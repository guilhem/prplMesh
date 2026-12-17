/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef BCL_SON_STEERING_BEACON_H
#define BCL_SON_STEERING_BEACON_H

#include <bcl/son/son_wireless_utils.h>
#include <endian.h>
#include <tlvf/swap.h>
#include <tlvf/wfa_map/tlvBeaconMetricsResponse.h>

namespace son {

inline bool valid_beacon_response(wfa_map::tlvBeaconMetricsResponse &response)
{
    using Report     = wfa_map::cMeasurementReportElement;
    const auto count = response.measurement_report_list_length();
    // TLVF models the fixed-size reports sent by the agent, without optional subelements.
    return response.reserved() == Report::BEACON_REPORT_RESP_SUCCESS && count &&
           response.length() + sizeof(response.type()) + sizeof(response.length()) ==
               response.get_initial_size() + count * Report::get_initial_size();
}

// Compare observations within one association. Some stations send a zero
// measurement start time but still report the serving BSS's 32-bit Parent TSF.
// Use serial arithmetic for that counter and never downgrade a full timestamp.
struct BeaconTime {
    uint64_t start = 0;
    uint32_t parent = 0;

    bool newer_than(const BeaconTime &previous) const
    {
        if (start || previous.start) {
            return start > previous.start;
        }
        const uint32_t delta = parent - previous.parent;
        return parent && (!previous.parent || (delta && delta < (uint32_t(1) << 31)));
    }
};

inline BeaconTime beacon_time(wfa_map::cMeasurementReportElement &report)
{
    using Report = wfa_map::cMeasurementReportElement;
    if (report.element_id() != Report::ID_MEASUREMENT_REPORT ||
        report.length() != Report::get_initial_size() - 2 ||
        report.measurement_type() != Report::TYPE_BEACON || report.measurement_req_mode() ||
        report.rcpi() > beerocks::RCPI_MAX ||
        wireless_utils::which_freq_op_cls(report.op_class()) == beerocks::FREQ_UNKNOWN ||
        !wireless_utils::is_channel_in_operating_class(report.op_class(), report.channel())) {
        return {};
    }
    // TLVF swaps network-order fields but the embedded 802.11 element is little-endian.
    return {le64toh(htonll(report.start_time())), le32toh(htonl(report.parent_tsf()))};
}

} // namespace son

#endif
