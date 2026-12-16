/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once

#include <cstdint>
#include <cstring>
#include <string>

namespace bwl {
namespace nl80211 {

// Only observations, 802.11k measurements and voluntary transition suggestions
// may cross this socket. ATTACH/DETACH use the separate event socket.
inline bool allowed_control_request(const std::string &cmd)
{
    if (cmd.find_first_of("\r\n\0", 0, 3) != std::string::npos) {
        return false;
    }
    if (cmd == "STATUS" || cmd == "PING" || cmd == "GET_CONFIG" || cmd == "STA-FIRST" ||
        cmd.compare(0, 4, "STA ") == 0 || cmd.compare(0, 9, "STA-NEXT ") == 0 ||
        cmd.compare(0, 11, "REQ_BEACON ") == 0) {
        return true;
    }
    return cmd.compare(0, 11, "BSS_TM_REQ ") == 0 &&
           cmd.find("disassoc") == std::string::npos && cmd.find("bss_term") == std::string::npos &&
           cmd.find("abridged") == std::string::npos && cmd.find("url=") == std::string::npos;
}

// GET_CONFIG can include passwords. Examine its fields in place, retaining
// only the Multi-AP role and the SAE/CCMP capability for the matching BSS.
struct bss_profile {
    uint8_t multi_ap = 0;
    uint8_t sae_mode = 0;
};

inline bss_profile read_bss_profile(char *reply, const std::string &bssid, const std::string &ssid)
{
    bss_profile profile;
    bool same_bssid = false, same_ssid = false, rsn = false, group = false, pairwise = false;
    bool sae = false, psk = false, unsupported = false;
    char *lines = nullptr;
    for (char *line = strtok_r(reply, "\n", &lines); line; line = strtok_r(nullptr, "\n", &lines)) {
        auto sep = std::strchr(line, '=');
        if (!sep) {
            continue;
        }
        *sep++ = '\0';
        if (!std::strcmp(line, "bssid")) {
            same_bssid = bssid == sep;
        } else if (!std::strcmp(line, "ssid")) {
            same_ssid = ssid == sep;
        } else if (!std::strcmp(line, "multi_ap") && *sep >= '0' && *sep <= '3' && !sep[1]) {
            profile.multi_ap = *sep - '0';
        } else if (!std::strcmp(line, "wpa")) {
            rsn = !std::strcmp(sep, "2");
        } else if (!std::strcmp(line, "group_cipher")) {
            group = !std::strcmp(sep, "CCMP");
        } else if (!std::strcmp(line, "rsn_pairwise_cipher")) {
            pairwise = !std::strcmp(sep, "CCMP") || !std::strcmp(sep, "CCMP ");
        } else if (!std::strcmp(line, "key_mgmt")) {
            char *tokens = nullptr;
            for (char *akm = strtok_r(sep, " ", &tokens); akm; akm = strtok_r(nullptr, " ", &tokens)) {
                if (!std::strcmp(akm, "SAE") || !std::strcmp(akm, "FT-SAE")) {
                    sae = true;
                } else if (!std::strcmp(akm, "WPA-PSK") || !std::strcmp(akm, "FT-PSK") ||
                           !std::strcmp(akm, "WPA-PSK-SHA256")) {
                    psk = true;
                } else if (std::strcmp(akm, "SAE-EXT-KEY") && std::strcmp(akm, "FT-SAE-EXT-KEY")) {
                    unsupported = true;
                }
            }
        }
    }
    if (same_bssid && same_ssid && rsn && group && pairwise && sae && !unsupported) {
        profile.sae_mode = psk ? 2 : 1;
    }
    return profile;
}

} // namespace nl80211
} // namespace bwl
