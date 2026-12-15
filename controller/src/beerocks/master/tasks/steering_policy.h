// SPDX-License-Identifier: BSD-2-Clause-Patent
// SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)

#pragma once

#include <algorithm>
#include <bcl/beerocks_defines.h>
#include <cstdlib>

namespace son {

struct SteeringPolicy {
    struct Components {
        int capacity, airtime, signal, band, backhaul, history;
        int dot(const Components &rhs) const
        {
            return capacity * rhs.capacity + airtime * rhs.airtime + signal * rhs.signal +
                   band * rhs.band + backhaul * rhs.backhaul + history * rhs.history;
        }
    };

    Components weights{30, 25, 15, 15, 10, 5};
    int preference_2g = 20;
    int preference_5g = 60;
    int preference_6g = 100;
    int min_gain      = 5;

    int total() const { return weights.dot({1, 1, 1, 1, 1, 1}); }

    bool load()
    {
        // Missing options use the compiled defaults. Never accept partial numbers.
        auto read = [](const char *key, int &dest) {
            auto value = std::getenv(key);
            if (!value) {
                return true;
            }
            if (!*value) {
                return false;
            }
            int n = 0;
            for (; *value; ++value) {
                if (*value < '0' || *value > '9') {
                    return false;
                }
                n = n * 10 + (*value - '0');
                if (n > 100) {
                    return false;
                }
            }
            dest = n;
            return true;
        };
        return read("PRPLMESH_STEERING_weight_capacity", weights.capacity) &&
               read("PRPLMESH_STEERING_weight_airtime", weights.airtime) &&
               read("PRPLMESH_STEERING_weight_signal", weights.signal) &&
               read("PRPLMESH_STEERING_weight_band", weights.band) &&
               read("PRPLMESH_STEERING_weight_backhaul", weights.backhaul) &&
               read("PRPLMESH_STEERING_weight_history", weights.history) &&
               read("PRPLMESH_STEERING_preference_2g", preference_2g) &&
               read("PRPLMESH_STEERING_preference_5g", preference_5g) &&
               read("PRPLMESH_STEERING_preference_6g", preference_6g) &&
               read("PRPLMESH_STEERING_min_gain", min_gain) && min_gain && total();
    }

    Components components(beerocks::eFreqType band, beerocks::eWiFiBandwidth width, uint8_t load,
                          uint8_t rcpi, int backhaul, bool failed) const
    {
        using namespace beerocks;
        const int preference = band == FREQ_24G  ? preference_2g
                               : band == FREQ_5G ? preference_5g
                                                 : preference_6g;
        // Width is a capacity proxy, capped at 160 MHz. RCPI maps -85..-45 dBm to 0..100.
        int capacity = width == BANDWIDTH_20   ? 25
                       : width == BANDWIDTH_40 ? 50
                       : width == BANDWIDTH_80 ? 75
                                               : 100;
        return {capacity,
                (255 - load) * 100 / 255,
                std::max(0, std::min(100, (int(rcpi) - 50) * 100 / 80)),
                preference,
                backhaul,
                failed ? 0 : 100};
    }

    int score(const Components &values) const
    {
        return total() ? (weights.dot(values) + total() / 2) / total() : 0;
    }
};

} // namespace son
