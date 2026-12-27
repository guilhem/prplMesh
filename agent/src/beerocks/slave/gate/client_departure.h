/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#pragma once

#include "../../client_association.h"
#include "../agent_db.h"
#include <tlvf/CmduMessageRx.h>
#include <tlvf/ieee_1905_1/tlvAlMacAddress.h>
#include <tlvf/wfa_map/tlvClientAssociationEvent.h>

namespace beerocks {
namespace gate {

// Every agent receives the multicast Topology Notification. Return the event only
// when another agent reports that a client joined one of its BSSes.
inline std::shared_ptr<wfa_map::tlvClientAssociationEvent>
client_joined_elsewhere(ieee1905_1::CmduMessageRx &rx, const sMacAddr &src, const sMacAddr &local)
{
    using Event = wfa_map::tlvClientAssociationEvent;
    auto al     = rx.getClass<ieee1905_1::tlvAlMacAddress>();
    auto event  = rx.getClass<Event>();
    if (!al || al->mac() != src || src == local || !event ||
        event->association_event() != Event::CLIENT_HAS_JOINED_THE_BSS ||
        !association::valid_addresses(event->client_mac(), event->bssid())) {
        return nullptr;
    }
    return event;
}

// VAP that still lists the client, or IFACE_ID_INVALID.
inline int8_t departed_vap(const AgentDB::sRadio &radio, const sMacAddr &client,
                           const sMacAddr &joined_bssid)
{
    auto sta = radio.associated_clients.find(client);
    if (sta == radio.associated_clients.end() || sta->second.bssid == joined_bssid) {
        return IFACE_ID_INVALID;
    }
    const auto &bssids = radio.front.bssids;
    for (size_t i = 0; i < bssids.size(); ++i) {
        if (bssids[i].mac == sta->second.bssid) {
            return IFACE_VAP_ID_MIN + i;
        }
    }
    return IFACE_ID_INVALID;
}

} // namespace gate
} // namespace beerocks
