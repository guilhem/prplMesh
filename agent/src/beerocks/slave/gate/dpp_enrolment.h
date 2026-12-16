/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#pragma once

#include "../agent_db.h"
#include <bcl/son/dpp_bss.h>
#include <tlvf/CmduMessageRx.h>
#include <tlvf/CmduMessageTx.h>
#include <tlvf/wfa_map/tlvAgentList.h>
#include <tlvf/wfa_map/tlvBssConfigurationReport.h>
#include <tlvf/wfa_map/tlvBssConfigurationRequest.h>
#include <tlvf/wfa_map/tlvBssConfigurationResponse.h>
#include <tlvf/wfa_map/tlvProfile2ApCapability.h>
#include <algorithm>
#include <unordered_set>

namespace beerocks {
namespace gate {

inline bool add_dpp_capabilities(ieee1905_1::CmduMessageTx &tx)
{
    using Capability = wfa_map::tlvProfile2ApCapability;
    auto capability  = tx.addClass<Capability>();
    if (!capability) {
        return false;
    }
    // OpenWrt owns service prioritization and VLANs.
    auto &flags                          = capability->capabilities_bit_field();
    flags.byte_counter_units             = Capability::KIBIBYTES;
    flags.dpp_onboarding                 = 1;
    flags.prioritization                 = 0;
    flags.traffic_separation             = 0;
    capability->max_prioritization_rules() = 0;
    capability->max_total_number_of_vids() = 0;
    return true;
}

// Keep the Result and subsequent Topology Responses consistent. OpenWrt
// chooses the participating interfaces and hostapd confirms SAE with CCMP.
inline bool advertised_bss(const AgentDB::sRadio &radio, const AgentDB::sRadio::sFront::sBssid &bss)
{
    const auto band = radio.wifi_channel.get_freq_type();
    return bss.active && bss.enabled && bss.fronthaul_bss && !bss.ssid.empty() &&
           bss.mac != net::network_utils::ZERO_MAC && !(bss.mac.oct[0] & 1) &&
           bss.apmld_mac == net::network_utils::ZERO_MAC && bss.mld_id < 0 &&
           ((band == FREQ_6G && bss.sae_mode == 1) ||
            ((band == FREQ_24G || band == FREQ_5G) && (bss.sae_mode == 1 || bss.sae_mode == 2)));
}

inline bool advertised_bssid(const AgentDB::sRadio &radio, const sMacAddr &mac)
{
    return std::any_of(radio.front.bssids.begin(), radio.front.bssids.end(), [&](const auto &bss) {
        return bss.mac == mac && advertised_bss(radio, bss);
    });
}

inline bool add_bss_report(ieee1905_1::CmduMessageTx &tx,
                           const std::vector<AgentDB::sRadio *> &radios)
{
    auto report = tx.addClass<wfa_map::tlvBssConfigurationReport>();
    if (!report || radios.empty()) {
        return false;
    }
    for (const auto radio : radios) {
        auto entry = report->create_radios();
        if (!entry || !radio || radio->front.iface_mac == net::network_utils::ZERO_MAC) {
            return false;
        }
        entry->ruid() = radio->front.iface_mac;
        for (const auto &bss : radio->front.bssids) {
            if (!advertised_bss(*radio, bss)) {
                continue;
            }
            auto info = entry->create_bss_info();
            if (!info) {
                return false;
            }
            info->bssid()                = bss.mac;
            info->bss_ie().fronthaul_bss = 1;
            info->bss_ie().backhaul_bss  = bss.backhaul_bss;
            info->bss_ie().r1_disallowed = bss.backhaul_bss_disallow_profile1_agent_association;
            info->bss_ie().r2_disallowed = bss.backhaul_bss_disallow_profile2_agent_association;
            if (!info->set_ssid(bss.ssid) || !entry->add_bss_info(info)) {
                return false;
            }
        }
        if (!report->add_radios(entry)) {
            return false;
        }
    }
    return true;
}

// EasyMesh 6.1 §5.3.8. Accept one exact no-configuration object per radio.
// An added BSSID means teardown. Additional TLVs could request VLAN or MLO changes.
inline bool no_bss_changes(ieee1905_1::CmduMessageRx &rx, uint16_t request_mid,
                           const std::vector<AgentDB::sRadio *> &radios)
{
    if (!request_mid || rx.getMessageId() != request_mid || radios.empty() ||
        rx.getMessageType() != ieee1905_1::eMessageType::BSS_CONFIGURATION_RESPONSE_MESSAGE) {
        return false;
    }
    auto objects = rx.getClassList<wfa_map::tlvBssConfigurationResponse>();
    if (objects.size() != radios.size()) {
        return false;
    }
    std::unordered_set<std::string> expected;
    for (const auto radio : radios) {
        if (!radio || radio->front.iface_mac == net::network_utils::ZERO_MAC ||
            !expected.insert(dpp_bss::no_config(radio->front.iface_mac)).second) {
            return false;
        }
    }
    size_t length = rx.getCmduHeaderLength() + rx.kTlvHeaderLength; // end of message
    for (const auto &object : objects) {
        const auto size = object->dpp_configuration_object_length();
        if (!size || !expected.erase(std::string(
                         reinterpret_cast<const char *>(object->dpp_configuration_object()), size))) {
            return false;
        }
        length += object->getLen();
    }
    return rx.getMessageLength() == length;
}

inline bool secure_agent_list(ieee1905_1::CmduMessageRx &rx, const sMacAddr &local)
{
    using List = wfa_map::tlvAgentList;
    auto list  = rx.getClass<List>();
    if (rx.getMessageType() != ieee1905_1::eMessageType::AGENT_LIST_MESSAGE || !list ||
        rx.getClassList<List>().size() != 1) {
        return false;
    }
    std::unordered_set<sMacAddr> agents;
    for (size_t i = 0; i < list->number_of_agents(); ++i) {
        auto entry = list->agents(i);
        if (!std::get<0>(entry)) {
            return false;
        }
        const auto &agent = std::get<1>(entry);
        if (agent.security != List::IEEE1905_ENABLED ||
            agent.multi_ap_profile != List::MULTIAP_PROFILE_3 ||
            agent.al_mac == net::network_utils::ZERO_MAC || (agent.al_mac.oct[0] & 1) ||
            !agents.insert(agent.al_mac).second) {
            return false;
        }
    }
    return agents.count(local);
}

} // namespace gate
} // namespace beerocks
