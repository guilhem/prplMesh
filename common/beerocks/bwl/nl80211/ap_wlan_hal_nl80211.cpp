/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "ap_wlan_hal_nl80211.h"
#include "hostapd_control.h"
#include "steering.h"
#include <bcl/beerocks_utils.h>
#include <bcl/network/network_utils.h>
#include <bcl/son/son_assoc_frame_utils.h>
#include <bcl/son/son_wireless_utils.h>
#include <bwl/key_value_parser.h>
#include <cmath>
#include <easylogging++.h>
#include <linux/nl80211.h>
#include <netlink/genl/ctrl.h>
#include <netlink/genl/family.h>
#include <netlink/genl/genl.h>
#include <netlink/msg.h>
#include <netlink/netlink.h>
#include <sstream>
#include <type_traits>

//////////////////////////////////////////////////////////////////////////////
////////////////////////// Local Module Definitions //////////////////////////
//////////////////////////////////////////////////////////////////////////////

namespace bwl {
namespace nl80211 {

#define BUFFER_SIZE 4096

// Temporary storage for station capabilities
struct SRadioCapabilitiesStrings {
    std::string supported_rates;
    std::string ht_cap;
    std::string ht_mcs;
    std::string vht_cap;
    std::string vht_mcs;
    std::string btm_supported;
    std::string nr_enabled;
    std::string non_pref_chan;
    std::string cell_capa;
};

//////////////////////////////////////////////////////////////////////////////
/////////////////////////// Local Module Functions ///////////////////////////
//////////////////////////////////////////////////////////////////////////////

static ap_wlan_hal::Event nl80211_to_bwl_event(const std::string &opcode)
{
    if (opcode == "AP-ENABLED") {
        return ap_wlan_hal::Event::AP_Enabled;
    } else if (opcode == "AP-DISABLED") {
        return ap_wlan_hal::Event::AP_Disabled;
    } else if (opcode == "AP-STA-CONNECTED") {
        return ap_wlan_hal::Event::STA_Connected;
    } else if (opcode == "AP-STA-DISCONNECTED") {
        return ap_wlan_hal::Event::STA_Disconnected;
    } else if (opcode == "INTERFACE-ENABLED") {
        return ap_wlan_hal::Event::Interface_Enabled;
    } else if (opcode == "INTERFACE-DISABLED") {
        return ap_wlan_hal::Event::Interface_Disabled;
    } else if (opcode == "ACS-STARTED") {
        return ap_wlan_hal::Event::ACS_Started;
    } else if (opcode == "ACS-COMPLETED") {
        return ap_wlan_hal::Event::ACS_Completed;
    } else if (opcode == "ACS-FAILED") {
        return ap_wlan_hal::Event::ACS_Failed;
    } else if (opcode == "AP-CSA-FINISHED") {
        return ap_wlan_hal::Event::CSA_Finished;
    } else if (opcode == "CTRL-EVENT-CHANNEL-SWITCH") {
        return ap_wlan_hal::Event::CTRL_Channel_Switch;
    } else if (opcode == "BSS-TM-RESP") {
        return ap_wlan_hal::Event::BSS_TM_Response;
    } else if (opcode == "DFS-CAC-COMPLETED") {
        return ap_wlan_hal::Event::DFS_CAC_Completed;
    } else if (opcode == "DFS-NOP-FINISHED") {
        return ap_wlan_hal::Event::DFS_NOP_Finished;
    } else if (opcode == "AP-MGMT-FRAME-RECEIVED") {
        return ap_wlan_hal::Event::AP_MGMT_FRAME_RECEIVED;
    } else if (opcode == "WPA_EVENT_EAP_FAILURE") {
        return ap_wlan_hal::Event::WPA_Event_EAP_Failure;
    } else if (opcode == "WPA_EVENT_EAP_FAILURE2") {
        return ap_wlan_hal::Event::WPA_Event_EAP_Failure2;
    } else if (opcode == "WPA_EVENT_EAP_TIMEOUT_FAILURE") {
        return ap_wlan_hal::Event::WPA_Event_EAP_Timeout_Failure;
    } else if (opcode == "WPA_EVENT_EAP_TIMEOUT_FAILURE2") {
        return ap_wlan_hal::Event::WPA_Event_EAP_Timeout_Failure2;
    } else if (opcode == "WPS_EVENT_TIMEOUT") {
        return ap_wlan_hal::Event::WPS_Event_Timeout;
    } else if (opcode == "WPS_EVENT_FAIL") {
        return ap_wlan_hal::Event::WPS_Event_Fail;
    } else if (opcode == "WPA_EVENT_SAE_UNKNOWN_PASSWORD_IDENTIFIER") {
        return ap_wlan_hal::Event::WPA_Event_SAE_Unknown_Password_Identifier;
    } else if (opcode == "WPS_EVENT_CANCEL") {
        return ap_wlan_hal::Event::WPS_Event_Cancel;
    } else if (opcode == "AP-STA-POSSIBLE-PSK-MISMATCH") {
        return ap_wlan_hal::Event::AP_Sta_Possible_Psk_Mismatch;
    }

    return ap_wlan_hal::Event::Invalid;
}

static uint8_t wpa_bw_to_beerocks_bw(const std::string &chan_width)
{
    // 20 MHz (no HT)
    // 20 MHz
    // 40 MHz
    // 80 MHz
    // 80+80 MHz
    // 160 MHz

    return (chan_width == "80+80") ? 160 : beerocks::string_utils::stoi(chan_width);
}

ap_wlan_hal_nl80211::ap_wlan_hal_nl80211(const std::string &iface_name, hal_event_cb_t callback,
                                         const hal_conf_t &hal_conf)
    : base_wlan_hal(bwl::HALType::AccessPoint, iface_name, IfaceType::Intel, callback, hal_conf),
      base_wlan_hal_nl80211(bwl::HALType::AccessPoint, iface_name, callback, BUFFER_SIZE, hal_conf)
{
    m_filtered_events.insert({});
}

ap_wlan_hal_nl80211::~ap_wlan_hal_nl80211() {}

HALState ap_wlan_hal_nl80211::attach(bool block)
{
    auto state = base_wlan_hal_nl80211::attach(block);

    // On Operational send the AP_Attached event to the AP Manager
    if (state == HALState::Operational) {
        event_queue_push(Event::AP_Attached);
    }

    return state;
}

bool ap_wlan_hal_nl80211::set_cce_indication(uint16_t advertise_cce)
{
    return false;
}

bool ap_wlan_hal_nl80211::refresh_radio_info()
{
    // Obtain radio information (frequency band, maximum supported bandwidth, capabilities and
    // supported channels) using NL80211.
    // Most of this data does not change during runtime. An exception is, for example, the DFS
    // state. So, to read the latest value, we need to refresh data on every call.

    nl80211_client::radio_info radio_info;
    if (!m_nl80211_client->get_radio_info(get_iface_name(), radio_info)) {
        LOG(ERROR) << "Unable to read radio info for interface " << m_radio_info.iface_name;
        return false;
    }

    if (radio_info.bands.empty()) {
        LOG(ERROR) << "Unable to read any band in radio for interface " << m_radio_info.iface_name;
        return false;
    }

    // A multi-band PHY can operate on 5 or 6 GHz with the same hw_mode. Read
    // the active frequency from hostapd instead of parsing a generated file.
    if (!base_wlan_hal_nl80211::refresh_radio_info()) {
        return false;
    }
    const auto band_info_it =
        std::find_if(radio_info.bands.begin(), radio_info.bands.end(),
                     [&](const bwl::nl80211_client::band_info &band) {
                         return !band.supported_channels.empty() &&
                                m_radio_info.frequency_band == band.get_frequency_band();
                     });

    if (band_info_it != radio_info.bands.end()) {
        m_radio_info.max_bandwidth = band_info_it->get_max_bandwidth();
        m_radio_info.ht_supported  = band_info_it->ht_supported;
        m_radio_info.ht_capability = band_info_it->ht_capability;
        std::copy_n(band_info_it->ht_mcs_set, m_radio_info.ht_mcs_set.size(),
                    m_radio_info.ht_mcs_set.begin());
        m_radio_info.vht_supported  = band_info_it->vht_supported;
        m_radio_info.vht_capability = band_info_it->vht_capability;
        // TODO: Sizes are changed, needs to be reworked!
        // std::copy_n(band_info_it->vht_mcs_set, m_radio_info.vht_mcs_set.size(),
        //             m_radio_info.vht_mcs_set.begin());
        m_radio_info.he_supported     = band_info_it->he_supported;
        m_radio_info.he_capability    = band_info_it->he_capability;
        m_radio_info.wifi6_capability = band_info_it->wifi6_capability;

        m_radio_info.channels_list.clear();
        for (auto const &pair : band_info_it->supported_channels) {
            auto &supported_channel_info = pair.second;
            auto &channel_info        = m_radio_info.channels_list[supported_channel_info.number];
            channel_info.tx_power_dbm = supported_channel_info.tx_power;
            channel_info.dfs_state    = supported_channel_info.is_dfs
                                         ? supported_channel_info.dfs_state
                                         : beerocks::eDfsState::DFS_STATE_MAX;

            for (auto bw : supported_channel_info.supported_bandwidths) {
                // Since bwl nl8011 does not support ranking, set all ranking to highest rank (1).
                channel_info.bw_info_list[bw] = 1;
            }
        }
    } else {
        LOG(ERROR) << "Failed to find a band that matches the frequency band of the radio info";
        return false;
    }

    return true;
}

// OpenWrt owns the AP and client admission. Reject configuration requests
// from any caller, including legacy controller tasks and local management.
bool ap_wlan_hal_nl80211::enable()
{
    return false;
}

bool ap_wlan_hal_nl80211::disable()
{
    return false;
}

bool ap_wlan_hal_nl80211::set_channel(int chan, beerocks::eWiFiBandwidth bw, int center_channel)
{
    return false;
}

bool ap_wlan_hal_nl80211::sta_allow(const sMacAddr &mac, const sMacAddr &bssid)
{
    return false;
}

bool ap_wlan_hal_nl80211::sta_deny(const sMacAddr &mac, const sMacAddr &bssid)
{
    return false;
}

bool ap_wlan_hal_nl80211::clear_blacklist()
{
    return false;
}

bool ap_wlan_hal_nl80211::sta_acceptlist_modify(const sMacAddr &mac, const sMacAddr &bssid,
                                                bwl::sta_acl_action action)
{
    return false;
}

bool ap_wlan_hal_nl80211::set_macacl_type(const eMacACLType &acl_type, const sMacAddr &bssid)
{
    return false;
}

bool ap_wlan_hal_nl80211::sta_disassoc(int8_t vap_id, const std::string &mac, uint32_t reason)
{
    return false;
}

bool ap_wlan_hal_nl80211::sta_deauth(int8_t vap_id, const std::string &mac, uint32_t reason)
{
    return false;
}

bool ap_wlan_hal_nl80211::can_suggest_transition(int8_t vap_id, const sMacAddr &sta)
{
    parsed_obj_map_t reply;
    if (!check_vap_id(vap_id) ||
        !wpa_ctrl_send_msg("STA " + tlvf::mac_to_string(sta), reply,
                           m_radio_info.available_vaps[vap_id].bss)) {
        return false;
    }
    return supports_voluntary_btm(reply["flags"], reply["AKMSuiteSelector"], reply["ext_capab"]);
}

bool ap_wlan_hal_nl80211::probe_sta(int8_t vap_id, const sMacAddr &sta)
{
    return check_vap_id(vap_id) && wpa_ctrl_send_msg("POLL_STA " + tlvf::mac_to_string(sta),
                                                     m_radio_info.available_vaps[vap_id].bss);
}

bool ap_wlan_hal_nl80211::forget_silent_sta(int8_t vap_id, const sMacAddr &sta,
                                            std::chrono::steady_clock::time_point since)
{
    parsed_obj_map_t reply;
    const auto mac = tlvf::mac_to_string(sta);
    if (!check_vap_id(vap_id) ||
        !wpa_ctrl_send_msg("STA " + mac, reply, m_radio_info.available_vaps[vap_id].bss)) {
        return false;
    }
    // Measure after the reply, so that a slow request cannot hide an answer.
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - since);
    if (!nl80211::silent_for(reply["inactive_msec"], elapsed.count())) {
        return false;
    }
    return wpa_ctrl_send_msg("DEAUTHENTICATE " + mac + " tx=0",
                             m_radio_info.available_vaps[vap_id].bss);
}

bool ap_wlan_hal_nl80211::sta_bss_steer(const sBtmRequestParams &params)
{
    LOG(TRACE) << __func__ << " vap_id: " << params.vap_id
               << " mac: " << tlvf::mac_to_string(params.mac)
               << ", BSS: " << tlvf::mac_to_string(params.bssid)
               << ", oper_class: " << params.oper_class << ", channel: " << params.chan
               << ", disassoc: " << params.disassoc_timer_btt
               << ", valid_int: " << params.valid_int_btt << ", reason: " << params.reason;

    if (params.disassoc_imminent || params.disassoc_timer_btt || params.abridged ||
        !check_vap_id(params.vap_id) || !m_radio_info.available_vaps.at(params.vap_id).sae_mode) {
        return false;
    }

    // Build command string
    std::string cmd = "BSS_TM_REQ " + tlvf::mac_to_string(params.mac) + " pref=1";

    // A voluntary offer has no reassociation delay.
    if (params.reason >= 0) {
        cmd += " mbo=" + std::to_string(params.reason) + ":0:0";
    }

    if (params.valid_int_btt) {
        cmd += " valid_int=" + std::to_string(params.valid_int_btt);
    }

    // The client just reported this reachable BSS. Give it maximum candidate preference.
    cmd += " neighbor=" + tlvf::mac_to_string(params.bssid) + ",3," +
           std::to_string(params.oper_class) + "," + std::to_string(params.chan) + ",0,0301ff";

    // Send command
    if (!wpa_ctrl_send_msg(cmd, m_radio_info.available_vaps[params.vap_id].bss)) {
        LOG(ERROR) << "sta_bss_steer() failed!";
        return false;
    }

    return true;
}

bool ap_wlan_hal_nl80211::update_vap_credentials(
    std::list<son::wireless_utils::sBssInfoConf> &bss_info_conf_list,
    const std::string &backhaul_wps_ssid, const std::string &backhaul_wps_passphrase,
    const std::string &bridge_ifname)
{
    return false;
}

bool ap_wlan_hal_nl80211::sta_unassoc_rssi_measurement(const std::string &mac, int chan,
                                                       beerocks::eWiFiBandwidth bw,
                                                       int vht_center_frequency, int delay,
                                                       int window_size)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    return false;
}

bool ap_wlan_hal_nl80211::sta_softblock_add(
    const std::string &vap_name, const std::string &client_mac, uint8_t reject_error_code,
    uint8_t probe_snr_threshold_hi, uint8_t probe_snr_threshold_lo,
    uint8_t authetication_snr_threshold_hi, uint8_t authetication_snr_threshold_lo)
{
    return false;
}

bool ap_wlan_hal_nl80211::sta_softblock_remove(const std::string &vap_name,
                                               const std::string &client_mac)
{
    return false;
}

bool ap_wlan_hal_nl80211::switch_channel(int chan, beerocks::eWiFiBandwidth bw,
                                         int vht_center_frequency, int csa_beacon_count)
{
    return false;
}

bool ap_wlan_hal_nl80211::cancel_cac(int chan, beerocks::eWiFiBandwidth bw,
                                     int vht_center_frequency, int secondary_chan)
{
    // TODO: implement
    return false;
}

bool ap_wlan_hal_nl80211::failsafe_channel_set(int chan, int bw, int vht_center_frequency)
{
    return false;
}

bool ap_wlan_hal_nl80211::failsafe_channel_get(int &chan, int &bw)
{
    return false;
}

bool ap_wlan_hal_nl80211::is_zwdfs_supported()
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    return false;
}

bool ap_wlan_hal_nl80211::set_zwdfs_antenna(bool enable)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    return false;
}

bool ap_wlan_hal_nl80211::is_zwdfs_antenna_enabled()
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    return false;
}

bool ap_wlan_hal_nl80211::hybrid_mode_supported() { return true; }

bool ap_wlan_hal_nl80211::restricted_channels_set(char *channel_list)
{
    return false;
}

bool ap_wlan_hal_nl80211::restricted_channels_get(char *channel_list)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    memset(channel_list, 0, beerocks::message::RESTRICTED_CHANNEL_LENGTH);
    return true;
}

bool ap_wlan_hal_nl80211::read_acs_report()
{
    LOG(TRACE) << __func__ << " for interface: " << get_radio_info().iface_name;

    // We're not going to support ACS in the NL80211 flavor of BWL.
    // The channel selection will instead be done by making the agent send channel scan reports to
    // the controller and the controller will take a decision based on the report (as part of
    // EasyMesh R2).
    return true;
}

bool ap_wlan_hal_nl80211::set_tx_power_limit(int tx_pow_limit)
{
    return false;
}

bool ap_wlan_hal_nl80211::set_mbo_assoc_disallow(const std::string &bssid, bool enable)
{
    return false;
}

bool ap_wlan_hal_nl80211::set_radio_mbo_assoc_disallow(bool enable)
{
    return false;
}

bool ap_wlan_hal_nl80211::set_primary_vlan_id(uint16_t primary_vlan_id)
{
    return false;
}

bool ap_wlan_hal_nl80211::set_disabled_subchannels(uint16_t bitmap)
{
    // There are no subchannels to disable in an empty request.
    if (bitmap) {
        return false;
    }
    return true;
}

bool ap_wlan_hal_nl80211::generate_connected_clients_events(
    bool &is_finished_all_clients, std::chrono::steady_clock::time_point max_iteration_timeout)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    is_finished_all_clients = true;
    return true;
}

bool ap_wlan_hal_nl80211::pre_generate_connected_clients_events()
{

    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    return true;
}

bool ap_wlan_hal_nl80211::start_wps_pbc()
{
    return false;
}

bool ap_wlan_hal_nl80211::process_nl80211_event(parsed_obj_map_t &parsed_obj)
{
    // Filter out empty events
    std::string opcode;
    if (!(parsed_obj.find(bwl::EVENT_KEYLESS_PARAM_OPCODE) != parsed_obj.end() &&
          !(opcode = parsed_obj[bwl::EVENT_KEYLESS_PARAM_OPCODE]).empty())) {
        return true;
    }

    // LOG(TRACE) << __func__ << " - opcode: |" << opcode << "|";

    auto event = nl80211_to_bwl_event(opcode);

    std::string interface;
    if (parsed_obj.find(bwl::EVENT_KEYLESS_PARAM_IFACE) != parsed_obj.end()) {
        interface = parsed_obj.at(bwl::EVENT_KEYLESS_PARAM_IFACE);
    }
    if (interface.empty()) {
        LOG(DEBUG) << "Could not find interface name.";
    }

    // Resolve the exact name reported by hostapd (e.g. phy0-ap1).
    auto vap_id = get_vap_id_with_bss(interface);

    switch (event) {

    case Event::AP_MGMT_FRAME_RECEIVED: {
        if (parsed_obj.find("buf") == parsed_obj.end() || parsed_obj["buf"].empty()) {
            LOG(ERROR) << "Management frame without data!";
            return false;
        }
        // Tunnel the Management request to the controller
        auto mgmt_frame = create_mgmt_frame_notification(parsed_obj["buf"].c_str());
        if (mgmt_frame) {
            event_queue_push(Event::MGMT_Frame, mgmt_frame);
            // only save association and re-association request frames:
            if ((mgmt_frame->type == eManagementFrameType::ASSOCIATION_REQUEST) ||
                (mgmt_frame->type == eManagementFrameType::REASSOCIATION_REQUEST)) {
                std::string src_mac           = tlvf::mac_to_string(mgmt_frame->mac);
                m_latest_assoc_frame[src_mac] = mgmt_frame;
                LOG(DEBUG) << "Saved assoc frame";
            }
        }

    } break;

    // STA Connected
    case Event::STA_Connected: {

        // TODO: Change to HAL objects
        auto msg_buff =
            ALLOC_SMART_BUFFER(sizeof(sACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION));
        auto msg =
            reinterpret_cast<sACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION *>(msg_buff.get());
        LOG_IF(!msg, FATAL) << "Memory allocation failed!";

        // Initialize the message
        memset(msg_buff.get(), 0, sizeof(sACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION));

        const auto vap = m_radio_info.available_vaps.find(vap_id);
        if (vap == m_radio_info.available_vaps.end()) {
            LOG(ERROR) << "Invalid vap_id " << vap_id;
            return false;
        }

        const auto &src_mac      = parsed_obj[bwl::EVENT_KEYLESS_PARAM_MAC];
        msg->params.vap_id       = vap_id;
        msg->params.mac          = tlvf::mac_from_string(src_mac);
        msg->params.bssid        = tlvf::mac_from_string(vap->second.mac);
        msg->params.capabilities = {};

        //init the freq band cap with the target radio freq band info
        msg->params.capabilities.band_5g_capable = m_radio_info.is_5ghz;
        msg->params.capabilities.band_2g_capable =
            (son::wireless_utils::which_freq_type(m_radio_info.vht_center_freq) ==
             beerocks::eFreqType::FREQ_24G);

        // Stock hostapd may report only AP-STA-CONNECTED. Never attach a
        // cached request from a different VAP or reuse it on a later roam.
        auto cached = m_latest_assoc_frame.find(src_mac);
        if (cached != m_latest_assoc_frame.end()) {
            auto frame = std::move(cached->second);
            m_latest_assoc_frame.erase(cached);
            if (frame->bssid == msg->params.bssid && !frame->data.empty() &&
                frame->data.size() <= sizeof(msg->params.association_frame)) {
                std::copy(frame->data.begin(), frame->data.end(), msg->params.association_frame);
                msg->params.association_frame_length = frame->data.size();
                const auto type = frame->type == eManagementFrameType::REASSOCIATION_REQUEST
                                      ? assoc_frame::AssocReqFrame::REASSOCIATION_REQUEST
                                      : assoc_frame::AssocReqFrame::ASSOCIATION_REQUEST;
                auto request = assoc_frame::AssocReqFrame::parse(
                    msg->params.association_frame, msg->params.association_frame_length, type);
                if (!son::assoc_frame_utils::get_station_capabilities_from_assoc_frame(
                        request, msg->params.capabilities)) {
                    LOG(WARNING) << "Unable to parse station capabilities for " << src_mac;
                }
            }
        }

        // Add the message to the queue
        event_queue_push(Event::STA_Connected, msg_buff);

    } break;

    // STA Disconnected
    case Event::STA_Disconnected: {

        // TODO: Change to HAL objects
        auto msg_buff =
            ALLOC_SMART_BUFFER(sizeof(sACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION));
        auto msg =
            reinterpret_cast<sACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION *>(msg_buff.get());
        LOG_IF(!msg, FATAL) << "Memory allocation failed!";

        // Initialize the message
        memset(msg_buff.get(), 0, sizeof(sACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION));

        if (vap_id < 0) {
            LOG(ERROR) << "Invalid vap_id " << vap_id;
            return false;
        }

        // Store the MAC address of the disconnected STA
        msg->params.vap_id = vap_id;
        msg->params.mac    = tlvf::mac_from_string(parsed_obj[bwl::EVENT_KEYLESS_PARAM_MAC]);

        // Add the message to the queue
        event_queue_push(Event::STA_Disconnected, msg_buff);

        m_latest_assoc_frame.erase(parsed_obj[bwl::EVENT_KEYLESS_PARAM_MAC]);

    } break;

    // BSS Transition (802.11v)
    case Event::BSS_TM_Response: {

        // TODO: Change to HAL objects
        auto msg_buff = ALLOC_SMART_BUFFER(sizeof(sACTION_APMANAGER_CLIENT_BSS_STEER_RESPONSE));
        auto msg = reinterpret_cast<sACTION_APMANAGER_CLIENT_BSS_STEER_RESPONSE *>(msg_buff.get());
        LOG_IF(!msg, FATAL) << "Memory allocation failed!";

        // Initialize the message
        memset(msg_buff.get(), 0, sizeof(sACTION_APMANAGER_CLIENT_BSS_STEER_RESPONSE));

        // Client params
        msg->params.mac         = tlvf::mac_from_string(parsed_obj[bwl::EVENT_KEYLESS_PARAM_MAC]);
        msg->params.status_code = beerocks::string_utils::stoi(parsed_obj["status_code"]);

        // Open source hostapd does not contain bssid where client connected
        // BSSID should be retrieved from Agent database, for simplify logic in the
        // Agent need to fill up BSSID here with ZERO_MAC.
        msg->params.source_bssid = beerocks::net::network_utils::ZERO_MAC;

        if (msg->params.status_code == 0) {
            if (parsed_obj.find("target_bssid") != parsed_obj.end()) {
                msg->params.target_bssid = tlvf::mac_from_string(parsed_obj.at("target_bssid"));
            } else {
                LOG(ERROR) << "BTM Response : status ACCEPT but no target bssid";
            }
        }

        // Add the message to the queue
        event_queue_push(Event::BSS_TM_Response, msg_buff);

    } break;

    case Event::CTRL_Channel_Switch: {
        std::string bandwidth = parsed_obj["ch_width"];
        if (bandwidth.empty()) {
            LOG(ERROR) << "Invalid bandwidth";
            return false;
        }
        m_radio_info.channel =
            son::wireless_utils::freq_to_channel(beerocks::string_utils::stoi(parsed_obj["freq"]));
        m_radio_info.bandwidth =
            beerocks::utils::convert_bandwidth_to_enum(wpa_bw_to_beerocks_bw(bandwidth));
        m_radio_info.channel_ext_above  = beerocks::string_utils::stoi(parsed_obj["ch_offset"]);
        m_radio_info.vht_center_freq    = beerocks::string_utils::stoi(parsed_obj["cf1"]);
        m_radio_info.is_dfs_channel     = beerocks::string_utils::stoi(parsed_obj["dfs"]);
        m_radio_info.last_csa_sw_reason = ChanSwReason::Unknown;
        if (son::wireless_utils::which_freq_type(m_radio_info.vht_center_freq) ==
            beerocks::eFreqType::FREQ_5G) {
            m_radio_info.is_5ghz = true;
        }
    } break;
    // ACS/CSA Completed
    case Event::ACS_Completed:
    case Event::CSA_Finished:
        event_queue_push(event);
        break;
    case Event::Interface_Disabled:
    case Event::ACS_Failed: {
        // Forward to the AP manager
        event_queue_push(event);
    } break;

    case Event::AP_Disabled: {
        auto msg_buff = ALLOC_SMART_BUFFER(sizeof(sHOSTAP_DISABLED_NOTIFICATION));
        auto msg      = reinterpret_cast<sHOSTAP_DISABLED_NOTIFICATION *>(msg_buff.get());
        LOG_IF(!msg, FATAL) << "Memory allocation failed!";

        memset(msg_buff.get(), 0, sizeof(sHOSTAP_DISABLED_NOTIFICATION));

        if (interface.empty()) {
            LOG(ERROR) << "Could not find interface name.";
            return false;
        }

        // Case of boards where main VAP and radio have same name
        if (vap_id == 0 && interface == get_iface_name()) {
            vap_id = beerocks::IFACE_RADIO_ID;
        }
        if (vap_id == beerocks::IFACE_ID_INVALID) {
            LOG(ERROR) << "Invalid vap_id " << vap_id;
            return false;
        }
        msg->vap_id = vap_id;

        event_queue_push(Event::AP_Disabled, msg_buff); // send message to the AP manager

    } break;
    case Event::AP_Enabled: {
        auto msg_buff = ALLOC_SMART_BUFFER(sizeof(sHOSTAP_ENABLED_NOTIFICATION));
        auto msg      = reinterpret_cast<sHOSTAP_ENABLED_NOTIFICATION *>(msg_buff.get());
        LOG_IF(!msg, FATAL) << "Memory allocation failed!";

        memset(msg_buff.get(), 0, sizeof(sHOSTAP_ENABLED_NOTIFICATION));

        // Case of boards where main VAP and radio have same name
        if (vap_id == 0 && interface == get_iface_name()) {
            vap_id = beerocks::IFACE_RADIO_ID;
        }
        if (vap_id == beerocks::IFACE_ID_INVALID) {
            LOG(ERROR) << "Invalid vap_id " << vap_id;
            return false;
        }
        msg->vap_id = vap_id;

        // same as in dwpal: AP enabling is done per vap
        if (msg->vap_id == beerocks::IFACE_RADIO_ID) {
            // Ignore AP-ENABLED on radio
            return true;
        }

        event_queue_push(Event::AP_Enabled, msg_buff);
    } break;
    case Event::WPA_Event_EAP_Failure:
    case Event::WPA_Event_EAP_Failure2:
    case Event::WPA_Event_EAP_Timeout_Failure:
    case Event::WPA_Event_EAP_Timeout_Failure2:
    case Event::WPS_Event_Timeout:
    case Event::WPS_Event_Fail:
    case Event::WPA_Event_SAE_Unknown_Password_Identifier:
    case Event::WPS_Event_Cancel:
    case Event::AP_Sta_Possible_Psk_Mismatch: {

        LOG(DEBUG) << "Sta Connection Failure";
        auto msg_buff = ALLOC_SMART_BUFFER(sizeof(sStaConnectionFail));
        auto msg      = reinterpret_cast<sStaConnectionFail *>(msg_buff.get());
        LOG_IF(!msg, FATAL) << "Memory allocation failed!";

        memset(msg_buff.get(), 0, sizeof(sStaConnectionFail));

        msg->sta_mac = tlvf::mac_from_string(parsed_obj[bwl::EVENT_KEYLESS_PARAM_MAC]);
        LOG(DEBUG) << "STA connection failure: offending Sta MAC: " << msg->sta_mac;

        msg->bssid = tlvf::mac_from_string(m_radio_info.available_vaps[vap_id].mac);
        LOG(DEBUG) << "STA connection failure: interface BSSID: " << msg->bssid;

        auto status_str = parsed_obj["status"];
        auto reason_str = parsed_obj["reason"];
        if (status_str.empty()) {
            status_str = reason_str.empty() ? "1" : "0";
        }
        if (reason_str.empty()) {
            reason_str = "0";
        }

        msg->status = beerocks::string_utils::stoi(status_str);
        msg->reason = beerocks::string_utils::stoi(reason_str);
        LOG(DEBUG) << "STA connection failure: status=" << msg->status << " reason=" << msg->reason;

        event_queue_push(event, msg_buff);
        break;
    }

    // Gracefully ignore unhandled events
    // TODO: Probably should be changed to an error once WAV will stop
    //       sending empty or irrelevant events...
    default: {
        LOG(DEBUG) << "Unhandled event received: " << opcode;
    } break;
    }

    return true;
}

int ap_wlan_hal_nl80211::add_bss(std::string &ifname, son::wireless_utils::sBssInfoConf &bss_conf,
                                 std::string &bridge, bool vbss)
{
    return -1;
}

bool ap_wlan_hal_nl80211::remove_bss(std::string &ifname)
{
    return false;
}

bool ap_wlan_hal_nl80211::add_key(const std::string &ifname, const sKeyInfo &key_info)
{
    return false;
}

bool ap_wlan_hal_nl80211::add_station(const std::string &ifname, const sMacAddr &mac,
                                      std::vector<uint8_t> &raw_assoc_req)
{
    return false;
}

bool ap_wlan_hal_nl80211::get_key(const std::string &ifname, sKeyInfo &key_info)
{
    return false;
}

bool ap_wlan_hal_nl80211::send_delba(const std::string &ifname, const sMacAddr &dst,
                                     const sMacAddr &src, const sMacAddr &bssid)
{
    return false;
}

void ap_wlan_hal_nl80211::send_unassoc_sta_link_metric_query(
    std::shared_ptr<wfa_map::tlvUnassociatedStaLinkMetricsQuery> &query)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
}

bool ap_wlan_hal_nl80211::prepare_unassoc_sta_link_metrics_response(
    std::shared_ptr<wfa_map::tlvUnassociatedStaLinkMetricsResponse> &response)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    return false;
}

bool ap_wlan_hal_nl80211::set_beacon_da(const std::string &ifname, const sMacAddr &mac)
{
    return false;
}

bool ap_wlan_hal_nl80211::update_beacon(const std::string &ifname)
{
    return false;
}

bool ap_wlan_hal_nl80211::set_no_deauth_unknown_sta(const std::string &ifname, bool value)
{
    return false;
}

bool ap_wlan_hal_nl80211::configure_service_priority(const uint8_t *data)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    return false;
}

bool ap_wlan_hal_nl80211::set_spatial_reuse_config(
    son::wireless_utils::sSpatialReuseParams &spatial_reuse_params)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    return false;
}

bool ap_wlan_hal_nl80211::get_spatial_reuse_config(
    son::wireless_utils::sSpatialReuseParams &spatial_reuse_params)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    return false;
}

bool ap_wlan_hal_nl80211::start_platform_acs(
    const std::shared_ptr<airties::cACSChannelList> &acs_list)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    return false;
}

bool ap_wlan_hal_nl80211::change_radio_mode_config(
    const airties::tlvAirtiesRadioCapability::sStandards &operating_standards)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    return false;
}

bool ap_wlan_hal_nl80211::update_mld_mode(std::string ssid, uint8_t mld_mode)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    return false;
}

bool ap_wlan_hal_nl80211::update_mld_unit(std::string ssid_alias, int8_t mld_unit, bool reconfigure)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED!";
    return false;
}

} // namespace nl80211

std::shared_ptr<ap_wlan_hal> ap_wlan_hal_create(std::string iface_name, hal_conf_t hal_conf,
                                                base_wlan_hal::hal_event_cb_t callback)
{
    return std::make_shared<nl80211::ap_wlan_hal_nl80211>(iface_name, callback, hal_conf);
}

} // namespace bwl
