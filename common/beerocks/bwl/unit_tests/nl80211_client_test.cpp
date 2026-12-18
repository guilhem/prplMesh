/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "../nl80211/steering.h"
#include "bwl/nl80211_client.h"

#include <gtest/gtest.h>

namespace {

/**
 * Time on value used in test cases
 */
constexpr uint64_t test_time_on_ms = 100;

/**
 * 100% channel utilization value
 */
constexpr uint8_t channel_utilization_100_percent = UINT8_MAX;

/**
 * 50% channel utilization value
 */
constexpr uint8_t channel_utilization_50_percent = UINT8_MAX / 2;

/**
 * 0% channel utilization value
 */
constexpr uint8_t channel_utilization_0_percent = 0;

TEST(nl80211_client_test, get_channel_utilization_should_succeed_with_100_percent)
{
    bwl::nl80211_client::sChannelSurveyInfo channel_survey_info;
    channel_survey_info.in_use       = true;
    channel_survey_info.time_on_ms   = test_time_on_ms;
    channel_survey_info.time_busy_ms = test_time_on_ms;

    bwl::nl80211_client::SurveyInfo survey_info{{channel_survey_info}};

    uint8_t channel_utilization;
    ASSERT_TRUE(survey_info.get_channel_utilization(channel_utilization));
    ASSERT_EQ(channel_utilization_100_percent, channel_utilization);
}

TEST(nl80211_client_test, get_channel_utilization_should_succeed_with_50_percent)
{
    bwl::nl80211_client::sChannelSurveyInfo channel_survey_info;
    channel_survey_info.in_use       = true;
    channel_survey_info.time_on_ms   = test_time_on_ms;
    channel_survey_info.time_busy_ms = test_time_on_ms / 2;

    bwl::nl80211_client::SurveyInfo survey_info{{channel_survey_info}};

    uint8_t channel_utilization;
    ASSERT_TRUE(survey_info.get_channel_utilization(channel_utilization));
    ASSERT_EQ(channel_utilization_50_percent, channel_utilization);
}

TEST(nl80211_client_test, get_channel_utilization_should_succeed_with_0_percent)
{
    bwl::nl80211_client::sChannelSurveyInfo channel_survey_info;
    channel_survey_info.in_use       = true;
    channel_survey_info.time_on_ms   = test_time_on_ms;
    channel_survey_info.time_busy_ms = 0;

    bwl::nl80211_client::SurveyInfo survey_info{{channel_survey_info}};

    uint8_t channel_utilization;
    ASSERT_TRUE(survey_info.get_channel_utilization(channel_utilization));
    ASSERT_EQ(channel_utilization_0_percent, channel_utilization);
}

TEST(nl80211_client_test, get_channel_utilization_should_fail_if_no_channel_in_use)
{
    bwl::nl80211_client::sChannelSurveyInfo channel_survey_info;
    channel_survey_info.in_use       = false;
    channel_survey_info.time_on_ms   = test_time_on_ms;
    channel_survey_info.time_busy_ms = 0;

    bwl::nl80211_client::SurveyInfo survey_info{{channel_survey_info}};

    uint8_t channel_utilization;
    ASSERT_FALSE(survey_info.get_channel_utilization(channel_utilization));
}

TEST(nl80211_client_test, get_channel_utilization_should_fail_if_time_on_is_zero)
{
    bwl::nl80211_client::sChannelSurveyInfo channel_survey_info;
    channel_survey_info.in_use       = true;
    channel_survey_info.time_on_ms   = 0;
    channel_survey_info.time_busy_ms = 0;

    bwl::nl80211_client::SurveyInfo survey_info{{channel_survey_info}};

    uint8_t channel_utilization;
    ASSERT_FALSE(survey_info.get_channel_utilization(channel_utilization));
}

TEST(nl80211_client_test, get_channel_utilization_should_fail_if_time_busy_is_greater_than_time_on)
{
    bwl::nl80211_client::sChannelSurveyInfo channel_survey_info;
    channel_survey_info.in_use       = true;
    channel_survey_info.time_on_ms   = test_time_on_ms;
    channel_survey_info.time_busy_ms = test_time_on_ms + 1;

    bwl::nl80211_client::SurveyInfo survey_info{{channel_survey_info}};

    uint8_t channel_utilization;
    ASSERT_FALSE(survey_info.get_channel_utilization(channel_utilization));
}

TEST(nl80211_client_test, interval_utilization_discards_missing_reset_and_cross_channel_samples)
{
    bwl::nl80211_client::sChannelSurveyInfo previous;
    bwl::nl80211_client::SurveyInfo survey;
    auto sample = [&](uint32_t frequency, uint64_t on, uint64_t busy) {
        survey.data.resize(2);
        auto &current         = survey.data.back();
        current.in_use        = true;
        current.frequency_mhz = frequency;
        current.time_on_ms    = on;
        current.time_busy_ms  = busy;
        return survey.sample_utilization(previous);
    };

    EXPECT_EQ(0, sample(5220, 1000, 50));
    EXPECT_EQ(204, sample(5220, 1100, 130));
    EXPECT_EQ(0, sample(5975, 1200, 140));
    EXPECT_EQ(25, sample(5975, 1300, 150));
    EXPECT_EQ(0, sample(5975, 100, 25));
    EXPECT_EQ(0, sample(5975, 100, 26));
    EXPECT_EQ(0, sample(5975, 110, 40));
    survey.data.clear();
    EXPECT_EQ(0, survey.sample_utilization(previous));
    EXPECT_EQ(0, sample(5975, 200, 80));
    EXPECT_EQ(0, sample(5975, 210, 220));
    EXPECT_EQ(0, sample(5975, 220, 100));
    EXPECT_EQ(1, sample(5975, 1318, 104));
    EXPECT_EQ(0, sample(5975, 2318, 104));
    EXPECT_EQ(1, sample(5975, 3318, 105));

    // An omitted busy counter must not create a zero baseline for the next interval.
    survey.data.back()               = {};
    survey.data.back().in_use        = true;
    survey.data.back().frequency_mhz = 5975;
    survey.data.back().time_on_ms    = 4318;
    EXPECT_EQ(0, survey.sample_utilization(previous));
    EXPECT_EQ(0, sample(5975, 5318, 105));
    EXPECT_EQ(0, sample(5975, 6318, 0));
    EXPECT_EQ(1, sample(5975, 7318, 1));
}

TEST(nl80211_client_test, voluntary_btm_requires_live_sae_and_extended_capability_bit_19)
{
    using bwl::nl80211::supports_voluntary_btm;
    const auto flags = "[AUTH][ASSOC][AUTHORIZED]";
    EXPECT_TRUE(supports_voluntary_btm(flags, "00-0f-ac-8", "00000800"));
    EXPECT_TRUE(supports_voluntary_btm(flags, "00-0f-ac-9", "0000AF"));
    EXPECT_FALSE(supports_voluntary_btm(flags, "00-0f-ac-2", "000008"));
    EXPECT_FALSE(supports_voluntary_btm("[ASSOC]", "00-0f-ac-8", "000008"));
    EXPECT_FALSE(supports_voluntary_btm(flags, "00-0f-ac-8", "0800F7"));
    EXPECT_FALSE(supports_voluntary_btm(flags, "00-0f-ac-8", "0000xz"));
    EXPECT_FALSE(supports_voluntary_btm(flags, "00-0f-ac-8", ""));
}
} // namespace
