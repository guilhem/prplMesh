/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "../beacon_report.h"

#include <gtest/gtest.h>
#include <tlvf/wfa_map/tlvBeaconMetricsResponse.h>

#include <cstring>

namespace {

const sMacAddr sta{{2, 0, 0, 0, 0, 1}};
const std::vector<uint8_t> frame{
    5,    1,    42,                      // Action header
    39,   29,   7,    0,    5,           // Measurement Report IE, token, mode and type
    131,  37,                            // Operating class and channel
    1,    2,    3,    4,    5,  6, 7, 8, // Start time
    0x12, 0x34, 9,    111,  63,          // Duration, frame info, RCPI and RSNI
    2,    0,    0,    0,    0,  2, 3,    // BSSID and antenna
    0xab, 0xcd, 0xef, 0x01,              // Parent TSF
};

TEST(BeaconReportTest, PreservesFixedFieldsAndByteOrder)
{
    const auto reports = son::parse_beacon_reports(frame, sta);
    ASSERT_EQ(1U, reports.size());
    EXPECT_EQ(wfa_map::cMeasurementReportElement::get_initial_size() - 2, reports[0].length);
    const auto &params = reports[0].params;
    const sMacAddr bssid{{2, 0, 0, 0, 0, 2}};
    EXPECT_EQ(0, std::memcmp(&sta, &params.sta_mac, sizeof(sta)));
    EXPECT_EQ(0, std::memcmp(&bssid, &params.bssid, sizeof(bssid)));
    EXPECT_EQ(7, params.measurement_token);
    EXPECT_EQ(0, params.rep_mode);
    EXPECT_EQ(131, params.op_class);
    EXPECT_EQ(37, params.channel);
    EXPECT_EQ(0x0102030405060708ULL, uint64_t(params.start_time));
    EXPECT_EQ(0x1234, uint16_t(params.duration));
    EXPECT_EQ(9, params.phy_type);
    EXPECT_EQ(111, params.rcpi);
    EXPECT_EQ(63, params.rsni);
    EXPECT_EQ(3, params.ant_id);
    EXPECT_EQ(0xabcdef01U, uint32_t(params.parent_tsf));
}

TEST(BeaconReportTest, ReadsOddOffsetsInConsecutiveReports)
{
    auto data = frame;
    data.insert(data.end(), frame.begin() + 3, frame.end());
    const auto reports = son::parse_beacon_reports(data, sta);
    ASSERT_EQ(2U, reports.size());
    EXPECT_EQ(0x0102030405060708ULL, uint64_t(reports[1].params.start_time));
    EXPECT_EQ(0x1234, uint16_t(reports[1].params.duration));
    EXPECT_EQ(0xabcdef01U, uint32_t(reports[1].params.parent_tsf));
}

TEST(BeaconReportTest, SkipsSubelementsAndKeepsReportOrder)
{
    auto data = frame;
    data[4] += 3;
    data.insert(data.end(), {164, 1, 0}); // Last Beacon Report Indication
    const auto second = data.size();
    data.insert(data.end(), frame.begin() + 3, frame.end());
    data[second + 2]  = 8;
    data[second + 3]  = 1;
    data[second + 18] = 255;

    const auto reports = son::parse_beacon_reports(data, sta);
    ASSERT_EQ(2U, reports.size());
    EXPECT_EQ(29, reports[0].length);
    EXPECT_EQ(7, reports[0].params.measurement_token);
    EXPECT_EQ(8, reports[1].params.measurement_token);
    EXPECT_EQ(1, reports[1].params.rep_mode);
    EXPECT_EQ(255, reports[1].params.rcpi);
    EXPECT_EQ(0xabcdef01U, uint32_t(reports[1].params.parent_tsf));
}

TEST(BeaconReportTest, StatusOnlyReportsDoNotCreateOrDiscardMeasurements)
{
    std::vector<uint8_t> data{5, 1, 42, 39, 3, 1, 0, 5, 39, 3, 2, 2, 5};
    EXPECT_TRUE(son::parse_beacon_reports(data, sta).empty());
    data.insert(data.end(), frame.begin() + 3, frame.end());
    data.insert(data.end(), {39, 3, 3, 4, 5});
    const auto reports = son::parse_beacon_reports(data, sta);
    ASSERT_EQ(1U, reports.size());
    EXPECT_EQ(7, reports[0].params.measurement_token);
}

TEST(BeaconReportTest, RejectsTruncatedHeadersAndFields)
{
    for (size_t size = 0; size < frame.size(); ++size) {
        const std::vector<uint8_t> prefix(frame.begin(), frame.begin() + size);
        EXPECT_TRUE(son::parse_beacon_reports(prefix, sta).empty()) << size;
    }
}

TEST(BeaconReportTest, RejectsIncompleteTrailingReportIncludingOptionalBytes)
{
    auto data = frame;
    data.push_back(39);
    EXPECT_TRUE(son::parse_beacon_reports(data, sta).empty());
    data.insert(data.end(), frame.begin() + 4, frame.end());
    data[frame.size() + 1] += 3;
    data.insert(data.end(), {164, 1});
    EXPECT_TRUE(son::parse_beacon_reports(data, sta).empty());
}

TEST(BeaconReportTest, RejectsUnexpectedElementsAndShortBodies)
{
    auto data = frame;
    data[3]   = 38;
    EXPECT_TRUE(son::parse_beacon_reports(data, sta).empty());
    data    = frame;
    data[7] = 3;
    EXPECT_TRUE(son::parse_beacon_reports(data, sta).empty());
    data    = frame;
    data[4] = 28;
    data.pop_back();
    EXPECT_TRUE(son::parse_beacon_reports(data, sta).empty());
}

} // namespace
