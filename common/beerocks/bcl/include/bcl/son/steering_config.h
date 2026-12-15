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

// Each controller and source agent opts in independently at startup.
inline bool steering_enabled()
{
    const auto value = std::getenv("PRPLMESH_STEERING");
    return value && std::strcmp(value, "1") == 0;
}

} // namespace son

#endif
