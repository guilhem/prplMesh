/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "1905_beacon_query_to_vs.h"
#include "steering_opportunity.h"
#include "vs_beacon_response_to_1905.h"
#include <bcl/network/network_utils.h>
#include <tlvf/CmduMessageTx.h>
#include <tlvf/wfa_map/tlvBeaconMetricsResponse.h>

#include <gtest/gtest.h>

namespace {

/////// 1905 --> vs   ////////////////////////////////////////////////////////////////////////////////////

/**
* const values to be used for both assignment and test
*/

const auto associated_sta_mac_1 = sMacAddr{0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
const uint8_t operating_class   = 0x73;
const uint8_t channel_number    = 255;
const uint8_t channel_1         = 46;
const uint8_t channel_2         = 31;

/**
* helper function to fill 1905 values
*/
static bool set_1905_values(ieee1905_1::CmduMessageTx &cmdu1905)
{
    auto beacon_metrics_query = cmdu1905.getClass<wfa_map::tlvBeaconMetricsQuery>();
    if (!beacon_metrics_query) {
        return false;
    }

    // fill some values
    beacon_metrics_query->associated_sta_mac() = associated_sta_mac_1;
    beacon_metrics_query->operating_class()    = operating_class;
    // for ap channel report list, this must be set to 255
    beacon_metrics_query->channel_number() = channel_number;

    auto ap_channel_list = beacon_metrics_query->create_ap_channel_reports_list();
    if (!ap_channel_list) {
        return false;
    }

    ap_channel_list->alloc_ap_channel_report_list(3);
    // the first is operating class, which is currently ignored system wide
    *ap_channel_list->ap_channel_report_list(0) = operating_class;
    *ap_channel_list->ap_channel_report_list(1) = channel_1;
    *ap_channel_list->ap_channel_report_list(2) = channel_2;

    beacon_metrics_query->add_ap_channel_reports_list(ap_channel_list);

    return true;
}

TEST(gate_beacon_query_test, loading_vs_from_1905_beacon_query)
{
    // preperation for beerocks

    // class list

    constexpr uint16_t buf_size_beerocks = 10000; // just an arbitrary size
    uint8_t buff_beerocks[buf_size_beerocks];
    ClassList cl(buff_beerocks, buf_size_beerocks);

    // beerocks
    auto added_class_vs =
        cl.addClass<beerocks_message::cACTION_MONITOR_CLIENT_BEACON_11K_REQUEST>();

    EXPECT_NE(added_class_vs, nullptr);

    auto beerocks = cl.getClass<beerocks_message::cACTION_MONITOR_CLIENT_BEACON_11K_REQUEST>();

    EXPECT_NE(beerocks, nullptr);

    // build 1905 message whthin a Tx message

    // construct a Tx message with beacon metrics query
    constexpr uint16_t buf_size_1905_tx = 10000; // just an arbitrary size
    uint8_t buff_1905_tx[buf_size_1905_tx];
    ieee1905_1::CmduMessageTx cmdu_1905(buff_1905_tx, buf_size_1905_tx);

    auto metrics_query =
        cmdu_1905.create(0x1, ieee1905_1::eMessageType::BEACON_METRICS_QUERY_MESSAGE);
    EXPECT_NE(metrics_query, nullptr);

    auto added_class_1905 = cmdu_1905.addClass<wfa_map::tlvBeaconMetricsQuery>();
    EXPECT_NE(added_class_1905, nullptr);

    // fill 1905 message with values
    bool filled = set_1905_values(cmdu_1905);
    EXPECT_TRUE(filled);

    // Rx - built from the tx message above
    ieee1905_1::CmduMessageRx rx(cmdu_1905.getMessageBuff(), cmdu_1905.getMessageBuffLength());

    bool parse_ok = rx.parse();
    EXPECT_EQ(parse_ok, true);

    auto tlv_becon_metrics_query = rx.getClass<wfa_map::tlvBeaconMetricsQuery>();
    EXPECT_NE(tlv_becon_metrics_query, nullptr);

    // DUT -
    bool load_ok = beerocks::gate::load(/*dst*/ beerocks, /*src*/ rx);
    EXPECT_EQ(load_ok, true);

    auto &beerocks_params = beerocks->params();

    // variables that were set in the test
    EXPECT_EQ(beerocks_params.channel, channel_number);
    EXPECT_EQ(beerocks_params.sta_mac, associated_sta_mac_1);
    EXPECT_EQ(beerocks_params.op_class, operating_class);

    // default values
    EXPECT_EQ(beerocks_params.bssid, beerocks::net::network_utils::ZERO_MAC);
    EXPECT_EQ(beerocks_params.measurement_mode, beerocks::MEASURE_MODE_ACTIVE);
    EXPECT_EQ(beerocks_params.duration, beerocks::BEACON_MEASURE_DEFAULT_ACTIVE_DURATION);
    EXPECT_EQ(beerocks_params.expected_reports_count, 1);
    EXPECT_EQ(beerocks_params.rand_ival, beerocks::BEACON_MEASURE_DEFAULT_RANDOMIZATION_INTERVAL);
    EXPECT_EQ(beerocks_params.report, 0);
    EXPECT_EQ(beerocks_params.repeats, 0);
    EXPECT_EQ(beerocks_params.parallel, 0);
    EXPECT_EQ(beerocks_params.enable, 0);
    EXPECT_EQ(beerocks_params.request, 1);
    EXPECT_EQ(beerocks_params.mandatory_duration, 0);
    EXPECT_EQ(beerocks_params.use_optional_ssid, 0);
}

/////// vs --> 1905 ////////////////////////////////////////////////////////////////////////////////////

/**
* const values to be used for both assignment and test
*/
const auto associated_sta_mac_2 = sMacAddr{0xba, 0xd0, 0xde, 0xad, 0xbe, 0xef};

void fill_vs_values(beerocks_message::cACTION_MONITOR_CLIENT_BEACON_11K_RESPONSE &vs)
{
    vs.params().sta_mac = associated_sta_mac_2;
}

TEST(gate_beacon_response_test, loading_1905_from_vs_response)
{
    // preperation for beerocks

    // class list
    constexpr uint16_t buf_size_beerocks = 10000;
    uint8_t buff_beerocks[buf_size_beerocks];
    ClassList cl(buff_beerocks, buf_size_beerocks);

    // beerocks
    auto added_class_vs =
        cl.addClass<beerocks_message::cACTION_MONITOR_CLIENT_BEACON_11K_RESPONSE>();
    EXPECT_NE(added_class_vs, nullptr);

    auto beerocks = cl.getClass<beerocks_message::cACTION_MONITOR_CLIENT_BEACON_11K_RESPONSE>();
    EXPECT_NE(beerocks, nullptr);

    // fill the vs message with values
    fill_vs_values(*beerocks);

    // build tx message from vs message

    // construct a Tx message with beacon metrics query
    constexpr uint16_t buf_size_1905_tx = 10000;
    uint8_t buff_1905_response[buf_size_1905_tx];
    ieee1905_1::CmduMessageTx response(buff_1905_response, buf_size_1905_tx);

    auto metrics_response =
        response.create(0x1, ieee1905_1::eMessageType::BEACON_METRICS_QUERY_MESSAGE);
    EXPECT_NE(metrics_response, nullptr);

    auto added_class_1905 = response.addClass<wfa_map::tlvBeaconMetricsResponse>();
    EXPECT_NE(added_class_1905, nullptr);

    // DUT -
    bool load_ok = beerocks::gate::load(/*dst*/ response, /*src*/ beerocks);
    EXPECT_EQ(load_ok, true);

    auto check_response = response.getClass<wfa_map::tlvBeaconMetricsResponse>();
    EXPECT_NE(check_response, nullptr);
    EXPECT_EQ(check_response->associated_sta_mac(), associated_sta_mac_2);
}

using namespace std::chrono_literals;
constexpr sMacAddr sta{{2, 0, 0, 0, 0, 1}};
constexpr sMacAddr source{{2, 0, 0, 0, 0, 2}};
constexpr sMacAddr target{{2, 0, 0, 0, 0, 3}};
constexpr sMacAddr controller{{2, 0, 0, 0, 0, 4}};
constexpr sMacAddr other{{2, 0, 0, 0, 0, 5}};

TEST(steering_opportunity, requires_distinct_unicast_addresses_and_never_requests_disassociation)
{
    uint8_t bytes[256]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    ASSERT_TRUE(tx.create(19, ieee1905_1::eMessageType::CLIENT_STEERING_REQUEST_MESSAGE));
    using Request = wfa_map::tlvSteeringRequest;
    auto tlv      = tx.addClass<Request>();
    ASSERT_TRUE(tlv);
    beerocks_message::sNodeBssSteerRequest out{};
    auto accepts = [&]() { return beerocks::gate::steering_opportunity(*tlv, out); };
    tlv->bssid() = source;
    tlv->steering_opportunity_window_sec() = 10;
    EXPECT_FALSE(accepts());
    ASSERT_TRUE(tlv->alloc_sta_list(1));
    ASSERT_TRUE(tlv->alloc_target_bssid_list(1));
    std::get<1>(tlv->sta_list(0))  = sta;
    auto &bss                      = std::get<1>(tlv->target_bssid_list(0));
    bss.target_bssid               = target;
    bss.target_bss_operating_class = 133;
    bss.target_bss_channel_number  = 7;

    out.disassoc_timer_ms = 100;
    out.disassoc_imminent = 1;
    ASSERT_TRUE(accepts());
    EXPECT_EQ(out.mac, sta);
    EXPECT_EQ(out.cur_bssid, source);
    EXPECT_EQ(out.target.bssid, target);
    EXPECT_EQ(out.target.channel, 7);
    EXPECT_EQ(out.target.operating_class, 133);
    EXPECT_EQ(out.target.reason, -1);
    EXPECT_EQ(out.voluntary, 1);
    EXPECT_EQ(out.disassoc_timer_ms, 0);
    EXPECT_EQ(out.disassoc_imminent, 0);
    EXPECT_EQ(out.abridged, 0);

    tlv->request_flags().request_mode = Request::REQUEST_IS_A_STEERING_MANDATE_TO_TRIGGER_STEERING;
    EXPECT_FALSE(accepts());
    tlv->request_flags().request_mode  = Request::REQUEST_IS_A_STEERING_OPPORTUNITY;
    tlv->btm_disassociation_timer_ms() = 100;
    EXPECT_FALSE(accepts());
    tlv->btm_disassociation_timer_ms()                   = 0;
    tlv->request_flags().btm_disassociation_imminent_bit = 1;
    EXPECT_FALSE(accepts());
    tlv->request_flags().btm_disassociation_imminent_bit = 0;
    tlv->request_flags().btm_abridged_bit                = 1;
    EXPECT_FALSE(accepts());
    tlv->request_flags().btm_abridged_bit = 0;
    bss.target_bss_channel_number         = 5;
    EXPECT_FALSE(accepts());
    bss.target_bss_operating_class = 81;
    EXPECT_TRUE(accepts());
    bss.target_bss_operating_class = 115;
    EXPECT_FALSE(accepts());
    bss.target_bss_channel_number = 44;
    EXPECT_TRUE(accepts());
    bss.target_bss_operating_class = 0;
    EXPECT_FALSE(accepts());
    bss.target_bss_operating_class = 131;
    bss.target_bss_channel_number  = 5;
    EXPECT_TRUE(accepts());
    bss.target_bssid = source;
    EXPECT_FALSE(accepts());
    bss.target_bssid              = target;
    std::get<1>(tlv->sta_list(0)) = source;
    EXPECT_FALSE(accepts());
    std::get<1>(tlv->sta_list(0)) = {};
    EXPECT_FALSE(accepts());
    std::get<1>(tlv->sta_list(0)) = other;
    EXPECT_TRUE(accepts());
    EXPECT_EQ(out.mac, other);
    bss.target_bssid.oct[0] = 1;
    EXPECT_FALSE(accepts());
    bss.target_bssid                       = target;
    tlv->steering_opportunity_window_sec() = 0;
    EXPECT_FALSE(accepts());
    tlv->steering_opportunity_window_sec() = 10;
    tlv->sta_list_length()                 = 2;
    EXPECT_FALSE(accepts());
    tlv->sta_list_length()          = 1;
    tlv->target_bssid_list_length() = 2;
    EXPECT_FALSE(accepts());
}

class SteeringObservation : public testing::Test {
protected:
    using Radio  = beerocks::AgentDB::sRadio;
    using Clock  = beerocks::BeaconQueryQueue::Clock;
    using Report = wfa_map::cMeasurementReportElement;
    Radio radio{"wlan1", "wlan1-sta"};
    beerocks::BeaconQueryQueue queue;
    beerocks_message::sNodeBssSteerRequest params{};
    std::unordered_map<sMacAddr, Clock::time_point> cooldowns;
    const Clock::time_point start = Clock::now();
    uint8_t bytes[256]{};
    std::shared_ptr<wfa_map::tlvBeaconMetricsResponse> response;

    void associate(sMacAddr mac)
    {
        radio.associated_clients.erase(mac);
        radio.associated_clients.emplace(mac, Radio::sClient{source, 0, bytes, 1});
    }

    void select_client(sMacAddr mac)
    {
        params.mac                     = mac;
        queue.active.params.sta_mac    = mac;
        response->associated_sta_mac() = mac;
        queue.association_time         = radio.associated_clients.at(mac).association_time;
    }

    void SetUp() override
    {
        radio.wifi_channel = beerocks::WifiChannel(44, beerocks::FREQ_5G, beerocks::BANDWIDTH_20);
        associate(sta);
        associate(other);
        auto &bss         = radio.front.bssids.front();
        bss.mac           = source;
        bss.fronthaul_bss = true;
        bss.enabled       = true;
        bss.sae_mode      = 1;
        bss.ssid          = "home";
        queue.controller  = controller;
        queue.active.sent = 1;
        auto &query       = queue.active.params;
        query.op_class    = 131;
        query.channel     = 5;
        query.bssid       = target;
        std::copy_n("home", 5, query.ssid);
        params.cur_bssid              = source;
        params.target.bssid           = target;
        params.target.operating_class = 133;
        params.target.channel         = 7;

        ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
        ASSERT_TRUE(tx.create(19, ieee1905_1::eMessageType::BEACON_METRICS_RESPONSE_MESSAGE));
        auto tlv = tx.addClass<wfa_map::tlvBeaconMetricsResponse>();
        ASSERT_TRUE(tlv);
        tlv->associated_sta_mac() = sta;
        auto report               = tlv->create_measurement_report_list();
        ASSERT_TRUE(report);
        report->length()     = Report::get_initial_size() - 2;
        report->op_class()   = 131;
        report->channel()    = 5;
        report->bssid()      = target;
        report->rcpi()       = 90;
        report->start_time() = htonll(htole64(1));
        ASSERT_TRUE(tlv->add_measurement_report_list(report));
        ASSERT_TRUE(tx.finalize());
        ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
        ASSERT_TRUE(rx.parse());
        response = rx.getClass<wfa_map::tlvBeaconMetricsResponse>();
        ASSERT_TRUE(response);
        select_client(sta);
    }

    Report &report() { return std::get<1>(response->measurement_report_list(0)); }
    void record(std::chrono::seconds elapsed = 0s)
    {
        beerocks::gate::record_steering_beacon(radio, queue, *response, start + elapsed);
    }
    bool consume(std::chrono::seconds elapsed = 10s, sMacAddr sender = controller)
    {
        return beerocks::gate::consume_steering_beacon(radio, sender, params, start + elapsed,
                                                       cooldowns);
    }
};

TEST_F(SteeringObservation, DeclinesAfterOpenWrtOrLocalPolicyChangesTheSource)
{
    record();
    auto &bss = radio.front.bssids.front();
    bss.enabled = false;
    EXPECT_FALSE(consume());
    bss.enabled  = true;
    bss.sae_mode = 0;
    EXPECT_FALSE(consume());
    bss.sae_mode = 255;
    EXPECT_FALSE(consume());
    bss.sae_mode = 2;
    EXPECT_TRUE(consume());
}

TEST_F(SteeringObservation, AcceptsAllSixCrossBandDirectionsOnly)
{
    struct Band {
        beerocks::eFreqType frequency;
        uint8_t primary_class;
        uint8_t primary;
        uint8_t target_class;
        uint8_t channel;
    };
    const Band bands[] = {
        {beerocks::FREQ_24G, 81, 5, 83, 5},
        {beerocks::FREQ_5G, 115, 44, 128, 42},
        {beerocks::FREQ_6G, 131, 5, 133, 7},
    };

    for (const auto &from : bands) {
        radio.wifi_channel =
            beerocks::WifiChannel(from.primary, from.frequency, beerocks::BANDWIDTH_20);
        for (const auto &to : bands) {
            associate(sta);
            select_client(sta);
            queue.active.params.op_class  = to.primary_class;
            queue.active.params.channel   = to.primary;
            report().op_class()           = to.primary_class;
            report().channel()            = to.primary;
            params.target.operating_class = to.target_class;
            params.target.channel         = to.channel;
            record();
            EXPECT_EQ(from.frequency != to.frequency, consume())
                << int(from.primary_class) << " -> " << int(to.target_class);
        }
    }
}

TEST_F(SteeringObservation, DoesNotConfuseChannelFiveOnTwoBands)
{
    record();
    params.target.operating_class = 81;
    params.target.channel         = 5;
    EXPECT_FALSE(consume());
    params.target.operating_class = 131;
    EXPECT_TRUE(consume());

    // A report on 6 GHz does not answer a 2.4 GHz query on the same number.
    queue.active.params.op_class = 81;
    report().start_time()        = htonll(htole64(2));
    record();
    EXPECT_FALSE(consume());
    params.target.operating_class = 81;
    EXPECT_FALSE(consume());
}

TEST_F(SteeringObservation, MatchesControllerStationBssAndCenterOnce)
{
    EXPECT_FALSE(consume());
    record();
    EXPECT_FALSE(consume(10s, other));
    params.mac = other;
    EXPECT_FALSE(consume());
    params.mac       = sta;
    params.cur_bssid = other;
    EXPECT_FALSE(consume());
    params.cur_bssid    = source;
    params.target.bssid = other;
    EXPECT_FALSE(consume());
    params.target.bssid   = target;
    params.target.channel = 23;
    EXPECT_FALSE(consume());
    params.target.channel = 7;
    EXPECT_TRUE(consume());
    EXPECT_FALSE(consume());
    record(11s);
    EXPECT_FALSE(consume(12s)); // Replayed TSF.
}

TEST_F(SteeringObservation, RequiresPositiveDirectedLocalEvidence)
{
    response->reserved() = Report::BEACON_REPORT_RESP_NO_REPORT;
    record();
    EXPECT_FALSE(consume());
    response->reserved()            = Report::BEACON_REPORT_RESP_SUCCESS;
    report().measurement_req_mode() = 1;
    record();
    EXPECT_FALSE(consume());
    report().measurement_req_mode() = 0;
    report().bssid()                = other;
    record();
    EXPECT_FALSE(consume());
    report().bssid()                = target;
    radio.front.bssids.front().ssid = "guest";
    record();
    EXPECT_FALSE(consume());
    radio.front.bssids.front().ssid = "home";
    report().rcpi()                 = son::min_steering_rcpi - 1;
    record();
    EXPECT_FALSE(consume());
    report().rcpi()       = son::min_steering_rcpi;
    report().start_time() = htonll(htole64(2));
    report().op_class()   = 133;
    report().channel()    = 7;
    record();
    params.target.operating_class = 131;
    params.target.channel         = 5;
    EXPECT_FALSE(consume());
    params.target.operating_class = 133;
    params.target.channel         = 7;
    EXPECT_TRUE(consume());
}

TEST_F(SteeringObservation, ExpiresAndDoesNotSurviveReassociation)
{
    record();
    EXPECT_FALSE(consume(15s));
    report().start_time() = htonll(htole64(2));
    record(16s);
    associate(sta);
    EXPECT_FALSE(consume(18s));
    queue.association_time = radio.associated_clients.at(sta).association_time - 1s;
    record(18s); // Old association's collection.
    EXPECT_FALSE(consume(19s));
    select_client(sta);
    record(19s);
    EXPECT_TRUE(consume(20s));
}

TEST_F(SteeringObservation, CooldownFollowsClientAcrossAssociationsOnly)
{
    cooldowns[sta] = start + 5min;
    record();
    EXPECT_FALSE(consume());
    select_client(other);
    record();
    EXPECT_TRUE(consume());
    associate(sta);
    select_client(sta);
    record(296s);
    EXPECT_FALSE(consume(299s));
    EXPECT_TRUE(consume(300s));
    EXPECT_TRUE(cooldowns.empty());
}
} // namespace
