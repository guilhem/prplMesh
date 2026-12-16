// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <tlvf/common/sMacAddr.h>
#include <string>

namespace beerocks {
namespace dpp_bss {

constexpr const char *request =
    R"({"name":"prplMesh","wi-fi_tech":"map","netRole":"mapAgent","akm":"506F9A02"})";

// EasyMesh 6.1 section 5.3.8. A BSSID alongside a null SSID would
// request teardown. Accept only the exact, per-radio no-configuration object.
inline std::string no_config(const sMacAddr &ruid)
{
    constexpr char hex[] = "0123456789abcdef";
    std::string json = R"({"wi-fi_tech":"inframap","discovery":{"ssid":null,"RUID":")";
    for (auto byte : ruid.oct) {
        json += hex[byte >> 4];
        json += hex[byte & 15];
    }
    return json + R"("}})";
}

} // namespace dpp_bss
} // namespace beerocks
