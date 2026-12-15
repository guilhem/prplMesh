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

#include <vector>

namespace son {

struct sBeaconReport {
    uint8_t length;
    beerocks_message::sBeaconResponse11k params;
};

// Decode one Radio Measurement Report action body. A malformed frame contributes no reports.
std::vector<sBeaconReport> parse_beacon_reports(const std::vector<uint8_t> &frame,
                                                const sMacAddr &sta_mac);

} // namespace son

#endif
