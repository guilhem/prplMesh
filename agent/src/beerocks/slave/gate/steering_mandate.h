/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#pragma once

#include "dpp_enrolment.h"
#include "steering_offer.h"
#include "tasks/beacon_query_queue.h"
#include <bcl/son/steering_beacon.h>
#include <bcl/son/steering_config.h>
#include <beerocks/tlvf/beerocks_message_apmanager.h>
#include <tlvf/CmduMessageTx.h>
#include <tlvf/wfa_map/tlvErrorCode.h>
#include <tlvf/wfa_map/tlvSteeringRequest.h>

namespace beerocks {
namespace gate {

// EasyMesh 6.1 §11.1. A targeted mandate instructs the agent to send a BTM request.
// The client decides whether to roam. Never fall back to disassociation.
inline bool steering_mandate(wfa_map::tlvSteeringRequest &request,
                             beerocks_message::sNodeBssSteerRequest &out)
{
    if (!son::valid_steering_mandate(request)) {
        return false;
    }
    const auto &bss = std::get<1>(request.target_bssid_list(0));
    out                        = {};
    out.mac                    = std::get<1>(request.sta_list(0));
    out.cur_bssid              = request.bssid();
    out.target.bssid           = bss.target_bssid;
    out.target.operating_class = bss.target_bss_operating_class;
    out.target.channel         = bss.target_bss_channel_number;
    out.target.reason          = -1;
    out.voluntary              = 1;
    return true;
}

inline bool steering_ack(ieee1905_1::CmduMessageTx &tx, uint16_t mid, const sMacAddr &sta,
                         bool associated)
{
    if (!tx.create(mid, ieee1905_1::eMessageType::ACK_MESSAGE)) {
        return false;
    }
    if (!associated) {
        using Error = wfa_map::tlvErrorCode;
        auto error  = tx.addClass<Error>();
        if (!error) {
            return false;
        }
        error->reason_code() = Error::STA_NOT_ASSOCIATED_WITH_ANY_BSS_OPERATED_BY_THE_AGENT;
        error->sta_mac()     = sta;
    }
    return true;
}

// Only retain directed measurements from the live association. A broadcast scan,
// an empty response or a replay cannot authorize a BTM request.
inline void record_steering_beacon(AgentDB::sRadio &radio, const BeaconQueryQueue &queue,
                                   wfa_map::tlvBeaconMetricsResponse &response,
                                   BeaconQueryQueue::Clock::time_point now)
{
    using Utils       = son::wireless_utils;
    const auto &query = queue.active.params;
    auto sta          = radio.associated_clients.find(response.associated_sta_mac());
    if (sta == radio.associated_clients.end() || query.sta_mac != sta->first ||
        queue.association_time != sta->second.association_time ||
        query.op_class <= 0 || query.op_class > UINT8_MAX ||
        !Utils::is_channel_in_operating_class(query.op_class, query.channel) ||
        Utils::get_bandwidth_from_op_class(query.op_class) != BANDWIDTH_20 ||
        !son::valid_steering_addresses(sta->first, sta->second.bssid, query.bssid) ||
        !queue.active.channels.empty() || !queue.active.sent) {
        return;
    }

    auto &seen        = sta->second.steering_beacon;
    seen.expires      = {};
    const auto &bsses = radio.front.bssids;
    if (!son::valid_beacon_response(response) ||
        std::none_of(bsses.begin(), bsses.end(), [&](const auto &bss) {
            return bss.mac == sta->second.bssid && bss.fronthaul_bss && !bss.ssid.empty() &&
                   bss.ssid == query.ssid;
        })) {
        return;
    }
    for (size_t i = 0; i < response.measurement_report_list_length(); ++i) {
        auto entry = response.measurement_report_list(i);
        if (!std::get<0>(entry)) {
            return;
        }
        auto &report   = std::get<1>(entry);
        const auto tsf = son::beacon_time(report);
        if (!tsf.newer_than(seen.tsf) || report.bssid() != query.bssid ||
            !queue.active.matches(report.bssid(), {report.op_class(), report.channel()})) {
            continue;
        }
        seen.tsf           = tsf;
        seen.controller    = queue.controller;
        seen.target        = report.bssid();
        seen.primary_class = query.op_class;
        seen.primary       = query.channel;
        seen.op_class      = report.op_class();
        seen.channel       = report.channel();
        seen.expires       = report.rcpi() >= son::min_steering_rcpi
                                 ? now + std::chrono::seconds(15)
                                 : BeaconQueryQueue::Clock::time_point{};
    }
}

inline bool consume_steering_beacon(
    AgentDB::sRadio &radio, const sMacAddr &controller,
    beerocks_message::sNodeBssSteerRequest &params, BeaconQueryQueue::Clock::time_point now,
    std::unordered_map<sMacAddr, SteeringOffer> &cooldowns)
{
    auto sta = radio.associated_clients.find(params.mac);
    if (sta == radio.associated_clients.end() || sta->second.bssid != params.cur_bssid) {
        return false;
    }
    // A BSS may have changed since the beacon report. Recheck the local
    // radio's eligibility immediately before consuming this observation.
    if (!advertised_bssid(radio, params.cur_bssid)) {
        return false;
    }
    auto &seen         = sta->second.steering_beacon;
    const auto &target = params.target;
    // The controller requests a primary channel and may advertise a wider center.
    const BeaconQuery::Channel primary{seen.primary_class, seen.primary};
    const auto from = radio.wifi_channel.get_freq_type();
    if (now >= seen.expires || controller != seen.controller || seen.target != target.bssid ||
        (from != FREQ_24G && from != FREQ_5G && from != FREQ_6G) ||
        from == son::wireless_utils::which_freq_op_cls(target.operating_class) ||
        !primary.matches({target.operating_class, target.channel}) ||
        (seen.op_class != seen.primary_class &&
         (seen.op_class != target.operating_class || seen.channel != target.channel))) {
        return false;
    }
    // A client that rejoined during the cooldown must still wait. Avoid evicting
    // unexpired entries if there is continuous churn in the associated clients.
    for (auto it = cooldowns.begin(); it != cooldowns.end();) {
        if (it->second.expired(now)) {
            it = cooldowns.erase(it);
        } else {
            ++it;
        }
    }
    if (cooldowns.count(params.mac) || cooldowns.size() >= 256) {
        return false;
    }
    // The client may have measured a primary channel (131/5) for a wide target (133/7).
    params.target.operating_class = seen.op_class;
    params.target.channel         = seen.channel;
    seen.expires                  = {};
    return true;
}

} // namespace gate
} // namespace beerocks
