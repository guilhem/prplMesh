/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 */

#pragma once

#include <tlvf/tlvftypes.h>

#include <algorithm>
#include <chrono>
#include <vector>

namespace son {

// hostapd allocates dialog tokens independently on every BSS. A single
// request can produce several BEACON-RESP-RX events with the same token.
class BeaconDialogs {
public:
    using Clock = std::chrono::steady_clock;

    void remember(const sMacAddr &sta, int8_t vap, uint8_t token, uint16_t collection,
                  Clock::time_point now)
    {
        if (!token) {
            return;
        }
        expire(now);
        for (auto &entry : m_pending) {
            if (entry.vap == vap && entry.token == token) {
                entry = {sta, vap, token, collection, now};
                return;
            }
        }
        m_pending.push_back({sta, vap, token, collection, now});
    }

    bool lookup(const sMacAddr &sta, int8_t vap, uint8_t token, Clock::time_point now,
                uint16_t &collection) const
    {
        for (const auto &entry : m_pending) {
            if (entry.vap == vap && entry.token == token && entry.sta == sta &&
                !entry.expired(now)) {
                collection = entry.collection;
                return true;
            }
        }
        return false;
    }

    void expire(Clock::time_point now)
    {
        m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(),
                                      [now](const Entry &e) { return e.expired(now); }),
                        m_pending.end());
    }

private:
    struct Entry {
        sMacAddr sta;
        int8_t vap;
        uint8_t token;
        uint16_t collection;
        Clock::time_point sent;
        bool expired(Clock::time_point now) const { return now - sent >= std::chrono::seconds(5); }
    };

    std::vector<Entry> m_pending;
};

} // namespace son
