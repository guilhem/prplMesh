/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#pragma once

#include <algorithm>
#include <cctype>
#include <string>

namespace bwl {
namespace nl80211 {

// hostapd STA returns the extended capabilities as hex without the IE header.
// BSS Transition Management is bit 19. Require an authenticated SAE session
// on the source AP, even if its SSID also allows WPA2 clients.
inline bool supports_voluntary_btm(const std::string &flags, const std::string &akm,
                                   const std::string &ext)
{
    if (flags.find("[AUTHORIZED]") == std::string::npos ||
        (akm != "00-0f-ac-8" && akm != "00-0f-ac-9") || ext.size() < 6 || ext.size() % 2 ||
        !std::all_of(ext.begin(), ext.end(), [](unsigned char ch) { return std::isxdigit(ch); })) {
        return false;
    }
    return ext[5] >= '8';
}

} // namespace nl80211
} // namespace bwl
