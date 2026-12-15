/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <chrono>
#include <cstdio>
#include <unordered_set>

#include <bcl/son/son_wireless_utils.h>

int main()
{
    using namespace beerocks;
    using son::wireless_utils;

    // Channel 5 can mean either 2.4 or 6 GHz. Check both the primary
    // frequency and the operating class (which uses the 80 MHz center).
    for (const auto &channel : {WifiChannel(5, FREQ_24G, BANDWIDTH_20),
                                WifiChannel(44, FREQ_5G, BANDWIDTH_80),
                                WifiChannel(5, FREQ_6G, BANDWIDTH_20),
                                WifiChannel(5, FREQ_6G, BANDWIDTH_80)}) {
        auto frequency =
            wireless_utils::channel_to_freq(channel.get_channel(), channel.get_freq_type());
        auto op_class = wireless_utils::get_operating_class_by_channel(channel);
        std::printf("%d %d\n", frequency, op_class);
    }
}
