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

// A zero timestamp cannot establish freshness. Compare TSFs within one association only.
inline uint64_t beacon_tsf(wfa_map::cMeasurementReportElement &report)
{
    using Report = wfa_map::cMeasurementReportElement;
    if (report.element_id() != Report::ID_MEASUREMENT_REPORT ||
        report.length() != Report::get_initial_size() - 2 ||
        report.measurement_type() != Report::TYPE_BEACON || report.measurement_req_mode() ||
        report.rcpi() > beerocks::RCPI_MAX ||
        wireless_utils::which_freq_op_cls(report.op_class()) == beerocks::FREQ_UNKNOWN ||
        !wireless_utils::is_channel_in_operating_class(report.op_class(), report.channel())) {
        return 0;
    }
    // TLVF swaps network-order fields but the embedded 802.11 element is little-endian.
    return le64toh(htonll(report.start_time()));
}

} // namespace son

#endif
