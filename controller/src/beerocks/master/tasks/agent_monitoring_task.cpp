/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2021 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "agent_monitoring_task.h"
#include "../db/db_algo.h"
#include "../son_actions.h"

#include <bcl/beerocks_string_utils.h>
#include <beerocks/tlvf/beerocks_message_control.h>
#include <bpl/bpl_cfg.h>
#include <easylogging++.h>
#include <tlvf/ieee_1905_1/tlv1905NeighborDevice.h>
#include <tlvf/ieee_1905_1/tlvDeviceInformation.h>
#include <tlvf/wfa_map/tlvApExtendedMetrics.h>
#include <tlvf/wfa_map/tlvApOperationalBSS.h>
#include <tlvf/wfa_map/tlvClientAssociationEvent.h>
#include <tlvf/wfa_map/tlvMetricReportingPolicy.h>
#include <tlvf/wfa_map/tlvProfile2Default802dotQSettings.h>
#include <tlvf/wfa_map/tlvProfile2RadioMetrics.h>
#include <tlvf/wfa_map/tlvProfile2TrafficSeparationPolicy.h>
#include <tlvf/wfa_map/tlvProfile2UnsuccessfulAssociationPolicy.h>
#include <tlvf/wfa_map/tlvQoSManagementDescriptor.h>
#include <tlvf/wfa_map/tlvQoSManagementPolicy.h>
#include <tlvf/wfa_map/tlvSteeringPolicy.h>

#include <cstdint>
#include <limits>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace beerocks;
using namespace net;
using namespace son;

constexpr std::chrono::seconds M1_TASK_RESCHEDULE_DELAY{1};

agent_monitoring_task::agent_monitoring_task(db &database_, ieee1905_1::CmduMessageTx &cmdu_tx_,
                                             task_pool &tasks_, const std::string &task_name_)
    : task(task_name_), database(database_), cmdu_tx(cmdu_tx_), tasks(tasks_)
{
}

void agent_monitoring_task::work()
{
    if (!m_ap_autoconfig_renew_sent) {
        /**
         * Usually, the ap-configuration sequence is started when the agent sends the ap-config
         * search request message, to which the controller responds with the ap-config response
         * message.
         * But with the scenario presented in PPM-1390, the controller process is restarted and
         * loads without ever receiving an ap-config search request message.
         * To resolve this, we can initialize the ap-config "handshake" by sending a ap-config
         * renew message, informing the agent of a newly restarted controller process.
         * To make sure all the tasks in the controller are running correctly, we need to send
         * the ap-config renew message after the controller finished its startup function,
         * during the event loop handling.
         * Doing this will give all the controller tasks enough time to finish their
         * initialization.
         * Since the agent_monitoring_task is responsible for handling the AGENT_JOIN as well as
         * the WSC autoconfiguration, it was suggested as the best place to send the ap-config
         * renew message from.
         **/
        son_actions::send_ap_config_renew_msg(cmdu_tx, database);
        m_ap_autoconfig_renew_sent = true;
    }

    if (m_m1_task_defer_armed && std::chrono::steady_clock::now() < m_m1_task_not_before) {
        return;
    }

    // Defer window has expired (or was not armed). Allow draining.
    m_m1_task_defer_armed = false;

    /**
     * Launch at most one pending M1-triggered task per work() invocation.
     *
     * This prevents monopolizing the event loop and helps keep the controller
     * responsive while draining queued agent requests and queries across
     * successive work() calls.
     **/
    for (const auto &agent : database.get_all_connected_agents()) {
        if (agent->is_m1_task_pending) {
            execute_deferred_task(*agent);
            agent->is_m1_task_pending = false;
            break;
        }
    }
}

bool agent_monitoring_task::handle_ieee1905_1_msg(const sMacAddr &src_mac,
                                                  ieee1905_1::CmduMessageRx &cmdu_rx)
{
    switch (cmdu_rx.getMessageType()) {
    case ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_WSC_MESSAGE: {
        // Controller::handle_cmdu dispatches only validated joins.
        return schedule_task(src_mac);
    }
    case ieee1905_1::eMessageType::TOPOLOGY_RESPONSE_MESSAGE: {
        start_agent_monitoring(src_mac, cmdu_rx);
        break;
    }
    case ieee1905_1::eMessageType::AP_METRICS_RESPONSE_MESSAGE: {
        save_bss_statistics(cmdu_rx);
        save_radio_statistics(src_mac, cmdu_rx);
        break;
    }
    default: {
        return false;
    }
    }
    return true;
}

void agent_monitoring_task::handle_event(int event_type, void *obj)
{
    switch (event_type) {
    case (DISCONNECTED): {
        if (!obj) {
            LOG(ERROR) << "Missing required Agent MAC";
            return;
        }

        std::string agent_mac = *static_cast<std::string *>(obj);
        auto agent            = database.m_agents.get(tlvf::mac_from_string(agent_mac));
        if (!agent) {
            LOG(INFO) << "Agent with mac is not found in database mac=" << agent_mac;
            return;
        }

        dm_add_agent_disconnected_event(agent->al_mac);
        break;
    }
    default:
        break;
    }
}

bool agent_monitoring_task::start_agent_monitoring(const sMacAddr &src_mac,
                                                   ieee1905_1::CmduMessageRx &cmdu_rx)
{
    LOG(DEBUG) << "Starting agent monitoring for agent " << src_mac;
    auto tlvDeviceInformation = cmdu_rx.getClass<ieee1905_1::tlvDeviceInformation>();
    if (!tlvDeviceInformation) {
        LOG(ERROR) << "ieee1905_1::tlvDeviceInformation not found";
        return false;
    }

    const auto &al_mac = tlvDeviceInformation->mac();
    auto ap_op_bss_tlv = cmdu_rx.getClass<wfa_map::tlvApOperationalBSS>();
    if (!ap_op_bss_tlv) {
        LOG(ERROR) << "ieee1905_1::tlvApOperationalBSS not found";
        return false;
    }

    if (al_mac != src_mac || !database.is_prplmesh(src_mac)) {
        return false;
    }

    if (m_agents.count(src_mac)) {
        dm_add_agent_disconnected_event(src_mac); // Agent reconnecting.

        if (!database.dm_check_objects_limit(m_agents[src_mac], MAX_EVENT_HISTORY_SIZE)) {
            return false;
        }
    }
    auto agent_connected_event_path = dm_add_agent_connected_event(src_mac, ap_op_bss_tlv, cmdu_rx);

    if (agent_connected_event_path.empty() && NBAPI_ON) {
        LOG(ERROR) << "Failed to add AgentConnectedEvent";
        return false;
    }
    m_agents[src_mac].push(agent_connected_event_path);

    if (!dm_add_neighbor_to_agent_connected_event(agent_connected_event_path, cmdu_rx)) {
        LOG(ERROR) << "Failed to add " << agent_connected_event_path << ".Neighbor";
        return false;
    }
    if (database.get_agent_monitoring_task_id() == db::TASK_ID_NOT_FOUND) {
        database.assign_agent_monitoring_task_id(id);
    }

    return true;
}

bool agent_monitoring_task::schedule_task(const sMacAddr &src_mac)
{
    // Coalesce per-radio joins and request one inventory per agent.
    auto agent = database.m_agents.get(src_mac);
    if (!agent || !agent->is_prplmesh || agent->state != STATE_CONNECTED) {
        return false;
    }
    // Mark the agent's M1-triggered requests and queries as pending.
    agent->is_m1_task_pending = true;

    // M1 messages may arrive in bursts from many agents, and also per radio
    // from the same agent. Arm deferral so the corresponding requests and
    // queries can be launched later in a coalesced manner.
    m_m1_task_defer_armed = true;
    m_m1_task_not_before  = std::chrono::steady_clock::now() + M1_TASK_RESCHEDULE_DELAY;

    return true;
}

bool agent_monitoring_task::execute_deferred_task(const Agent &agent)
{
    if (!send_multi_ap_policy_config_request(agent.al_mac, cmdu_tx)) {
        LOG(ERROR) << "Failed to send Metric Reporting Policy to radio agent=" << agent.al_mac;
    }

    if (!database.setting_certification_mode()) {
        son_actions::send_topology_query_msg(agent.al_mac, cmdu_tx, database);
        // trigger AP capability query
        if (!cmdu_tx.create(0, ieee1905_1::eMessageType::AP_CAPABILITY_QUERY_MESSAGE)) {
            LOG(ERROR) << "Failed building message AP_CAPABILITY_QUERY_MESSAGE!";
            return false;
        }
        son_actions::send_cmdu_to_agent(agent.al_mac, cmdu_tx, database);
    }

    if (agent.profile > wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1) {

        if (!send_backhaul_sta_capability_query(agent.al_mac, cmdu_tx)) {
            LOG(ERROR) << "Failed to send Backhaul STA Capability Query to agent=" << agent.al_mac;
        }
    }

    return true;
}

bool agent_monitoring_task::send_multi_ap_policy_config_request(const sMacAddr &dst_mac,
                                                                ieee1905_1::CmduMessageTx &cmdu_tx)
{
    if (!cmdu_tx.create(0, ieee1905_1::eMessageType::MULTI_AP_POLICY_CONFIG_REQUEST_MESSAGE)) {
        LOG(ERROR) << "Failed building MULTI_AP_POLICY_CONFIG_REQUEST_MESSAGE ! ";
        return false;
    }

    auto agent = database.m_agents.get(dst_mac);
    if (!agent) {
        LOG(ERROR) << "Agent with mac is not found in database mac=" << dst_mac;
        return false;
    }

    auto metric_reporting_policy_tlv = cmdu_tx.addClass<wfa_map::tlvMetricReportingPolicy>();
    if (!metric_reporting_policy_tlv) {
        LOG(ERROR) << "addClass wfa_map::tlvMetricReportingPolicy has failed";
        return false;
    }

    metric_reporting_policy_tlv->metrics_reporting_interval_sec() =
        database.config.link_metrics_request_interval_seconds.count();

    if (!metric_reporting_policy_tlv->alloc_metrics_reporting_conf_list(agent->radios.size())) {
        LOG(ERROR) << "alloc_metrics_reporting_conf_list() has failed";
        return false;
    }

    uint8_t radio_idx = 0;
    for (const auto &radio : agent->radios) {
        if (!std::get<0>(metric_reporting_policy_tlv->metrics_reporting_conf_list(radio_idx))) {
            LOG(ERROR) << "Failed to get metrics_reporting_conf from TLV_METRIC_REPORTING_POLICY";
            return false;
        }

        auto &reporting_conf =
            std::get<1>(metric_reporting_policy_tlv->metrics_reporting_conf_list(radio_idx));

        reporting_conf.radio_uid = radio.second->radio_uid;
        reporting_conf.policy.include_associated_sta_link_metrics_tlv_in_ap_metrics_response =
            radio.second->metric_reporting_policies.assoc_sta_link_metrics_inclusion_policy =
                database.config.assoc_sta_link_metrics_inclusion_policy;
        reporting_conf.policy.include_associated_sta_traffic_stats_tlv_in_ap_metrics_response =
            radio.second->metric_reporting_policies.assoc_sta_traffic_stats_inclusion_policy =
                database.config.assoc_sta_traffic_stats_inclusion_policy;
        reporting_conf.policy
            .include_associated_wifi_6_sta_status_report_tlv_in_ap_metrics_response =
            radio.second->metric_reporting_policies.assoc_wifi6_sta_status_report_inclusion_policy =
                database.config.assoc_wifi6_sta_status_report_inclusion_policy;

        reporting_conf.sta_metrics_reporting_rcpi_threshold =
            radio.second->metric_reporting_policies.sta_reporting_rcpi_threshold =
                database.config.sta_reporting_rcpi_threshold;
        reporting_conf.sta_metrics_reporting_rcpi_hysteresis_margin_override =
            radio.second->metric_reporting_policies
                .sta_reporting_rcpi_hyst_margin_override_threshold =
                database.config.sta_reporting_rcpi_hysteresis_margin_override_threshold;
        reporting_conf.ap_channel_utilization_reporting_threshold =
            radio.second->metric_reporting_policies.ap_reporting_channel_utilization_threshold =
                database.config.ap_reporting_channel_utilization_threshold;
        radio_idx++;
    }

    if (!database.dm_set_metric_reporting_policies(*agent)) {
        LOG(ERROR) << "Failed to set metric reporting policy parameters in DM for Agent"
                   << agent->al_mac;
        return false;
    }

    return son_actions::send_cmdu_to_agent(dst_mac, cmdu_tx, database);
}

bool agent_monitoring_task::send_backhaul_sta_capability_query(const sMacAddr &dst_mac,
                                                               ieee1905_1::CmduMessageTx &cmdu_tx)
{
    LOG(DEBUG) << "Preparing BACKHAUL_STA_CAPABILITY_QUERY_MESSAGE, dst_mac=" << dst_mac;
    if (!cmdu_tx.create(0, ieee1905_1::eMessageType::BACKHAUL_STA_CAPABILITY_QUERY_MESSAGE)) {
        LOG(ERROR) << "Failed building BACKHAUL_STA_CAPABILITY_QUERY_MESSAGE ! ";
        return false;
    }

    return son_actions::send_cmdu_to_agent(dst_mac, cmdu_tx, database);
}

void agent_monitoring_task::dm_add_sta_to_agent_connected_event(
    const std::string &obj_path, const sMacAddr &bssid,
    std::shared_ptr<wfa_map::tlvAssociatedClients> &assoc_client_tlv)
{
    auto ambiorix_dm = database.get_ambiorix_obj();

    if (!ambiorix_dm) {
        LOG(ERROR) << "Failed to get Ambiorix datamodel";
        return;
    }
    for (int i = 0; i < assoc_client_tlv->bss_list_length(); i++) {
        auto bss = std::get<1>(assoc_client_tlv->bss_list(i));

        if (bssid == bss.bssid()) {
            for (int j = 0; j < bss.clients_associated_list_length(); j++) {
                auto sta      = std::get<1>(bss.clients_associated_list(j));
                auto sta_path = ambiorix_dm->add_instance(obj_path + ".STA");

                if (sta_path.empty() && NBAPI_ON) {
                    LOG(ERROR) << "Failed to add " << obj_path << ".STA, mac: " << sta.mac();
                    return;
                }
                ambiorix_dm->set_current_time(sta_path);
                auto trans = ambiorix_dm->create_transaction(sta_path);
                if (!trans) {
                    continue;
                }

                bool ret = true;
                ret &= trans->set("MACAddress", sta.mac());
                ret &= trans->set("LastConnectTime", sta.time_since_last_association_sec());
                ret &= trans->apply();
                if (!ret) {
                    LOG(ERROR) << "Failed to set values of " << sta_path;
                }
            }
            return;
        }
    }
}

std::string agent_monitoring_task::dm_add_agent_connected_event(
    const sMacAddr &agent_mac, std::shared_ptr<wfa_map::tlvApOperationalBSS> &ap_op_bss_tlv,
    ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto ambiorix_dm = database.get_ambiorix_obj();

    if (!ambiorix_dm) {
        LOG(ERROR) << "Failed to get Ambiorix datamodel";
        return {};
    }

    auto tlv_assoc_client = cmdu_rx.getClass<wfa_map::tlvAssociatedClients>();

    if (!tlv_assoc_client) {
        LOG(DEBUG) << "getClass tlvAssociatedClients failed";
    }

    std::string agent_connected_event_path =
        CONTROLLER_ROOT_DM ".AgentConnectedEvent.AgentConnected";
    std::string agent_connected_path = ambiorix_dm->add_instance(agent_connected_event_path);

    if (agent_connected_path.empty() && NBAPI_ON) {
        LOG(ERROR) << "Failed to add " << agent_connected_event_path << ", mac: " << agent_mac;
        return {};
    }

    ambiorix_dm->set(agent_connected_path, "ID", agent_mac);
    ambiorix_dm->set_current_time(agent_connected_path);
    for (int i = 0; i < ap_op_bss_tlv->radio_list_length(); i++) {
        auto radio      = std::get<1>(ap_op_bss_tlv->radio_list(i));
        auto radio_path = ambiorix_dm->add_instance(agent_connected_path + ".Radio");

        if (radio_path.empty() && NBAPI_ON) {
            LOG(ERROR) << "Failed to add " << agent_connected_path
                       << ".Radio, mac: " << radio.radio_uid();
            return agent_connected_path;
        }
        ambiorix_dm->set(radio_path, "ID", radio.radio_uid());
        for (int j = 0; j < radio.radio_bss_list_length(); j++) {
            auto bss      = std::get<1>(radio.radio_bss_list(j));
            auto bss_path = ambiorix_dm->add_instance(radio_path + ".BSS");

            if (bss_path.empty() && NBAPI_ON) {
                LOG(ERROR) << "Failed to add " << radio_path << ".BSS BSSID: " << bss.radio_bssid();
                return agent_connected_path;
            }
            auto trans = ambiorix_dm->create_transaction(bss_path);
            if (trans) {
                bool ret = true;
                ret &= trans->set("BSSID", bss.radio_bssid());
                ret &= trans->set("SSID", bss.ssid_str());
                ret &= trans->apply();
                if (!ret) {
                    LOG(ERROR) << "Failed to set values of " << bss_path;
                }
            }
            if (tlv_assoc_client) {
                dm_add_sta_to_agent_connected_event(bss_path, bss.radio_bssid(), tlv_assoc_client);
            }
        }
    }
    return agent_connected_path;
}

bool agent_monitoring_task::dm_add_neighbor_to_agent_connected_event(
    const std::string &event_path, ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto ambiorix_dm = database.get_ambiorix_obj();

    if (!ambiorix_dm) {
        LOG(ERROR) << "Failed to get Ambiorix datamodel";
        return {};
    }

    auto tlv1905NeighborDeviceList = cmdu_rx.getClassList<ieee1905_1::tlv1905NeighborDevice>();
    for (const auto &tlv1905NeighborDevice : tlv1905NeighborDeviceList) {
        if (!tlv1905NeighborDevice) {
            LOG(ERROR) << "getClassList<ieee1905_1::tlv1905NeighborDevice> failed";
            return false;
        }
        auto device_count = tlv1905NeighborDevice->mac_al_1905_device_length() /
                            sizeof(ieee1905_1::tlv1905NeighborDevice::sMacAl1905Device);
        for (size_t i = 0; i < device_count; i++) {
            const auto neighbor_al_mac_tuple = tlv1905NeighborDevice->mac_al_1905_device(i);

            if (!std::get<0>(neighbor_al_mac_tuple)) {
                LOG(ERROR) << "Failed to get al_mac element.";
                return false;
            }

            auto &neighbor_mac = std::get<1>(neighbor_al_mac_tuple).mac;
            auto neighbor_path = ambiorix_dm->add_instance(event_path + ".Neighbor");

            if (neighbor_path.empty() && NBAPI_ON) {
                LOG(ERROR) << "Failed to add " << event_path << ".Neighbor";
                return false;
            }
            if (!ambiorix_dm->set(neighbor_path, "ID", neighbor_mac)) {
                LOG(ERROR) << "Failed to set ID for : " << neighbor_path;
                return false;
            }
        }
    }
    return true;
}

void agent_monitoring_task::save_bss_statistics(ieee1905_1::CmduMessageRx &cmdu_rx)
{
    for (auto ap_extended_metric_tlv : cmdu_rx.getClassList<wfa_map::tlvApExtendedMetrics>()) {
        auto bss_stats = std::make_shared<sBssStats>();

        bss_stats->unicast_bytes_sent       = ap_extended_metric_tlv->unicast_bytes_sent();
        bss_stats->unicast_bytes_received   = ap_extended_metric_tlv->unicast_bytes_received();
        bss_stats->multicast_bytes_sent     = ap_extended_metric_tlv->multicast_bytes_sent();
        bss_stats->multicast_bytes_received = ap_extended_metric_tlv->multicast_bytes_received();
        bss_stats->broadcast_bytes_sent     = ap_extended_metric_tlv->broadcast_bytes_sent();
        bss_stats->broadcast_bytes_received = ap_extended_metric_tlv->broadcast_bytes_received();
        m_bss_stats[ap_extended_metric_tlv->bssid()] = bss_stats;
    }
}

void agent_monitoring_task::save_radio_statistics(const sMacAddr &src_mac,
                                                  ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto radio_metrics_tlv = cmdu_rx.getClass<wfa_map::tlvProfile2RadioMetrics>();
    auto agent             = database.m_agents.get(src_mac);

    if (!agent) {
        LOG(ERROR) << "Agent with mac is not found in database mac=" << src_mac;
        return;
    }
    if (!radio_metrics_tlv) {
        if (agent->profile >
            wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1) {
            LOG(ERROR) << "Agent " << src_mac << " has profile " << agent->profile
                       << ", it should have included Profile2 Radio Metrics!";
        }
        return;
    }

    auto radio_stats = std::make_shared<sRadioStats>();

    radio_stats->noise                            = radio_metrics_tlv->noise();
    radio_stats->transmit                         = radio_metrics_tlv->transmit();
    radio_stats->receive_self                     = radio_metrics_tlv->receive_self();
    radio_stats->receive_other                    = radio_metrics_tlv->receive_other();
    radio_stats->utilization                      = 0; // TO DO: PPM-1136
    m_radio_stats[radio_metrics_tlv->radio_uid()] = radio_stats;
}

bool agent_monitoring_task::dm_add_agent_disconnected_event(const sMacAddr &agent_mac)
{
    if (!database.dm_check_objects_limit(m_disconnected, MAX_EVENT_HISTORY_SIZE)) {
        LOG(ERROR) << "Failed to remove overflow AgentDisconnectedEvent objects.";
        return false;
    }

    auto ambiorix_dm = database.get_ambiorix_obj();

    if (!ambiorix_dm) {
        LOG(ERROR) << "ambiorix_dm is nullptr";
        return false;
    }

    std::string agent_discon_event_path =
        CONTROLLER_ROOT_DM ".AgentDisconnectedEvent.AgentDisconnected";
    std::string agent_discon_path = ambiorix_dm->add_instance(agent_discon_event_path);

    if (agent_discon_path.empty()) {
        LOG(ERROR) << "Failed to add " << agent_discon_event_path << " for mac: " << agent_mac;
        return false;
    }
    m_disconnected.push(agent_discon_path);
    if (!ambiorix_dm->set(agent_discon_path, "ID", agent_mac)) {
        LOG(ERROR) << "Failed to set " << agent_discon_path << "ID";
        return false;
    }
    if (!dm_set_agent_disconnected_event_params(agent_discon_path, agent_mac)) {
        return false;
    }
    return true;
}

bool agent_monitoring_task::dm_set_agent_disconnected_event_params(
    const std::string &agent_discon_path, const sMacAddr &agent_mac)
{
    bool ok          = true;
    auto ambiorix_dm = database.get_ambiorix_obj();

    if (!ambiorix_dm) {
        LOG(ERROR) << "ambiorix_dm is nullptr";
        return false;
    }

    auto agent = database.m_agents.get(agent_mac);

    if (!agent) {
        LOG(ERROR) << "Agent with mac is not found in database mac=" << agent_mac;
        return false;
    }
    for (const auto &radio : agent->radios) {

        auto radio_path = ambiorix_dm->add_instance(agent_discon_path + ".Radio");

        if (radio_path.empty() && NBAPI_ON) {
            LOG(ERROR) << "Failed to add " << agent_discon_path + ".Radio"
                       << ". MAC: " << radio.first;
            return false;
        }
        auto radio_stats = m_radio_stats.get(radio.first);
        auto trans       = ambiorix_dm->create_transaction(radio_path);
        if (!trans) {
            return false;
        }

        ok &= trans->set("ID", radio.first);
        if (radio_stats) {
            ok &= trans->set("Utilization", radio_stats->utilization);
            ok &= trans->set("Transmit", radio_stats->transmit);
            ok &= trans->set("ReceiveSelf", radio_stats->receive_self);
            ok &= trans->set("ReceiveOther", radio_stats->receive_other);
            ok &= trans->set("Noise", radio_stats->noise);
        }
        ok &= trans->apply();
        if (!ok) {
            LOG(ERROR) << "Failed to set parameter for " << radio_path;
            return false;
        }
        for (const auto &bss : radio.second->bsses) {

            auto bss_path = ambiorix_dm->add_instance(radio_path + ".BSS");

            if (bss_path.empty() && NBAPI_ON) {
                LOG(ERROR) << "Failed to add " << radio_path + ".BSS"
                           << ". BSSID: " << bss.first;
                return false;
            }
            auto bss_stats = m_bss_stats.get(bss.first);
            trans          = ambiorix_dm->create_transaction(bss_path);
            if (!trans) {
                return false;
            }

            ok &= trans->set("BSSID", bss.first);
            if (bss_stats) {
                ok &= trans->set("UnicastBytesSent", bss_stats->unicast_bytes_sent);
                ok &= trans->set("UnicastBytesReceived", bss_stats->unicast_bytes_received);
                ok &= trans->set("MulticastBytesSent", bss_stats->multicast_bytes_sent);
                ok &= trans->set("MulticastBytesReceived", bss_stats->multicast_bytes_received);
                ok &= trans->set("BroadcastBytesSent", bss_stats->broadcast_bytes_sent);
                ok &= trans->set("BroadcastBytesReceived", bss_stats->broadcast_bytes_received);
            }
            ok &= trans->apply();
            if (!ok) {
                LOG(ERROR) << "Failed to set parameter for " << bss_path;
                return false;
            }
            for (const auto &sta : bss.second->connected_stations) {

                auto sta_path = ambiorix_dm->add_instance(bss_path + ".STA");

                if (sta_path.empty() && NBAPI_ON) {
                    LOG(ERROR) << "Failed to add " << bss_path + ".STA"
                               << ". MAC: " << sta.first;
                    return false;
                }
                if (!ambiorix_dm->set(sta_path, "MACAddress", sta.first)) {
                    LOG(ERROR) << "Failed to set MACAddress for " << sta_path;
                    return false;
                }
            }
        }
    }

    auto neighbors = database.get_1905_1_neighbors(agent_mac);

    for (const auto &neighbor : neighbors) {
        auto neighbor_path = ambiorix_dm->add_instance(agent_discon_path + ".Neighbor");

        if (neighbor_path.empty() && NBAPI_ON) {
            LOG(ERROR) << "Failed to add " << agent_discon_path + ".Neighbor"
                       << ". MAC: " << neighbor;
            return false;
        }
        ok &= ambiorix_dm->set(neighbor_path, "ID", neighbor);
    }
    if (!ok) {
        LOG(ERROR) << "Failed to set some of parameter for " << agent_discon_path;
    }
    return ok;
}
