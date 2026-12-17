/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "../beacon_query_queue.h"

#include <gtest/gtest.h>

namespace {

using beerocks::BeaconQuery;
using beerocks::BeaconQueryQueue;
using Admission = BeaconQueryQueue::Admission;
using namespace std::chrono_literals;

constexpr sMacAddr sta{{2, 0, 0, 0, 1, 1}};
constexpr sMacAddr neighbor{{2, 0, 0, 0, 2, 2}};
constexpr sMacAddr ap{{2, 0, 0, 0, 3, 3}};
constexpr sMacAddr controller{{2, 0, 0, 0, 4, 4}};
constexpr BeaconQueryQueue::Clock::time_point start{};

BeaconQuery request(uint16_t mid, sMacAddr client = sta)
{
    BeaconQuery query;
    query.mid             = mid;
    query.params.sta_mac  = client;
    query.params.bssid    = ap;
    query.params.channel  = 5;
    query.params.op_class = 131;
    query.params.duration = 50;
    return query;
}

TEST(BeaconQueryQueue, PassiveScanUsesTheDispatchedBand)
{
    auto params = request(1).params;
    params.measurement_mode = beerocks::MEASURE_MODE_ACTIVE;
    params.op_class = 81;
    BeaconQuery::select_measurement_mode(params);
    EXPECT_EQ(beerocks::MEASURE_MODE_ACTIVE, params.measurement_mode);
    EXPECT_EQ(50U, unsigned(params.duration));
    params.op_class = 131;
    BeaconQuery::select_measurement_mode(params);
    EXPECT_EQ(beerocks::MEASURE_MODE_PASSIVE, params.measurement_mode);
    EXPECT_EQ(120U, unsigned(params.duration));
    params.duration = 140;
    BeaconQuery::select_measurement_mode(params);
    EXPECT_EQ(140U, unsigned(params.duration));
}

TEST(BeaconQueryQueue, LastDispatchDoesNotReleaseTheStation)
{
    BeaconQueryQueue first, second;
    first.active = request(42);
    first.begin(1, start);
    first.active.sent = 1; // Dispatch at 100 ms.
    EXPECT_EQ(start + 1000ms, first.deadline);
    EXPECT_EQ(Admission::Duplicate, first.enqueue(request(42)));
    EXPECT_EQ(Admission::Queued, first.enqueue(request(43)));
    EXPECT_EQ(Admission::Duplicate, first.enqueue(request(43)));
    EXPECT_EQ(Admission::Full, first.enqueue(request(44)));
    second.active = request(42, neighbor);
    second.begin(2, start + 150ms);

    EXPECT_FALSE(first.advance(start + 150ms));
    EXPECT_EQ(42, first.active.mid);
    EXPECT_EQ(start + 1150ms, second.deadline);
    EXPECT_FALSE(first.advance(start + 999ms));
    EXPECT_TRUE(first.advance(start + 1300ms));
    EXPECT_EQ(43, first.active.mid);
    EXPECT_EQ(0u, first.active.sent);
    EXPECT_FALSE(first.advance(start + 1400ms));
}

TEST(BeaconQueryQueue, NoReportStillBelongsToTheCurrentCollectionOnly)
{
    BeaconQueryQueue queue;
    queue.active = request(0);
    queue.begin(11, start);
    queue.active.sent = 1;
    ASSERT_EQ(Admission::Queued, queue.enqueue(request(1)));

    uint8_t bytes[128]{};
    wfa_map::tlvBeaconMetricsResponse response(bytes, sizeof(bytes));
    response.associated_sta_mac() = sta;
    response.reserved() = wfa_map::cMeasurementReportElement::BEACON_REPORT_RESP_NO_REPORT;
    EXPECT_TRUE(queue.accepts(11, start + 1001ms, response));
    EXPECT_FALSE(queue.accepts(11, start + 1300ms, response));
    ASSERT_TRUE(queue.advance(start + 1300ms));
    queue.begin(12, start + 1300ms);
    EXPECT_FALSE(queue.accepts(11, start + 1350ms, response));
    response.associated_sta_mac() = neighbor;
    EXPECT_FALSE(queue.accepts(12, start + 2301ms, response));
}

TEST(BeaconQueryQueue, ReassociationOnTheSameRadioInvalidatesBothQueries)
{
    BeaconQueryQueue queue;
    queue.active           = request(1);
    queue.controller       = controller;
    queue.iface_name       = "wlan1";
    queue.association_time = start;
    queue.begin(11, start);
    ASSERT_EQ(Admission::Queued, queue.enqueue(request(2)));
    EXPECT_TRUE(queue.current(controller, "wlan1", start));
    EXPECT_FALSE(queue.current(controller, "wlan1", start + 150ms));
    EXPECT_FALSE(queue.current(controller, "wlan2", start));
    EXPECT_FALSE(queue.current(neighbor, "wlan1", start));
}

TEST(BeaconQueryQueue, RejectsStaleBssOrBandButAcceptsPrimaryAndCenter)
{
    BeaconQueryQueue queue;
    queue.active = request(3);
    queue.begin(8, start);
    uint8_t bytes[128]{};
    wfa_map::tlvBeaconMetricsResponse response(bytes, sizeof(bytes));
    response.associated_sta_mac() = sta;
    auto report                   = response.create_measurement_report_list();
    ASSERT_TRUE(report);
    report->op_class() = 131;
    report->channel()  = 5;
    report->bssid()    = ap;
    ASSERT_TRUE(response.add_measurement_report_list(report));
    EXPECT_FALSE(queue.accepts(8, start + 50ms, response));
    queue.active.sent = 1;
    EXPECT_TRUE(queue.accepts(8, start + 1001ms, response));
    report->op_class() = 81;
    EXPECT_FALSE(queue.accepts(8, start + 1001ms, response));
    report->op_class() = 133;
    report->channel()  = 7;
    EXPECT_TRUE(queue.accepts(8, start + 1001ms, response));
    report->bssid() = neighbor;
    EXPECT_FALSE(queue.accepts(8, start + 1001ms, response));
    report->bssid()   = ap;
    report->channel() = 23;
    EXPECT_FALSE(queue.accepts(8, start + 1001ms, response));
}

TEST(BeaconQueryQueue, MultiChannelCollectionOnlyMatchesDispatchedChannels)
{
    auto query     = request(7);
    query.channels = {{115, 36}, {131, 5}};
    EXPECT_EQ(1900, query.timeout());
    query.sent = 1;
    EXPECT_TRUE(query.matches(ap, {115, 36}));
    EXPECT_FALSE(query.matches(ap, {131, 5}));
    query.sent = 2;
    EXPECT_TRUE(query.matches(ap, {133, 7}));
    query.channels.resize(150);
    EXPECT_EQ(0, query.timeout());
}

} // namespace
