/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#pragma once

#include <bcl/son/son_wireless_utils.h>
#include <bcl/son/voluntary_steering_config.h>
#include <beerocks/tlvf/beerocks_message_apmanager.h>
#include <tlvf/wfa_map/tlvSteeringRequest.h>

namespace beerocks {
namespace gate {

// A steering opportunity may always be declined. Do not pass an opportunity to
// the mandate handler, which can disconnect a client that cannot accept BTM.
inline bool steering_opportunity(const son::VoluntarySteeringConfig &trial,
                                 wfa_map::tlvSteeringRequest &request,
                                 beerocks_message::sNodeBssSteerRequest &out)
{
    using Utils = son::wireless_utils;
    if (!trial.suggest || request.bssid() != trial.source ||
        request.request_flags().request_mode !=
            wfa_map::tlvSteeringRequest::REQUEST_IS_A_STEERING_OPPORTUNITY ||
        !request.steering_opportunity_window_sec() || request.btm_disassociation_timer_ms() ||
        request.request_flags().btm_disassociation_imminent_bit ||
        request.request_flags().btm_abridged_bit || request.sta_list_length() != 1 ||
        request.target_bssid_list_length() != 1) {
        return false;
    }

    auto sta    = request.sta_list(0);
    auto target = request.target_bssid_list(0);
    if (!std::get<0>(sta) || !trial.owns(std::get<1>(sta)) || !std::get<0>(target)) {
        return false;
    }

    const auto &bss = std::get<1>(target);
    auto op_class   = bss.target_bss_operating_class;
    auto channel    = bss.target_bss_channel_number;
    if (bss.target_bssid != trial.target || Utils::which_freq_op_cls(op_class) != FREQ_6G ||
        !Utils::is_channel_in_operating_class(op_class, channel)) {
        return false;
    }

    out                        = {};
    out.mac                    = trial.sta;
    out.cur_bssid              = trial.source;
    out.target.bssid           = trial.target;
    out.target.operating_class = op_class;
    out.target.channel         = channel;
    out.target.reason          = -1;
    out.voluntary              = 1;
    return true;
}

} // namespace gate
} // namespace beerocks
