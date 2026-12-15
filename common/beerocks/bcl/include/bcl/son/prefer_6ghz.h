/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef BCL_SON_PREFER_6GHZ_H
#define BCL_SON_PREFER_6GHZ_H

#include <bcl/network/network_utils.h>
#include <cstdlib>
#include <cstring>

namespace son {

constexpr uint8_t min_6ghz_rcpi = 90; // -65 dBm

inline bool valid_steering_addresses(const sMacAddr &sta, const sMacAddr &source,
                                     const sMacAddr &target)
{
    auto unicast = [](const sMacAddr &mac) {
        return mac != beerocks::net::network_utils::ZERO_MAC && !(mac.oct[0] & 1);
    };
    return unicast(sta) && unicast(source) && unicast(target) && sta != source && sta != target &&
           source != target;
}

// Each controller and source agent opts in independently at startup.
inline bool prefer_6ghz_enabled()
{
    const auto value = std::getenv("PRPLMESH_PREFER_6GHZ");
    return value && std::strcmp(value, "1") == 0;
}

} // namespace son

#endif
