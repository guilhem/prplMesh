/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef VOLUNTARY_STEERING_CONFIG_H
#define VOLUNTARY_STEERING_CONFIG_H

#include <bcl/network/network_utils.h>
#include <cstdlib>
#include <tlvf/tlvftypes.h>

namespace son {

// One explicitly enrolled client and pair of BSSes per trial. Both endpoints
// must independently opt in before a Steering Opportunity can lead to a BTM.
struct VoluntarySteeringConfig {
    sMacAddr sta{};
    sMacAddr source{};
    sMacAddr target{};
    bool suggest = false;

    bool enrolled(const sMacAddr &mac) const
    {
        return sta != beerocks::net::network_utils::ZERO_MAC && mac == sta;
    }
    bool owns(const sMacAddr &mac) const { return suggest && enrolled(mac); }

    static VoluntarySteeringConfig parse(const char *mode, const char *client, const char *from,
                                         const char *to)
    {
        if (!mode || (std::string(mode) != "observe" && std::string(mode) != "suggest")) {
            return {};
        }
        auto unicast = [](const char *value, sMacAddr &mac) {
            return value && beerocks::net::network_utils::is_valid_mac(value) &&
                   tlvf::mac_from_string(mac.oct, value) &&
                   mac != beerocks::net::network_utils::ZERO_MAC && !(mac.oct[0] & 1);
        };
        VoluntarySteeringConfig result;
        if (!unicast(client, result.sta) || !unicast(from, result.source) ||
            !unicast(to, result.target) || result.source == result.target ||
            result.sta == result.source || result.sta == result.target) {
            return {};
        }
        result.suggest = std::string(mode) == "suggest";
        return result;
    }

    static VoluntarySteeringConfig from_environment()
    {
        return parse(std::getenv("PRPLMESH_6GHZ_MODE"), std::getenv("PRPLMESH_6GHZ_STA"),
                     std::getenv("PRPLMESH_6GHZ_SOURCE"), std::getenv("PRPLMESH_6GHZ_TARGET"));
    }
};

} // namespace son
#endif
