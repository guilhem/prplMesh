/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "ap_autoconfiguration_task.h"
#include "../agent_db.h"
#include "../gate/controller_discovery.h"
#include "../gate/dpp_enrolment.h"
#include "../son_slave_thread.h"
#include "capability_reporting_task.h"
#include "link_metrics_collection_task.h"
#include <beerocks/tlvf/beerocks_message_apmanager.h>
#include <easylogging++.h>
#include <tlvf/wfa_map/tlvBackhaulStaRadioCapabilities.h>
#include <tlvf/wfa_map/tlvChannelScanReportingPolicy.h>
#include <tlvf/wfa_map/tlvControllerCapability.h>
#include <tlvf/wfa_map/tlvMetricReportingPolicy.h>
#include <tlvf/wfa_map/tlvProfile2UnsuccessfulAssociationPolicy.h>
#include <tlvf/wfa_map/tlvSteeringPolicy.h>

using namespace beerocks;
using namespace net;

namespace {
using Message = ieee1905_1::eMessageType;
using Profile = wfa_map::tlvProfile2MultiApProfile;
constexpr auto retry_interval = std::chrono::seconds(3);
} // namespace

ApAutoConfigurationTask::ApAutoConfigurationTask(slave_thread &btl_ctx,
                                                 ieee1905_1::CmduMessageTx &cmdu_tx)
    : Task(eTaskType::AP_AUTOCONFIGURATION), m_btl_ctx(btl_ctx), m_cmdu_tx(cmdu_tx)
{
}

uint16_t ApAutoConfigurationTask::next_mid()
{
    // Zero lets the transport choose a MID. The agent needs its own for correlation.
    if (++m_mid == UINT16_MAX) {
        m_mid = 1;
    }
    return m_mid;
}

void ApAutoConfigurationTask::handle_event(uint8_t event, const void *)
{
    if (event != INIT_TASK && event != START_AP_AUTOCONFIGURATION) {
        return;
    }
    {
        auto db = AgentDB::get();
        db->statuses.ap_autoconfiguration_completed = false;
        db->statuses.controller_connected           = false;
        db->controller_info                        = {};
    }
    m_pending_inventory.clear();
    m_state    = event == INIT_TASK ? State::IDLE : State::DISCOVER;
    m_deadline = {};
    m_attempts = 0;
    work();
}

void ApAutoConfigurationTask::work()
{
    const auto now = std::chrono::steady_clock::now();
    if (m_state == State::IDLE || now < m_deadline) {
        return;
    }
    auto db = AgentDB::get();
    m_deadline = now + retry_interval;
    switch (m_state) {
    case State::WAIT_INVENTORY:
        if (!m_pending_inventory.empty()) {
            for (const auto &iface : m_pending_inventory) {
                send_ap_bss_info_update_request(iface);
            }
            return;
        }
        if (send_bss_request()) {
            m_state = State::WAIT_BSS_RESPONSE;
        }
        return;
    case State::OPERATIONAL:
        if (!gate::controller_silent(db->controller_info.last_controller_contact_time, now)) {
            return;
        }
        // Keep hostapd and the wired backhaul running during controller recovery.
        db->statuses.ap_autoconfiguration_completed = false;
        db->statuses.controller_connected           = false;
        db->controller_info                        = {};
        m_attempts = 0;
        m_state    = State::DISCOVER;
        LOG(WARNING) << "No unicast controller contact for 180s, restarting discovery";
        break;
    case State::WAIT_BSS_RESPONSE:
    case State::WAIT_AGENT_LIST:
        // Repeat discovery after a lost response or controller restart. Old MIDs
        // cannot advance the new exchange.
        LOG(WARNING) << "DPP BSS enrolment timed out, retrying discovery";
        db->controller_info = {};
        m_state = State::DISCOVER;
        break;
    case State::DISCOVER:
        break;
    case State::IDLE:
        return;
    }

    // EasyMesh §6.1 allows one Search for all radios. §5.3.8 then uses one
    // BSS Configuration Request covering every radio on this agent.
    for (const auto radio : db->get_radios_list()) {
        if (!radio || radio->wifi_channel.get_freq_type() == FREQ_UNKNOWN) {
            continue;
        }
        m_band = radio->wifi_channel.get_freq_type();
        if (gate::controller_search(m_cmdu_tx, next_mid(), db->bridge.mac, m_band,
                                    db->device_conf.local_controller)) {
            m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx);
        }
        if (++m_attempts == 20 &&
            db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wired) {
            m_btl_ctx.send_event(slave_thread::eEvent::WIRED_ONBOARDING_FAILED);
        }
        return;
    }
}

bool ApAutoConfigurationTask::handle_cmdu(ieee1905_1::CmduMessageRx &rx, uint32_t iface_index,
                                          const sMacAddr &dst_mac, const sMacAddr &src_mac, int fd,
                                          std::shared_ptr<beerocks_header> header)
{
    if (rx.getMessageType() == Message::VENDOR_SPECIFIC_MESSAGE) {
        // Only local AP manager IPC carries VAP state.
        return fd != net::FileDescriptor::invalid_descriptor &&
               handle_vendor_specific(rx, src_mac, fd, header);
    }
    auto db = AgentDB::get();
    if (src_mac == network_utils::ZERO_MAC || (src_mac.oct[0] & 1) || dst_mac != db->bridge.mac ||
        (db->device_conf.local_controller && src_mac != db->bridge.mac) ||
        (db->controller_info.bridge_mac != network_utils::ZERO_MAC &&
         src_mac != db->controller_info.bridge_mac)) {
        return false;
    }
    switch (rx.getMessageType()) {
    case Message::AP_AUTOCONFIGURATION_RESPONSE_MESSAGE:
        if (m_state == State::DISCOVER && m_mid && rx.getMessageId() == m_mid &&
            gate::controller_response_band(rx) == m_band) {
            handle_controller_response(rx, iface_index, src_mac);
        }
        return true;
    case Message::BSS_CONFIGURATION_RESPONSE_MESSAGE:
        if (m_state == State::WAIT_BSS_RESPONSE &&
            gate::no_bss_changes(rx, m_mid, db->get_radios_list()) &&
            m_cmdu_tx.create(next_mid(), Message::BSS_CONFIGURATION_RESULT_MESSAGE) &&
            gate::add_bss_report(m_cmdu_tx, db->get_radios_list()) &&
            m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx)) {
            m_state    = State::WAIT_AGENT_LIST;
            m_deadline = std::chrono::steady_clock::now() + retry_interval;
        }
        return true;
    case Message::AGENT_LIST_MESSAGE:
        if (m_state == State::WAIT_AGENT_LIST && gate::secure_agent_list(rx, db->bridge.mac)) {
            m_state = State::OPERATIONAL;
            db->controller_info.last_controller_contact_time = std::chrono::steady_clock::now();
            db->statuses.ap_autoconfiguration_completed = true;
            db->statuses.controller_connected           = true;
            for (const auto radio : db->get_radios_list()) {
                m_btl_ctx.send_operating_channel_report(radio->front.iface_name);
                send_ap_connected_sta_notifications_request(radio->front.iface_name);
            }
            m_btl_ctx.notify_topology_change();
        }
        return true;
    case Message::MULTI_AP_POLICY_CONFIG_REQUEST_MESSAGE:
        if (db->statuses.controller_connected && src_mac == db->controller_info.bridge_mac) {
            handle_multi_ap_policy_config_request(rx);
        }
        return true;
    default:
        return false;
    }
}

void ApAutoConfigurationTask::handle_controller_response(ieee1905_1::CmduMessageRx &rx,
                                                         uint32_t iface_index,
                                                         const sMacAddr &src_mac)
{
    auto db = AgentDB::get();
    if (iface_index) {
        const auto iface = network_utils::linux_get_iface_name(iface_index);
        const auto matches = [&](const AgentDB::sEthernetPort &port) {
            return port.iface_name == iface;
        };
        const auto &ports = db->ethernet;
        if (std::any_of(ports.wan_candidates.begin(), ports.wan_candidates.end(), matches)) {
            m_btl_ctx.send_event(slave_thread::eEvent::WIRED_CONTROLLER_DETECTED, iface_index);
        }
    }
    // Transport authenticates the peer. A bridged LAN port is valid ingress.
    db->controller_info.last_controller_contact_time = std::chrono::steady_clock::now();
    db->controller_info.bridge_mac      = src_mac;
    db->controller_info.profile_support = Profile::MULTIAP_PROFILE_3;
    m_btl_ctx.send_event(slave_thread::eEvent::CONTROLLER_DISCOVERED);
    auto capability = rx.getClass<wfa_map::tlvControllerCapability>();
    if (capability && capability->flags().early_ap_capability) {
        db->controller_info.early_ap_capability = true;
        m_btl_ctx.send_event(slave_thread::eEvent::CONTROLLER_EARLY_AP_CAPABILITY);
    }

    m_pending_inventory.clear();
    for (const auto radio : db->get_radios_list()) {
        const auto &iface = radio->front.iface_name;
        m_pending_inventory.insert(iface);
        auto msg = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE>(m_cmdu_tx);
        if (msg) {
            msg->profile() = Profile::MULTIAP_PROFILE_3;
            m_btl_ctx.send_cmdu(m_btl_ctx.get_ap_manager_fd(iface), m_cmdu_tx);
        }
    }
    m_state = State::WAIT_INVENTORY;
    m_deadline = {};
    work();
}

bool ApAutoConfigurationTask::send_bss_request()
{
    auto db = AgentDB::get();
    if (!m_cmdu_tx.create(next_mid(), Message::BSS_CONFIGURATION_REQUEST_MESSAGE)) {
        return false;
    }
    auto profile = m_cmdu_tx.addClass<Profile>();
    if (!profile) {
        return false;
    }
    profile->profile() = Profile::MULTIAP_PROFILE_3;
    auto service = m_cmdu_tx.addClass<wfa_map::tlvSupportedService>();
    if (!service || !service->alloc_supported_service_list()) {
        return false;
    }
    std::get<1>(service->supported_service_list(0)) = wfa_map::tlvSupportedService::MULTI_AP_AGENT;
    for (const auto radio : db->get_radios_list()) {
        if (radio->back.iface_name.empty()) {
            continue;
        }
        using Backhaul = wfa_map::tlvBackhaulStaRadioCapabilities;
        auto backhaul = m_cmdu_tx.addClass<Backhaul>();
        if (!backhaul) {
            return false;
        }
        backhaul->ruid() = radio->front.iface_mac;
        if (radio->back.iface_mac != network_utils::ZERO_MAC) {
            backhaul->sta_mac_included() = Backhaul::FIELD_PRESENT;
            if (!backhaul->set_sta_mac(radio->back.iface_mac)) {
                return false;
            }
        }
        break;
    }
    CapabilityReportingTask capabilities(m_btl_ctx, m_cmdu_tx);
    if (!capabilities.add_radio_capabilities()) {
        return false;
    }
    auto request = m_cmdu_tx.addClass<wfa_map::tlvBssConfigurationRequest>();
    return request && request->set_dpp_configuration_request_object(
                          dpp_bss::request, std::strlen(dpp_bss::request)) &&
           m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx);
}

bool ApAutoConfigurationTask::handle_vendor_specific(
    ieee1905_1::CmduMessageRx &cmdu_rx, const sMacAddr &src_mac, int sd,
    std::shared_ptr<beerocks_header> beerocks_header)
{
    if (!beerocks_header) {
        LOG(ERROR) << "beerocks_header is nullptr";
        return false;
    }

    switch (beerocks_header->action_op()) {
    case beerocks_message::ACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION: {
        handle_vs_ap_enabled_notification(cmdu_rx, sd, beerocks_header);
        break;
    }
    case beerocks_message::ACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION: {
        handle_vs_vaps_list_update_notification(cmdu_rx, sd, beerocks_header);
        break;
    }

    default: {
        // Message was not handled, therefore return false.
        return false;
    }
    }
    return true;
}

void ApAutoConfigurationTask::handle_multi_ap_policy_config_request(
    ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto mid = cmdu_rx.getMessageId();
    LOG(DEBUG) << "Received MULTI_AP_POLICY_CONFIG_REQUEST_MESSAGE, mid=" << std::hex << int(mid);

    // send ACK_MESSAGE back to the controller
    if (!m_cmdu_tx.create(mid, ieee1905_1::eMessageType::ACK_MESSAGE)) {
        LOG(ERROR) << "cmdu creation of type ACK_MESSAGE, has failed";
        return;
    }
    LOG(DEBUG) << "Sending ACK message to the originator, mid=" << std::hex << mid;
    m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx);

    /** Steering Policy **/
    auto db                  = AgentDB::get();
    auto steering_policy_tlv = cmdu_rx.getClass<wfa_map::tlvSteeringPolicy>();
    if (steering_policy_tlv) {
        //BTM Steering Disallowed list
        std::unordered_set<sMacAddr> new_disallowed_stas;
        for (size_t i = 0; i < steering_policy_tlv->btm_steering_disallowed_sta_list_length();
             i++) {
            auto tuple = steering_policy_tlv->btm_steering_disallowed_sta_list(i);
            if (!std::get<0>(tuple)) {
                LOG(ERROR) << "Failed to get btm_steering_disallowed_sta[" << i
                           << "] from TLV_STEERING_POLICY";
                return;
            }
            new_disallowed_stas.insert(std::get<1>(tuple));
        }
        db->steering_policy.btm_steering_disallowed = std::move(new_disallowed_stas);
    }

    /** Link Metrics Policy **/
    auto metric_reporting_policy_tlv = cmdu_rx.getClass<wfa_map::tlvMetricReportingPolicy>();
    if (metric_reporting_policy_tlv) {
        for (size_t i = 0; i < metric_reporting_policy_tlv->metrics_reporting_conf_list_length();
             i++) {
            auto tuple = metric_reporting_policy_tlv->metrics_reporting_conf_list(i);
            if (!std::get<0>(tuple)) {
                LOG(ERROR) << "Failed to get metrics_reporting_conf[" << i
                           << "] from TLV_METRIC_REPORTING_POLICY";
                return;
            }

            auto metrics_reporting_conf = std::get<1>(tuple);

            auto radio =
                db->get_radio_by_mac(metrics_reporting_conf.radio_uid, AgentDB::eMacType::RADIO);
            if (!radio) {
                LOG(ERROR) << "RUID not found " << metrics_reporting_conf.radio_uid;
                continue;
            }

            radio->ap_metrics_reporting_policy = metrics_reporting_conf.policy;

            auto monitor_fd = m_btl_ctx.get_monitor_fd(radio->front.iface_name);

            /**
             * The Agent forwards the request message again "as is" to the monitor thread.
             */
            if (monitor_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
                LOG(ERROR) << "monitor_socket is null";
                return;
            }

            if (!m_btl_ctx.forward_cmdu_to_uds(monitor_fd, cmdu_rx)) {
                LOG(ERROR) << "Failed to forward message to monitor";
                return;
            }
        }

        /**
         * The AP Metrics Reporting Interval field indicates if periodic AP metrics reporting is
         * to be enabled, and if so the cadence.
         */
        db->link_metrics_policy.reporting_interval_sec =
            metric_reporting_policy_tlv->metrics_reporting_interval_sec();

        /**
         * Notify the link metrics collection task that the metric reporting policy has been
         * updated. It will start or update a timer for periodic reporting if necessary.
         */
        m_btl_ctx.task_pool_send_event(
            eTaskType::LINK_METRICS_COLLECTION,
            LinkMetricsCollectionTask::eEvent::METRIC_REPORTING_POLICY_UPDATED);
    }

    /** Channel Scan Policy **/
    auto channel_scan_reporting_policy = cmdu_rx.getClass<wfa_map::tlvChannelScanReportingPolicy>();
    if (channel_scan_reporting_policy) {
        db->link_metrics_policy.report_independent_channel_scans =
            (channel_scan_reporting_policy->report_independent_channel_scans() ==
             channel_scan_reporting_policy->REPORT_INDEPENDENT_CHANNEL_SCANS);
    }

    /** Unsuccessful Association Policy **/
    const auto unsuccessful_association_policy_tlv =
        cmdu_rx.getClass<wfa_map::tlvProfile2UnsuccessfulAssociationPolicy>();
    if (unsuccessful_association_policy_tlv) {
        // Set enable/disable
        db->link_metrics_policy.report_unsuccessful_associations =
            unsuccessful_association_policy_tlv->report_unsuccessful_associations().report;

        // Set reporting rate
        db->link_metrics_policy.failed_associations_maximum_reporting_rate =
            unsuccessful_association_policy_tlv->maximum_reporting_rate();

        // Reset internal counters
        db->link_metrics_policy.number_of_reports_in_last_minute = 0;
        db->link_metrics_policy.failed_association_last_reporting_time_point =
            std::chrono::steady_clock::time_point::min();

        LOG(DEBUG) << "Unsuccessful Association Policy tlv found, mid: " << mid
                   << "\n Report: " << db->link_metrics_policy.report_unsuccessful_associations
                   << "; maximum reporting rate: "
                   << db->link_metrics_policy.failed_associations_maximum_reporting_rate;
    }

    return;
}

void ApAutoConfigurationTask::handle_vs_ap_enabled_notification(
    ieee1905_1::CmduMessageRx &cmdu_rx, int fd, std::shared_ptr<beerocks_header> beerocks_header)
{
    auto notification_in =
        beerocks_header
            ->addClass<beerocks_message::cACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION>();
    if (!notification_in) {
        LOG(ERROR) << "addClass cACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION failed";
        return;
    }

    auto radio_iface = m_btl_ctx.m_radio_managers.get_radio_iface_from_fd(fd);

    auto db    = AgentDB::get();
    auto radio = db->radio(radio_iface);
    if (!radio) {
        return;
    }

    LOG(INFO) << "received ACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION "
              << notification_in->vap_info().iface_name;

    const auto &vap_info = notification_in->vap_info();
    auto bssid           = std::find_if(radio->front.bssids.begin(), radio->front.bssids.end(),
                              [&vap_info](const beerocks::AgentDB::sRadio::sFront::sBssid &bssid) {
                                  return bssid.mac == vap_info.mac;
                              });
    if (bssid == radio->front.bssids.end()) {
        LOG(ERROR) << "Radio does not contain BSSID: " << vap_info.mac;
        return;
    }

    // Update VAP info (BSSID) in the AgentDB
    bssid->sae_mode      = m_btl_ctx.steering_sae_mode(radio_iface, vap_info);
    bssid->iface_name    = vap_info.iface_name;
    bssid->active        = true;
    bssid->enabled       = true;
    bssid->ssid          = vap_info.ssid;
    bssid->fronthaul_bss = vap_info.fronthaul_vap;
    bssid->backhaul_bss  = vap_info.backhaul_vap;
    if (vap_info.backhaul_vap) {
        bssid->backhaul_bss_disallow_profile1_agent_association =
            vap_info.profile1_backhaul_sta_association_disallowed;
        bssid->backhaul_bss_disallow_profile2_agent_association =
            vap_info.profile2_backhaul_sta_association_disallowed;
    }

    bssid->mld_id          = notification_in->mld_unit();
    bssid->configured_ssid = notification_in->configured_ssid_str();
    bssid->link_id         = vap_info.link_id;
    bssid->apmld_mac       = vap_info.ap_mld_mac;

    if (update_ap_mld_link(db->ap_mld_configurations, vap_info.ssid, radio->front.iface_mac,
                           vap_info.mac, vap_info.link_id, vap_info.ap_mld_mac)) {
        LOG(DEBUG) << "Affiliated AP updated for SSID: " << vap_info.ssid
                   << ", ruid: " << radio->front.iface_mac << ", bssid: " << vap_info.mac
                   << ", link_id: " << int(vap_info.link_id)
                   << ", AP MLD MAC: " << vap_info.ap_mld_mac;
    }

    if (db->statuses.controller_connected) {
        m_btl_ctx.notify_topology_change();
    }
}

void ApAutoConfigurationTask::handle_vs_vaps_list_update_notification(
    ieee1905_1::CmduMessageRx &cmdu_rx, int fd, std::shared_ptr<beerocks_header> beerocks_header)
{
    auto notification_in =
        beerocks_header
            ->addClass<beerocks_message::cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION>();
    if (!notification_in) {
        LOG(ERROR) << "addClass cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION failed";
        return;
    }

    auto radio_iface = m_btl_ctx.m_radio_managers.get_radio_iface_from_fd(fd);
    auto db          = AgentDB::get();
    auto radio       = db->radio(radio_iface);
    if (!radio) {
        return;
    }

    const auto &fronthaul_iface = radio->front.iface_name;

    m_btl_ctx.update_vaps_info(fronthaul_iface, notification_in->params().vaps);
    m_btl_ctx.update_vaps_type(fronthaul_iface, notification_in->vap_type_list().vap_types);
    m_btl_ctx.update_vaps_mld_units(fronthaul_iface,
                                    notification_in->vap_mld_unit_list().vap_mld_units);

    if (m_state == State::WAIT_INVENTORY && m_pending_inventory.erase(radio_iface) &&
        m_pending_inventory.empty()) {
        m_deadline = {};
    }
    if (db->statuses.controller_connected) {
        m_btl_ctx.notify_topology_change();
    }
}

bool ApAutoConfigurationTask::send_ap_bss_info_update_request(const std::string &radio_iface)
{
    // request the current vap list from ap_manager
    auto request = message_com::create_vs_message<
        beerocks_message::cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_REQUEST>(m_cmdu_tx);
    if (!request) {
        LOG(ERROR) << "Failed building cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_REQUEST message!";
        return false;
    }
    auto ap_manager_fd = m_btl_ctx.get_ap_manager_fd(radio_iface);
    return m_btl_ctx.send_cmdu(ap_manager_fd, m_cmdu_tx);
}

bool ApAutoConfigurationTask::send_ap_connected_sta_notifications_request(
    const std::string &radio_iface)
{
    // request the current vap list from ap_manager
    auto client_notifications_request = message_com::create_vs_message<
        beerocks_message::
            cACTION_APMANAGER_HOSTAP_GENERATE_CLIENT_ASSOCIATION_NOTIFICATIONS_REQUEST>(m_cmdu_tx);
    if (!client_notifications_request) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }
    auto ap_manager_fd = m_btl_ctx.get_ap_manager_fd(radio_iface);
    return m_btl_ctx.send_cmdu(ap_manager_fd, m_cmdu_tx);
}
