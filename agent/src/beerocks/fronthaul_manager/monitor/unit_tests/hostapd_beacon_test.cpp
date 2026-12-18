/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 */

#include "../beacon_dialogs.h"
#include "../../ap_manager/beacon_report.h"
#include <bcl/son/steering_beacon.h>
#include <beerocks/tlvf/beerocks_message.h>
#include <beerocks/tlvf/beerocks_message_monitor.h>
#include <nl80211/beacon_measurement.h>

#include <gtest/gtest.h>
#include <tlvf/CmduMessageRx.h>
#include <tlvf/CmduMessageTx.h>

namespace {

using namespace std::chrono_literals;
using bwl::nl80211::beacon_token;
using bwl::nl80211::decode_beacon;

constexpr sMacAddr sta{{2, 0, 0, 0, 0, 1}};
constexpr sMacAddr other{{2, 0, 0, 0, 0, 2}};
const std::string body = "8305000000000000000078000464ff02000000000200e3e35dd702020100";

TEST(HostapdBeacon, RejectsInvalidTokensAndReports)
{
    EXPECT_EQ(255, beacon_token("255\n"));
    for (auto invalid : {"", "0", "FAIL", "256", "-1", "3 4", "1a", "1\n2"}) {
        EXPECT_EQ(0, beacon_token(invalid));
    }
    bwl::SBeaconResponse11k out{};
    for (auto mode : {"01", "02", "04", "invalid"}) {
        EXPECT_FALSE(decode_beacon("7", mode, body, out));
    }
    for (auto length : {0, 28, 51, 53, 56, 58}) {
        EXPECT_FALSE(decode_beacon("7", "00", body.substr(0, length), out));
    }
    EXPECT_FALSE(decode_beacon("0", "00", body, out));
    EXPECT_FALSE(decode_beacon("7", "00", "ZZ" + body.substr(2), out));
    EXPECT_FALSE(decode_beacon("7", "00", std::string(body).replace(26, 2, "ff"), out));
    EXPECT_FALSE(decode_beacon("7", "00", std::string(body).replace(30, 2, "01"), out));
}

TEST(HostapdBeacon, PreservesCollectionIdAcrossTheMonitorSocket)
{
    using Request = beerocks_message::cACTION_MONITOR_CLIENT_BEACON_11K_REQUEST;
    constexpr uint16_t collection = 0x1234;
    uint8_t bytes[1024]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    ASSERT_TRUE(beerocks::message_com::create_vs_message<Request>(tx, collection));
    ASSERT_TRUE(tx.finalize());

    ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
    ASSERT_TRUE(rx.parse());
    auto header = beerocks::message_com::parse_intel_vs_message(rx);
    ASSERT_TRUE(header);
    EXPECT_EQ(beerocks_message::ACTION_MONITOR, header->action());
    EXPECT_EQ(Request::get_action_op(), header->action_op());
    EXPECT_EQ(collection, header->id());
}

TEST(HostapdBeacon, CorrelatesPerBssAndStationUntilExpiry)
{
    son::BeaconDialogs dialogs;
    const auto now = son::BeaconDialogs::Clock::time_point{};
    dialogs.remember(sta, 0, 6, 51, now);
    dialogs.remember(sta, 1, 6, 52, now);
    dialogs.remember(sta, 0, 7, 53, now);
    uint16_t id{};
    EXPECT_FALSE(dialogs.lookup(sta, 1, 7, now, id));
    EXPECT_FALSE(dialogs.lookup(other, 0, 6, now, id));
    ASSERT_TRUE(dialogs.lookup(sta, 1, 6, now, id));
    EXPECT_EQ(52, id);
    ASSERT_TRUE(dialogs.lookup(sta, 0, 6, now, id));
    EXPECT_EQ(51, id);
    dialogs.remember(other, 0, 6, 54, now + 1s);
    EXPECT_FALSE(dialogs.lookup(sta, 0, 6, now + 1s, id));
    EXPECT_FALSE(dialogs.lookup(sta, 0, 7, now + 5s, id));
    dialogs.expire(now + 5s);
    ASSERT_TRUE(dialogs.lookup(other, 0, 6, now + 5s, id));
    EXPECT_EQ(54, id);
}

TEST(HostapdBeacon, PreservesTheMeasurementInAnEasyMeshResponse)
{
    bwl::SBeaconResponse11k out{};
    ASSERT_TRUE(decode_beacon("6", "00", body, out));
    EXPECT_EQ(6, out.dialog_token);
    uint8_t bytes[256]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    ASSERT_TRUE(tx.create(22, ieee1905_1::eMessageType::BEACON_METRICS_RESPONSE_MESSAGE));
    auto tlv = tx.addClass<wfa_map::tlvBeaconMetricsResponse>();
    ASSERT_TRUE(tlv);
    tlv->associated_sta_mac() = sta;
    ASSERT_TRUE(son::append_beacon_report(*tlv, out));
    ASSERT_TRUE(tx.finalize());
    ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
    ASSERT_TRUE(rx.parse());
    auto response = rx.getClass<wfa_map::tlvBeaconMetricsResponse>();
    ASSERT_TRUE(response);
    ASSERT_TRUE(son::valid_beacon_response(*response));
    ASSERT_EQ(1, response->measurement_report_list_length());
    auto &report = std::get<1>(response->measurement_report_list(0));
    EXPECT_EQ(other, report.bssid());
    EXPECT_EQ(131, report.op_class());
    EXPECT_EQ(5, report.channel());
    EXPECT_EQ(100, report.rcpi());
    EXPECT_EQ(255, report.rsni());
    EXPECT_EQ(120U, unsigned(le16toh(htons(report.duration()))));
    EXPECT_EQ(0U, son::beacon_time(report).start);
    EXPECT_EQ(0xd75de3e3U, son::beacon_time(report).parent);
}

} // namespace
