/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#pragma once

#include <beerocks/tlvf/beerocks_message_apmanager.h>
#include <bwl/base_wlan_hal_types.h>
#include <tlvf/tlvftypes.h>
#include <vector>

namespace beerocks {
namespace association {

using Notification = beerocks_message::cACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION;

inline bool valid_addresses(const sMacAddr &sta, const sMacAddr &bssid)
{
    return sta != sMacAddr{} && !(sta.oct[0] & 1) && bssid != sMacAddr{} && !(bssid.oct[0] & 1) &&
           sta != bssid;
}

// Both the hostapd station sweep and AP-STA-CONNECTED identify the VAP even
// when hostapd has no association request to supply a BSSID.
inline bool set_identity(Notification &out, const bwl::sClientAssociationParams &params,
                         const std::string &vap_mac)
{
    auto bssid = params.bssid;
    if (!params.is_mlo) {
        const auto vap_bssid = tlvf::mac_from_string(vap_mac);
        if (bssid == sMacAddr{}) {
            bssid = vap_bssid;
        }
        if (bssid != vap_bssid || !valid_addresses(params.mac, bssid)) {
            return false;
        }
    }

    out.mac()    = params.mac;
    out.vap_id() = params.vap_id;
    out.bssid()  = bssid;
    out.is_mlo() = params.is_mlo;
    return true;
}

// TLVF's association_frame() accesses element zero, which does not exist
// for clients imported without a (re)association request.
inline bool read_frame(Notification &in, std::vector<uint8_t> &frame)
{
    const auto length = in.association_frame_length();
    if (!length) {
        frame.clear();
        return true;
    }
    if (length > message::ASSOCIATION_MAX_LENGTH) {
        return false;
    }
    const auto *data = in.association_frame();
    if (!data) {
        return false;
    }
    frame.assign(data, data + length);
    return true;
}

} // namespace association
} // namespace beerocks
