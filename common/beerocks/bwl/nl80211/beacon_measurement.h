/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 */

#pragma once

#include <bcl/beerocks_string_utils.h>
#include <bwl/mon_wlan_hal_types.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <endian.h>

namespace bwl {
namespace nl80211 {

// REQ_BEACON replies with a decimal dialog token.
inline uint8_t beacon_token(const std::string &text)
{
    const auto length = text.find_first_not_of("0123456789");
    const auto digits = std::min(length, text.size());
    if (!digits || digits > 3 || text.find_first_not_of("\r\n", digits) != std::string::npos) {
        return 0;
    }
    const auto value = std::strtoul(text.c_str(), nullptr, 10);
    return value <= UINT8_MAX ? value : 0;
}

// hostapd strips the three-byte Measurement Report header. The fixed part
// of the reported beacon is 26 bytes, followed by optional subelements.
inline bool decode_beacon(const std::string &token, const std::string &mode,
                          const std::string &hex, SBeaconResponse11k &out)
{
    const auto dialog = beacon_token(token);
    if (!dialog || mode != "00" || hex.size() < 52 || hex.size() > 504 || hex.size() % 2 ||
        !std::all_of(hex.begin(), hex.end(), [](unsigned char c) { return std::isxdigit(c); })) {
        return false;
    }
    const auto bytes = beerocks::string_utils::hex_to_bytes<std::vector<uint8_t>>(hex);
    for (size_t i = 26; i < bytes.size();) {
        if (bytes.size() - i < 2 || bytes[i + 1] > bytes.size() - i - 2) {
            return false;
        }
        i += 2 + bytes[i + 1];
    }
    if (!bytes[0] || !bytes[1] || bytes[13] > 220 || (bytes[15] & 1) ||
        std::all_of(bytes.begin() + 15, bytes.begin() + 21, [](uint8_t b) { return !b; })) {
        return false;
    }

    out.dialog_token      = dialog;
    out.measurement_token = 1; // hostapd_send_beacon_req uses one measurement per request.
    out.rep_mode          = 0;
    out.op_class          = bytes[0];
    out.channel           = bytes[1];
    uint64_t start;
    uint16_t duration;
    uint32_t parent;
    std::memcpy(&start, bytes.data() + 2, sizeof(start));
    std::memcpy(&duration, bytes.data() + 10, sizeof(duration));
    std::memcpy(&parent, bytes.data() + 22, sizeof(parent));
    // TLVF serializes multi-byte fields in network order. Preserve the
    // embedded 802.11 element byte for byte, as in the raw-frame path.
    out.start_time = be64toh(start);
    out.duration   = be16toh(duration);
    out.phy_type   = bytes[12];
    out.rcpi       = bytes[13];
    out.rsni       = bytes[14];
    std::memcpy(out.bssid.oct, bytes.data() + 15, sizeof(out.bssid.oct));
    out.ant_id     = bytes[21];
    out.parent_tsf = be32toh(parent);
    return true;
}

} // namespace nl80211
} // namespace bwl
