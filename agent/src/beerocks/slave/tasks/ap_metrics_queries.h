// SPDX-License-Identifier: BSD-2-Clause-Patent
// SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)

#pragma once

#include <chrono>
#include <tlvf/common/sMacAddr.h>
#include <tlvf/tlvftypes.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace beerocks {

// Monitors answer independently. Keep the requested subset, outstanding BSSIDs
// and both kinds of measurements together until this particular MID completes.
template <typename BssMetrics, typename RadioMetrics> class ApMetricsQueries {
public:
    using Clock = std::chrono::steady_clock;
    struct Query {
        std::unordered_set<sMacAddr> requested;
        std::unordered_set<sMacAddr> outstanding;
        std::vector<BssMetrics> bsses;
        std::vector<RadioMetrics> radios;
        size_t pending = 0;
        Clock::time_point expires;

        bool finish_radio(const RadioMetrics &metrics)
        {
            if (!pending) {
                return false;
            }
            radios.push_back(metrics);
            return --pending == 0;
        }
    };

    Query &start(uint16_t mid, Clock::time_point now)
    {
        auto &query   = m_queries[mid];
        query         = {};
        query.expires = now + std::chrono::seconds(15);
        return query;
    }

    Query *find(uint16_t mid, Clock::time_point now)
    {
        auto it = m_queries.find(mid);
        return it != m_queries.end() && now < it->second.expires ? &it->second : nullptr;
    }

    void expire(Clock::time_point now)
    {
        for (auto it = m_queries.begin(); it != m_queries.end();) {
            if (now >= it->second.expires) {
                it = m_queries.erase(it);
            } else {
                ++it;
            }
        }
    }

    void erase(uint16_t mid) { m_queries.erase(mid); }
    void clear() { m_queries.clear(); }

private:
    std::unordered_map<uint16_t, Query> m_queries;
};

} // namespace beerocks
