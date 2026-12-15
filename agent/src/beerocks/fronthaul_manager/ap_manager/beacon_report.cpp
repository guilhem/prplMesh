/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "beacon_report.h"

#include <tlvf/wfa_map/tlvBeaconMetricsResponse.h>

#include <cstring>

namespace son {

std::vector<sBeaconReport> parse_beacon_reports(const std::vector<uint8_t> &frame,
                                                const sMacAddr &sta_mac)
{
    using Report = wfa_map::cMeasurementReportElement;

    constexpr size_t action_header = 3; // Category, action, dialog token
    constexpr size_t ie_header     = 2; // Element ID and length
    constexpr size_t report_header = 3; // Measurement token, mode and type
    // IEEE 802.11-2020 9.4.2.21.7, including the report header but no optional subelements.
    constexpr uint8_t beacon_length = 29;

    std::vector<sBeaconReport> reports;
    size_t pos = action_header;
    while (pos < frame.size()) {
        if (frame.size() - pos < ie_header || frame[pos] != Report::ID_MEASUREMENT_REPORT) {
            return {};
        }
        const auto length = frame[pos + 1];
        pos += ie_header;
        if (length > frame.size() - pos || length < report_header) {
            return {};
        }

        const auto *body = frame.data() + pos;
        pos += length; // Skip optional subelements, including in the last report.
        if (body[2] != Report::TYPE_BEACON) {
            return {};
        }
        if (length == report_header) {
            // No results, incapable or refused. Other reports in the frame are still useful.
            continue;
        }
        if (length < beacon_length) {
            return {};
        }

        // The frame can start at any alignment. The generated struct_swap() accesses
        // 16- and 32-bit fields directly, so swap before storing the packed result.
        alignas(uint64_t) beerocks_message::sBeaconResponse11k params{};
        params.sta_mac           = sta_mac;
        params.measurement_token = body[0];
        params.rep_mode          = body[1];
        params.op_class          = body[3];
        params.channel           = body[4];
        std::memcpy(&params.start_time, body + 5, sizeof(params.start_time));
        std::memcpy(&params.duration, body + 13, sizeof(params.duration));
        params.phy_type = body[15];
        params.rcpi     = body[16];
        params.rsni     = body[17];
        std::memcpy(&params.bssid, body + 18, sizeof(params.bssid));
        params.ant_id = body[24];
        std::memcpy(&params.parent_tsf, body + 25, sizeof(params.parent_tsf));
        params.struct_swap();
        reports.push_back({beacon_length, params});
    }
    return reports;
}

} // namespace son
