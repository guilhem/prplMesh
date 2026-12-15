// SPDX-License-Identifier: BSD-2-Clause-Patent
// SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)

#include "../ap_metrics_queries.h"
#include <gtest/gtest.h>

namespace {

using Queries = beerocks::ApMetricsQueries<int, int>;
using namespace std::chrono_literals;
constexpr Queries::Clock::time_point start{};
constexpr sMacAddr source{{2, 0, 0, 0, 0, 1}};
constexpr sMacAddr target{{2, 0, 0, 0, 0, 2}};

TEST(ApMetricsQueries, interleaved_monitors_and_periodic_collection_keep_their_own_samples)
{
    Queries queries;
    auto &first = queries.start(41, start);
    first.requested.insert(source);
    auto &second = queries.start(42, start);
    second.requested.insert(target);
    first.pending = second.pending = 2;

    // Target radio replies to both MIDs before the source answers either.
    first.bsses.push_back(11);
    EXPECT_FALSE(first.finish_radio(101));
    second.bsses.push_back(22);
    EXPECT_FALSE(second.finish_radio(102));
    auto &periodic   = queries.start(UINT16_MAX, start + 1s);
    periodic.pending = 1;
    EXPECT_TRUE(periodic.finish_radio(103));
    queries.erase(UINT16_MAX);

    ASSERT_TRUE(queries.find(41, start + 2s));
    first.bsses.push_back(33);
    EXPECT_TRUE(first.finish_radio(104));
    EXPECT_EQ((std::vector<int>{11, 33}), first.bsses);
    EXPECT_EQ((std::vector<int>{101, 104}), first.radios);
    queries.erase(41);

    auto remaining = queries.find(42, start + 3s);
    ASSERT_TRUE(remaining);
    EXPECT_EQ(1U, remaining->requested.count(target));
    EXPECT_FALSE(remaining->requested.count(source));
    remaining->bsses.push_back(44);
    EXPECT_TRUE(remaining->finish_radio(105));
    EXPECT_EQ((std::vector<int>{22, 44}), remaining->bsses);
    EXPECT_EQ((std::vector<int>{102, 105}), remaining->radios);
}

TEST(ApMetricsQueries, reset_reuse_and_expiry_discard_partial_measurements)
{
    Queries queries;
    queries.start(7, start).bsses.push_back(11);
    EXPECT_TRUE(queries.start(7, start + 1s).bsses.empty());
    EXPECT_FALSE(queries.find(7, start + 16s));
    queries.start(8, start + 10s);
    queries.expire(start + 16s);
    EXPECT_FALSE(queries.find(7, start + 1s));
    EXPECT_TRUE(queries.find(8, start + 16s));
    queries.clear();
    EXPECT_FALSE(queries.find(8, start + 16s));
}

} // namespace
