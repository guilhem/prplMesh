/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#pragma once

#include <tlvf/tlvftypes.h>
#include <chrono>

namespace beerocks {
namespace gate {

// A BTM response can arrive after reassociation. Keep the requested source
// with the per-station cooldown instead of looking up the current association.
struct SteeringOffer {
    using Clock = std::chrono::steady_clock;
    Clock::time_point sent;
    sMacAddr source;
    sMacAddr controller;

    bool accepts(const sMacAddr &peer, const sMacAddr &bssid, Clock::time_point now) const
    {
        return controller == peer && peer != sMacAddr{} &&
               (bssid == sMacAddr{} || bssid == source) &&
               now >= sent && now - sent < std::chrono::seconds(30);
    }

    bool expired(Clock::time_point now) const { return now - sent >= std::chrono::minutes(5); }
};

} // namespace gate
} // namespace beerocks
