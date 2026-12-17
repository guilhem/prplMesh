/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef BEACON_REPORT_H
#define BEACON_REPORT_H

#include <beerocks/tlvf/beerocks_message_common.h>

#include <tlvf/wfa_map/tlvBeaconMetricsResponse.h>

#include <vector>

namespace son {

struct sBeaconReport {
    uint8_t length;
    beerocks_message::sBeaconResponse11k params;
};

// Both hostapd control events and raw management frames carry the same
// fixed measurement element. Optional subelements are not forwarded.
template <class Params>
bool append_beacon_report(wfa_map::tlvBeaconMetricsResponse &tlv, const Params &source)
{
    auto report = tlv.create_measurement_report_list();
    if (!report) {
        return false;
    }
    report->length()               = wfa_map::cMeasurementReportElement::get_initial_size() - 2;
    report->measurement_token()    = source.measurement_token;
    report->measurement_req_mode() = source.rep_mode;
    report->op_class()             = source.op_class;
    report->channel()              = source.channel;
    report->start_time()           = source.start_time;
    report->duration()             = source.duration;
    report->phy_type()             = source.phy_type;
    report->rcpi()                 = source.rcpi;
    report->rsni()                 = source.rsni;
    tlvf::mac_from_array(source.bssid.oct, report->bssid());
    report->antenna_id() = source.ant_id;
    report->parent_tsf() = source.parent_tsf;
    return tlv.add_measurement_report_list(std::move(report));
}

// Decode one Radio Measurement Report action body. A malformed frame contributes no reports.
std::vector<sBeaconReport> parse_beacon_reports(const std::vector<uint8_t> &frame,
                                                const sMacAddr &sta_mac);

} // namespace son

#endif
