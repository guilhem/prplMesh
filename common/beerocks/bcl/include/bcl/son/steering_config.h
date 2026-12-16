/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef BCL_SON_STEERING_CONFIG_H
#define BCL_SON_STEERING_CONFIG_H

#include <bcl/network/network_utils.h>
#include <bcl/son/son_wireless_utils.h>
#include <tlvf/wfa_map/tlvSteeringRequest.h>
#include <cstdlib>
#include <cstring>

namespace son {

constexpr uint8_t min_steering_rcpi = 70; // -75 dBm

inline bool valid_steering_addresses(const sMacAddr &sta, const sMacAddr &source,
                                     const sMacAddr &target)
{
    auto unicast = [](const sMacAddr &mac) {
        return mac != beerocks::net::network_utils::ZERO_MAC && !(mac.oct[0] & 1);
    };
    return unicast(sta) && unicast(source) && unicast(target) && sta != source && sta != target &&
           source != target;
}

// Only single-client mandates with one explicit target and no forced transition.
// The low five bits include Link Removal Imminent in EasyMesh 6.1.
inline bool valid_steering_mandate(wfa_map::tlvSteeringRequest &request)
{
    if (request.request_flags().request_mode !=
            wfa_map::tlvSteeringRequest::REQUEST_IS_A_STEERING_MANDATE_TO_TRIGGER_STEERING ||
        request.request_flags().reserved || request.steering_opportunity_window_sec() ||
        request.btm_disassociation_timer_ms() ||
        request.request_flags().btm_disassociation_imminent_bit ||
        request.request_flags().btm_abridged_bit || request.sta_list_length() != 1 ||
        request.target_bssid_list_length() != 1) {
        return false;
    }

    auto sta    = request.sta_list(0);
    auto target = request.target_bssid_list(0);
    if (!std::get<0>(sta) || !std::get<0>(target)) {
        return false;
    }

    const auto &mac = std::get<1>(sta);
    const auto &bss = std::get<1>(target);
    auto op_class   = bss.target_bss_operating_class;
    auto channel    = bss.target_bss_channel_number;
    if (!valid_steering_addresses(mac, request.bssid(), bss.target_bssid) ||
        wireless_utils::which_freq_op_cls(op_class) == beerocks::FREQ_UNKNOWN ||
        !wireless_utils::is_channel_in_operating_class(op_class, channel)) {
        return false;
    }

    return true;
}

// Each controller and source agent opts in independently at startup.
inline bool steering_enabled()
{
    const auto value = std::getenv("PRPLMESH_STEERING");
    return value && std::strcmp(value, "1") == 0;
}

} // namespace son

#endif
