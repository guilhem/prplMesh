/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#pragma once

#include "../../client_association.h"
#include "dpp_enrolment.h"
#include <tlvf/wfa_map/tlvAssociatedClients.h>

namespace beerocks {
namespace gate {

// A non-MLO association must match the VAP on the reporting AP manager's
// radio. An AP MLD address may differ from every physical link BSSID.
inline bool matches_client_vap(const AgentDB::sRadio &radio, association::Notification &in)
{
    if (in.is_mlo()) {
        return true;
    }
    const int index = int(in.vap_id()) - int(IFACE_VAP_ID_MIN);
    return index >= 0 && index < int(radio.front.bssids.size()) &&
           association::valid_addresses(in.mac(), in.bssid()) &&
           radio.front.bssids[index].mac == in.bssid();
}

inline bool add_associated_clients(ieee1905_1::CmduMessageTx &tx,
                                   const std::vector<AgentDB::sRadio *> &radios)
{
    std::shared_ptr<wfa_map::tlvAssociatedClients> clients;
    const auto now = std::chrono::steady_clock::now();
    for (const auto radio : radios) {
        if (!radio) {
            continue;
        }
        for (const auto &bss : radio->front.bssids) {
            if (!gate::advertised_bss(*radio, bss)) {
                continue;
            }
            // An empty list clears stale associations after the last client leaves.
            // Omit the TLV only when there is no advertised BSS to report.
            if (!clients) {
                clients = tx.addClass<wfa_map::tlvAssociatedClients>();
                if (!clients) {
                    return false;
                }
            }
            if (std::none_of(radio->associated_clients.begin(), radio->associated_clients.end(),
                             [&](const auto &sta) { return sta.second.bssid == bss.mac; })) {
                continue;
            }
            auto entry = clients->create_bss_list();
            if (!entry) {
                return false;
            }
            entry->bssid() = bss.mac;
            for (const auto &sta : radio->associated_clients) {
                if (sta.second.bssid != bss.mac) {
                    continue;
                }
                auto info = entry->create_clients_associated_list();
                if (!info) {
                    return false;
                }
                auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                                   now - sta.second.association_time).count();
                info->mac() = sta.first;
                info->time_since_last_association_sec() =
                    elapsed < 0 || elapsed > UINT16_MAX ? UINT16_MAX : elapsed;
                if (!entry->add_clients_associated_list(info)) {
                    return false;
                }
            }
            if (!clients->add_bss_list(entry)) {
                return false;
            }
        }
    }
    return true;
}

} // namespace gate
} // namespace beerocks
