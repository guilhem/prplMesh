/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "ap_autoconfiguration_task.h"
#include "link_metrics_collection_task.h"

#include "../agent_db.h"
#include "../son_slave_thread.h"
#include "../tlvf_utils.h"
#include "multi_vendor.h"
#include <bcl/beerocks_config_file.h>

#include <bcl/beerocks_utils.h>
#include <bcl/beerocks_version.h>
#include <bcl/beerocks_wifi_channel.h>
#include <bcl/network/network_utils.h>
#include <mapf/common/utils.h>

#include <beerocks/tlvf/beerocks_message.h>
#include <beerocks/tlvf/beerocks_message_apmanager.h>
#include <beerocks/tlvf/beerocks_message_control.h>
#include <beerocks/tlvf/beerocks_message_monitor.h>
#include <beerocks/tlvf/beerocks_message_platform.h>

#include <mapf/common/encryption.h>
#include <tlvf/WSC/m1.h>
#include <tlvf/airties/eAirtiesTLVId.h>
#include <tlvf/airties/tlvAirtiesMsgType.h>
#include <tlvf/airties/tlvAirtiesRadioCapability.h>
#include <tlvf/ieee_1905_1/tlvAlMacAddress.h>
#include <tlvf/ieee_1905_1/tlvAutoconfigFreqBand.h>
#include <tlvf/ieee_1905_1/tlvSearchedRole.h>
#include <tlvf/ieee_1905_1/tlvSupportedFreqBand.h>
#include <tlvf/ieee_1905_1/tlvSupportedRole.h>
#include <tlvf/wfa_map/tlvApRadioIdentifier.h>
#include <tlvf/wfa_map/tlvChannelScanReportingPolicy.h>
#include <tlvf/wfa_map/tlvControllerCapability.h>
#include <tlvf/wfa_map/tlvMetricReportingPolicy.h>
#include <tlvf/wfa_map/tlvProfile2ApRadioAdvancedCapabilities.h>
#include <tlvf/wfa_map/tlvProfile2MultiApProfile.h>
#include <tlvf/wfa_map/tlvProfile2UnsuccessfulAssociationPolicy.h>
#include <tlvf/wfa_map/tlvSearchedService.h>
#include <tlvf/wfa_map/tlvSteeringPolicy.h>
#include <tlvf/wfa_map/tlvSupportedService.h>

#include <beerocks/tlvf/beerocks_message_control.h>

#include <bpl/bpl_board.h>
#include <bpl/bpl_cfg.h>

#include <algorithm>
#include <functional>
#include <sstream>

#include <easylogging++.h>

#include <sstream>

using namespace beerocks;
using namespace net;
using namespace multi_vendor;

namespace {
bool is_wired_backhaul_candidate(const std::string &iface_name)
{
    auto db = AgentDB::get();
    return std::any_of(db->ethernet.wan_candidates.begin(), db->ethernet.wan_candidates.end(),
                       [&](const AgentDB::sEthernetPort &candidate) {
                           return candidate.iface_name == iface_name;
                       });
}

bool is_lan_ethernet_iface(const std::string &iface_name)
{
    auto db = AgentDB::get();
    return std::any_of(db->ethernet.lan.begin(), db->ethernet.lan.end(),
                       [&](const AgentDB::sEthernetPort &lan_iface) {
                           return lan_iface.iface_name == iface_name;
                       });
}

} // namespace

static constexpr uint8_t AUTOCONFIG_DISCOVERY_TIMEOUT_SECONDS    = 3;
static constexpr uint8_t MAX_WIRED_CONTROLLER_DISCOVERY_ATTEMPTS = 20;
#define HANDLE_THIRD_PARTY_ENABLE "1"

#define FSM_MOVE_STATE(radio_iface, new_state)                                                     \
    ({                                                                                             \
        LOG(TRACE) << "AP_AUTOCONFIGURATION " << radio_iface                                       \
                   << " FSM: " << fsm_state_to_string(m_radios_conf_params[radio_iface].state)     \
                   << " --> " << fsm_state_to_string(new_state);                                   \
        m_radios_conf_params[radio_iface].state = new_state;                                       \
    })

const std::string ApAutoConfigurationTask::fsm_state_to_string(eState status)
{
    switch (status) {
    case eState::UNCONFIGURED:
        return "UNCONFIGURED";
    case eState::CONTROLLER_DISCOVERY:
        return "CONTROLLER_DISCOVERY";
    case eState::WAIT_FOR_CONTROLLER_DISCOVERY_COMPLETE:
        return "WAIT_FOR_CONTROLLER_DISCOVERY_COMPLETE";
    case eState::SEND_AP_AUTOCONFIGURATION_WSC_M1:
        return "SEND_AP_AUTOCONFIGURATION_WSC_M1";
    case eState::WAIT_JOIN_RESPONSE:
        return "WAIT_JOIN_RESPONSE";
    case eState::WAIT_VAP_INVENTORY:
        return "WAIT_VAP_INVENTORY";
    case eState::CONFIGURED:
        return "CONFIGURED";
    case eState::SKIPPED:
        return "SKIPPED";
    default:
        LOG(ERROR) << "state argument doesn't have an enum";
        break;
    }
    return std::string();
}

ApAutoConfigurationTask::ApAutoConfigurationTask(slave_thread &btl_ctx,
                                                 ieee1905_1::CmduMessageTx &cmdu_tx)
    : Task(eTaskType::AP_AUTOCONFIGURATION), m_btl_ctx(btl_ctx), m_cmdu_tx(cmdu_tx)
{
}

void ApAutoConfigurationTask::work()
{
    if (!m_task_is_active) {
        return;
    }

    uint8_t configured_aps_count = 0;
    for (auto &radios_conf_param_kv : m_radios_conf_params) {
        const auto &radio_iface = radios_conf_param_kv.first;
        auto &conf_params       = radios_conf_param_kv.second;
        switch (conf_params.state) {
        case eState::UNCONFIGURED: {
            break;
        }
        case eState::CONTROLLER_DISCOVERY: {
            auto db = AgentDB::get();

            auto radio = db->radio(radio_iface);
            if (!radio) {
                continue;
            }

            // If another radio with same band already finished the discovery phase, we can skip
            // directly to the per-radio join.
            if (m_discovery_status[radio->wifi_channel.get_freq_type()].completed) {
                FSM_MOVE_STATE(radio_iface, eState::SEND_AP_AUTOCONFIGURATION_WSC_M1);
                break;
            }

            // If another radio with same band already have sent the
            // AP_AUTOCONFIGURATION_SEARCH_MESSAGE, we can skip and let it handle it.
            if (m_discovery_status[radio->wifi_channel.get_freq_type()].msg_sent) {
                continue;
            }

            if (send_ap_autoconfiguration_search_message(radio_iface)) {
                m_discovery_status[radio->wifi_channel.get_freq_type()].msg_sent = true;
            }

            if (m_discovery_status[radio->wifi_channel.get_freq_type()].skipped) {
                FSM_MOVE_STATE(radio_iface, eState::SKIPPED);
                break;
            }

            conf_params.timeout = std::chrono::steady_clock::now() +
                                  std::chrono::seconds(AUTOCONFIG_DISCOVERY_TIMEOUT_SECONDS);

            FSM_MOVE_STATE(radio_iface, eState::WAIT_FOR_CONTROLLER_DISCOVERY_COMPLETE);
            break;
        }
        case eState::WAIT_FOR_CONTROLLER_DISCOVERY_COMPLETE: {
            auto db    = AgentDB::get();
            auto radio = db->radio(radio_iface);
            if (!radio) {
                continue;
            }

            auto &discovery_status = m_discovery_status[radio->wifi_channel.get_freq_type()];

            if (discovery_status.completed) {
                FSM_MOVE_STATE(radio_iface, eState::SEND_AP_AUTOCONFIGURATION_WSC_M1);
                break;
            }

            if (std::chrono::steady_clock::now() > conf_params.timeout) {
                // Wired backhaul selection only proves that a usable bridge port exists.
                // If controller discovery keeps timing out, the wired path is not valid and
                // BackhaulManager should restart without selecting wired again.
                if (db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wired) {
                    discovery_status.failed_attempts++;

                    if (discovery_status.failed_attempts >=
                            MAX_WIRED_CONTROLLER_DISCOVERY_ATTEMPTS &&
                        !discovery_status.wired_onboarding_failed_notified) {
                        discovery_status.wired_onboarding_failed_notified = true;
                        m_btl_ctx.send_event(slave_thread::eEvent::WIRED_ONBOARDING_FAILED);
                    }
                }

                FSM_MOVE_STATE(radio_iface, eState::CONTROLLER_DISCOVERY);
                discovery_status.msg_sent = false;
            }
            break;
        }
        case eState::SEND_AP_AUTOCONFIGURATION_WSC_M1: {
            send_ap_autoconfiguration_wsc_m1_message(radio_iface);
            conf_params.timeout =
                std::chrono::steady_clock::now() +
                std::chrono::seconds(beerocks::ieee1905_1_consts::AUTOCONFIG_M2_TIMEOUT_SECONDS);
            FSM_MOVE_STATE(radio_iface, eState::WAIT_JOIN_RESPONSE);
            break;
        }
        case eState::WAIT_JOIN_RESPONSE: {
            if (std::chrono::steady_clock::now() > conf_params.timeout) {

                // About to retry M1 after a timeout: the initial early
                // capability report already went out on discovery, so this
                // covers only actual retries, not the first M1 send.
                auto db = AgentDB::get();
                if (db->controller_info.early_ap_capability && !db->statuses.first_join_received) {
                    LOG(DEBUG) << "M1 retry timeout for " << radio_iface
                               << ", resending early AP capability report";
                    m_btl_ctx.send_event(slave_thread::eEvent::CONTROLLER_EARLY_AP_CAPABILITY);
                }

                FSM_MOVE_STATE(radio_iface, eState::SEND_AP_AUTOCONFIGURATION_WSC_M1);
            }
            break;
        }
        case eState::WAIT_VAP_INVENTORY: {
            configuration_complete_wait_action(radio_iface);
            break;
        }
        case eState::CONFIGURED: {
            if (conf_params.pending_renew) {
                conf_params.pending_renew = false;
                FSM_MOVE_STATE(radio_iface, eState::SEND_AP_AUTOCONFIGURATION_WSC_M1);
            } else {
                configured_aps_count++;
            }
            break;
        }
        case eState::SKIPPED: {
            configured_aps_count++;
            break;
        }
        default:
            break;
        }
    }

    // Update status on the database.
    auto db = AgentDB::get();
    if (configured_aps_count > 0 && configured_aps_count == m_radios_conf_params.size()) {
        db->statuses.ap_autoconfiguration_completed = true;
        db->statuses.controller_connected           = true;
        m_task_is_active                            = false;
        LOG(DEBUG) << "Link to the controller is established";

        // Send pre-associated sta notification request to all radio
        for (const auto &radios_conf_param_kv : m_radios_conf_params) {
            const auto &radio_iface = radios_conf_param_kv.first;
            if (radios_conf_param_kv.second.state == eState::SKIPPED) {
                LOG(ERROR) << "Skipping send_ap_connected_sta_notifications_request for "
                           << radio_iface;
                continue;
            }
            m_btl_ctx.send_operating_channel_report(radio_iface);
            if (!send_ap_connected_sta_notifications_request(radio_iface)) {
                LOG(ERROR) << "send_ap_connected_sta_notifications_request failed for "
                           << radio_iface;
                continue;
            }
            LOG(DEBUG) << "Pre-associated station notification request send done for radio iface "
                       << radio_iface;
        }
    }
}

void ApAutoConfigurationTask::handle_event(uint8_t event_enum_value, const void *event_obj)
{
    switch (eEvent(event_enum_value)) {
    case INIT_TASK: {
        auto db = AgentDB::get();

        db->statuses.ap_autoconfiguration_completed = false;
        db->statuses.controller_connected           = false;
        db->statuses.first_join_received              = false;

        m_radios_conf_params.clear();
        // Reset the discovery statuses.
        for (auto &discovery_status : m_discovery_status) {
            discovery_status.second = {};
        }
        m_task_is_active = false;
        break;
    }
    case START_AP_AUTOCONFIGURATION: {
        std::string bridge_iface_name;
        {
            auto db = AgentDB::get();
            for (const auto radio : db->get_radios_list()) {
                if (!radio) {
                    continue;
                }

                if (event_obj) {
                    auto specific_iface_ptr = reinterpret_cast<const std::string *>(event_obj);
                    if (*specific_iface_ptr != radio->front.iface_name) {
                        continue;
                    }
                }

                LOG(DEBUG) << "starting discovery sequence on radio_iface="
                           << radio->front.iface_name;
                FSM_MOVE_STATE(radio->front.iface_name, eState::CONTROLLER_DISCOVERY);
                m_task_is_active = true;
            }
            bridge_iface_name = db->bridge.iface_name;
        }

        /* Workaround: Send Gratuitous ARP to get autoconfig response
           from Controller which is available after hops greater than 1.
        */
        std::string str_iface_ip;
        std::string str_iface_mac;
        int arp_socket   = -1;
        int count        = 5;
        sMacAddr dst_mac = {.oct = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff}};

        /* Get the IP address and MAC Address of the bridge */
        if (!network_utils::linux_iface_get_ip(bridge_iface_name, str_iface_ip)) {
            LOG(ERROR) << "Failed reading '" << bridge_iface_name << "' IP!";
            return;
        }
        if (!network_utils::linux_iface_get_mac(bridge_iface_name, str_iface_mac)) {
            LOG(ERROR) << "Failed reading '" << bridge_iface_name << "' MAC!";
            return;
        }
        /* Send Gratuitous ARP*/
        LOG(DEBUG) << "Sending Gratuitous ARP from "
                   << " Bridge: " << bridge_iface_name << " IP: " << str_iface_ip
                   << " Src MAC: " << str_iface_mac << " Dst MAC: " << tlvf::mac_to_string(dst_mac)
                   << " Count: " << count;

        network_utils::arp_send(bridge_iface_name, str_iface_ip, str_iface_ip, dst_mac,
                                tlvf::mac_from_string(str_iface_mac), count, arp_socket);
        // Call work() to not waste time, and send_ap_autoconfiguration_search_message immediately.
        work();
        break;
    }
    default: {
        LOG(DEBUG) << "Message handler doesn't exists for event type " << event_enum_value;
        break;
    }
    }
}

bool ApAutoConfigurationTask::handle_cmdu(ieee1905_1::CmduMessageRx &cmdu_rx, uint32_t iface_index,
                                          const sMacAddr &dst_mac, const sMacAddr &src_mac, int fd,
                                          std::shared_ptr<beerocks_header> beerocks_header)
{
    switch (cmdu_rx.getMessageType()) {
    case ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_RESPONSE_MESSAGE: {
        handle_ap_autoconfiguration_response(cmdu_rx, iface_index, src_mac);
        return true;
    }
    case ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_WSC_MESSAGE: {
        handle_join_response(cmdu_rx, src_mac);
        return true;
    }
    case ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_RENEW_MESSAGE: {
        if (src_mac == AgentDB::get()->controller_info.bridge_mac) {
            handle_ap_autoconfiguration_wsc_renew(cmdu_rx);
        }
        return true;
    }
    case ieee1905_1::eMessageType::MULTI_AP_POLICY_CONFIG_REQUEST_MESSAGE: {
        if (src_mac == AgentDB::get()->controller_info.bridge_mac) {
            handle_multi_ap_policy_config_request(cmdu_rx);
        }
        return true;
    }
    case ieee1905_1::eMessageType::VENDOR_SPECIFIC_MESSAGE: {
        // Internally, the 'handle_vendor_specific' might not really handle
        // the CMDU, thus we need to return the real return value and not 'true'.
        return handle_vendor_specific(cmdu_rx, src_mac, fd, beerocks_header);
    }
    default: {
        // Message was not handled, therefore return false.
        return false;
    }
    }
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

void ApAutoConfigurationTask::configuration_complete_wait_action(const std::string &radio_iface)
{
    auto &params = m_radios_conf_params.at(radio_iface);
    const auto now = std::chrono::steady_clock::now();
    if (params.sent_vaps_list_update && params.received_vaps_list_update) {
        FSM_MOVE_STATE(radio_iface, eState::CONFIGURED);
        return;
    }

    // OpenWrt already owns live APs. No credential/enable response will arrive.
    // Retry a lost or empty inventory without changing the state of any BSS.
    if (!params.sent_vaps_list_update || now >= params.timeout) {
        params.sent_vaps_list_update = send_ap_bss_info_update_request(radio_iface);
        params.timeout = now + std::chrono::seconds(AUTOCONFIG_DISCOVERY_TIMEOUT_SECONDS);
    }
}

bool ApAutoConfigurationTask::send_ap_autoconfiguration_search_message(
    const std::string &radio_iface)
{
    auto db = AgentDB::get();

    auto numberOfSupportedService = 2;
    if (db->device_conf.local_controller) {
        numberOfSupportedService += 2;
    }
    if (db->device_conf.certification_mode) {
        // The R4 QCA WFA controller won't answer Autoconfig Searches that specify EM_AP_AGENT as a supported service. See PPM-3287.
        numberOfSupportedService = 1;
    }

    ieee1905_1::tlvAutoconfigFreqBand::eValue freq_band =
        ieee1905_1::tlvAutoconfigFreqBand::IEEE_802_11_2_4_GHZ;
    /*
     * TODO
     * this is a workaround, need to find a better way to know each slave's band
     */
    auto radio = db->radio(radio_iface);
    if (!radio) {
        LOG(DEBUG) << "Radio of iface " << radio_iface << " does not exist on the db";
        return false;
    }
    if (radio->wifi_channel.get_freq_type() == beerocks::eFreqType::FREQ_24G) {
        freq_band = ieee1905_1::tlvAutoconfigFreqBand::IEEE_802_11_2_4_GHZ;
    } else if (radio->wifi_channel.get_freq_type() == beerocks::eFreqType::FREQ_5G) {
        freq_band = ieee1905_1::tlvAutoconfigFreqBand::IEEE_802_11_5_GHZ;
    } else if (radio->wifi_channel.get_freq_type() == beerocks::eFreqType::FREQ_6G) {
        if (db->device_conf.certification_mode &&
            db->device_conf.certification_program != std::string("mapr6")) {
            LOG(INFO) << "Certification mode: skipping AP-Autoconfiguration Search on 6GHz iface: "
                      << radio_iface;
            m_discovery_status[beerocks::eFreqType::FREQ_6G].skipped = true;
            return false;
        }
        freq_band = ieee1905_1::tlvAutoconfigFreqBand::IEEE_802_11_6_GHZ;
    } else {
        LOG(ERROR) << "unsupported freq_type=" << int(radio->wifi_channel.get_freq_type())
                   << ", iface=" << radio_iface;
        return false;
    }

    auto create_autoconfig_search = [&]() -> bool {
        auto cmdu_header =
            m_cmdu_tx.create(0, ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_SEARCH_MESSAGE);
        if (!cmdu_header) {
            LOG(ERROR) << "cmdu creation of type AP_AUTOCONFIGURATION_SEARCH_MESSAGE, has failed";
            return false;
        }

        auto tlvAlMacAddress = m_cmdu_tx.addClass<ieee1905_1::tlvAlMacAddress>();
        if (!tlvAlMacAddress) {
            LOG(ERROR) << "addClass ieee1905_1::tlvAlMacAddress failed";
            return false;
        }
        tlvAlMacAddress->mac() = db->bridge.mac;

        auto tlvSearchedRole = m_cmdu_tx.addClass<ieee1905_1::tlvSearchedRole>();
        if (!tlvSearchedRole) {
            LOG(ERROR) << "addClass ieee1905_1::tlvSearchedRole failed";
            return false;
        }
        tlvSearchedRole->value() = ieee1905_1::tlvSearchedRole::REGISTRAR;

        auto tlvAutoconfigFreqBand = m_cmdu_tx.addClass<ieee1905_1::tlvAutoconfigFreqBand>();
        if (!tlvAutoconfigFreqBand) {
            LOG(ERROR) << "addClass ieee1905_1::tlvAutoconfigFreqBand failed";
            return false;
        }
        tlvAutoconfigFreqBand->value() = freq_band;

        auto tlvSupportedService = m_cmdu_tx.addClass<wfa_map::tlvSupportedService>();
        if (!tlvSupportedService) {
            LOG(ERROR) << "addClass wfa_map::tlvSupportedService failed";
            return false;
        }
        if (!tlvSupportedService->alloc_supported_service_list(numberOfSupportedService)) {
            LOG(ERROR) << "alloc_supported_service_list failed";
            return false;
        }
        for (int serviceID = 0; serviceID < tlvSupportedService->supported_service_list_length();
             serviceID++) {
            auto supportedServiceTuple = tlvSupportedService->supported_service_list(serviceID);
            if (!std::get<0>(supportedServiceTuple)) {
                LOG(ERROR) << "Invalid tlvSupportedService";
                return false;
            }
            if (serviceID == 0) {
                std::get<1>(supportedServiceTuple) =
                    wfa_map::tlvSupportedService::eSupportedService::MULTI_AP_AGENT;
            } else if (serviceID == 1) {
                std::get<1>(supportedServiceTuple) =
                    wfa_map::tlvSupportedService::eSupportedService::EM_AP_AGENT;
            } else if (serviceID == 2) {
                std::get<1>(supportedServiceTuple) =
                    wfa_map::tlvSupportedService::eSupportedService::MULTI_AP_CONTROLLER;
            } else if (serviceID == 3) {
                std::get<1>(supportedServiceTuple) =
                    wfa_map::tlvSupportedService::eSupportedService::EM_AP_CONTROLLER;
            }
        }

        auto tlvSearchedService = m_cmdu_tx.addClass<wfa_map::tlvSearchedService>();
        if (!tlvSearchedService) {
            LOG(ERROR) << "addClass wfa_map::tlvSearchedService failed";
            return false;
        }
        if (!tlvSearchedService->alloc_searched_service_list()) {
            LOG(ERROR) << "alloc_searched_service_list failed";
            return false;
        }
        auto searchedServiceTuple = tlvSearchedService->searched_service_list(0);
        if (!std::get<0>(searchedServiceTuple)) {
            LOG(ERROR) << "Failed accessing searched_service_list";
            return false;
        }
        std::get<1>(searchedServiceTuple) =
            wfa_map::tlvSearchedService::eSearchedService::MULTI_AP_CONTROLLER;

        // Add prplMesh handshake in a vendor specific TLV.
        // If the controller is prplMesh, it will reply to the autoconfig search with
        // handshake response.
        auto request =
            message_com::add_vs_tlv<beerocks_message::cACTION_CONTROL_SLAVE_HANDSHAKE_REQUEST>(
                m_cmdu_tx);
        if (!request) {
            LOG(ERROR) << "Failed adding cACTION_CONTROL_SLAVE_HANDSHAKE_REQUEST";
            return false;
        }
        auto beerocks_header                      = message_com::get_beerocks_header(m_cmdu_tx);
        beerocks_header->actionhdr()->direction() = beerocks::BEEROCKS_DIRECTION_CONTROLLER;

        // The add_vs_tlv method invokes the handler to add Vendor specific TLVs to the
        // WSC search message.
        if (!multi_vendor::tlvf_handler::add_vs_tlv(
                m_cmdu_tx, ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_SEARCH_MESSAGE)) {
            LOG(ERROR) << "Failed adding few TLVs in AP Search Message";
        }
        return true;
    };

    if (!create_autoconfig_search()) {
        LOG(ERROR) << "Failed creating search message";
        return false;
    }

    const bool include_profile_tlv =
        (db->device_conf.multi_ap_profile >
         wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1) ||
        db->device_conf.is_multiap_profile_1_as_of_r4;

    // We no longer send duplicate Autoconfig Search messages.
    // The presence of the Multi-AP Profile TLV now depends on Agent’s own configured profile:
    // - For R1 Agents (profile <= 1), the TLV is omitted to stay compatible with R1 controllers.
    // - For R2+ Agents (profile >= 2), the TLV is included to advertise full capability.
    if (include_profile_tlv) {
        auto tlvProfile2MultiApProfile = m_cmdu_tx.addClass<wfa_map::tlvProfile2MultiApProfile>();
        if (!tlvProfile2MultiApProfile) {
            LOG(ERROR) << "addClass wfa_map::tlvProfile2MultiApProfile failed";
            return false;
        }
        tlvProfile2MultiApProfile->profile() = db->device_conf.multi_ap_profile;
    }

    LOG(DEBUG) << "sending autoconfig search message, bridge_mac=" << db->bridge.mac
               << " multi_ap_profile=" << db->device_conf.multi_ap_profile
               << (include_profile_tlv ? " with Profile TLV" : " without Profile TLV");
    return m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx);
}

bool ApAutoConfigurationTask::send_ap_autoconfiguration_wsc_m1_message(
    const std::string &radio_iface)
{
    LOG(DEBUG) << "Sending AP_AUTOCONFIGURATION_WSC_MESSAGE with M1 " << radio_iface;
    if (!m_cmdu_tx.create(0, ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_WSC_MESSAGE)) {
        LOG(ERROR) << "Failed creating AP_AUTOCONFIGURATION_WSC_MESSAGE";
        return false;
    }

    // Platform board metadata can enter WBAPI; fetch it before locking AgentDB.
    bpl::sBoardInfo board_info;
    bpl::get_board_info(board_info);

    bool prplmesh_controller;
    {
        auto db    = AgentDB::get();
        auto radio = db->radio(radio_iface);
        if (!radio) {
            return false;
        }

        if (!tlvf_utils::add_ap_radio_basic_capabilities(m_cmdu_tx, radio->front.iface_mac)) {
            LOG(ERROR) << "Failed adding AP Radio Basic Capabilities TLV";
            return false;
        }

        if (!add_wsc_m1_tlv(radio_iface, board_info)) {
            LOG(ERROR) << "Failed adding WSC M1 TLV";
            return false;
        }

        // If the Multi-AP Agent onboards to a Multi-AP Controller that implements Profile-1, the
        // Multi-AP Agent shall set the Byte Counter Units field to 0x00 (bytes) and report the
        // values of the BytesSent and BytesReceived fields in the Associated STA Traffic Stats TLV
        // in bytes. Section 9.1 of the spec.
        db->device_conf.byte_counter_units =
            wfa_map::tlvProfile2ApCapability::eByteCounterUnits::BYTES;

        if (db->controller_info.profile_support >=
            wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_2) {
            /* One Profile-2 AP Capability TLV */
            auto profile2_ap_capability_tlv =
                m_cmdu_tx.addClass<wfa_map::tlvProfile2ApCapability>();
            if (!profile2_ap_capability_tlv) {
                LOG(ERROR) << "addClass wfa_map::tlvProfile2ApCapability failed";
                return false;
            }

            // If a Multi-AP Agent that implements Profile-2 sends a Profile-2 AP Capability TLV
            // shall set the Byte Counter Units field to 0x01 (KiB (kibibytes)). Section 9.1 of
            // the spec.
            db->device_conf.byte_counter_units =
                wfa_map::tlvProfile2ApCapability::eByteCounterUnits::KIBIBYTES;
            profile2_ap_capability_tlv->capabilities_bit_field().byte_counter_units =
                db->device_conf.byte_counter_units;

            // Calculate max total number of VLANs which can be configured on the Agent, and
            // save it on on the AgentDB.
            db->traffic_separation.max_number_of_vlans_ids =
                db->get_radios_list().size() * eBeeRocksIfaceIds::IFACE_TOTAL_VAPS;

            profile2_ap_capability_tlv->max_total_number_of_vids() =
                db->traffic_separation.max_number_of_vlans_ids;

            /* One AP Radio Advanced Capabilities TLV */
            auto ap_radio_advanced_capabilities_tlv =
                m_cmdu_tx.addClass<wfa_map::tlvProfile2ApRadioAdvancedCapabilities>();
            if (!ap_radio_advanced_capabilities_tlv) {
                LOG(ERROR) << "addClass wfa_map::tlvProfile2ApRadioAdvancedCapabilities failed";
                return false;
            }

            ap_radio_advanced_capabilities_tlv->radio_uid() = radio->front.iface_mac;

            // Currently Set the flag as we don't support traffic separation.
            ap_radio_advanced_capabilities_tlv->advanced_radio_capabilities().combined_front_back =
                radio->front.hybrid_mode_supported;
            ap_radio_advanced_capabilities_tlv->advanced_radio_capabilities()
                .combined_profile1_and_profile2 = 0;
            ap_radio_advanced_capabilities_tlv->advanced_radio_capabilities().mscs =
                radio->mscs_supported;
            ap_radio_advanced_capabilities_tlv->advanced_radio_capabilities().scs =
                radio->scs_supported;

            // TODO: Fill in the missing fields (related to R4 specification, PPM-2327).
        }

        prplmesh_controller = db->controller_info.prplmesh_controller;
        if (prplmesh_controller) {
            auto notification = message_com::add_vs_tlv<
                beerocks_message::cACTION_CONTROL_SLAVE_JOINED_NOTIFICATION>(m_cmdu_tx);

            if (!notification) {
                LOG(ERROR) << "Failed building cACTION_CONTROL_SLAVE_JOINED_NOTIFICATION!";
                return false;
            }

            notification->openwrt_managed() = 1;

            // Version
            string_utils::copy_string(notification->slave_version(message::VERSION_LENGTH),
                                      beerocks::version::get_module_version(),
                                      message::VERSION_LENGTH);

            // Platform Configuration
            auto &config = m_btl_ctx.get_agent_conf();
            notification->low_pass_filter_on() =
                config.radios.at(radio_iface).backhaul_wireless_iface_filter_low;
            notification->enable_repeater_mode() =
                config.radios.at(radio_iface).enable_repeater_mode;

            // Backhaul Params
            bool wireless_bh_manager =
                db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wireless &&
                radio->back.iface_name == db->backhaul.selected_iface_name;

            std::string first_radio_iface;
            auto first_radio_it = db->get_radios_list().begin();
            if (first_radio_it != db->get_radios_list().end()) {
                first_radio_iface = (*first_radio_it)->front.iface_name;
            }
            bool wired_bh_manager =
                db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wired &&
                first_radio_iface == radio_iface;

            if (db->device_conf.local_gw) {
                if (radio_iface == first_radio_iface) {
                    notification->backhaul_params().is_backhaul_manager = true;
                }
            } else {
                notification->backhaul_params().is_backhaul_manager =
                    wireless_bh_manager || wired_bh_manager;
            }

            if (db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wireless) {
                auto wireless_bh_radio = db->radio(db->backhaul.selected_iface_name);
                notification->backhaul_params().backhaul_mac = wireless_bh_radio->back.iface_mac;
                notification->backhaul_params().backhaul_channel =
                    wireless_bh_radio->wifi_channel.get_channel();
                notification->backhaul_params().backhaul_iface_type =
                    eIfaceType::IFACE_TYPE_WIFI_INTEL;
            } else if (db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wired) {
                notification->backhaul_params().backhaul_mac     = db->ethernet.wan.mac;
                notification->backhaul_params().backhaul_channel = 0;
                notification->backhaul_params().backhaul_iface_type =
                    eIfaceType::IFACE_TYPE_ETHERNET;
            } else { // Local GW
                notification->backhaul_params().backhaul_mac     = {};
                notification->backhaul_params().backhaul_channel = 0;
                notification->backhaul_params().backhaul_iface_type =
                    eIfaceType::IFACE_TYPE_GW_BRIDGE;
            }

            notification->backhaul_params().backhaul_bssid = db->backhaul.backhaul_bssid;
            notification->backhaul_params().backhaul_is_wireless =
                db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wireless;

            // Read the IP addresses of the bridge interface
            network_utils::iface_info bridge_info;
            if (beerocks::net::network_utils::get_iface_info(bridge_info, db->bridge.iface_name) !=
                0) {
                LOG(ERROR) << "Failed reading addresses for: " << db->bridge.iface_name;
                return false;
            }
            notification->backhaul_params().bridge_ipv4 =
                network_utils::ipv4_from_string(bridge_info.ip);
            notification->backhaul_params().backhaul_ipv4 =
                notification->backhaul_params().bridge_ipv4;

            // Platform Settings
            notification->platform_settings().local_master = db->device_conf.local_controller;

            // Wlan Settings
            notification->wlan_settings().band_enabled = true;
            notification->wlan_settings().channel      = radio->wifi_channel.get_channel();
            // Hostap Params
            string_utils::copy_string(notification->hostap().iface_name,
                                      radio->front.iface_name.c_str(),
                                      beerocks::message::IFACE_NAME_LENGTH);
            notification->hostap().iface_mac      = radio->front.iface_mac;
            notification->hostap().ant_num        = radio->number_of_antennas;
            notification->hostap().tx_power       = radio->tx_power_dB;
            notification->hostap().frequency_band = radio->wifi_channel.get_freq_type();
            notification->hostap().max_bandwidth  = radio->max_supported_bw;
            notification->hostap().ht_supported   = radio->ht_supported;
            notification->hostap().ht_capability  = radio->ht_capability;
            std::copy_n(radio->ht_mcs_set.begin(), beerocks::message::HT_MCS_SET_SIZE,
                        notification->hostap().ht_mcs_set);
            notification->hostap().vht_supported    = radio->vht_supported;
            notification->hostap().vht_capability   = radio->vht_capability;
            notification->hostap().he_supported     = radio->he_supported;
            notification->hostap().he_capability    = radio->he_capability;
            notification->hostap().wifi6_capability = radio->wifi6_capability;

            notification->hostap().ant_gain = config.radios.at(radio_iface).hostap_ant_gain;

            // Channel Selection Params
            notification->cs_params().channel   = radio->wifi_channel.get_channel();
            notification->cs_params().bandwidth = radio->wifi_channel.get_bandwidth();
            notification->cs_params().channel_ext_above_primary =
                radio->wifi_channel.get_ext_above_primary();
            if (radio->wifi_channel.get_freq_type() == eFreqType::FREQ_6G &&
                radio->wifi_channel.get_bandwidth() == eWiFiBandwidth::BANDWIDTH_160) {
                notification->cs_params().vht_center_frequency =
                    radio->wifi_channel.get_center_frequency_2();
            } else {
                notification->cs_params().vht_center_frequency =
                    radio->wifi_channel.get_center_frequency();
            }
            notification->cs_params().tx_power = radio->tx_power_dB;
        }
    } // Vendor handlers can enter WBAPI; release AgentDB first.

    // The add_vs_tlv method invokes the handler to add Vendor specific TLVs to the
    // AP_AUTOCONFIGURATION_WSC_MESSAGE.
    if (!multi_vendor::tlvf_handler::add_vs_tlv(
            m_cmdu_tx, ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_WSC_MESSAGE)) {
        LOG(ERROR) << "Failed adding few TLVs in AP_AUTOCONFIGURATION_WSC_MESSAGE";
    }
    if (!prplmesh_controller) {
        LOG(INFO) << "Configured as non-prplMesh, not sending SLAVE_JOINED_NOTIFICATION";
    }
    m_btl_ctx.send_cmdu_to_controller(radio_iface, m_cmdu_tx);
    LOG(DEBUG) << "sending WSC M1 Size=" << m_cmdu_tx.getMessageLength();
    return true;
}

bool ApAutoConfigurationTask::add_wsc_m1_tlv(const std::string &radio_iface,
                                             const bpl::sBoardInfo &board_info)
{
    auto tlv = m_cmdu_tx.addClass<ieee1905_1::tlvWsc>();
    if (tlv == nullptr) {
        LOG(ERROR) << "Error creating tlvWsc";
        return false;
    }

    // Allocate maximum allowed length for the payload, so it can accommodate variable length
    // data inside the internal TLV list.
    // On finalize(), the buffer is shrunk back to its real size.
    size_t payload_length =
        tlv->getBuffRemainingBytes() - ieee1905_1::tlvEndOfMessage::get_initial_size();
    tlv->alloc_payload(payload_length);

    WSC::m1::config cfg;
    auto db    = AgentDB::get();
    auto radio = db->radio(radio_iface);
    if (!radio) {
        LOG(ERROR) << "Cannot find radio for " << radio_iface;
        return false;
    }

    cfg.msg_type = WSC::eWscMessageType::WSC_MSG_TYPE_M1;
    cfg.mac      = db->bridge.mac;

    mapf::encryption::diffie_hellman dh;
    std::copy(dh.nonce(), dh.nonce() + dh.nonce_length(), cfg.enrollee_nonce);
    copy_pubkey(dh, cfg.pub_key);
    cfg.auth_type_flags =
        WSC::eWscAuth(WSC::eWscAuth::WSC_AUTH_OPEN | WSC::eWscAuth::WSC_AUTH_WPA2PSK |
                      WSC::eWscAuth::WSC_AUTH_SAE | WSC::eWscAuth::WSC_AUTH_SAE_AKM24);
    cfg.encr_type_flags = uint16_t(WSC::eWscEncr::WSC_ENCR_AES) |
                          uint16_t(WSC::eWscEncr::WSC_ENCR_TKIP) |
                          uint16_t(WSC::eWscEncr::WSC_ENCR_NONE);

    cfg.manufacturer        = board_info.manufacturer;
    cfg.model_name          = board_info.manufacturer_model;
    cfg.serial_number       = board_info.serial_number;
    cfg.model_number        = board_info.model_number;
    cfg.primary_dev_type_id = WSC::WSC_DEV_NETWORK_INFRA_AP;
    cfg.device_name         = "prplmesh-agent";
    switch (radio->wifi_channel.get_freq_type()) {
    case beerocks::FREQ_24G:
        cfg.bands = WSC::WSC_RF_BAND_2GHZ;
        break;
    case beerocks::FREQ_5G:
        cfg.bands = WSC::WSC_RF_BAND_5GHZ;
        break;
    case beerocks::FREQ_24G_5G:
        cfg.bands = WSC::WSC_RF_BAND_2GHZ_5GHZ;
        break;
    case beerocks::FREQ_6G:
        cfg.bands = WSC::WSC_RF_BAND_6GHZ;
        break;
    default:
        LOG(ERROR) << "The frequency type of " << radio_iface
                   << " must be 2.4GHz, 5GHz or 6GHz. Frequency:"
                   << beerocks::utils::convert_frequency_type_to_string(
                          radio->wifi_channel.get_freq_type());
        return false;
    }
    auto attributes = WSC::m1::create(*tlv, cfg);
    if (!attributes)
        return false;

    return true;
}

void ApAutoConfigurationTask::handle_ap_autoconfiguration_response(
    ieee1905_1::CmduMessageRx &cmdu_rx, uint32_t iface_index, const sMacAddr &src_mac)
{
    auto db = AgentDB::get();
    /*
     * Local agent with prpl controller - src_mac and bridge_mac have to be same
     * Local agent with non-prpl controller - src_mac and bridge_mac can be different
     * as the vendor controller can be sending AP response from vendor specific controller MAC,
     * hence this check can be skipped.
     */
    if (db->device_conf.local_controller && !db->device_conf.local_non_prplmesh_controller &&
        src_mac != db->bridge.mac) {
        LOG(ERROR) << "[Multiple Controllers Detected] This agent has a local controller with mac="
                   << db->bridge.mac << " but response came from src_mac=" << src_mac
                   << ", ignoring";
        return;
    }
    if (db->controller_info.bridge_mac != network_utils::ZERO_MAC &&
        src_mac != db->controller_info.bridge_mac) {
        LOG(ERROR) << "[Multiple Controllers Detected] current controller_bridge_mac="
                   << db->controller_info.bridge_mac
                   << " but response came from src_mac=" << src_mac << ", ignoring";
        return;
    }

    auto tlvSupportedRole = cmdu_rx.getClass<ieee1905_1::tlvSupportedRole>();
    if (!tlvSupportedRole) {
        LOG(ERROR) << "getClass tlvSupportedRole failed";
        return;
    }

    if (tlvSupportedRole->value() != ieee1905_1::tlvSupportedRole::REGISTRAR) {
        LOG(ERROR) << "invalid tlvSupportedRole value";
        return;
    }

    auto tlvSupportedFreqBand = cmdu_rx.getClass<ieee1905_1::tlvSupportedFreqBand>();
    if (!tlvSupportedFreqBand) {
        LOG(ERROR) << "getClass tlvSupportedFreqBand failed";
        return;
    }

    std::string band_name;
    beerocks::eFreqType freq_type = beerocks::eFreqType::FREQ_UNKNOWN;
    switch (tlvSupportedFreqBand->value()) {
    case ieee1905_1::tlvSupportedFreqBand::BAND_2_4G:
        band_name = "2.4GHz";
        freq_type = beerocks::eFreqType::FREQ_24G;
        break;
    case ieee1905_1::tlvSupportedFreqBand::BAND_5G:
        band_name = "5GHz";
        freq_type = beerocks::eFreqType::FREQ_5G;
        break;
    case ieee1905_1::tlvSupportedFreqBand::BAND_6G:
        band_name = "6GHz";
        freq_type = beerocks::eFreqType::FREQ_6G;
        break;
    case ieee1905_1::tlvSupportedFreqBand::BAND_60G:
        LOG(DEBUG) << "received autoconfiguration response for 60GHz band, unsupported";
        return;
    default:
        LOG(ERROR) << "invalid tlvSupportedFreqBand value";
        return;
    }

    // We are sending the search message multiple times to support diffrent Profiles Controllers.
    // As a result we might get several responses. If we already completed the discovery return
    // right away to prevent redundant processing and log printing.
    auto discovery_status_it = m_discovery_status.find(freq_type);
    if (discovery_status_it != m_discovery_status.end() && discovery_status_it->second.completed) {
        return;
    }

    LOG(DEBUG) << "received ap_autoconfiguration response for " << band_name << " band";

    // Set prplmesh_controller to false by default. If "SLAVE_HANDSHAKE_RESPONSE" is received, mark
    // it to 'true'.
    bool prplmesh_controller = false;

    auto beerocks_header = message_com::parse_intel_vs_message(cmdu_rx);
    if (beerocks_header &&
        beerocks_header->action_op() == beerocks_message::ACTION_CONTROL_SLAVE_HANDSHAKE_RESPONSE) {
        // Mark controller as prplMesh.
        LOG(DEBUG) << "prplMesh controller: received ACTION_CONTROL_SLAVE_HANDSHAKE_RESPONSE from "
                   << src_mac;
        prplmesh_controller = true;
    } else {
        LOG(DEBUG) << "Ignoring unsupported controller " << src_mac;
        return;
    }

    auto tlvProfile2MultiApProfile = cmdu_rx.getClass<wfa_map::tlvProfile2MultiApProfile>();
    if (tlvProfile2MultiApProfile) {
        db->controller_info.profile_support = tlvProfile2MultiApProfile->profile();
        if (db->controller_info.profile_support ==
            wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1) {
            db->controller_info.profile_support =
                wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1_AS_OF_R4;
        }
    }

    auto controller_capability_tlv = cmdu_rx.getClass<wfa_map::tlvControllerCapability>();
    if (controller_capability_tlv) {
        if (controller_capability_tlv->flags().early_ap_capability) {
            db->controller_info.early_ap_capability = true;
        }
    }

    auto tlvSupportedService = cmdu_rx.getClass<wfa_map::tlvSupportedService>();
    if (!tlvSupportedService) {
        LOG(ERROR) << "getClass tlvSupportedService failed";
        return;
    }
    bool controller_found          = false;
    bool multi_ap_controller_found = false;
    for (int i = 0; i < tlvSupportedService->supported_service_list_length(); i++) {
        auto supportedServiceTuple = tlvSupportedService->supported_service_list(i);
        if (!std::get<0>(supportedServiceTuple)) {
            LOG(ERROR) << "Invalid tlvSupportedService";
            return;
        }
        if (std::get<1>(supportedServiceTuple) ==
            wfa_map::tlvSupportedService::eSupportedService::MULTI_AP_CONTROLLER) {
            multi_ap_controller_found = true;
        }
        if (std::get<1>(supportedServiceTuple) ==
            wfa_map::tlvSupportedService::eSupportedService::EM_AP_CONTROLLER) {
            db->em_ap_controller_found = true;
        }
    }
    if (db->em_handle_third_party == HANDLE_THIRD_PARTY_ENABLE) {

        if (multi_ap_controller_found && (db->em_ap_controller_found)) {
            controller_found = true;
        } else {
            LOG(DEBUG) << "Detected third party vendor controller. Ignore the message.";
        }
    } else {
        controller_found = multi_ap_controller_found;
    }

    if (!controller_found) {
        LOG(WARNING)
            << "Invalid tlvSupportedService - supported service is not MULTI_AP_CONTROLLER";
        return;
    }

    if (iface_index != 0) {
        const auto iface_name = beerocks::net::network_utils::linux_get_iface_name(iface_index);
        const bool wired_backhaul_candidate = is_wired_backhaul_candidate(iface_name);

        // A wired AP-Autoconfiguration Response is enough to prove controller reachability on
        // that port. Enforce the configured candidate policy here before the generic
        // CONTROLLER_DISCOVERED event can make the agent appear connected through a non-candidate
        // Ethernet path. Wireless/local-bus responses are intentionally left to the normal flow.
        if (!wired_backhaul_candidate && is_lan_ethernet_iface(iface_name)) {
            LOG(WARNING) << "Ignoring AP-Autoconfiguration Response from controller on "
                            "non-candidate wired interface "
                         << iface_name << " (iface_index=" << iface_index << ")";
            return;
        }

        if (wired_backhaul_candidate) {
            LOG(DEBUG) << "Controller discovery response received on wired candidate " << iface_name
                       << " (iface_index=" << iface_index << "). Notifying BackhaulManager.";
            m_btl_ctx.send_event(slave_thread::eEvent::WIRED_CONTROLLER_DETECTED, iface_index);
        }
    }

    m_btl_ctx.send_event(slave_thread::eEvent::CONTROLLER_DISCOVERED);

    // Mark discovery status completed on band mentioned on the response and fill AgentDB fields.
    db->controller_info.prplmesh_controller           = prplmesh_controller;
    db->controller_info.bridge_mac                    = src_mac;
    auto &discovery_status                            = m_discovery_status[freq_type];
    discovery_status.completed                        = true;
    discovery_status.failed_attempts                  = 0;
    discovery_status.wired_onboarding_failed_notified = false;
    LOG(DEBUG) << "controller_discovered on " << band_name
               << " band, controller bridge_mac=" << src_mac
               << ", prplmesh_controller=" << prplmesh_controller;

    // Send Early AP Capability
    if (db->controller_info.early_ap_capability &&
        !db->controller_info.early_ap_capability_report_sent) {
        db->controller_info.early_ap_capability_report_sent = true;
        m_btl_ctx.send_event(slave_thread::eEvent::CONTROLLER_EARLY_AP_CAPABILITY);
    }

    // Update the AP Manager with the Multi-AP Controller Profile
    m_btl_ctx.m_radio_managers.do_on_each_radio_manager(
        [&](slave_thread::sManagedRadio &radio_manager,
            const std::string &fronthaul_iface) -> bool {
            auto msg = message_com::create_vs_message<
                beerocks_message::cACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE>(m_cmdu_tx);
            if (!msg) {
                LOG(ERROR)
                    << "Failed building cACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE message!";
                return false;
            }
            msg->profile() = db->controller_info.profile_support;
            m_btl_ctx.send_cmdu(radio_manager.ap_manager_fd, m_cmdu_tx);
            return true;
        });
}

void ApAutoConfigurationTask::handle_join_response(ieee1905_1::CmduMessageRx &cmdu_rx,
                                                   const sMacAddr &src_mac)
{
    auto ruid = cmdu_rx.getClass<wfa_map::tlvApRadioIdentifier>();
    if (!ruid || cmdu_rx.getClass<ieee1905_1::tlvWsc>()) {
        // Only accept the profile-free response. Never apply WSC credentials.
        return;
    }
    auto db = AgentDB::get();
    if (!db->controller_info.prplmesh_controller || src_mac != db->controller_info.bridge_mac) {
        return;
    }
    auto radio = db->get_radio_by_mac(ruid->radio_uid(), AgentDB::eMacType::RADIO);
    if (!radio) {
        return;
    }
    const auto &iface = radio->front.iface_name;
    auto it = m_radios_conf_params.find(iface);
    if (!m_task_is_active || it == m_radios_conf_params.end() ||
        it->second.state != eState::WAIT_JOIN_RESPONSE ||
        !handle_ap_autoconfiguration_wsc_vs_extension_tlv(cmdu_rx, iface)) {
        return;
    }

    db->statuses.first_join_received = true;
    it->second.sent_vaps_list_update = false;
    it->second.received_vaps_list_update = false;
    FSM_MOVE_STATE(iface, eState::WAIT_VAP_INVENTORY);
}

void ApAutoConfigurationTask::handle_ap_autoconfiguration_wsc_renew(
    ieee1905_1::CmduMessageRx &cmdu_rx)
{
    LOG(INFO) << "received autoconfig renew message";

    if (!m_btl_ctx.link_to_controller()) {
        LOG(INFO) << "No link to Multi-AP Controller, ignoring renew.";
        return;
    }

    auto tlvAlMac = cmdu_rx.getClass<ieee1905_1::tlvAlMacAddress>();
    if (!tlvAlMac) {
        LOG(ERROR) << "tlvAlMac missing - ignoring autconfig renew message";
        return;
    }

    const auto &src_mac = tlvAlMac->mac();
    LOG(DEBUG) << "AP-Autoconfiguration Renew Message from Controller " << src_mac;
    auto db = AgentDB::get();
    if (src_mac != db->controller_info.bridge_mac) {
        LOG(ERROR) << "[Multiple Controllers Detected] Ignoring AP-Autoconfiguration Renew Message "
                      "from an unknown Controller: "
                   << src_mac;
        return;
    }

    auto tlvSupportedRole = cmdu_rx.getClass<ieee1905_1::tlvSupportedRole>();
    if (!tlvSupportedRole) {
        LOG(ERROR) << "tlvSupportedRole missing - ignoring autconfig renew message";
        return;
    }

    LOG(DEBUG) << "tlvSupportedRole->value()=" << int(tlvSupportedRole->value());
    if (tlvSupportedRole->value() != ieee1905_1::tlvSupportedRole::REGISTRAR) {
        LOG(ERROR) << "invalid tlvSupportedRole value, supporting only REGISTRAR controllers";
        return;
    }

    // Not reading tlvSupportedFreqBand since the Multi-AP Specification Version 2.0 section 7.1
    // defines that should reply with AP-Autoconfiguration WSC message "for each of its radios,
    // irrespective of the value specified in the SupportedFreqBand TLV.
    auto tlvSupportedFreqBand = cmdu_rx.getClass<ieee1905_1::tlvSupportedFreqBand>();
    if (!tlvSupportedFreqBand) {
        LOG(ERROR) << "tlvSupportedFreqBand missing - ignoring autoconfig renew message";
        return;
    }

    for (const auto radio : db->get_radios_list()) {
        if (!radio) {
            return;
        }

        auto &radio_conf_params = m_radios_conf_params[radio->front.iface_name];
        const bool renew_already_in_progress =
            (radio_conf_params.state == eState::SEND_AP_AUTOCONFIGURATION_WSC_M1) ||
            (radio_conf_params.state == eState::WAIT_JOIN_RESPONSE) ||
            (radio_conf_params.state == eState::WAIT_VAP_INVENTORY);
        if (renew_already_in_progress) {
            LOG(DEBUG) << "Delay renew on " << radio->front.iface_name << " while state is "
                       << fsm_state_to_string(radio_conf_params.state);
            radio_conf_params.pending_renew = true;
            continue;
        }

        m_task_is_active = true;

        FSM_MOVE_STATE(radio->front.iface_name, eState::SEND_AP_AUTOCONFIGURATION_WSC_M1);
    }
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

    auto notification_out = message_com::create_vs_message<
        beerocks_message::cACTION_CONTROL_HOSTAP_AP_ENABLED_NOTIFICATION>(m_cmdu_tx);
    if (!notification_out) {
        LOG(ERROR) << "Failed building message!";
        return;
    }

    notification_out->vap_id()   = notification_in->vap_id();
    notification_out->vap_info() = notification_in->vap_info();
    notification_out->vap_info().sae_mode = bssid->sae_mode;
    m_btl_ctx.send_cmdu_to_controller(radio->front.iface_name, m_cmdu_tx);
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

    auto &radio_conf_params = m_radios_conf_params[radio_iface];
    LOG(INFO) << "received ACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION "
              << fronthaul_iface << " waiting for it? " << radio_conf_params.sent_vaps_list_update;

    m_btl_ctx.update_vaps_info(fronthaul_iface, notification_in->params().vaps);
    m_btl_ctx.update_vaps_type(fronthaul_iface, notification_in->vap_type_list().vap_types);
    m_btl_ctx.update_vaps_mld_units(fronthaul_iface,
                                    notification_in->vap_mld_unit_list().vap_mld_units);

    auto notification_out = message_com::create_vs_message<
        beerocks_message::cACTION_CONTROL_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION>(m_cmdu_tx);
    if (!notification_out) {
        LOG(ERROR) << "Failed building message!";
        return;
    }

    notification_out->params() = notification_in->params();
    for (size_t i = 0; i < radio->front.bssids.size(); ++i) {
        notification_out->params().vaps[i].sae_mode = radio->front.bssids[i].sae_mode;
    }
    LOG(TRACE) << "handle ACTION_CONTROL_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION " << fronthaul_iface;
    m_btl_ctx.send_cmdu_to_controller(fronthaul_iface, m_cmdu_tx);

    // This probably changed the "AP Operational BSS" list in topology, so send a notification
    auto bh_topo_notif_cmd = message_com::create_vs_message<
        beerocks_message::cACTION_BACKHAUL_TOPOLOGY_NOTIFICATION_COMMAND>(m_cmdu_tx);
    if (!bh_topo_notif_cmd) {
        LOG(ERROR) << "Failed building message cACTION_BACKHAUL_TOPOLOGY_NOTIFICATION_COMMAND";
        return;
    }

    auto backhaul_manager_cmdu_client = m_btl_ctx.get_backhaul_manager_cmdu_client();
    if (!backhaul_manager_cmdu_client) {
        LOG(ERROR) << "Failed to get backhaul manager cmdu client";
        return;
    }

    LOG(DEBUG) << "Sending ACTION_BACKHAUL_TOPOLOGY_NOTIFICATION_COMMAND to BH manager";
    backhaul_manager_cmdu_client->send_cmdu(m_cmdu_tx);

    // Do not complete enrollment on stale, disabled or empty BSS entries.
    radio_conf_params.received_vaps_list_update =
        radio_conf_params.sent_vaps_list_update &&
        std::any_of(radio->front.bssids.begin(), radio->front.bssids.end(), [](const auto &bss) {
            return bss.active && bss.enabled && bss.fronthaul_bss && !bss.ssid.empty() &&
                   bss.mac != net::network_utils::ZERO_MAC;
        });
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

bool ApAutoConfigurationTask::handle_ap_autoconfiguration_wsc_vs_extension_tlv(
    ieee1905_1::CmduMessageRx &cmdu_rx, const std::string &radio_iface)
{
    auto beerocks_header = message_com::parse_intel_vs_message(cmdu_rx);
    if (!beerocks_header) {
        LOG(WARNING) << "Missing OpenWrt controller join response";
        return false;
    }

    LOG(INFO) << "MaxLinear Controller join response";
    LOG(DEBUG) << "ACTION_CONTROL_SLAVE_JOINED_RESPONSE " << radio_iface;

    if (beerocks_header->action_op() != beerocks_message::ACTION_CONTROL_SLAVE_JOINED_RESPONSE) {
        LOG(ERROR) << "Unexpected Intel action op " << beerocks_header->action_op();
        return false;
    }

    auto joined_response =
        beerocks_header->addClass<beerocks_message::cACTION_CONTROL_SLAVE_JOINED_RESPONSE>();
    if (!joined_response || joined_response->openwrt_managed() != 1) {
        LOG(ERROR) << "Expected an OpenWrt-managed join response";
        return false;
    }

    if (joined_response->err_code() != beerocks::JOIN_RESP_NO_ERROR) {
        LOG(WARNING) << "Controller rejected join for " << radio_iface
                     << " with status " << int(joined_response->err_code());
        return false;
    }

    std::string controller_version(joined_response->master_version(message::VERSION_LENGTH));

    LOG(DEBUG) << "Version (Controller/Agent): " << controller_version << "/"
               << beerocks::version::get_module_version();
    auto agent_version_s = version::version_from_string(beerocks::version::get_module_version());
    auto controller_version_s = version::version_from_string(controller_version);

    // check for mismatch
    if (controller_version_s.major != agent_version_s.major ||
        controller_version_s.minor != agent_version_s.minor ||
        controller_version_s.build_number != agent_version_s.build_number) {
        LOG(WARNING) << "controller_version != agent_version";
        LOG(WARNING) << "Version (Controller/Agent): " << controller_version << "/"
                     << beerocks::version::get_module_version();
    }

    if (!send_platform_version_notification(radio_iface, controller_version)) {
        LOG(ERROR) << "send_platform_version_notification failed";
        return false;
    }

    if (!send_monitor_son_config(radio_iface, joined_response->config())) {
        LOG(ERROR) << "send_monitor_son_config failed";
        return false;
    }

    return true;
}

bool ApAutoConfigurationTask::send_platform_version_notification(
    const std::string &radio_iface, const std::string &controller_version)
{
    // Send Controller version + Agent version to platform manager
    auto notification = message_com::create_vs_message<
        beerocks_message::cACTION_PLATFORM_MASTER_SLAVE_VERSIONS_NOTIFICATION>(m_cmdu_tx);
    if (!notification) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }
    string_utils::copy_string(notification->versions().master_version, controller_version.c_str(),
                              sizeof(beerocks_message::sVersions::master_version));
    string_utils::copy_string(notification->versions().slave_version,
                              beerocks::version::get_module_version(),
                              sizeof(beerocks_message::sVersions::slave_version));

    auto platform_manager_cmdu_client = m_btl_ctx.get_platform_manager_cmdu_client();
    if (!platform_manager_cmdu_client) {
        LOG(ERROR) << "Failed to get platform manager cmdu client";
        return false;
    }
    platform_manager_cmdu_client->send_cmdu(m_cmdu_tx);

    LOG(DEBUG) << "send ACTION_PLATFORM_MASTER_SLAVE_VERSIONS_NOTIFICATION " << radio_iface;
    return true;
}

bool ApAutoConfigurationTask::send_monitor_son_config(
    const std::string &radio_iface, const beerocks_message::sSonConfig &son_config)
{
    LOG(INFO) << "sending ACTION_MONITOR_SON_CONFIG_UPDATE " << radio_iface;

    auto update =
        message_com::create_vs_message<beerocks_message::cACTION_MONITOR_SON_CONFIG_UPDATE>(
            m_cmdu_tx);
    if (!update) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }

    update->config() = son_config;

    auto monitor_fd = m_btl_ctx.get_monitor_fd(radio_iface);
    m_btl_ctx.send_cmdu(monitor_fd, m_cmdu_tx);

    LOG(DEBUG) << "SON_CONFIG_UPDATE " << radio_iface << ":" << std::endl
               << "monitor_total_ch_load_notification_th_hi_percent="
               << son_config.monitor_total_ch_load_notification_lo_th_percent << std::endl
               << "monitor_total_ch_load_notification_th_lo_percent="
               << son_config.monitor_total_ch_load_notification_hi_th_percent << std::endl
               << "monitor_total_ch_load_notification_delta_th_percent="
               << son_config.monitor_total_ch_load_notification_delta_th_percent << std::endl
               << "monitor_min_active_clients=" << son_config.monitor_min_active_clients
               << std::endl
               << "monitor_active_client_th=" << son_config.monitor_active_client_th << std::endl
               << "monitor_client_load_notification_delta_th_percent="
               << son_config.monitor_client_load_notification_delta_th_percent << std::endl
               << "monitor_rx_rssi_notification_threshold_dbm="
               << son_config.monitor_rx_rssi_notification_threshold_dbm << std::endl
               << "monitor_rx_rssi_notification_delta_db="
               << son_config.monitor_rx_rssi_notification_delta_db << std::endl
               << "monitor_ap_idle_threshold_B=" << son_config.monitor_ap_idle_threshold_B
               << std::endl
               << "monitor_ap_active_threshold_B=" << son_config.monitor_ap_active_threshold_B
               << std::endl
               << "monitor_ap_idle_stable_time_sec=" << son_config.monitor_ap_idle_stable_time_sec
               << std::endl
               << "monitor_disable_initiative_arp=" << son_config.monitor_disable_initiative_arp
               << std::endl;

    return true;
}
