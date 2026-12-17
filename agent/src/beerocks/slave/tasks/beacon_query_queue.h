/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef BEACON_QUERY_QUEUE_H
#define BEACON_QUERY_QUEUE_H

#include <bcl/network/file_descriptor.h>
#include <bcl/son/son_wireless_utils.h>
#include <beerocks/tlvf/beerocks_message_monitor.h>
#include <tlvf/wfa_map/tlvBeaconMetricsResponse.h>

#include <algorithm>
#include <chrono>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace beerocks {

struct BeaconQuery {
    struct Channel {
        uint8_t op_class;
        uint8_t channel;

        bool matches(Channel report) const
        {
            using Utils = son::wireless_utils;
            if (Utils::which_freq_op_cls(op_class) != Utils::which_freq_op_cls(report.op_class)) {
                return false;
            }
            if (!channel || channel == report.channel) {
                return true;
            }
            // The same BSS may be described by a primary (131/5) or center channel (133/7).
            bool center = Utils::is_operating_class_using_central_channel(op_class);
            if (center == Utils::is_operating_class_using_central_channel(report.op_class)) {
                return false;
            }
            auto wide    = center ? *this : report;
            auto primary = center ? report.channel : channel;
            auto width =
                Utils::get_bandwidth_from_channel_and_op_class(wide.channel, wide.op_class);
            return wide.channel &&
                   Utils::get_center_channel(primary, wide.op_class, width) == wide.channel;
        }
    };

    uint16_t mid = 0;
    beerocks_message::sBeaconRequest11k params{};
    std::vector<Channel> channels;
    size_t sent = 0;

    static void select_measurement_mode(beerocks_message::sBeaconRequest11k &request)
    {
        // Passive scans can see a 6 GHz BSS even when active probing is restricted.
        if (son::wireless_utils::which_freq_op_cls(request.op_class) == FREQ_6G) {
            request.measurement_mode = MEASURE_MODE_PASSIVE;
            if (request.duration < BEACON_MEASURE_DEFAULT_PASSIVE_DURATION) {
                request.duration = BEACON_MEASURE_DEFAULT_PASSIVE_DURATION;
            }
        }
    }

    std::chrono::milliseconds interval() const
    {
        return std::chrono::milliseconds(400 + params.duration);
    }

    // The local AP Manager request encodes the entire collection window in 16 bits.
    uint16_t timeout() const
    {
        auto ms = 1000 + uint64_t(channels.size()) * interval().count();
        return ms <= std::numeric_limits<uint16_t>::max() ? uint16_t(ms) : 0;
    }

    bool matches(const sMacAddr &bssid, Channel report) const
    {
        constexpr sMacAddr wildcard{{255, 255, 255, 255, 255, 255}};
        if (!sent || (params.bssid != wildcard && params.bssid != bssid)) {
            return false;
        }
        if (channels.empty()) {
            return Channel{uint8_t(params.op_class), params.channel}.matches(report);
        }
        return std::any_of(channels.begin(), channels.begin() + sent,
                           [report](Channel channel) { return channel.matches(report); });
    }
};

// One instance per associated station. Sending the last channel ends dispatch
// only. The AP Manager still owns the collection until it flushes all frames.
struct BeaconQueryQueue {
    using Clock = std::chrono::steady_clock;
    enum class Admission { Duplicate, Queued, Full };

    std::string iface_name;
    sMacAddr controller{};
    Clock::time_point association_time;
    BeaconQuery active;
    std::unique_ptr<BeaconQuery> next;
    uint16_t collection_id = 0;
    int req_timer          = net::FileDescriptor::invalid_descriptor;
    Clock::time_point deadline;
    bool responded = false;

    Admission enqueue(BeaconQuery query)
    {
        if (query.mid == active.mid || (next && query.mid == next->mid)) {
            return Admission::Duplicate;
        }
        if (next) {
            return Admission::Full;
        }
        next = std::make_unique<BeaconQuery>(std::move(query));
        return Admission::Queued;
    }

    bool current(const sMacAddr &source, const std::string &iface, Clock::time_point since) const
    {
        return controller == source && iface_name == iface && since == association_time;
    }

    void begin(uint16_t id, Clock::time_point now)
    {
        responded     = false;
        collection_id = id;
        deadline      = now + std::chrono::milliseconds(active.timeout());
    }

    bool expired(Clock::time_point now) const
    {
        // Leave time for the response batches to traverse the local socket.
        return now >= deadline + std::chrono::milliseconds(250);
    }

    bool advance(Clock::time_point now)
    {
        if (!next || !expired(now)) {
            return false;
        }
        active = std::move(*next);
        next.reset();
        return true;
    }

    bool accepts(uint16_t id, Clock::time_point now,
                 wfa_map::tlvBeaconMetricsResponse &response) const
    {
        if (collection_id != id || expired(now) ||
            response.associated_sta_mac() != active.params.sta_mac) {
            return false;
        }
        // Validate the target even when hostapd has already matched a dialog token.
        for (size_t i = 0; i < response.measurement_report_list_length(); ++i) {
            auto entry = response.measurement_report_list(i);
            if (!std::get<0>(entry)) {
                return false;
            }
            auto &report = std::get<1>(entry);
            if (!active.matches(report.bssid(), {report.op_class(), report.channel()})) {
                return false;
            }
        }
        return true;
    }
};

} // namespace beerocks
#endif
