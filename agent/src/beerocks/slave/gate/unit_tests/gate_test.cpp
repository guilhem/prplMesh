/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "1905_beacon_query_to_vs.h"
#include "client_departure.h"
#include "client_inventory.h"
#include "controller_discovery.h"
#include "dpp_enrolment.h"
#include "steering_mandate.h"
#include "vs_beacon_response_to_1905.h"
#include <bcl/network/network_utils.h>
#include <tlvf/CmduMessageRx.h>
#include <tlvf/CmduMessageTx.h>
#include <tlvf/ieee_1905_1/tlvVendorSpecific.h>
#include <tlvf/ieee_1905_1/tlvWsc.h>
#include <tlvf/wfa_map/tlvBeaconMetricsResponse.h>
#include <tlvf/wfa_map/tlvProfile2Default802dotQSettings.h>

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

TEST(dpp_enrolment, repeats_discovery_after_three_minutes_without_controller_contact)
{
    auto last = std::chrono::steady_clock::now();
    EXPECT_FALSE(beerocks::gate::controller_silent(last, last + 179s));
    EXPECT_TRUE(beerocks::gate::controller_silent(last, last + 180s));
    EXPECT_FALSE(beerocks::gate::controller_silent(last + 150s, last + 180s));
}

TEST(dpp_enrolment, search_has_only_standard_profile_three_services)
{
    using namespace beerocks;
    using Profile = wfa_map::tlvProfile2MultiApProfile;
    for (auto band : {FREQ_24G, FREQ_5G, FREQ_6G}) {
        uint8_t bytes[256]{};
        ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
        ASSERT_TRUE(gate::controller_search(tx, 19, source, band, false));
        ASSERT_TRUE(tx.finalize());
        ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
        ASSERT_TRUE(rx.parse());
        EXPECT_EQ(19, rx.getMessageId());
        ASSERT_TRUE(rx.getClass<Profile>());
        EXPECT_EQ(Profile::MULTIAP_PROFILE_3, rx.getClass<Profile>()->profile());
        auto service = rx.getClass<wfa_map::tlvSupportedService>();
        ASSERT_TRUE(service);
        ASSERT_EQ(1, service->supported_service_list_length());
        EXPECT_EQ(wfa_map::tlvSupportedService::MULTI_AP_AGENT,
                  std::get<1>(service->supported_service_list(0)));
        EXPECT_FALSE(rx.getClass<ieee1905_1::tlvVendorSpecific>());
        EXPECT_FALSE(rx.getClass<ieee1905_1::tlvWsc>());
    }
}

TEST(dpp_enrolment, announces_dpp_and_leaves_prioritization_and_vlans_to_openwrt)
{
    using Capability = wfa_map::tlvProfile2ApCapability;
    uint8_t bytes[128]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    ASSERT_TRUE(tx.create(31, ieee1905_1::eMessageType::BSS_CONFIGURATION_REQUEST_MESSAGE));
    ASSERT_TRUE(beerocks::gate::add_dpp_capabilities(tx));
    ASSERT_TRUE(tx.finalize());
    ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
    ASSERT_TRUE(rx.parse());
    auto capability = rx.getClass<Capability>();
    ASSERT_TRUE(capability);
    const auto &flags = capability->capabilities_bit_field();
    EXPECT_EQ(Capability::KIBIBYTES, flags.byte_counter_units);
    EXPECT_EQ(1, flags.dpp_onboarding);
    EXPECT_EQ(0, flags.prioritization);
    EXPECT_EQ(0, flags.traffic_separation);
    EXPECT_EQ(0, capability->max_prioritization_rules());
    EXPECT_EQ(0, capability->max_total_number_of_vids());
}

TEST(dpp_enrolment, requires_profile_three_controller_with_1905_security)
{
    using namespace beerocks;
    using Profile  = wfa_map::tlvProfile2MultiApProfile;
    using Security = wfa_map::tlv1905LayerSecurityCapability;
    uint8_t bytes[256]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    ASSERT_TRUE(tx.create(19, ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_RESPONSE_MESSAGE));
    auto role = tx.addClass<ieee1905_1::tlvSupportedRole>();
    ASSERT_TRUE(role);
    role->value() = ieee1905_1::tlvSupportedRole::REGISTRAR;
    auto band = tx.addClass<ieee1905_1::tlvSupportedFreqBand>();
    ASSERT_TRUE(band);
    band->value() = ieee1905_1::tlvSupportedFreqBand::BAND_6G;
    auto service = tx.addClass<wfa_map::tlvSupportedService>();
    ASSERT_TRUE(service && service->alloc_supported_service_list(1));
    std::get<1>(service->supported_service_list(0)) = wfa_map::tlvSupportedService::MULTI_AP_CONTROLLER;
    auto profile = tx.addClass<Profile>();
    ASSERT_TRUE(profile);
    profile->profile() = Profile::MULTIAP_PROFILE_3;
    auto security = tx.addClass<Security>();
    ASSERT_TRUE(security);
    security->onboarding_protocol()  = Security::IEEE1905_PROVISIONING_PROTOCOL;
    security->mic_algorithm()        = Security::HMAC_SHA256;
    security->encryption_algorithm() = Security::AES_SIV;
    ASSERT_TRUE(tx.addClass<wfa_map::tlvControllerCapability>());
    ASSERT_TRUE(tx.finalize());
    ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
    ASSERT_TRUE(rx.parse());
    EXPECT_EQ(FREQ_6G, gate::controller_response_band(rx));
    rx.getClass<Profile>()->profile() = Profile::MULTIAP_PROFILE_2;
    EXPECT_EQ(FREQ_UNKNOWN, gate::controller_response_band(rx));
    rx.getClass<Profile>()->profile() = Profile::MULTIAP_PROFILE_3;
    rx.getClass<Security>()->mic_algorithm() = Security::RESERVED2;
    EXPECT_EQ(FREQ_UNKNOWN, gate::controller_response_band(rx));
}

TEST(dpp_enrolment, rejects_teardown_partial_duplicate_stale_and_extra_configuration)
{
    using namespace beerocks;
    AgentDB::sRadio a{"wlan0", ""}, b{"wlan1", ""};
    a.front.iface_mac = source;
    b.front.iface_mac = target;
    auto check = [&](const std::vector<std::string> &objects, bool extra, bool accept) {
        uint8_t bytes[512]{};
        ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
        ASSERT_TRUE(tx.create(31, ieee1905_1::eMessageType::BSS_CONFIGURATION_RESPONSE_MESSAGE));
        for (const auto &json : objects) {
            auto object = tx.addClass<wfa_map::tlvBssConfigurationResponse>();
            ASSERT_TRUE(object && object->set_dpp_configuration_object(json.data(), json.size()));
        }
        if (extra) {
            ASSERT_TRUE(tx.addClass<wfa_map::tlvProfile2Default802dotQSettings>());
        }
        ASSERT_TRUE(tx.finalize());
        ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
        ASSERT_TRUE(rx.parse());
        EXPECT_EQ(accept, gate::no_bss_changes(rx, 31, {&a, &b}));
        EXPECT_FALSE(gate::no_bss_changes(rx, 32, {&a, &b}));
    };
    const auto first  = dpp_bss::no_config(source);
    const auto second = dpp_bss::no_config(target);
    check({second, first}, false, true);
    check({first}, false, false);
    check({second, second}, false, false);
    check({first, second}, true, false);
    check({first, dpp_bss::no_config(other)}, false, false);
    check({first, second.substr(0, second.size() - 2) + R"(,"bssid":"020000000003"}})"},
          false, false);
}

TEST(dpp_enrolment, requires_local_secure_membership)
{
    using List = wfa_map::tlvAgentList;
    uint8_t bytes[128]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    ASSERT_TRUE(tx.create(33, ieee1905_1::eMessageType::AGENT_LIST_MESSAGE));
    auto list = tx.addClass<List>();
    ASSERT_TRUE(list && list->alloc_agents(2));
    for (size_t i = 0; i < 2; ++i) {
        auto &agent            = std::get<1>(list->agents(i));
        agent.al_mac           = i ? source : target;
        agent.security         = List::IEEE1905_ENABLED;
        agent.multi_ap_profile = List::MULTIAP_PROFILE_3;
    }
    ASSERT_TRUE(tx.finalize());
    ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
    ASSERT_TRUE(rx.parse());
    EXPECT_TRUE(beerocks::gate::secure_agent_list(rx, source));
    EXPECT_FALSE(beerocks::gate::secure_agent_list(rx, other));
    auto &agent    = std::get<1>(rx.getClass<List>()->agents(1));
    agent.security = List::IEEE1905_NOT_ENABLED;
    EXPECT_FALSE(beerocks::gate::secure_agent_list(rx, source));
    agent.security = List::IEEE1905_ENABLED;
    agent.al_mac   = target;
    EXPECT_FALSE(beerocks::gate::secure_agent_list(rx, target));
}

TEST(dpp_enrolment, only_advertises_selected_sae_bsses_and_requires_pure_sae_on_six)
{
    using namespace beerocks;
    AgentDB::sRadio radio{"wlan0", ""};
    radio.front.iface_mac = controller;
    radio.wifi_channel    = WifiChannel(5, FREQ_6G, BANDWIDTH_20);
    auto &bss             = radio.front.bssids[0];
    bss.mac               = source;
    bss.ssid              = "home";
    bss.enabled = bss.active = bss.fronthaul_bss = true;
    bss.sae_mode = 1;
    EXPECT_TRUE(gate::advertised_bss(radio, bss));
    auto &mixed = radio.front.bssids[1];
    mixed       = bss;
    mixed.mac   = target;
    mixed.sae_mode = 2;
    EXPECT_FALSE(gate::advertised_bss(radio, mixed));
    uint8_t bytes[256]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    ASSERT_TRUE(tx.create(32, ieee1905_1::eMessageType::BSS_CONFIGURATION_RESULT_MESSAGE));
    ASSERT_TRUE(gate::add_bss_report(tx, {&radio}));
    ASSERT_TRUE(tx.finalize());
    ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
    ASSERT_TRUE(rx.parse());
    auto report = rx.getClass<wfa_map::tlvBssConfigurationReport>();
    ASSERT_TRUE(report);
    ASSERT_EQ(1, report->number_of_reported_radios());
    auto &entry = std::get<1>(report->radios(0));
    EXPECT_EQ(controller, entry.ruid());
    ASSERT_EQ(1, entry.number_of_bss());
    EXPECT_EQ(source, std::get<1>(entry.bss_info(0)).bssid());
    radio.wifi_channel = WifiChannel(44, FREQ_5G, BANDWIDTH_20);
    EXPECT_TRUE(gate::advertised_bss(radio, mixed));
    mixed.sae_mode = 0;
    EXPECT_FALSE(gate::advertised_bss(radio, mixed));
    bss.enabled = false;
    EXPECT_FALSE(gate::advertised_bss(radio, bss));
}

TEST(steering_mandate, acknowledges_receipt_and_reports_a_missing_station_with_the_request_mid)
{
    using Error = wfa_map::tlvErrorCode;
    for (bool associated : {false, true}) {
        uint8_t bytes[128]{};
        ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
        ASSERT_TRUE(beerocks::gate::steering_ack(tx, 0x8345, sta, associated));
        ASSERT_TRUE(tx.finalize());
        ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
        ASSERT_TRUE(rx.parse());
        EXPECT_EQ(ieee1905_1::eMessageType::ACK_MESSAGE, rx.getMessageType());
        EXPECT_EQ(0x8345, rx.getMessageId());
        auto error = rx.getClass<Error>();
        if (associated) {
            EXPECT_FALSE(error);
        } else {
            ASSERT_TRUE(error);
            EXPECT_EQ(0x02, error->reason_code());
            EXPECT_EQ(sta, error->sta_mac());
        }
    }
}

TEST(steering_mandate, requires_distinct_unicast_addresses_and_never_requests_disassociation)
{
    uint8_t bytes[256]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    ASSERT_TRUE(tx.create(19, ieee1905_1::eMessageType::CLIENT_STEERING_REQUEST_MESSAGE));
    using Request = wfa_map::tlvSteeringRequest;
    auto tlv      = tx.addClass<Request>();
    ASSERT_TRUE(tlv);
    beerocks_message::sNodeBssSteerRequest out{};
    auto accepts = [&]() { return beerocks::gate::steering_mandate(*tlv, out); };
    tlv->bssid() = source;
    tlv->request_flags().request_mode = Request::REQUEST_IS_A_STEERING_MANDATE_TO_TRIGGER_STEERING;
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

    tlv->request_flags().request_mode = Request::REQUEST_IS_A_STEERING_OPPORTUNITY;
    EXPECT_FALSE(accepts());
    tlv->request_flags().request_mode = Request::REQUEST_IS_A_STEERING_MANDATE_TO_TRIGGER_STEERING;
    tlv->request_flags().reserved = 0x10; // Link Removal Imminent in EasyMesh 6.1
    EXPECT_FALSE(accepts());
    tlv->request_flags().reserved      = 0;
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
    tlv->steering_opportunity_window_sec() = 10;
    EXPECT_FALSE(accepts());
    tlv->steering_opportunity_window_sec() = 0;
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
    std::unordered_map<sMacAddr, beerocks::gate::SteeringOffer> cooldowns;
    const Clock::time_point start = Clock::now();
    uint8_t bytes[256]{};
    std::shared_ptr<wfa_map::tlvBeaconMetricsResponse> response;

    void associate(sMacAddr mac)
    {
        radio.associated_clients.erase(mac);
        radio.associated_clients.emplace(mac, Radio::sClient{source, {}, 1});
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
        bss.active        = true;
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

TEST_F(SteeringObservation, ForgetsOnlyClientsThatAnotherAgentReportsJoined)
{
    using namespace beerocks;
    using Event = wfa_map::tlvClientAssociationEvent;
    const sMacAddr peer{0x02, 0, 0, 0, 0x10, 1}, local{0x02, 0, 0, 0, 0x10, 2};
    uint8_t wire[256]{};
    auto joined = [&](sMacAddr al, sMacAddr client, sMacAddr bssid, Event::eAssociationEvent what) {
        std::fill(std::begin(wire), std::end(wire), 0);
        ieee1905_1::CmduMessageTx tx(wire, sizeof(wire));
        EXPECT_TRUE(tx.create(7, ieee1905_1::eMessageType::TOPOLOGY_NOTIFICATION_MESSAGE));
        auto al_tlv = tx.addClass<ieee1905_1::tlvAlMacAddress>();
        auto event  = tx.addClass<Event>();
        EXPECT_TRUE(al_tlv && event);
        al_tlv->mac()              = al;
        event->client_mac()        = client;
        event->bssid()             = bssid;
        event->association_event() = what;
        EXPECT_TRUE(tx.finalize());
        ieee1905_1::CmduMessageRx rx(wire, tx.getMessageLength());
        EXPECT_TRUE(rx.parse());
        return bool(gate::client_joined_elsewhere(rx, peer, local));
    };
    EXPECT_TRUE(joined(peer, sta, target, Event::CLIENT_HAS_JOINED_THE_BSS));
    EXPECT_FALSE(joined(peer, sta, target, Event::CLIENT_HAS_LEFT_THE_BSS));
    EXPECT_FALSE(joined(local, sta, target, Event::CLIENT_HAS_JOINED_THE_BSS));
    EXPECT_FALSE(joined(peer, {}, target, Event::CLIENT_HAS_JOINED_THE_BSS));
    EXPECT_FALSE(joined(peer, sta, {}, Event::CLIENT_HAS_JOINED_THE_BSS));
    const sMacAddr broadcast{0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    EXPECT_FALSE(joined(peer, broadcast, target, Event::CLIENT_HAS_JOINED_THE_BSS));

    radio.front.bssids[1]     = radio.front.bssids[0];
    radio.front.bssids[0].mac = other;
    EXPECT_EQ(IFACE_VAP_ID_MIN + 1, gate::departed_vap(radio, sta, target));
    EXPECT_EQ(IFACE_ID_INVALID, gate::departed_vap(radio, sta, source));
    EXPECT_EQ(IFACE_ID_INVALID, gate::departed_vap(radio, controller, target));
    radio.front.bssids[1].mac = {};
    EXPECT_EQ(IFACE_ID_INVALID, gate::departed_vap(radio, sta, target));
}

TEST_F(SteeringObservation, ImportsFramelessClientOnExactVapForTopologyAndSteering)
{
    using namespace beerocks;
    // OpenWrt's STA-FIRST/STA-NEXT sweep supplies just a station and its VAP.
    radio.associated_clients.clear();
    radio.front.bssids[1]     = radio.front.bssids[0];
    radio.front.bssids[0].mac = other;
    bwl::sClientAssociationParams event{};
    event.mac    = sta;
    event.vap_id = 1;
    uint8_t payload[512]{};
    association::Notification in(payload, sizeof(payload));
    ASSERT_TRUE(in.isInitialized());
    ASSERT_TRUE(association::set_identity(in, event, tlvf::mac_to_string(source)));
    ASSERT_TRUE(gate::matches_client_vap(radio, in));
    ASSERT_EQ(source, in.bssid());
    std::vector<uint8_t> frame;
    ASSERT_TRUE(association::read_frame(in, frame));
    EXPECT_TRUE(frame.empty());
    radio.associated_clients.emplace(
        in.mac(), Radio::sClient{in.bssid(), std::move(frame), in.capabilities().btm_supported});

    uint8_t wire[256]{};
    ieee1905_1::CmduMessageTx tx(wire, sizeof(wire));
    ASSERT_TRUE(tx.create(34, ieee1905_1::eMessageType::TOPOLOGY_RESPONSE_MESSAGE));
    ASSERT_TRUE(gate::add_associated_clients(tx, {&radio}));
    ASSERT_TRUE(tx.finalize());
    ieee1905_1::CmduMessageRx rx(wire, tx.getMessageLength());
    ASSERT_TRUE(rx.parse());
    auto clients = rx.getClass<wfa_map::tlvAssociatedClients>();
    ASSERT_TRUE(clients);
    ASSERT_EQ(1, clients->bss_list_length());
    auto &entry = std::get<1>(clients->bss_list(0));
    EXPECT_EQ(source, entry.bssid());
    ASSERT_EQ(1, entry.clients_associated_list_length());
    EXPECT_EQ(sta, std::get<1>(entry.clients_associated_list(0)).mac());

    select_client(sta);
    EXPECT_FALSE(consume());
    record();
    EXPECT_TRUE(consume());
}

TEST_F(SteeringObservation, ReportsLastClientDepartureOnlyForAnAdvertisedBss)
{
    radio.associated_clients.clear();
    for (bool active : {false, true}) {
        radio.front.bssids.front().active = active;
        uint8_t wire[256]{};
        ieee1905_1::CmduMessageTx tx(wire, sizeof(wire));
        ASSERT_TRUE(tx.create(34, ieee1905_1::eMessageType::TOPOLOGY_RESPONSE_MESSAGE));
        ASSERT_TRUE(beerocks::gate::add_associated_clients(tx, {&radio}));
        ASSERT_TRUE(tx.finalize());
        ieee1905_1::CmduMessageRx rx(wire, tx.getMessageLength());
        ASSERT_TRUE(rx.parse());
        auto clients = rx.getClass<wfa_map::tlvAssociatedClients>();
        ASSERT_EQ(active, bool(clients));
        if (clients) {
            EXPECT_EQ(1, clients->length());
            EXPECT_EQ(0, clients->bss_list_length());
        }
    }
}

TEST_F(SteeringObservation, RejectsInconsistentPhysicalBssWithoutRewritingMldIdentity)
{
    using namespace beerocks;
    uint8_t payload[512]{};
    association::Notification in(payload, sizeof(payload));
    ASSERT_TRUE(in.isInitialized());
    const auto vap = tlvf::mac_to_string(source);
    bwl::sClientAssociationParams event{};
    event.mac = sta;
    EXPECT_FALSE(association::set_identity(in, event, ""));
    EXPECT_FALSE(association::set_identity(in, event, "01:00:00:00:00:01"));
    EXPECT_FALSE(association::set_identity(in, event, tlvf::mac_to_string(sta)));
    event.bssid = source;
    ASSERT_TRUE(association::set_identity(in, event, vap));
    EXPECT_TRUE(gate::matches_client_vap(radio, in));
    in.vap_id() = -1;
    EXPECT_FALSE(gate::matches_client_vap(radio, in));
    in.vap_id() = IFACE_TOTAL_VAPS;
    EXPECT_FALSE(gate::matches_client_vap(radio, in));
    in.vap_id() = 1;
    EXPECT_FALSE(gate::matches_client_vap(radio, in));
    in.bssid() = {};
    EXPECT_FALSE(gate::matches_client_vap(radio, in));
    event.bssid = target;
    EXPECT_FALSE(association::set_identity(in, event, vap));
    event.is_mlo = 1;
    ASSERT_TRUE(association::set_identity(in, event, vap));
    EXPECT_EQ(target, in.bssid());
    EXPECT_TRUE(gate::matches_client_vap(radio, in));
}

TEST(client_association, KeepsCompleteFrameAndRejectsOversizeWithoutTruncation)
{
    using namespace beerocks;
    constexpr size_t limit = message::ASSOCIATION_MAX_LENGTH;
    uint8_t payload[limit + 512]{};
    association::Notification in(payload, sizeof(payload));
    ASSERT_TRUE(in.isInitialized());
    std::vector<uint8_t> data(limit, 0xab);
    data.back() = 0xfe;
    ASSERT_TRUE(in.set_association_frame(data.data(), data.size()));
    std::vector<uint8_t> frame;
    ASSERT_TRUE(association::read_frame(in, frame));
    EXPECT_EQ(data, frame);
    ASSERT_TRUE(in.alloc_association_frame(1));
    EXPECT_FALSE(association::read_frame(in, frame));
}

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
            if (from.frequency != to.frequency) {
                EXPECT_EQ(to.primary_class, params.target.operating_class);
                EXPECT_EQ(to.primary, params.target.channel);
            }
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

TEST_F(SteeringObservation, RequiresProgressWhenOnlyParentTsfIsAvailable)
{
    report().start_time() = 0;
    record();
    EXPECT_FALSE(consume());
    report().parent_tsf() = htonl(htole32(0xd75de3e3));
    record();
    EXPECT_TRUE(consume());
    record(11s);
    EXPECT_FALSE(consume(12s));
    report().parent_tsf() = htonl(htole32(0xd75de3e2));
    record(12s);
    EXPECT_FALSE(consume(13s));
    report().parent_tsf() = htonl(htole32(0xd78cc3eb));
    record(13s);
    EXPECT_TRUE(consume(14s));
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
    EXPECT_EQ(133, params.target.operating_class);
    EXPECT_EQ(7, params.target.channel);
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

TEST_F(SteeringObservation, response_uses_the_mandate_source_even_after_reassociation)
{
    auto &offer = cooldowns[sta];
    offer       = {start, source, controller};
    radio.associated_clients.erase(sta);
    EXPECT_TRUE(offer.accepts(controller, {}, start + 1s));
    EXPECT_TRUE(offer.accepts(controller, source, start + 1s));
    EXPECT_FALSE(offer.accepts(controller, target, start + 1s));
    EXPECT_FALSE(offer.accepts(other, source, start + 1s));
    EXPECT_FALSE(offer.accepts(controller, {}, start + 30s));
    offer.controller = {};
    EXPECT_FALSE(offer.accepts(controller, {}, start + 2s));
    EXPECT_FALSE(offer.expired(start + 2s));
}

TEST_F(SteeringObservation, CooldownFollowsClientAcrossAssociationsOnly)
{
    cooldowns[sta] = {start, source, controller};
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
