/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <bcl/beerocks_event_loop_mock.h>

#include "ambiorix_dummy.h"
#include "ambiorix_mock.h"

#include <endian.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <memory>
#include <tlvf/CmduMessageRx.h>
#include <tlvf/CmduMessageTx.h>

#include "../db.h"
#include "../../openwrt_messages.h"
#include "protection.h"
#include "../../tasks/voluntary_steering_task.h"
#include <tlvf/wfa_map/tlvApMetricQuery.h>
#include <tlvf/wfa_map/tlvErrorCode.h>
#include <tlvf/wfa_map/tlvAssociatedStaLinkMetrics.h>
#include <tlvf/wfa_map/tlvAssociatedStaTrafficStats.h>
#include <tlvf/wfa_map/tlvBeaconMetricsQuery.h>
#include <tlvf/wfa_map/tlvSteeringBTMReport.h>
#include <tlvf/wfa_map/tlvSteeringRequest.h>

using ::testing::_;
using ::testing::DoAll;
using ::testing::InSequence;
using ::testing::Invoke;
using ::testing::InvokeWithoutArgs;
using ::testing::Matcher;
using ::testing::Return;
using ::testing::SaveArg;
using ::testing::StrEq;
using ::testing::StrictMock;

TEST(OpenWrtMessages, NoProvisioningOrVendorMessages)
{
    using Message = ieee1905_1::eMessageType;
    uint8_t bytes[2048]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    for (auto type : {Message::AP_AUTOCONFIGURATION_WSC_MESSAGE,
                      Message::AP_AUTOCONFIGURATION_RENEW_MESSAGE,
                      Message::VENDOR_SPECIFIC_MESSAGE, Message::BSS_CONFIGURATION_RESPONSE_MESSAGE}) {
        ASSERT_TRUE(tx.create(1, type));
        EXPECT_FALSE(son::allowed_controller_message(tx, true));
    }
    ASSERT_TRUE(tx.create(2, Message::AP_AUTOCONFIGURATION_RESPONSE_MESSAGE));
    EXPECT_TRUE(son::allowed_controller_message(tx, false));
    ASSERT_TRUE(tx.addClass<ieee1905_1::tlvWsc>());
    EXPECT_FALSE(son::allowed_controller_message(tx, false));
}

TEST(OpenWrtMessages, NullSsidPerRadioWithoutTeardownOrCredentials)
{
    using Message = ieee1905_1::eMessageType;
    using Object  = wfa_map::tlvBssConfigurationResponse;
    uint8_t bytes[2048]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    const std::unordered_set<sMacAddr> radios{tlvf::mac_from_string("02:01:02:03:04:05"),
                                             tlvf::mac_from_string("02:01:02:03:04:06")};
    ASSERT_TRUE(tx.create(31, Message::BSS_CONFIGURATION_RESPONSE_MESSAGE));
    ASSERT_TRUE(tx.addClass<Object>());
    EXPECT_FALSE(son::allowed_controller_message(tx, true, 0, &radios));
    ASSERT_TRUE(tx.create(31, Message::BSS_CONFIGURATION_RESPONSE_MESSAGE));
    ASSERT_TRUE(son::allowed_controller_message(tx, false, 0, &radios));
    ASSERT_TRUE(tx.finalize());
    ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
    ASSERT_TRUE(rx.parse());
    EXPECT_EQ(31, rx.getMessageId());
    auto objects = rx.getClassList<Object>();
    ASSERT_EQ(2U, objects.size());
    std::unordered_set<std::string> expected{
        R"({"wi-fi_tech":"inframap","discovery":{"ssid":null,"RUID":"020102030405"}})",
        R"({"wi-fi_tech":"inframap","discovery":{"ssid":null,"RUID":"020102030406"}})"};
    for (const auto &object : objects) {
        std::string json(reinterpret_cast<const char *>(object->dpp_configuration_object()),
                         object->dpp_configuration_object_length());
        EXPECT_EQ(1U, expected.erase(json));
    }
}

TEST(OpenWrtMessages, RequiresExactlyTheRequestedRadiosInTheResult)
{
    using Message = ieee1905_1::eMessageType;
    const auto a  = tlvf::mac_from_string("02:01:02:03:04:05");
    const auto b  = tlvf::mac_from_string("02:01:02:03:04:06");
    const auto c  = tlvf::mac_from_string("02:01:02:03:04:07");
    auto verify = [&](std::vector<sMacAddr> radios, bool expected) {
        uint8_t bytes[1024]{};
        ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
        ASSERT_TRUE(tx.create(31, Message::BSS_CONFIGURATION_RESULT_MESSAGE));
        auto report = tx.addClass<wfa_map::tlvBssConfigurationReport>();
        ASSERT_TRUE(report);
        for (const auto &ruid : radios) {
            auto radio = report->create_radios();
            ASSERT_TRUE(radio);
            radio->ruid() = ruid;
            ASSERT_TRUE(report->add_radios(radio));
        }
        ASSERT_TRUE(tx.finalize());
        ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
        ASSERT_TRUE(rx.parse());
        EXPECT_EQ(expected, son::matches_requested_radios(rx, {a, b}));
    };
    verify({b, a}, true);
    verify({a}, false);
    verify({a, a}, false);
    verify({a, c}, false);
}

TEST(OpenWrtMessages, ListIncludesBothSecureProfileThreeAgents)
{
    using List = wfa_map::tlvAgentList;
    std::vector<sMacAddr> members{tlvf::mac_from_string("02:01:02:03:04:05"),
                                  tlvf::mac_from_string("02:01:02:03:04:06")};
    uint8_t bytes[1024]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    ASSERT_TRUE(son::build_agent_list(tx, members));
    ASSERT_TRUE(son::allowed_controller_message(tx, false));
    ASSERT_TRUE(tx.finalize());
    ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
    ASSERT_TRUE(rx.parse());
    auto list = rx.getClass<List>();
    ASSERT_TRUE(list);
    ASSERT_EQ(2U, list->number_of_agents());
    for (size_t i = 0; i < members.size(); ++i) {
        auto member = list->agents(i);
        ASSERT_TRUE(std::get<0>(member));
        EXPECT_TRUE(std::get<1>(member).al_mac == members[i]);
        EXPECT_TRUE(std::get<1>(member).multi_ap_profile == List::MULTIAP_PROFILE_3);
        EXPECT_TRUE(std::get<1>(member).security == List::IEEE1905_ENABLED);
    }
}

TEST(OpenWrtMessages, OnlyMeasurementsAndVoluntaryMoves)
{
    using Message = ieee1905_1::eMessageType;
    using Request = wfa_map::tlvSteeringRequest;
    uint8_t bytes[2048]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    ASSERT_TRUE(tx.create(1, Message::CHANNEL_SELECTION_REQUEST_MESSAGE));
    EXPECT_FALSE(son::allowed_controller_message(tx, true));
    ASSERT_TRUE(tx.create(2, Message::CLIENT_ASSOCIATION_CONTROL_REQUEST_MESSAGE));
    EXPECT_FALSE(son::allowed_controller_message(tx, true));
    ASSERT_TRUE(tx.create(3, Message::BEACON_METRICS_QUERY_MESSAGE));
    EXPECT_TRUE(son::allowed_controller_message(tx, false));
    ASSERT_TRUE(tx.create(4, Message::MULTI_AP_POLICY_CONFIG_REQUEST_MESSAGE));
    EXPECT_FALSE(son::allowed_controller_message(tx, true));
    ASSERT_TRUE(tx.addClass<wfa_map::tlvMetricReportingPolicy>());
    EXPECT_TRUE(son::allowed_controller_message(tx, false));
    ASSERT_TRUE(tx.addClass<wfa_map::tlvApMetricQuery>());
    EXPECT_FALSE(son::allowed_controller_message(tx, false));
    ASSERT_TRUE(tx.create(5, Message::CLIENT_STEERING_REQUEST_MESSAGE));
    auto request = tx.addClass<Request>();
    ASSERT_TRUE(request);
    ASSERT_TRUE(request->alloc_sta_list(1));
    ASSERT_TRUE(request->alloc_target_bssid_list(1));
    request->bssid()               = tlvf::mac_from_string("02:00:00:00:00:01");
    std::get<1>(request->sta_list(0)) = tlvf::mac_from_string("02:00:00:00:00:02");
    auto &bss                      = std::get<1>(request->target_bssid_list(0));
    bss.target_bssid               = tlvf::mac_from_string("02:00:00:00:00:03");
    bss.target_bss_operating_class = 133;
    bss.target_bss_channel_number  = 7;
    request->request_flags().request_mode = Request::REQUEST_IS_A_STEERING_OPPORTUNITY;
    EXPECT_FALSE(son::allowed_controller_message(tx, true, 5));
    request->request_flags().request_mode =
        Request::REQUEST_IS_A_STEERING_MANDATE_TO_TRIGGER_STEERING;
    EXPECT_FALSE(son::allowed_controller_message(tx, false, 5));
    EXPECT_FALSE(son::allowed_controller_message(tx, true));
    EXPECT_FALSE(son::allowed_controller_message(tx, true, 6));
    EXPECT_TRUE(son::allowed_controller_message(tx, true, 5));
    request->request_flags().btm_disassociation_imminent_bit = 1;
    EXPECT_FALSE(son::allowed_controller_message(tx, true, 5));
    request->request_flags().btm_disassociation_imminent_bit = 0;
    ASSERT_TRUE(tx.addClass<Request>());
    EXPECT_FALSE(son::allowed_controller_message(tx, true, 5));
}

TEST(OpenWrtMessages, RepeatsOnlyAClientJoinToOtherAgents)
{
    using Message = ieee1905_1::eMessageType;
    using Event   = wfa_map::tlvClientAssociationEvent;
    const auto local  = tlvf::mac_from_string("02:00:00:00:00:01");
    const auto client = tlvf::mac_from_string("02:00:00:00:00:02");
    const auto bssid  = tlvf::mac_from_string("02:00:00:00:00:03");
    uint8_t bytes[1024]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    ASSERT_TRUE(tx.create(1, Message::TOPOLOGY_NOTIFICATION_MESSAGE));
    EXPECT_FALSE(son::allowed_controller_message(tx, true));
    ASSERT_TRUE(son::build_client_joined(tx, local, client, bssid));
    EXPECT_TRUE(son::allowed_controller_message(tx, false));
    tx.getClass<Event>()->association_event() = Event::CLIENT_HAS_LEFT_THE_BSS;
    EXPECT_FALSE(son::allowed_controller_message(tx, false));
    ASSERT_TRUE(son::build_client_joined(tx, local, client, bssid));
    ASSERT_TRUE(tx.addClass<Event>());
    EXPECT_FALSE(son::allowed_controller_message(tx, false));

    ASSERT_TRUE(son::build_client_joined(tx, local, client, bssid));
    ASSERT_TRUE(tx.finalize());
    // The transport must accept and authenticate this exact message as unicast.
    const mesh_dpp::Mac from{2, 0, 0, 0, 0, 1}, to{2, 0, 0, 0, 0, 4};
    const mesh_dpp::Key pairwise{1}, group{2};
    mesh_dpp::Protection sender, receiver;
    sender.install(to, pairwise, group, 1);
    receiver.install(from, pairwise, group, 1);
    mesh_dpp::Bytes wire(bytes, bytes + tx.getMessageLength());
    const auto plain = wire;
    ASSERT_TRUE(sender.seal(from, to, wire));
    ASSERT_NE(plain, wire);
    ASSERT_TRUE(receiver.open(from, to, wire));
    ASSERT_EQ(plain, wire);
    ieee1905_1::CmduMessageRx rx(wire.data(), wire.size());
    ASSERT_TRUE(rx.parse());
    auto al    = rx.getClass<ieee1905_1::tlvAlMacAddress>();
    auto event = rx.getClass<Event>();
    ASSERT_TRUE(al && event);
    EXPECT_EQ(local, al->mac());
    EXPECT_EQ(client, event->client_mac());
    EXPECT_EQ(bssid, event->bssid());
}

namespace {

std::unique_ptr<beerocks::nbapi::AmbiorixTrans> dummy_transaction(const std::string &)
{
    return std::make_unique<beerocks::nbapi::AmbiorixTransDummy>();
}

constexpr auto g_assoc_event_path = DATAELEMENTS_ROOT_DM ".AssociationEvent.AssociationEventData";
constexpr auto g_device_path      = DATAELEMENTS_ROOT_DM ".Network.Device";
constexpr auto g_controller_data_model_path = "config/odl/controller.odl";
constexpr auto g_zero_mac                   = "00:00:00:00:00:00";
constexpr auto g_bridge_mac                 = "46:55:66:77:00:00";
constexpr auto g_bridge_oui                 = "465566";
constexpr auto g_radio_mac_1                = "46:55:66:77:00:21";
constexpr auto g_radio_mac_2                = "46:55:66:77:00:22";
constexpr auto g_client_mac                 = "46:55:66:77:00:31";
constexpr auto g_affiliated_sta_mac         = "46:55:66:77:00:32";
constexpr auto g_sta_mld_mac_2              = "46:55:66:77:00:33";
constexpr auto g_agent_mac                  = "46:55:66:77:00:51";
constexpr auto g_ap_mld_mac                 = "46:55:66:77:00:61";
constexpr auto g_vap_id_1                   = 1;
constexpr auto g_bssid_1                    = "46:55:66:77:00:03";
constexpr auto g_ssid_1                     = "dummy_ssid";
constexpr auto g_interface_mac_1            = "46:55:66:77:00:41";
constexpr auto g_interface_mac_2            = "46:55:66:77:00:42";
const std::string g_device_path_multiapcaps = std::string(g_device_path) + ".1.MultiAPCapabilities";
const std::string g_radio_path_1            = std::string(g_device_path) + ".1.Radio.1";
const std::string g_radio_path_2            = std::string(g_device_path) + ".1.Radio.2";
const std::string g_agent_path              = std::string(g_device_path) + ".2";
const std::string g_agent_path_multiapcaps  = g_agent_path + ".MultiAPCapabilities";
const std::string g_radio_1_bss_path_1      = std::string(g_radio_path_1) + ".BSS.1";
const std::string g_radio_1_bss_path_2      = std::string(g_radio_path_1) + ".BSS.2";
const std::string g_radio_2_bss_path_1      = std::string(g_radio_path_2) + ".BSS.1";
const std::string g_radio_2_bss_path_2      = std::string(g_radio_path_2) + ".BSS.2";
const std::string g_radio_1_qm_descriptor_path =
    std::string(g_radio_1_bss_path_1) + ".QMDescriptor";
const std::string g_sta_path_1            = std::string(g_radio_1_bss_path_1) + ".STA.1";
const std::string g_sta_mld_path          = std::string(g_device_path) + ".1.APMLD.1.STAMLD.1";
const std::string g_sta_mld_path_2        = std::string(g_device_path) + ".1.APMLD.1.STAMLD.2";
const std::string g_affiliated_sta_path   = g_sta_mld_path + ".AffiliatedSTA.1";
const std::string g_affiliated_sta_path_2 = g_sta_mld_path + ".AffiliatedSTA.2";
const std::string g_assoc_event_path_1    = std::string(g_assoc_event_path) + ".1";
const std::string g_interface_path_1      = std::string(g_device_path) + ".1.Interface.1";
const std::string g_interface_path_2      = std::string(g_device_path) + ".1.Interface.2";

TEST(DbSingleShotCounter, callback_triggered_when_decrement_reaches_zero)
{
    unsigned callback_calls = 0;

    son::SingleShotCounter counter(1, [&callback_calls]() { callback_calls++; });

    EXPECT_EQ(1U, counter.count_down());
    EXPECT_EQ(1U, callback_calls);
}

TEST(DbSingleShotCounter, callback_not_triggered_if_counter_does_not_reach_zero)
{
    unsigned callback_calls = 0;

    son::SingleShotCounter counter(1, [&callback_calls]() { callback_calls++; });

    EXPECT_EQ(1U, counter.count_up());
    EXPECT_EQ(2U, counter.count_down());
    EXPECT_EQ(0U, callback_calls);
}

TEST(DbSingleShotCounter, callback_triggered_after_enough_decrements)
{
    unsigned callback_calls = 0;

    son::SingleShotCounter counter(1, [&callback_calls]() { callback_calls++; });

    EXPECT_EQ(1U, counter.count_up());
    EXPECT_EQ(2U, counter.count_down());
    EXPECT_EQ(0U, callback_calls);
    EXPECT_EQ(1U, counter.count_down());
    EXPECT_EQ(1U, callback_calls);
}

TEST(DbSingleShotCounter, callback_is_single_shot)
{
    unsigned callback_calls = 0;

    son::SingleShotCounter counter(1, [&callback_calls]() { callback_calls++; });

    EXPECT_EQ(1U, counter.count_down());
    EXPECT_EQ(1U, callback_calls);
    EXPECT_EQ(0U, counter.count_up());
    EXPECT_EQ(1U, counter.count_down());
    EXPECT_EQ(1U, callback_calls);
}

TEST(DbSingleShotCounter, bool_operator_is_true_while_callback_is_armed)
{
    son::SingleShotCounter counter(1, []() {});

    EXPECT_TRUE(counter);
    EXPECT_EQ(1U, counter.count_down());
    EXPECT_FALSE(counter);
}

TEST(DbSingleShotCounter, bool_operator_stays_false_after_callback_fires)
{
    son::SingleShotCounter counter(1, []() {});

    EXPECT_EQ(1U, counter.count_down());
    EXPECT_FALSE(counter);
    EXPECT_EQ(0U, counter.count_up());
    EXPECT_FALSE(counter);
}

TEST(DbIeee1905NetworkDb, sref_hasher_uses_only_lower_four_octets_of_each_mac)
{
    using sRef = son::db::ieee1905_network_db::sAL::sRef;

    const sRef ref1 = {tlvf::mac_from_string("aa:bb:01:02:03:04"),
                       tlvf::mac_from_string("11:22:05:06:07:08")};
    const sRef ref2 = {tlvf::mac_from_string("cc:dd:01:02:03:04"),
                       tlvf::mac_from_string("33:44:05:06:07:08")};

    EXPECT_FALSE(ref1 == ref2);
    EXPECT_EQ(sRef::hasher{}(ref1), sRef::hasher{}(ref2));
}

TEST(DbIeee1905NetworkDb, erasing_al_cleans_references_via_ref_handles)
{
    const auto local_al_mac       = tlvf::mac_from_string(g_bridge_mac);
    const auto local_iface_mac    = tlvf::mac_from_string("46:55:66:77:00:12");
    const auto neighbor_al_mac    = tlvf::mac_from_string("de:ad:be:ef:00:00");
    const auto neighbor_iface_mac = tlvf::mac_from_string("12:34:56:78:9a:bc");

    son::db::ieee1905_network_db network;

    auto &local_al = network.al[local_al_mac];
    local_al.interfaces[local_iface_mac];

    auto &neighbor_al = network.al[neighbor_al_mac];
    neighbor_al.interfaces[neighbor_iface_mac];

    // Neighbor refers to local AL.
    neighbor_al.interfaces[neighbor_iface_mac].ieee1905_neighbors.emplace(
        local_al_mac,
        son::db::ieee1905_network_db::sAL::sNeighbor{
            {}, false, {network.al, local_al_mac, {neighbor_al_mac, neighbor_iface_mac}}});

    // Local AL refers to neighbor.
    local_al.interfaces[local_iface_mac].ieee1905_neighbors.emplace(
        neighbor_al_mac,
        son::db::ieee1905_network_db::sAL::sNeighbor{
            {}, false, {network.al, neighbor_al_mac, {local_al_mac, local_iface_mac}}});

    EXPECT_EQ(1U, local_al.references.size());
    EXPECT_EQ(1U, neighbor_al.references.size());

    // Local AL no longer refers to neighbor.
    local_al.interfaces[local_iface_mac].ieee1905_neighbors.erase(neighbor_al_mac);
    EXPECT_EQ(0U, neighbor_al.references.size());

    // Removing neighbor AL should also remove neighbor->local reference.
    network.al.erase(neighbor_al_mac);
    EXPECT_EQ(0U, network.al.count(neighbor_al_mac));
    EXPECT_EQ(1U, network.al.count(local_al_mac));
    EXPECT_EQ(0U, local_al.references.size());
}

class DbTest : public ::testing::Test {

protected:
    // The database holds references to its configuration and logger.
    son::db::sDbMasterConfig m_master_conf{};
    beerocks::logging m_logger{"logger", beerocks::config_file::SConfigLog{}};
    std::shared_ptr<StrictMock<beerocks::nbapi::AmbiorixMock>> m_ambiorix;
    std::shared_ptr<son::db> m_db;

    void SetUp() override
    {
        m_ambiorix = std::make_shared<StrictMock<beerocks::nbapi::AmbiorixMock>>();

        m_logger.set_log_level_state(beerocks::LOG_LEVEL_ERROR, true);

        m_db = std::make_shared<son::db>(m_master_conf, m_logger,
                                         tlvf::mac_from_string(g_bridge_mac), m_ambiorix);

        ASSERT_TRUE(m_db != nullptr);

        EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_bridge_mac)).WillRepeatedly(Return(0));
        EXPECT_CALL(*m_ambiorix, add_instance(g_device_path))
            .WillOnce(Return(std::string(g_device_path) + ".1"));
        EXPECT_CALL(*m_ambiorix,
                    set(std::string(g_device_path) + ".1", "ID",
                        Matcher<const sMacAddr &>(tlvf::mac_from_string(g_bridge_mac))))
            .WillOnce(Return(true));
        EXPECT_CALL(*m_ambiorix, create_transaction(g_device_path_multiapcaps))
            .WillOnce(Invoke(dummy_transaction));
        EXPECT_CALL(*m_ambiorix, set(std::string(g_device_path) + ".1", "CollectionInterval",
                                     Matcher<const uint32_t &>(_)))
            .WillOnce(Return(true));

        EXPECT_CALL(*m_ambiorix, set(std::string(g_device_path) + ".1.MultiAPDevice",
                                     "ManufacturerOUI", Matcher<const std::string &>(g_bridge_oui)))
            .WillOnce(Return(true));

        EXPECT_CALL(*m_ambiorix,
                    create_transaction(std::string(g_device_path) + ".1.MultiAPDevice"))
            .WillOnce(Invoke(dummy_transaction));

        EXPECT_CALL(*m_ambiorix, set(std::string(g_device_path) + ".1", "X_PRPLWARE-COM_AgentType",
                                     Matcher<const std::string &>("prplMesh")))
            .WillOnce(Return(true));

        m_db->set_prplmesh(tlvf::mac_from_string(g_bridge_mac));
        EXPECT_EQ(std::string(g_device_path) + ".1",
                  m_db->get_agent_data_model_path(tlvf::mac_from_string(g_bridge_mac)));
        EXPECT_CALL(*m_ambiorix, set_current_time(_, _)).WillRepeatedly(Return(true));
        EXPECT_CALL(*m_ambiorix, set(_, "X_PRPLWARE-COM_Name", Matcher<const std::string &>(_)))
            .WillRepeatedly(Return(true));
    }
};

class DbTestRadio1 : public ::DbTest {

protected:
    void SetUp() override
    {

        // Load base settings.
        DbTest::SetUp();

        //device always exists
        EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_bridge_mac)).WillRepeatedly(Return(1));

        //expectations for add_radio
        EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_radio_mac_1)).WillRepeatedly(Return(1));
        EXPECT_CALL(*m_ambiorix, add_instance(std::string(g_device_path) + ".1.Radio"))
            .WillOnce(Return(g_radio_path_1));
        EXPECT_CALL(*m_ambiorix, create_transaction(g_radio_path_1))
            .WillOnce(Invoke(dummy_transaction));

        //prepare scenario
        EXPECT_TRUE(m_db->add_radio(tlvf::mac_from_string(g_radio_mac_1),
                                    tlvf::mac_from_string(g_bridge_mac)));
        EXPECT_TRUE(m_db->get_radio_by_uid(tlvf::mac_from_string(g_radio_mac_1)));
        EXPECT_EQ(std::string(g_device_path) + ".1.Radio.1",
                  m_db->get_radio_data_model_path(tlvf::mac_from_string(g_radio_mac_1)));
    }
};

TEST_F(DbTest, AddAgentReusesExistingDataModelDevice)
{
    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_agent_mac)).WillOnce(Return(2));

    EXPECT_CALL(*m_ambiorix, create_transaction(g_agent_path_multiapcaps))
        .WillOnce(Invoke(dummy_transaction));
    EXPECT_CALL(*m_ambiorix, set(std::string(g_device_path) + ".1", "CollectionInterval",
                                 Matcher<const uint32_t &>(_)))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, set(g_agent_path, "CollectionInterval", Matcher<const uint32_t &>(_)))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, set(g_agent_path + ".MultiAPDevice", "ManufacturerOUI",
                                 Matcher<const std::string &>(g_bridge_oui)))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, set(g_agent_path + ".MultiAPDevice", "EasyMeshAgentOperationMode",
                                 Matcher<const std::string &>("Running")))
        .WillOnce(Return(true));

    auto agent = m_db->add_agent(tlvf::mac_from_string(g_agent_mac));
    ASSERT_TRUE(agent);
    EXPECT_EQ(g_agent_path, agent->dm_path);
    EXPECT_EQ(g_agent_path, m_db->get_agent_data_model_path(tlvf::mac_from_string(g_agent_mac)));
}

class DbTestRadio1Bss1 : public ::DbTestRadio1 {

protected:
    void SetUp() override
    {

        // Load base settings with Radio.
        DbTestRadio1::SetUp();

        const std::string radio_path = std::string(g_device_path) + ".1.Radio";
        const std::string bss_path   = radio_path + ".1.BSS";

        //expectations for add_bss
        EXPECT_CALL(*m_ambiorix, add_instance(bss_path)).WillOnce(Return(bss_path + ".1"));
        EXPECT_CALL(*m_ambiorix, create_transaction(bss_path + ".1"))
            .WillOnce(Invoke(dummy_transaction));
        EXPECT_CALL(*m_ambiorix, set_current_time(_, _)).WillOnce(Return(true));

        //add virtual AP to radio
        auto radio = m_db->get_radio(tlvf::mac_from_string(g_bridge_mac),
                                     tlvf::mac_from_string(g_radio_mac_1));
        if (radio) {
            EXPECT_TRUE(m_db->add_bss(*radio, tlvf::mac_from_string(g_bssid_1), g_ssid_1,
                                      g_vap_id_1) != nullptr);
        }
    }
};

class DbTestRadio1Sta1 : public ::DbTestRadio1Bss1 {

protected:
    void SetUp() override
    {

        // Load base settings with Radio and BSS added.
        DbTestRadio1Bss1::SetUp();

        //expectations for add_station
        EXPECT_CALL(*m_ambiorix, add_instance(std::string(g_radio_1_bss_path_1) + ".STA"))
            .WillOnce(Return(std::string(g_radio_1_bss_path_1) + ".STA.1"));
        EXPECT_CALL(*m_ambiorix, create_transaction(g_sta_path_1))
            .WillOnce(Invoke(dummy_transaction));
        EXPECT_CALL(*m_ambiorix, set_current_time(std::string(g_sta_path_1), _))
            .WillOnce(Return(true));
        EXPECT_CALL(*m_ambiorix, set_current_time(std::string(g_sta_path_1 + ".MultiAPSTA"), _))
            .WillOnce(Return(true));
        EXPECT_CALL(*m_ambiorix,
                    create_transaction(g_sta_path_1 + ".MultiAPSTA.SteeringSummaryStats"))
            .WillRepeatedly(Invoke(dummy_transaction));

        EXPECT_CALL(*m_ambiorix, add_instance(std::string(g_assoc_event_path)))
            .WillRepeatedly(Return(std::string(g_assoc_event_path_1)));
        EXPECT_CALL(*m_ambiorix, create_transaction(g_assoc_event_path_1))
            .WillRepeatedly(Invoke(dummy_transaction));

        //prepare scenario
        EXPECT_TRUE(m_db->add_station(tlvf::mac_from_string(g_bridge_mac),
                                      tlvf::mac_from_string(g_client_mac),
                                      tlvf::mac_from_string(g_bssid_1)));
        EXPECT_TRUE(m_db->has_station(tlvf::mac_from_string(g_client_mac)));
        EXPECT_EQ(std::string(g_radio_1_bss_path_1) + ".STA.1",
                  m_db->get_sta_data_model_path(tlvf::mac_from_string(g_client_mac)));

        EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_client_mac)).WillRepeatedly(Return(1));
    }
};

TEST_F(DbTestRadio1Sta1, steering_failures_are_counted_per_station_and_target_band)
{
    m_master_conf.roaming_6ghz_failed_attemps_threshold  = 2;
    m_master_conf.roaming_5ghz_failed_attemps_threshold  = 3;
    m_master_conf.roaming_24ghz_failed_attemps_threshold = 1;
    auto sta = m_db->get_station(tlvf::mac_from_string(g_client_mac));
    ASSERT_TRUE(sta);
    auto other = m_db->m_stations.add(tlvf::mac_from_string(g_affiliated_sta_mac));
    ASSERT_TRUE(other);

    EXPECT_TRUE(m_db->update_sta_failed_6ghz_steer_attempt(g_client_mac));
    EXPECT_TRUE(m_db->update_sta_failed_5ghz_steer_attempt(g_client_mac));
    EXPECT_TRUE(m_db->update_sta_failed_24ghz_steer_attempt(g_client_mac));
    EXPECT_TRUE(m_db->get_sta_6ghz_support(g_client_mac));
    EXPECT_TRUE(m_db->get_sta_5ghz_support(g_client_mac));
    EXPECT_FALSE(m_db->get_sta_24ghz_support(g_client_mac));

    EXPECT_TRUE(m_db->update_sta_failed_6ghz_steer_attempt(g_client_mac));
    EXPECT_TRUE(m_db->update_sta_failed_5ghz_steer_attempt(g_client_mac));
    EXPECT_FALSE(m_db->get_sta_6ghz_support(g_client_mac));
    EXPECT_TRUE(m_db->get_sta_5ghz_support(g_client_mac));
    EXPECT_TRUE(m_db->update_sta_failed_5ghz_steer_attempt(g_client_mac));
    EXPECT_FALSE(m_db->get_sta_5ghz_support(g_client_mac));

    EXPECT_EQ(2, sta->steer_attempts->failed_6ghz_steer_attempts);
    EXPECT_EQ(3, sta->steer_attempts->failed_5ghz_steer_attempts);
    EXPECT_EQ(1, sta->steer_attempts->failed_24ghz_steer_attempts);
    EXPECT_TRUE(other->supports_6ghz);
    EXPECT_TRUE(other->supports_5ghz);
    EXPECT_TRUE(other->supports_24ghz);
}

TEST_F(DbTestRadio1, steering_failures_leave_radio_capabilities_unchanged)
{
    m_master_conf.roaming_6ghz_failed_attemps_threshold  = 1;
    m_master_conf.roaming_5ghz_failed_attemps_threshold  = 1;
    m_master_conf.roaming_24ghz_failed_attemps_threshold = 1;
    const auto mac = tlvf::mac_from_string(g_radio_mac_1);
    auto radio     = m_db->get_radio_by_uid(mac);
    ASSERT_TRUE(radio);

    EXPECT_FALSE(m_db->update_sta_failed_6ghz_steer_attempt(g_radio_mac_1));
    EXPECT_FALSE(m_db->update_sta_failed_5ghz_steer_attempt(g_radio_mac_1));
    EXPECT_FALSE(m_db->update_sta_failed_24ghz_steer_attempt(g_radio_mac_1));

    // Radio UIDs and station addresses live in separate maps.
    auto sta = m_db->m_stations.add(mac);
    ASSERT_TRUE(sta);
    EXPECT_TRUE(m_db->update_sta_failed_6ghz_steer_attempt(g_radio_mac_1));
    EXPECT_TRUE(m_db->update_sta_failed_5ghz_steer_attempt(g_radio_mac_1));
    EXPECT_TRUE(m_db->update_sta_failed_24ghz_steer_attempt(g_radio_mac_1));
    EXPECT_FALSE(sta->supports_6ghz);
    EXPECT_FALSE(sta->supports_5ghz);
    EXPECT_FALSE(sta->supports_24ghz);
    EXPECT_TRUE(radio->supports_6ghz);
    EXPECT_TRUE(radio->supports_5ghz);
    EXPECT_TRUE(radio->supports_24ghz);
}

TEST_F(DbTestRadio1Sta1, steering_checks_the_target_band_even_when_channel_numbers_overlap)
{
    auto sta = m_db->get_station(tlvf::mac_from_string(g_client_mac));
    ASSERT_TRUE(sta);
    auto remote           = m_db->m_agents.add(tlvf::mac_from_string(g_agent_mac));
    auto radio            = remote->radios.add(tlvf::mac_from_string(g_radio_mac_2));
    constexpr auto target = "46:55:66:77:00:04";
    radio->bsses.add(tlvf::mac_from_string(target), *radio);

    auto can_steer_to = [&](uint8_t channel, beerocks::eFreqType band) {
        radio->wifi_channel = beerocks::WifiChannel(channel, band, beerocks::BANDWIDTH_20);
        return m_db->can_start_client_steering(g_client_mac, target);
    };

    sta->supports_24ghz = false;
    EXPECT_FALSE(can_steer_to(5, beerocks::FREQ_24G));
    EXPECT_TRUE(can_steer_to(44, beerocks::FREQ_5G));
    EXPECT_TRUE(can_steer_to(5, beerocks::FREQ_6G));

    sta->supports_24ghz = true;
    sta->supports_5ghz  = false;
    EXPECT_TRUE(can_steer_to(5, beerocks::FREQ_24G));
    EXPECT_FALSE(can_steer_to(44, beerocks::FREQ_5G));
    EXPECT_TRUE(can_steer_to(5, beerocks::FREQ_6G));

    sta->supports_5ghz = true;
    sta->supports_6ghz = false;
    EXPECT_TRUE(can_steer_to(5, beerocks::FREQ_24G));
    EXPECT_TRUE(can_steer_to(44, beerocks::FREQ_5G));
    EXPECT_FALSE(can_steer_to(5, beerocks::FREQ_6G));
}

class DbBeaconObservation : public DbTestRadio1Sta1 {
protected:
    using Response        = wfa_map::tlvBeaconMetricsResponse;
    using Report          = wfa_map::cMeasurementReportElement;
    const sMacAddr sender = tlvf::mac_from_string(g_bridge_mac);
    std::shared_ptr<Station> sta;
    std::shared_ptr<Agent::sRadio::sBss> target;
    uint8_t bytes[256] = {};
    std::shared_ptr<Response> response;

    void SetUp() override
    {
        DbTestRadio1Sta1::SetUp();
        sta = m_db->get_station(tlvf::mac_from_string(g_client_mac));
        ASSERT_TRUE(sta && sta->get_bss());
        sta->state = beerocks::STATE_CONNECTED;
        sta->get_bss()->radio.wifi_channel =
            beerocks::WifiChannel(44, beerocks::FREQ_5G, beerocks::BANDWIDTH_80);

        auto remote         = m_db->m_agents.add(tlvf::mac_from_string(g_agent_mac));
        auto radio          = remote->radios.add(tlvf::mac_from_string(g_radio_mac_2));
        radio->wifi_channel = beerocks::WifiChannel(5, beerocks::FREQ_6G, beerocks::BANDWIDTH_80);
        target              = radio->bsses.add(tlvf::mac_from_string("46:55:66:77:00:04"), *radio);
        target->ssid        = g_ssid_1;
        target->enabled     = true;
        target->fronthaul   = true;

        receive(255);
    }

    void receive(uint64_t tsf)
    {
        // The AP manager copies the 802.11 field into sBeaconResponse11k, then
        // swaps that structure before queueing it for the response TLV.
        beerocks_message::sBeaconResponse11k params{};
        params.start_time = htole64(tsf);
        params.struct_swap();

        // Exercise the same fixed-size elements and zero MID emitted by the agent.
        response.reset();
        ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
        ASSERT_TRUE(tx.create(0, ieee1905_1::eMessageType::BEACON_METRICS_RESPONSE_MESSAGE));
        auto tlv = tx.addClass<Response>();
        ASSERT_TRUE(tlv);
        tlv->associated_sta_mac() = sta->mac;
        auto element              = tlv->create_measurement_report_list();
        ASSERT_TRUE(element);
        element->length()     = Report::get_initial_size() - 2;
        element->op_class()   = 133;
        element->channel()    = 7;
        element->bssid()      = target->bssid;
        element->rcpi()       = 127;
        element->rsni()       = 48;
        element->start_time() = params.start_time;
        ASSERT_TRUE(tlv->add_measurement_report_list(element));
        ASSERT_TRUE(tx.finalize());
        ieee1905_1::CmduMessageRx rx(bytes, tx.getMessageLength());
        ASSERT_TRUE(rx.parse());
        response = rx.getClass<Response>();
        ASSERT_TRUE(response);
        ASSERT_EQ(1, response->measurement_report_list_length());
    }

    Report &report() { return std::get<1>(response->measurement_report_list(0)); }
    const Station::sBeaconObservation *observe()
    {
        m_db->record_steering_beacon_metrics(sender, *response);
        return sta->get_steering_beacon_since({});
    }
};

TEST_F(DbBeaconObservation, accepts_remote_center_and_primary_but_not_overlapping_channels)
{
    const auto since = std::chrono::steady_clock::now();
    const auto *seen = observe();
    ASSERT_TRUE(seen);
    EXPECT_EQ(target->bssid, seen->bssid);
    EXPECT_EQ(133, seen->op_class);
    EXPECT_EQ(7, seen->channel);
    EXPECT_EQ(127, seen->rcpi);
    EXPECT_EQ(48, seen->rsni);
    EXPECT_EQ(255U, seen->tsf.start);
    EXPECT_EQ(seen, sta->get_steering_beacon_since(since));
    EXPECT_EQ(nullptr, sta->get_steering_beacon_since(seen->received + std::chrono::seconds(1)));

    ASSERT_NO_FATAL_FAILURE(receive(256));
    report().channel() = 5;
    EXPECT_EQ(7, observe()->channel); // class 133 needs the center
    report().op_class() = 81;
    EXPECT_EQ(133, observe()->op_class); // 2.4 GHz channel 5
    report().op_class() = 131;
    EXPECT_EQ(131, observe()->op_class);
    EXPECT_EQ(5, seen->channel);
    EXPECT_EQ(256U, seen->tsf.start);
}

TEST_F(DbBeaconObservation, rejects_unknown_or_unrelated_reports)
{
    m_db->record_steering_beacon_metrics(tlvf::mac_from_string(g_agent_mac), *response);
    EXPECT_FALSE(sta->get_steering_beacon_since({}));
    target->enabled = false;
    EXPECT_FALSE(observe());
    target->enabled = true;
    target->ssid    = "other";
    EXPECT_FALSE(observe());
    target->ssid     = g_ssid_1;
    report().bssid() = tlvf::mac_from_string(g_zero_mac);
    EXPECT_FALSE(observe());
    report().bssid()               = target->bssid;
    response->associated_sta_mac() = tlvf::mac_from_string(g_zero_mac);
    EXPECT_FALSE(observe());
}

TEST_F(DbBeaconObservation, rejects_unsuccessful_or_incomplete_measurements)
{
    response->reserved() = Report::BEACON_REPORT_RESP_NO_REPORT;
    EXPECT_FALSE(observe());
    response->reserved()            = Report::BEACON_REPORT_RESP_SUCCESS;
    report().measurement_req_mode() = 4;
    EXPECT_FALSE(observe());
    report().measurement_req_mode() = 0;
    report().rcpi()                 = beerocks::RCPI_INVALID;
    EXPECT_FALSE(observe());
    report().rcpi() = 120;
    --report().length();
    EXPECT_FALSE(observe());
    ++report().length();
    response->measurement_report_list_length() = 0;
    EXPECT_FALSE(observe());
}

TEST_F(DbBeaconObservation, same_bss_refresh_preserves_tsf_until_a_new_association)
{
    ASSERT_TRUE(observe());
    m_db->set_station_bss(sta, sta->get_bss());
    ASSERT_TRUE(sta->get_steering_beacon_since({}));
    ASSERT_NO_FATAL_FAILURE(receive(1));
    EXPECT_EQ(255U, observe()->tsf.start);

    // A join notification resets measurements even if the previous disconnect was missed.
    sta->clear_cross_rssi();
    EXPECT_FALSE(sta->get_steering_beacon_since({}));
    ASSERT_TRUE(observe());
    EXPECT_EQ(1U, sta->get_steering_beacon_since({})->tsf.start);
}

TEST_F(DbBeaconObservation, requires_advancing_parent_tsf_when_start_time_is_missing)
{
    receive(0);
    EXPECT_FALSE(observe());
    report().parent_tsf() = htonl(htole32(0xfffffff0));
    ASSERT_TRUE(observe());
    EXPECT_EQ(0xfffffff0U, observe()->tsf.parent);
    report().parent_tsf() = htonl(htole32(0x20));
    EXPECT_EQ(0x20U, observe()->tsf.parent);
    auto received = observe()->received;
    report().parent_tsf() = htonl(htole32(0xfffffff0));
    EXPECT_EQ(received, observe()->received);
    report().parent_tsf() = htonl(htole32(0x80000020));
    EXPECT_EQ(received, observe()->received);
    receive(42);
    EXPECT_EQ(42U, observe()->tsf.start);
    receive(0);
    report().parent_tsf() = htonl(htole32(0x30));
    EXPECT_EQ(42U, observe()->tsf.start);
}

TEST_F(DbBeaconObservation, duplicates_and_older_reports_do_not_refresh_the_observation)
{
    auto seen = observe();
    ASSERT_TRUE(seen);
    auto received   = seen->received;
    report().rcpi() = 180;
    EXPECT_EQ(received, observe()->received);
    ASSERT_NO_FATAL_FAILURE(receive(1));
    EXPECT_EQ(received, observe()->received);
    EXPECT_EQ(127, seen->rcpi);
    ASSERT_TRUE(m_db->set_sta_state(g_client_mac, beerocks::STATE_DISCONNECTED));
    EXPECT_FALSE(observe());
    ASSERT_TRUE(m_db->set_sta_state(g_client_mac, beerocks::STATE_CONNECTED));
    ASSERT_TRUE(observe());
    sta->set_bss(nullptr);
    EXPECT_FALSE(sta->get_steering_beacon_since({}));
}

TEST(BandPath, never_treats_six_as_two_point_four)
{
    using namespace beerocks;
    using namespace son;
    EXPECT_EQ(BandPath::PhyEstimate, band_path(FREQ_5G, FREQ_24G));
    EXPECT_EQ(BandPath::PhyEstimate, band_path(FREQ_24G, FREQ_5G));
    EXPECT_EQ(BandPath::Unsupported, band_path(FREQ_5G, FREQ_6G));
    EXPECT_EQ(BandPath::Unsupported, band_path(FREQ_6G, FREQ_5G));
    EXPECT_EQ(BandPath::Unsupported, band_path(FREQ_24G, FREQ_6G));
    EXPECT_EQ(BandPath::Unsupported, band_path(FREQ_5G, FREQ_UNKNOWN));
}

class Voluntary : public DbBeaconObservation {
protected:
    using Task            = son::VoluntarySteeringTask;
    using Message         = ieee1905_1::eMessageType;
    using BTM             = wfa_map::tlvSteeringBTMReport;
    const sMacAddr remote = tlvf::mac_from_string(g_agent_mac);
    std::shared_ptr<Agent::sRadio::sBss> source;
    Task::Clock::time_point now = Task::Clock::now();
    uint8_t output[512]{};
    ieee1905_1::CmduMessageTx tx{output, sizeof(output)};
    std::unique_ptr<Task> steering;
    uint16_t source_mid = 0, target_mid = 0, offer_mid = 0;
    unsigned queries = 0, reverse_queries = 0, offers = 0;
    uint64_t tsf          = 255;
    uint8_t source_rcpi   = 100;
    uint8_t primary_class = 131, target_class = 133, target_number = 7;
    bool same_agent = false;
    sMacAddr queried{};

    void SetUp() override
    {
        DbBeaconObservation::SetUp();
        source                                                 = sta->get_bss();
        source->enabled                                        = true;
        source->fronthaul                                      = true;
        m_master_conf.assoc_sta_link_metrics_inclusion_policy  = true;
        m_master_conf.scoring_enabled                          = true;
        m_master_conf.assoc_sta_traffic_stats_inclusion_policy = true;
        m_db->m_agents.get(sender)->onboarding = Agent::Onboarding::OPERATIONAL;
        // Match the gateway's wired path so only the radio scores differ.
        m_db->m_agents.get(remote)->backhaul.backhaul_iface_type = beerocks::IFACE_TYPE_ETHERNET;
        m_db->m_agents.get(remote)->onboarding = Agent::Onboarding::OPERATIONAL;
        start({});
    }

    void start(son::SteeringPolicy policy)
    {
        steering = std::make_unique<Task>(
            *m_db, tx,
            [this](const sMacAddr &agent) {
                capture(agent);
                return true;
            },
            [this] { return now; }, policy);
    }

    // Decode the wire messages rather than inspecting internal decision state.
    void capture(const sMacAddr &agent)
    {
        ASSERT_TRUE(son::allowed_controller_message(tx, true, m_db->m_scoring_mid));
        ASSERT_TRUE(tx.finalize());
        ieee1905_1::CmduMessageRx rx(output, tx.getMessageLength());
        ASSERT_TRUE(rx.parse());
        ASSERT_NE(0, rx.getMessageId());
        ASSERT_NE(UINT16_MAX, rx.getMessageId());
        switch (rx.getMessageType()) {
        case Message::AP_METRICS_QUERY_MESSAGE: {
            auto query = rx.getClass<wfa_map::tlvApMetricQuery>();
            ASSERT_TRUE(query);
            ASSERT_EQ(1, query->bssid_list_length());
            ASSERT_TRUE(agent == sender || agent == remote);
            auto &bssid = std::get<1>(query->bssid_list(0));
            EXPECT_EQ(bssid == source->bssid || same_agent ? sender : remote, agent);
            (bssid == source->bssid ? source_mid : target_mid) = rx.getMessageId();
            return;
        }
        case Message::BEACON_METRICS_QUERY_MESSAGE: {
            auto query = rx.getClass<wfa_map::tlvBeaconMetricsQuery>();
            ASSERT_TRUE(query);
            EXPECT_EQ(sta->mac, query->associated_sta_mac());
            queried = query->bssid();
            EXPECT_EQ(g_ssid_1, query->ssid_str());
            if (sta->get_bss() == target && !same_agent) {
                ++reverse_queries;
                EXPECT_EQ(remote, agent);
                EXPECT_EQ(source->bssid, queried);
                EXPECT_EQ(115, query->operating_class());
                EXPECT_EQ(source->radio.wifi_channel.get_channel(), query->channel_number());
                return;
            }
            ++queries;
            EXPECT_EQ(sender, agent);
            EXPECT_EQ(primary_class, query->operating_class());
            EXPECT_EQ(target->radio.wifi_channel.get_channel(), query->channel_number());
            return;
        }
        case Message::CLIENT_STEERING_REQUEST_MESSAGE: {
            ++offers;
            offer_mid = rx.getMessageId();
            EXPECT_EQ(sender, agent);
            using Request = wfa_map::tlvSteeringRequest;
            auto request  = rx.getClass<Request>();
            ASSERT_TRUE(request);
            EXPECT_EQ(source->bssid, request->bssid());
            EXPECT_EQ(Request::REQUEST_IS_A_STEERING_MANDATE_TO_TRIGGER_STEERING,
                      request->request_flags().request_mode);
            EXPECT_EQ(0, request->steering_opportunity_window_sec());
            EXPECT_EQ(0, request->request_flags().reserved);
            EXPECT_EQ(0, request->request_flags().btm_abridged_bit);
            EXPECT_EQ(0, request->request_flags().btm_disassociation_imminent_bit);
            EXPECT_EQ(0, request->btm_disassociation_timer_ms());
            ASSERT_EQ(1, request->sta_list_length());
            EXPECT_EQ(sta->mac, std::get<1>(request->sta_list(0)));
            ASSERT_EQ(1, request->target_bssid_list_length());
            auto &candidate = std::get<1>(request->target_bssid_list(0));
            EXPECT_EQ(target->bssid, candidate.target_bssid);
            EXPECT_EQ(target_class, candidate.target_bss_operating_class);
            EXPECT_EQ(target_number, candidate.target_bss_channel_number);
            return;
        }
        default:
            FAIL() << "Unexpected CMDU " << rx.getMessageType();
        }
    }

    void advance(int seconds)
    {
        now += std::chrono::seconds(seconds);
        steering->work();
    }

    void metrics(bool local, uint8_t load, uint32_t packets = 0, bool wrong_agent = false)
    {
        uint8_t buf[256]{};
        ieee1905_1::CmduMessageTx reply(buf, sizeof(buf));
        ASSERT_TRUE(
            reply.create(local ? source_mid : target_mid, Message::AP_METRICS_RESPONSE_MESSAGE));
        auto metric = reply.addClass<wfa_map::tlvApMetrics>();
        ASSERT_TRUE(metric);
        metric->bssid()               = local ? source->bssid : target->bssid;
        metric->channel_utilization() = load;
        ASSERT_TRUE(metric->alloc_estimated_service_info_field(3));
        if (local && source_rcpi) {
            auto link = reply.addClass<wfa_map::tlvAssociatedStaLinkMetrics>();
            ASSERT_TRUE(link && link->alloc_bssid_info_list(1));
            link->sta_mac()                       = sta->mac;
            auto &info                            = std::get<1>(link->bssid_info_list(0));
            info.bssid                            = source->bssid;
            info.sta_measured_uplink_rcpi_dbm_enc = source_rcpi;
        }
        if (packets) {
            auto stats = reply.addClass<wfa_map::tlvAssociatedStaTrafficStats>();
            ASSERT_TRUE(stats);
            stats->sta_mac()      = sta->mac;
            stats->packets_sent() = packets;
        }
        ASSERT_TRUE(reply.finalize());
        ieee1905_1::CmduMessageRx rx(buf, reply.getMessageLength());
        ASSERT_TRUE(rx.parse());
        steering->handle_ieee1905_1_msg((local || same_agent) != wrong_agent ? sender : remote, rx);
    }

    void sample(uint8_t rcpi = 100, uint8_t load = 185, uint8_t other = 75)
    {
        ASSERT_EQ(target->bssid, queried);
        metrics(true, load);
        metrics(false, other);
        receive(++tsf);
        report().rcpi()     = rcpi;
        report().op_class() = target_class;
        report().channel()  = target_number;
        m_db->record_steering_beacon_metrics(sender, *response, now + std::chrono::seconds(1));
        advance(10);
    }

    void offer()
    {
        advance(0);
        sample();
        sample();
        ASSERT_EQ(0U, offers);
        sample();
        ASSERT_EQ(3U, queries);
        ASSERT_EQ(1U, offers);
    }

    void btm(BTM::eBTMStatusCode status)
    {
        // Header, BTM report with an optional six-byte target, then the end-of-message TLV.
        const size_t frame_size = status == BTM::ACCEPT ? 33 : 27;
        uint8_t buf[34]{};
        buf[frame_size] = 0xa5;
        ieee1905_1::CmduMessageTx reply(buf, frame_size);
        ASSERT_TRUE(reply.create(1, Message::CLIENT_STEERING_BTM_REPORT_MESSAGE));
        auto report = reply.addClass<BTM>();
        ASSERT_TRUE(report);
        report->bssid()           = source->bssid;
        report->sta_mac()         = sta->mac;
        report->btm_status_code() = status;
        if (status == BTM::ACCEPT) {
            ASSERT_TRUE(report->set_target_bssid(target->bssid));
        }
        ASSERT_TRUE(reply.finalize());
        ASSERT_EQ(frame_size, reply.getMessageLength());
        EXPECT_EQ(0xa5, buf[frame_size]);
        ieee1905_1::CmduMessageRx rx(buf, reply.getMessageLength());
        ASSERT_TRUE(rx.parse());
        steering->handle_ieee1905_1_msg(sender, rx);
    }
};

TEST(SteeringPolicy, validates_relative_weights_and_gain)
{
    son::SteeringPolicy policy;
    EXPECT_TRUE(policy.load());
    EXPECT_EQ(100, policy.total());
    policy.weights = {0, 0, 0, 0, 0, 0};
    EXPECT_FALSE(policy.load());
    policy.weights.band = 1;
    EXPECT_EQ(60, policy.score({0, 0, 0, 60, 0, 0}));
    setenv("PRPLMESH_STEERING_preference_5g", "97", 1);
    EXPECT_TRUE(policy.load());
    EXPECT_EQ(97, policy.preference_5g);
    unsetenv("PRPLMESH_STEERING_preference_5g");
    for (auto invalid : {"", "0", "101", "-1", "25%", " 1", "999999999999"}) {
        setenv("PRPLMESH_STEERING_min_gain", invalid, 1);
        EXPECT_FALSE(policy.load());
    }
    unsetenv("PRPLMESH_STEERING_min_gain");
}

TEST_F(Voluntary, stale_inventory_cannot_reverse_a_fast_transition)
{
    ASSERT_EQ(sta, m_db->add_station(remote, sta->mac, target->bssid));
    const auto generation = sta->association_generation();
    EXPECT_FALSE(m_db->restore_station(sender, sta->mac, source->bssid));
    EXPECT_EQ(target, sta->get_bss());
    EXPECT_EQ(remote, sta->al_mac);
    EXPECT_EQ(generation, sta->association_generation());

    m_db->set_station_bss(sta, source);
    sta->al_mac = sender;
    sta->state = beerocks::STATE_DISCONNECTED;
    ASSERT_EQ(sta, m_db->restore_station(remote, sta->mac, target->bssid));
    EXPECT_EQ(target, sta->get_bss());
}

TEST_F(Voluntary, preference_can_move_an_idle_client_and_hysteresis_can_keep_it)
{
    advance(0);
    for (int i = 0; i < 3; ++i) {
        sample(100, 10, 10);
    }
    ASSERT_EQ(1U, offers);
    btm(BTM::REJECT_INSUFFICIENT_CAPACITY);
    advance(301);
    // Previous refusal costs five points for this client and target.
    for (int i = 0; i < 3; ++i) {
        sample(100, 10, 10);
        advance(10);
    }
    EXPECT_EQ(1U, offers);
}

TEST_F(Voluntary, refuses_missing_and_invalid_source_link_metrics)
{
    for (auto invalid : {0, 220, 255}) {
        source_rcpi = invalid;
        advance(10);
        sample();
        EXPECT_FALSE(m_db->is_steering_candidate(sta->mac));
    }
    EXPECT_EQ(0U, offers);
}

TEST_F(Voluntary, evaluates_all_destinations_and_confirms_the_strongest_again)
{
    auto first = target;
    auto other = target->radio.bsses.add(tlvf::mac_from_string("46:55:66:77:00:05"), target->radio);
    other->ssid    = g_ssid_1;
    other->enabled = other->fronthaul = true;
    advance(0);
    sample(127);
    target = other;
    sample(85);
    target = first;
    sample(127);
    sample(127);
    ASSERT_EQ(0U, offers);
    sample(127);
    EXPECT_EQ(1U, offers);
}

TEST_F(Voluntary, later_destination_can_win_even_when_first_clears_the_margin)
{
    auto other = target->radio.bsses.add(tlvf::mac_from_string("46:55:66:77:00:05"), target->radio);
    other->ssid    = g_ssid_1;
    other->enabled = other->fronthaul = true;
    advance(0);
    sample(85);
    target = other;
    sample(127);
    sample(127);
    ASSERT_EQ(0U, offers);
    sample(127);
    EXPECT_EQ(1U, offers);
}

TEST_F(Voluntary, never_steers_below_the_configured_gain)
{
    son::SteeringPolicy policy;
    policy.min_gain = 7;
    start(policy);
    for (int i = 0; i < 3; ++i) {
        advance(10);
        sample(100, 10, 10);
        EXPECT_FALSE(m_db->is_steering_candidate(sta->mac));
    }
    EXPECT_EQ(0U, offers);
}

TEST_F(Voluntary, two_point_four_to_six_distinguishes_overlapping_channel_numbers)
{
    using namespace beerocks;
    source->radio.wifi_channel = WifiChannel(5, FREQ_24G, BANDWIDTH_20);
    ASSERT_NO_FATAL_FAILURE(offer());
}

TEST_F(Voluntary, two_point_four_to_five_between_eligible_fronthauls)
{
    using namespace beerocks;
    target->radio.wifi_channel = source->radio.wifi_channel;
    source->radio.wifi_channel = WifiChannel(1, FREQ_24G, BANDWIDTH_20);
    primary_class = 115;
    target_class  = 128;
    target_number = 42;
    ASSERT_NO_FATAL_FAILURE(offer());
}

TEST_F(Voluntary, six_to_two_point_four_when_airtime_is_the_only_weight)
{
    using namespace beerocks;
    source->radio.wifi_channel = target->radio.wifi_channel;
    target->radio.wifi_channel = WifiChannel(5, FREQ_24G, BANDWIDTH_20);
    primary_class = target_class = 81;
    target_number = 5;
    son::SteeringPolicy policy;
    policy.weights = {0, 1, 0, 0, 0, 0};
    start(policy);
    ASSERT_NO_FATAL_FAILURE(offer());
}

TEST_F(Voluntary, weights_allow_a_return_from_six_to_five)
{
    using namespace beerocks;
    std::swap(source->radio.wifi_channel, target->radio.wifi_channel);
    primary_class = 115;
    target_class  = 128;
    target_number = 42;
    son::SteeringPolicy policy;
    policy.weights       = {0, 0, 0, 1, 0, 0};
    policy.preference_5g = 90;
    policy.preference_6g = 30;
    start(policy);
    ASSERT_NO_FATAL_FAILURE(offer());
}

TEST_F(Voluntary, two_point_four_on_the_same_agent_uses_independent_metrics)
{
    using namespace beerocks;
    auto radio = m_db->m_agents.get(sender)->radios.add(tlvf::mac_from_string("42:55:66:77:00:07"));
    radio->wifi_channel = WifiChannel(5, FREQ_24G, BANDWIDTH_20);
    target              = radio->bsses.add(tlvf::mac_from_string("46:55:66:77:00:06"), *radio);
    target->ssid        = g_ssid_1;
    target->enabled = target->fronthaul = true;
    sta->selected_bands = FREQ_24G;
    same_agent          = true;
    primary_class = target_class = 81;
    target_number                = 5;
    son::SteeringPolicy policy;
    policy.weights = {0, 1, 0, 0, 0, 0};
    start(policy);
    ASSERT_NO_FATAL_FAILURE(offer());
    EXPECT_NE(source_mid, target_mid);
}

TEST_F(Voluntary, matches_primary_and_numbered_vaps_by_complete_interface_name)
{
    m_master_conf.load_steer_on_vaps = "wlan0,wlan1.1";
    source->radio.iface_name         = "wlan1";
    target->radio.iface_name         = "wlan0";
    EXPECT_FALSE(m_db->is_vap_on_steer_list(target->bssid)); // No VAP list received yet.
    target->update_vap_id(0);
    EXPECT_TRUE(m_db->is_vap_on_steer_list(source->bssid));
    EXPECT_TRUE(m_db->is_vap_on_steer_list(target->bssid));
    m_master_conf.load_steer_on_vaps = "wlan0.01,wlan1.10";
    EXPECT_FALSE(m_db->is_vap_on_steer_list(source->bssid));
    EXPECT_FALSE(m_db->is_vap_on_steer_list(target->bssid));
    m_master_conf.load_steer_on_vaps = "wlan0.0,wlan1";
    EXPECT_FALSE(m_db->is_vap_on_steer_list(source->bssid)); // VAP 1 is not the primary.
    EXPECT_TRUE(m_db->is_vap_on_steer_list(target->bssid));
    target->radio.iface_name.clear();
    EXPECT_FALSE(m_db->is_vap_on_steer_list(target->bssid));
    target->radio.iface_name         = "phy0-ap0";
    m_master_conf.load_steer_on_vaps = "phy0-ap0,wlan1.1";
    ASSERT_NO_FATAL_FAILURE(offer());
}

TEST_F(Voluntary, disabled_or_missing_traffic_policy_does_not_probe)
{
    m_master_conf.scoring_enabled = false;
    advance(0);
    m_master_conf.scoring_enabled                          = true;
    m_master_conf.assoc_sta_traffic_stats_inclusion_policy = false;
    advance(10);
    EXPECT_EQ(0U, queries);
    EXPECT_FALSE(m_db->is_steering_candidate(sta->mac));
    m_master_conf.assoc_sta_traffic_stats_inclusion_policy = true;
    advance(10);
    ASSERT_EQ(1U, queries);
    EXPECT_TRUE(m_db->is_steering_candidate(sta->mac));
    sample();
    sample();
    m_master_conf.scoring_enabled = false;
    sample();
    EXPECT_EQ(0U, offers);
    EXPECT_FALSE(m_db->is_steering_candidate(sta->mac));
}

TEST_F(Voluntary, requires_operational_source_and_client_permission)
{
    auto agent         = m_db->m_agents.get(sender);
    agent->onboarding = Agent::Onboarding::DISCOVERED;
    advance(0);
    agent->onboarding = Agent::Onboarding::OPERATIONAL;
    sta->selected_bands = beerocks::FREQ_5G;
    advance(10);
    sta->selected_bands = beerocks::FREQ_UNKNOWN;
    sta->confined       = true;
    advance(10);
    sta->confined = false;
    agent->disallowed_btm_steering_stations.add(sta);
    advance(10);
    agent->disallowed_btm_steering_stations.clear();
    target->is_vbss = true;
    advance(10);
    EXPECT_EQ(0U, queries);
    EXPECT_EQ(0U, offers);
}

TEST_F(Voluntary, requires_two_operational_agents_and_eligible_fronthaul_bsses)
{
    target->fronthaul = false;
    advance(0);
    target->fronthaul = true;
    source->fronthaul = false;
    advance(10);
    source->fronthaul = true;
    m_db->m_agents.get(remote)->onboarding = Agent::Onboarding::WAIT_RESULT;
    advance(10);
    EXPECT_EQ(0U, queries);
    EXPECT_EQ(0U, offers);
}

TEST_F(Voluntary, cycles_through_clients_and_ignores_late_measurements)
{
    auto first     = sta;
    auto second    = m_db->m_stations.add(tlvf::mac_from_string(g_affiliated_sta_mac));
    second->state  = beerocks::STATE_CONNECTED;
    second->al_mac = sender;
    m_db->set_station_bss(second, source);
    advance(0);
    ASSERT_EQ(1U, queries);
    EXPECT_TRUE(m_db->is_steering_candidate(first->mac));
    EXPECT_FALSE(m_db->is_steering_candidate(second->mac));
    uint16_t old_mid = source_mid;
    sta              = second;
    advance(10); // No response from the first station.
    ASSERT_EQ(2U, queries);
    EXPECT_FALSE(m_db->is_steering_candidate(first->mac));
    EXPECT_TRUE(m_db->is_steering_candidate(second->mac));
    source_mid = old_mid;
    metrics(true, 190);
    metrics(false, 50);
    receive(++tsf);
    m_db->record_steering_beacon_metrics(sender, *response, now + std::chrono::seconds(1));
    sta = first;
    advance(10); // The stale source metric cannot complete the second station's round.
    ASSERT_EQ(3U, queries);
    EXPECT_TRUE(m_db->is_steering_candidate(first->mac));
    EXPECT_FALSE(m_db->is_steering_candidate(second->mac));
    EXPECT_EQ(0U, offers);
}

TEST_F(Voluntary, refusal_and_reassociation_do_not_block_another_client)
{
    auto first = sta;
    ASSERT_NO_FATAL_FAILURE(offer());
    btm(BTM::REJECT_INSUFFICIENT_CAPACITY);
    EXPECT_FALSE(m_db->is_steering_candidate(first->mac));
    EXPECT_TRUE(m_db->matches_steering_offer(first->mac, sender, source->bssid));
    EXPECT_FALSE(m_db->matches_steering_offer(first->mac, remote, source->bssid));
    EXPECT_FALSE(m_db->matches_steering_offer(first->mac, sender, target->bssid));
    ASSERT_TRUE(m_db->remove_sta(first->mac));
    first         = m_db->m_stations.add(first->mac);
    first->al_mac = sender;
    first->state  = beerocks::STATE_CONNECTED;
    m_db->set_station_bss(first, source);
    sta         = m_db->m_stations.add(tlvf::mac_from_string(g_affiliated_sta_mac));
    sta->al_mac = sender;
    sta->state  = beerocks::STATE_CONNECTED;
    m_db->set_station_bss(sta, source);
    advance(10);
    EXPECT_TRUE(m_db->is_steering_candidate(sta->mac));
    sample();
    sample();
    sample();
    ASSERT_EQ(2U, offers);
    btm(BTM::REJECT_INSUFFICIENT_CAPACITY);
    advance(220);
    EXPECT_EQ(6U, queries);
    sta = first;
    advance(40);
    EXPECT_EQ(7U, queries);
    EXPECT_TRUE(m_db->is_steering_candidate(first->mac));
}

TEST_F(Voluntary, missing_response_releases_reservation_and_rotates_to_another_bss)
{
    auto first = target;
    auto other = target->radio.bsses.add(tlvf::mac_from_string("46:55:66:77:00:05"), target->radio);
    other->ssid      = g_ssid_1;
    other->enabled   = true;
    other->fronthaul = true;
    advance(0);
    ASSERT_EQ(1U, queries);
    advance(10);
    EXPECT_TRUE(m_db->is_steering_candidate(sta->mac));
    target = other;
    ASSERT_EQ(2U, queries);
    sample();
    sample();
    target->enabled = false;
    sample();
    EXPECT_EQ(0U, offers);
    EXPECT_FALSE(m_db->is_steering_candidate(sta->mac));
    target = first;
    advance(10);
    EXPECT_EQ(5U, queries);
}

TEST_F(Voluntary, restarts_on_weak_or_incomplete_round_and_same_bss_rejoin)
{
    advance(0);
    sample();
    sample(69);
    advance(10);
    sample();
    sample(100, 185, 0);
    advance(10);
    sample();
    sample(100, 100, 200);
    advance(10);
    sample();
    metrics(true, 185);
    metrics(false, 75, 0, true);
    receive(++tsf);
    m_db->record_steering_beacon_metrics(sender, *response, now + std::chrono::seconds(1));
    advance(10);
    advance(10);
    sample();
    sample();
    sta->clear_cross_rssi();
    sample();
    advance(10);
    sample();
    sample();
    EXPECT_EQ(0U, offers);
    sample();
    EXPECT_EQ(1U, offers);
}

TEST_F(Voluntary, no_reuse_of_old_beacon_or_previous_channel)
{
    advance(0);
    sample();
    sample();
    metrics(true, 185);
    metrics(false, 75);
    advance(10);
    advance(10);
    sample();
    sample();
    target->radio.wifi_channel =
        beerocks::WifiChannel(21, beerocks::FREQ_6G, beerocks::BANDWIDTH_80);
    advance(10);
    EXPECT_EQ(0U, offers);
}

TEST_F(Voluntary, ignores_temporary_channel_and_stale_round)
{
    advance(0);
    sample();
    sample();
    auto &channel = target->radio.wifi_channel;
    channel       = beerocks::WifiChannel(21, beerocks::FREQ_6G, beerocks::BANDWIDTH_80);
    metrics(true, 185);
    metrics(false, 75);
    receive(++tsf);
    report().channel() = 23;
    m_db->record_steering_beacon_metrics(sender, *response, now + std::chrono::seconds(1));
    channel = beerocks::WifiChannel(5, beerocks::FREQ_6G, beerocks::BANDWIDTH_80);
    advance(10);
    advance(10);
    sample();
    sample();
    metrics(true, 185);
    metrics(false, 75);
    receive(++tsf);
    m_db->record_steering_beacon_metrics(sender, *response, now + std::chrono::seconds(1));
    advance(20);
    EXPECT_EQ(0U, offers);
}

TEST_F(Voluntary, matches_steering_error_to_source_mid_and_station)
{
    ASSERT_NO_FATAL_FAILURE(offer());
    ASSERT_NE(0, offer_mid);
    EXPECT_EQ(0, m_db->m_scoring_mid);
    auto ack = [&](const sMacAddr &agent, uint16_t mid, const sMacAddr &station, bool missing) {
        uint8_t bytes[128]{};
        ieee1905_1::CmduMessageTx reply(bytes, sizeof(bytes));
        ASSERT_TRUE(reply.create(mid, Message::ACK_MESSAGE));
        if (missing) {
            using Error = wfa_map::tlvErrorCode;
            auto error  = reply.addClass<Error>();
            ASSERT_TRUE(error);
            error->reason_code() = Error::STA_NOT_ASSOCIATED_WITH_ANY_BSS_OPERATED_BY_THE_AGENT;
            error->sta_mac()     = station;
        }
        ASSERT_TRUE(reply.finalize());
        ieee1905_1::CmduMessageRx rx(bytes, reply.getMessageLength());
        ASSERT_TRUE(rx.parse());
        steering->handle_ieee1905_1_msg(agent, rx);
    };
    ack(sender, offer_mid, sta->mac, false);
    ack(sender, offer_mid + 1, sta->mac, true);
    ack(remote, offer_mid, sta->mac, true);
    ack(sender, offer_mid, remote, true);
    EXPECT_TRUE(m_db->is_steering_candidate(sta->mac));
    ack(sender, offer_mid, sta->mac, true);
    EXPECT_FALSE(m_db->is_steering_candidate(sta->mac));
    EXPECT_EQ(0U, steering->successes());
    advance(299);
    EXPECT_EQ(3U, queries);
}

TEST_F(Voluntary, refusal_is_not_a_legacy_failure_and_starts_cooldown)
{
    ASSERT_NO_FATAL_FAILURE(offer());
    btm(BTM::REJECT_STA_BSS_CANDIDATE_LIST_PROVIDED);
    EXPECT_FALSE(m_db->is_steering_candidate(sta->mac));
    advance(299);
    EXPECT_EQ(3U, queries);
    EXPECT_EQ(0U, steering->successes());
    EXPECT_EQ(0, sta->steer_attempts->failed_6ghz_steer_attempts);
    EXPECT_TRUE(sta->supports_6ghz);
    EXPECT_EQ(source, sta->get_bss());
    advance(10);
    EXPECT_EQ(4U, queries);
}

TEST_F(Voluntary, accepted_without_reassociation_times_out)
{
    ASSERT_NO_FATAL_FAILURE(offer());
    btm(BTM::ACCEPT);
    advance(31);
    advance(290);
    EXPECT_EQ(3U, queries);
    EXPECT_EQ(0U, steering->successes());
}

TEST_F(Voluntary, late_roam_starts_a_new_cooldown_on_return_without_counting_a_success)
{
    ASSERT_NO_FATAL_FAILURE(offer());
    advance(31);
    m_db->set_station_bss(sta, target);
    sta->al_mac = remote;
    advance(310);
    EXPECT_EQ(1U, reverse_queries);
    m_db->set_station_bss(sta, source);
    sta->al_mac = sender;
    advance(10);
    advance(290);
    EXPECT_EQ(3U, queries);
    EXPECT_EQ(0U, steering->successes());
    advance(10);
    EXPECT_EQ(4U, queries);
}

TEST_F(Voluntary, requires_two_distinct_target_traffic_samples_and_cools_down_on_return)
{
    ASSERT_NO_FATAL_FAILURE(offer());
    btm(BTM::ACCEPT);
    m_db->set_station_bss(sta, target);
    sta->al_mac = remote;
    advance(3);
    metrics(false, 65, 123);
    metrics(false, 65, 124); // same MID
    advance(3);
    metrics(false, 65, 123);
    advance(3);
    metrics(false, 65, 125, true);
    EXPECT_EQ(0U, steering->successes());
    metrics(false, 65, 125);
    EXPECT_EQ(1U, steering->successes());
    advance(301);
    EXPECT_EQ(1U, reverse_queries);
    m_db->set_station_bss(sta, source);
    sta->al_mac = sender;
    advance(10);
    advance(290);
    EXPECT_EQ(3U, queries);
}

class DbTestRadio1StaMld : public ::DbTestRadio1Sta1 {

protected:
    void SetUp() override
    {
        DbTestRadio1Sta1::SetUp();

        auto agent = m_db->m_agents.get(tlvf::mac_from_string(g_bridge_mac));
        ASSERT_TRUE(agent);

        auto &ap_mld = agent->ap_mlds[tlvf::mac_from_string(g_ap_mld_mac)];
        auto sta_mld = ap_mld.sta_mlds.add(tlvf::mac_from_string(g_client_mac));
        ASSERT_TRUE(sta_mld);
        sta_mld->dm_path = g_sta_mld_path;

        auto affiliated_sta = sta_mld->affiliated_stas.add(tlvf::mac_from_string(g_client_mac));
        ASSERT_TRUE(affiliated_sta);
        affiliated_sta->bssid   = tlvf::mac_from_string(g_bssid_1);
        affiliated_sta->dm_path = g_affiliated_sta_path;

        affiliated_sta = sta_mld->affiliated_stas.add(tlvf::mac_from_string(g_affiliated_sta_mac));
        ASSERT_TRUE(affiliated_sta);
        affiliated_sta->bssid   = tlvf::mac_from_string(g_bssid_1);
        affiliated_sta->dm_path = g_affiliated_sta_path_2;
    }
};

class DbTestInterface1 : public ::DbTest {

protected:
    void SetUp() override
    {
        DbTest::SetUp();

        // expectations for interface creation
        EXPECT_CALL(*m_ambiorix, add_instance(std::string(g_device_path) + ".1.Interface"))
            .WillOnce(Return(std::string(g_interface_path_1)))
            .WillOnce(Return(std::string(g_interface_path_2)));

        EXPECT_CALL(*m_ambiorix,
                    set(std::string(g_interface_path_1), "MACAddress",
                        Matcher<const sMacAddr &>(tlvf::mac_from_string(g_interface_mac_1))))
            .WillRepeatedly(Return(true));

        EXPECT_CALL(*m_ambiorix,
                    set(std::string(g_interface_path_2), "MACAddress",
                        Matcher<const sMacAddr &>(tlvf::mac_from_string(g_interface_mac_2))))
            .WillRepeatedly(Return(true));

        EXPECT_CALL(*m_ambiorix, create_transaction(g_interface_path_1))
            .WillOnce(Invoke(dummy_transaction));
        EXPECT_CALL(*m_ambiorix, create_transaction(g_interface_path_2))
            .WillOnce(Invoke(dummy_transaction));

        //prepare scenario
        EXPECT_TRUE(m_db->add_interface(
            tlvf::mac_from_string(g_bridge_mac), tlvf::mac_from_string(g_interface_mac_1),
            ieee1905_1::eMediaType::IEEE_802_3AB_GIGABIT_ETHERNET, "Up", "eth0"));
        EXPECT_TRUE(m_db->add_interface(
            tlvf::mac_from_string(g_bridge_mac), tlvf::mac_from_string(g_interface_mac_2),
            ieee1905_1::eMediaType::IEEE_802_3AB_GIGABIT_ETHERNET, "Up", "eth1"));
    }
};

void expect_scan_result(const std::shared_ptr<StrictMock<beerocks::nbapi::AmbiorixMock>> &ambiorix,
                        const std::string &radio_path, uint32_t scan_result_index,
                        const std::string &timestamp, bool existing = false)
{
    constexpr uint8_t operating_class = 115;
    constexpr uint8_t channel         = 36;

    const auto scan_result_path = radio_path + ".ScanResult." + std::to_string(scan_result_index);
    const auto op_class_path    = scan_result_path + ".OpClassScan.1";
    const auto channel_path     = op_class_path + ".ChannelScan.1";

    EXPECT_CALL(*ambiorix,
                get_instance_index(radio_path + ".ScanResult.[TimeStamp == '%s'].", timestamp))
        .WillOnce(Return(existing ? scan_result_index : 0));
    if (!existing) {
        EXPECT_CALL(*ambiorix, add_instance(radio_path + ".ScanResult"))
            .WillOnce(Return(scan_result_path));
        EXPECT_CALL(*ambiorix,
                    set(scan_result_path, "TimeStamp", Matcher<const std::string &>(timestamp)))
            .WillOnce(Return(true));
    }

    EXPECT_CALL(*ambiorix,
                get_instance_index(scan_result_path + ".OpClassScan.[OperatingClass == '%s'].",
                                   std::to_string(operating_class)))
        .WillOnce(Return(existing ? 1 : 0));
    if (!existing) {
        EXPECT_CALL(*ambiorix, add_instance(scan_result_path + ".OpClassScan"))
            .WillOnce(Return(op_class_path));
    }
    EXPECT_CALL(*ambiorix,
                set(op_class_path, "OperatingClass", Matcher<const uint8_t &>(operating_class)))
        .WillOnce(Return(true));

    EXPECT_CALL(*ambiorix, get_instance_index(op_class_path + ".ChannelScan.[Channel == '%s'].",
                                              std::to_string(channel)))
        .WillOnce(Return(existing ? 1 : 0));
    if (!existing) {
        EXPECT_CALL(*ambiorix, add_instance(op_class_path + ".ChannelScan"))
            .WillOnce(Return(channel_path));
    }
    EXPECT_CALL(*ambiorix, create_transaction(channel_path)).WillOnce(Invoke(dummy_transaction));
}

bool add_scan_result(const std::shared_ptr<son::db> &database, const std::string &timestamp)
{
    return database->dm_add_scan_result(tlvf::mac_from_string(g_radio_mac_1), 115, 36, 90, 50, {},
                                        timestamp);
}

class DbTestFullScanHistory : public DbTestRadio1 {
protected:
    static std::string timestamp(uint32_t index)
    {
        return "2026-07-11T12:0" + std::to_string(index) + ":00Z";
    }

    void SetUp() override
    {
        DbTestRadio1::SetUp();
        for (uint32_t index = 1; index <= 5; ++index) {
            expect_scan_result(m_ambiorix, g_radio_path_1, index, timestamp(index));
            ASSERT_TRUE(add_scan_result(m_db, timestamp(index)));
        }
    }

    void add_sixth_scan_result()
    {
        EXPECT_CALL(*m_ambiorix, remove_instance(g_radio_path_1 + ".ScanResult", 1))
            .WillOnce(Return(true));
        expect_scan_result(m_ambiorix, g_radio_path_1, 6, timestamp(6));
        EXPECT_TRUE(add_scan_result(m_db, timestamp(6)));
    }
};

TEST_F(DbTestFullScanHistory, dm_scan_result_for_unknown_radio_preserves_history)
{
    EXPECT_TRUE(m_db->dm_add_scan_result(tlvf::mac_from_string(g_radio_mac_2), 115, 36, 90, 50, {},
                                         timestamp(6)));

    add_sixth_scan_result();
}

TEST_F(DbTestFullScanHistory, dm_scan_result_without_radio_path_preserves_history)
{
    const auto radio_mac = tlvf::mac_from_string(g_radio_mac_2);
    EXPECT_CALL(*m_ambiorix, add_instance(std::string(g_device_path) + ".1.Radio"))
        .WillOnce(Return(std::string{}));
    ASSERT_FALSE(m_db->add_radio(radio_mac, tlvf::mac_from_string(g_bridge_mac)));
    ASSERT_NE(m_db->get_radio_by_uid(radio_mac), nullptr);
    ASSERT_TRUE(m_db->get_radio_data_model_path(radio_mac).empty());

    EXPECT_TRUE(m_db->dm_add_scan_result(radio_mac, 115, 36, 90, 50, {}, timestamp(6)));

    add_sixth_scan_result();
}

TEST_F(DbTestFullScanHistory, dm_scan_result_updates_preserve_history_and_fifo)
{
    // Updating either the oldest or another result must not evict or recreate it.
    for (uint32_t index : {1U, 3U}) {
        expect_scan_result(m_ambiorix, g_radio_path_1, index, timestamp(index), true);
        ASSERT_TRUE(add_scan_result(m_db, timestamp(index)));
    }

    add_sixth_scan_result();
}

TEST_F(DbTestFullScanHistory, dm_new_scan_result_evicts_only_oldest_history)
{
    add_sixth_scan_result();
}

TEST_F(DbTestFullScanHistory, dm_scan_result_eviction_failure_preserves_history)
{
    EXPECT_CALL(*m_ambiorix, get_instance_index(g_radio_path_1 + ".ScanResult.[TimeStamp == '%s'].",
                                                timestamp(6)))
        .WillOnce(Return(0));
    EXPECT_CALL(*m_ambiorix, remove_instance(g_radio_path_1 + ".ScanResult", 1))
        .WillOnce(Return(false));
    EXPECT_FALSE(add_scan_result(m_db, timestamp(6)));

    add_sixth_scan_result();
}

TEST_F(DbTest, dm_should_have_controller_bridge)
{
    EXPECT_TRUE(m_db->get_agent(tlvf::mac_from_string(g_bridge_mac)));
}

TEST_F(DbTest, dm_should_replace_device_ssid_to_vid_mapping)
{
    const auto agent = m_db->get_agent(tlvf::mac_from_string(g_bridge_mac));
    ASSERT_TRUE(agent);

    const auto mapping_path  = agent->dm_path + ".SSIDtoVIDMapping";
    const auto instance_path = mapping_path + ".1";
    son::wireless_utils::sTrafficSeparationSsid mapping;
    mapping.ssid    = "guest";
    mapping.vlan_id = 20;

    EXPECT_CALL(*m_ambiorix, remove_all_instances(mapping_path)).WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, add_instance(mapping_path)).WillOnce(Return(instance_path));
    EXPECT_CALL(*m_ambiorix, create_transaction(instance_path)).WillOnce(Invoke(dummy_transaction));

    EXPECT_TRUE(m_db->dm_clear_device_ssid_to_vid_map(*agent));
    EXPECT_TRUE(m_db->dm_set_device_ssid_to_vid_map(*agent, mapping));
}

TEST_F(DbTest, dm_should_report_failure_clearing_device_ssid_to_vid_mapping)
{
    const auto agent = m_db->get_agent(tlvf::mac_from_string(g_bridge_mac));
    ASSERT_TRUE(agent);

    const auto mapping_path = agent->dm_path + ".SSIDtoVIDMapping";
    EXPECT_CALL(*m_ambiorix, remove_all_instances(mapping_path)).WillOnce(Return(false));

    EXPECT_FALSE(m_db->dm_clear_device_ssid_to_vid_map(*agent));
}

TEST_F(DbTestRadio1, dm_remove_radio_prunes_scan_result_history_before_index_reuse)
{
    for (uint32_t index = 1; index <= 5; ++index) {
        const auto timestamp = "2026-07-11T10:0" + std::to_string(index) + ":00Z";
        expect_scan_result(m_ambiorix, g_radio_path_1, index, timestamp);
        EXPECT_TRUE(add_scan_result(m_db, timestamp));
    }

    auto radio = m_db->get_radio_by_uid(tlvf::mac_from_string(g_radio_mac_1));
    ASSERT_NE(radio, nullptr);
    EXPECT_CALL(*m_ambiorix, remove_instance(std::string(g_device_path) + ".1.Radio", 1))
        .WillOnce(Return(true));
    EXPECT_TRUE(m_db->dm_remove_radio(*radio));

    EXPECT_CALL(*m_ambiorix, add_instance(std::string(g_device_path) + ".1.Radio"))
        .WillOnce(Return(g_radio_path_1));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_radio_path_1))
        .WillOnce(Invoke(dummy_transaction));
    EXPECT_TRUE(
        m_db->add_radio(tlvf::mac_from_string(g_radio_mac_1), tlvf::mac_from_string(g_bridge_mac)));

    const std::string timestamp = "2026-07-11T10:06:00Z";
    expect_scan_result(m_ambiorix, g_radio_path_1, 1, timestamp);
    EXPECT_TRUE(add_scan_result(m_db, timestamp));
}

TEST_F(DbTestRadio1, dm_remove_device_prunes_scan_result_history_before_index_reuse)
{
    for (uint32_t index = 1; index <= 5; ++index) {
        const auto timestamp = "2026-07-11T11:0" + std::to_string(index) + ":00Z";
        expect_scan_result(m_ambiorix, g_radio_path_1, index, timestamp);
        EXPECT_TRUE(add_scan_result(m_db, timestamp));
    }

    EXPECT_CALL(*m_ambiorix, remove_instance(g_device_path, 1)).WillOnce(Return(true));
    EXPECT_TRUE(m_db->remove_agent(tlvf::mac_from_string(g_bridge_mac)));

    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_bridge_mac))
        .WillOnce(Return(0))
        .RetiresOnSaturation();
    EXPECT_CALL(*m_ambiorix, add_instance(g_device_path))
        .WillOnce(Return(std::string(g_device_path) + ".1"));
    EXPECT_CALL(*m_ambiorix, set(std::string(g_device_path) + ".1", "ID",
                                 Matcher<const sMacAddr &>(tlvf::mac_from_string(g_bridge_mac))))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_device_path_multiapcaps))
        .WillOnce(Invoke(dummy_transaction));
    EXPECT_CALL(*m_ambiorix, set(std::string(g_device_path) + ".1", "CollectionInterval",
                                 Matcher<const uint32_t &>(_)))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, set(std::string(g_device_path) + ".1.MultiAPDevice", "ManufacturerOUI",
                                 Matcher<const std::string &>(g_bridge_oui)))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, create_transaction(std::string(g_device_path) + ".1.MultiAPDevice"))
        .WillOnce(Invoke(dummy_transaction));
    ASSERT_NE(m_db->add_gateway(tlvf::mac_from_string(g_bridge_mac)), nullptr);

    EXPECT_CALL(*m_ambiorix, add_instance(std::string(g_device_path) + ".1.Radio"))
        .WillOnce(Return(g_radio_path_1));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_radio_path_1))
        .WillOnce(Invoke(dummy_transaction));
    EXPECT_TRUE(
        m_db->add_radio(tlvf::mac_from_string(g_radio_mac_1), tlvf::mac_from_string(g_bridge_mac)));

    const std::string timestamp = "2026-07-11T11:06:00Z";
    expect_scan_result(m_ambiorix, g_radio_path_1, 1, timestamp);
    EXPECT_TRUE(add_scan_result(m_db, timestamp));
}

TEST_F(DbTest, test_add_node_radio)
{
    const std::string radio_path = std::string(g_device_path) + ".1.Radio";

    //radio node and path may not exist
    EXPECT_FALSE(m_db->get_radio_by_uid(tlvf::mac_from_string(g_radio_mac_1)));

    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_bridge_mac)).WillRepeatedly(Return(1));
    EXPECT_CALL(*m_ambiorix, add_instance(std::string(radio_path)))
        .WillOnce(Return(std::string(radio_path) + ".1"));
    EXPECT_CALL(*m_ambiorix, create_transaction(std::string(radio_path) + ".1"))
        .WillOnce(Invoke(dummy_transaction));

    //add radio node
    EXPECT_TRUE(
        m_db->add_radio(tlvf::mac_from_string(g_radio_mac_1), tlvf::mac_from_string(g_bridge_mac)));

    //radio node and path must exist
    EXPECT_TRUE(m_db->get_radio_by_uid(tlvf::mac_from_string(g_radio_mac_1)));
    EXPECT_EQ(std::string(radio_path) + ".1",
              m_db->get_radio_data_model_path(tlvf::mac_from_string(g_radio_mac_1)));
}

TEST_F(DbTest, test_add_vap)
{
    const std::string radio_path = std::string(g_device_path) + ".1.Radio";
    const std::string bss_path   = radio_path + ".1.BSS";

    //device always exists
    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_bridge_mac)).WillRepeatedly(Return(1));

    //BSS node and path may not exist
    EXPECT_FALSE(m_db->get_radio_by_uid(tlvf::mac_from_string(g_radio_mac_1)));

    //expectations for add_radio
    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_radio_mac_1)).WillRepeatedly(Return(1));
    EXPECT_CALL(*m_ambiorix, add_instance(std::string(radio_path)))
        .WillOnce(Return(std::string(radio_path) + ".1"));
    EXPECT_CALL(*m_ambiorix, create_transaction(std::string(radio_path) + ".1"))
        .WillOnce(Invoke(dummy_transaction));

    //prepare scenario
    EXPECT_TRUE(
        m_db->add_radio(tlvf::mac_from_string(g_radio_mac_1), tlvf::mac_from_string(g_bridge_mac)));
    EXPECT_TRUE(m_db->get_radio_by_uid(tlvf::mac_from_string(g_radio_mac_1)));
    EXPECT_EQ(std::string(radio_path) + ".1",
              m_db->get_radio_data_model_path(tlvf::mac_from_string(g_radio_mac_1)));

    //expectations for add_bss
    EXPECT_CALL(*m_ambiorix, add_instance(bss_path)).WillOnce(Return(bss_path + ".1"));
    EXPECT_CALL(*m_ambiorix, create_transaction(bss_path + ".1"))
        .WillOnce(Invoke(dummy_transaction));
    EXPECT_CALL(*m_ambiorix, set_current_time(std::string(bss_path) + ".1", _))
        .WillOnce(Return(true));

    //add virtual AP to radio
    auto radio =
        m_db->get_radio(tlvf::mac_from_string(g_bridge_mac), tlvf::mac_from_string(g_radio_mac_1));
    if (radio) {
        EXPECT_TRUE(m_db->add_bss(*radio, tlvf::mac_from_string(g_bssid_1), g_ssid_1, g_vap_id_1) !=
                    nullptr);
    }
}

TEST_F(DbTestRadio1Bss1, set_qm_descriptor_adds_new_instance)
{
    static constexpr auto descriptor_element = "b9030102";

    EXPECT_CALL(
        *m_ambiorix,
        get_instance_index(g_radio_1_qm_descriptor_path + ".[ClientMAC == '%s'].", g_client_mac))
        .WillOnce(Return(0));
    EXPECT_CALL(*m_ambiorix, add_instance(g_radio_1_qm_descriptor_path))
        .WillOnce(Return(g_radio_1_qm_descriptor_path + ".1"));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_radio_1_qm_descriptor_path + ".1"))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_TRUE(m_db->set_qm_descriptor(tlvf::mac_from_string(g_bssid_1),
                                        tlvf::mac_from_string(g_client_mac), descriptor_element));
}

TEST_F(DbTestRadio1Bss1, set_qm_descriptor_updates_existing_instance)
{
    static constexpr auto descriptor_element = "b904010203";

    EXPECT_CALL(
        *m_ambiorix,
        get_instance_index(g_radio_1_qm_descriptor_path + ".[ClientMAC == '%s'].", g_client_mac))
        .WillOnce(Return(1));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_radio_1_qm_descriptor_path + ".1"))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_TRUE(m_db->set_qm_descriptor(tlvf::mac_from_string(g_bssid_1),
                                        tlvf::mac_from_string(g_client_mac), descriptor_element));
}

TEST_F(DbTestRadio1Bss1, controller_qm_descriptor_reuses_qmid_and_clears_remove)
{
    static constexpr auto add_descriptor    = "b9020100";
    static constexpr auto change_descriptor = "b9020102";
    static constexpr auto remove_descriptor = "b9020101";
    const auto bssid                        = tlvf::mac_from_string(g_bssid_1);
    const auto client_mac                   = tlvf::mac_from_string(g_client_mac);
    const auto agent_mac                    = tlvf::mac_from_string(g_bridge_mac);

    InSequence sequence;

    EXPECT_CALL(
        *m_ambiorix,
        get_instance_index(g_radio_1_qm_descriptor_path + ".[ClientMAC == '%s'].", g_client_mac))
        .WillOnce(Return(0));
    EXPECT_CALL(*m_ambiorix, add_instance(g_radio_1_qm_descriptor_path))
        .WillOnce(Return(g_radio_1_qm_descriptor_path + ".1"));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_radio_1_qm_descriptor_path + ".1"))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_TRUE(m_db->set_controller_qm_descriptor(bssid, client_mac, add_descriptor));

    auto descriptors = m_db->get_controller_qm_descriptors(agent_mac);
    ASSERT_EQ(1U, descriptors.size());
    EXPECT_EQ(1U, descriptors.front().qmid);
    EXPECT_EQ(add_descriptor, descriptors.front().descriptor_element);

    EXPECT_CALL(
        *m_ambiorix,
        get_instance_index(g_radio_1_qm_descriptor_path + ".[ClientMAC == '%s'].", g_client_mac))
        .WillOnce(Return(1));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_radio_1_qm_descriptor_path + ".1"))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_TRUE(m_db->set_controller_qm_descriptor(bssid, client_mac, change_descriptor));

    descriptors = m_db->get_controller_qm_descriptors(agent_mac);
    ASSERT_EQ(1U, descriptors.size());
    EXPECT_EQ(1U, descriptors.front().qmid);
    EXPECT_EQ(change_descriptor, descriptors.front().descriptor_element);

    EXPECT_CALL(
        *m_ambiorix,
        get_instance_index(g_radio_1_qm_descriptor_path + ".[ClientMAC == '%s'].", g_client_mac))
        .WillOnce(Return(1));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_radio_1_qm_descriptor_path + ".1"))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_TRUE(m_db->set_controller_qm_descriptor(bssid, client_mac, remove_descriptor));

    descriptors = m_db->get_controller_qm_descriptors(agent_mac);
    ASSERT_EQ(1U, descriptors.size());
    EXPECT_EQ(1U, descriptors.front().qmid);
    EXPECT_EQ(remove_descriptor, descriptors.front().descriptor_element);

    EXPECT_CALL(
        *m_ambiorix,
        get_instance_index(g_radio_1_qm_descriptor_path + ".[ClientMAC == '%s'].", g_client_mac))
        .WillOnce(Return(1));
    EXPECT_CALL(*m_ambiorix, remove_instance(g_radio_1_qm_descriptor_path, 1))
        .WillOnce(Return(true));

    EXPECT_TRUE(m_db->clear_transient_controller_qm_descriptors(agent_mac));
    EXPECT_TRUE(m_db->get_controller_qm_descriptors(agent_mac).empty());
}

TEST_F(DbTestRadio1Bss1, controller_qm_descriptor_rejects_invalid_initial_request)
{
    const auto bssid      = tlvf::mac_from_string(g_bssid_1);
    const auto client_mac = tlvf::mac_from_string(g_client_mac);

    EXPECT_FALSE(m_db->set_controller_qm_descriptor(bssid, client_mac, "b9020101"));
    EXPECT_FALSE(m_db->set_controller_qm_descriptor(bssid, client_mac, "b9020102"));
    EXPECT_FALSE(m_db->set_controller_qm_descriptor(bssid, client_mac, "b9020103"));
}

TEST_F(DbTest, test_set_ap_ht_capabilities)
{
    const std::string capabilities1    = g_radio_path_1 + ".Capabilities.";
    const std::string capabilities2    = g_radio_path_2 + ".Capabilities.";
    const std::string ht_capabilities1 = capabilities1 + "HTCapabilities.";
    const std::string ht_capabilities2 = capabilities2 + "HTCapabilities.";

    wfa_map::tlvApHtCapabilities::sFlags flags1    = {};
    flags1.reserved                                = 0;
    flags1.ht_support_40mhz                        = 1;
    flags1.short_gi_support_40mhz                  = 0;
    flags1.short_gi_support_20mhz                  = 1;
    flags1.max_num_of_supported_rx_spatial_streams = 2;
    flags1.max_num_of_supported_tx_spatial_streams = 3;

    wfa_map::tlvApHtCapabilities::sFlags flags2    = {};
    flags2.reserved                                = 0;
    flags2.ht_support_40mhz                        = 0;
    flags2.short_gi_support_40mhz                  = 1;
    flags2.short_gi_support_20mhz                  = 0;
    flags2.max_num_of_supported_rx_spatial_streams = 1;
    flags2.max_num_of_supported_tx_spatial_streams = 2;

    //device always exists
    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_bridge_mac)).WillRepeatedly(Return(1));

    //cannot set capabilities to not existent radio
    EXPECT_FALSE(m_db->set_ap_ht_capabilities(tlvf::mac_from_string(g_radio_mac_1), flags1));
    EXPECT_FALSE(m_db->set_ap_ht_capabilities(tlvf::mac_from_string(g_radio_mac_2), flags2));

    //expectations for add_node_radios
    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_radio_mac_1)).WillRepeatedly(Return(1));
    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_radio_mac_2)).WillRepeatedly(Return(2));
    EXPECT_CALL(*m_ambiorix, add_instance(std::string(g_device_path) + ".1.Radio"))
        .WillOnce(Return(std::string(g_device_path) + ".1.Radio.1"))
        .WillOnce(Return(std::string(g_device_path) + ".1.Radio.2"));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_radio_path_1))
        .WillOnce(Invoke(dummy_transaction));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_radio_path_2))
        .WillOnce(Invoke(dummy_transaction));

    //prepare scenario
    EXPECT_TRUE(
        m_db->add_radio(tlvf::mac_from_string(g_radio_mac_1), tlvf::mac_from_string(g_bridge_mac)));
    EXPECT_TRUE(
        m_db->add_radio(tlvf::mac_from_string(g_radio_mac_2), tlvf::mac_from_string(g_bridge_mac)));
    EXPECT_TRUE(m_db->get_radio_by_uid(tlvf::mac_from_string(g_radio_mac_1)));
    EXPECT_EQ(std::string(g_device_path) + ".1.Radio.1",
              m_db->get_radio_data_model_path(tlvf::mac_from_string(g_radio_mac_1)));
    EXPECT_TRUE(m_db->get_radio_by_uid(tlvf::mac_from_string(g_radio_mac_2)));
    EXPECT_EQ(std::string(g_device_path) + ".1.Radio.2",
              m_db->get_radio_data_model_path(tlvf::mac_from_string(g_radio_mac_2)));

    // expectations for set_ap_ht_capabilities
    EXPECT_CALL(*m_ambiorix, add_optional_subobject(capabilities1, "HTCapabilities"))
        .WillOnce(Return(true));

    EXPECT_CALL(*m_ambiorix, add_optional_subobject(capabilities2, "HTCapabilities"))
        .WillOnce(Return(true));

    EXPECT_CALL(*m_ambiorix, create_transaction(ht_capabilities1))
        .WillOnce(Invoke(dummy_transaction));
    EXPECT_CALL(*m_ambiorix, create_transaction(ht_capabilities2))
        .WillOnce(Invoke(dummy_transaction));

    //execute test
    EXPECT_TRUE(m_db->set_ap_ht_capabilities(tlvf::mac_from_string(g_radio_mac_1), flags1));
    EXPECT_TRUE(m_db->set_ap_ht_capabilities(tlvf::mac_from_string(g_radio_mac_2), flags2));
}

TEST_F(DbTest, test_add_hostap_supported_operating_class)
{
    const std::string operating_classes =
        std::string(g_radio_path_1) + ".Capabilities.OperatingClasses";
    const std::string non_operable = std::string(operating_classes) + ".1.NonOperable";

    //device always exists
    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_bridge_mac)).WillRepeatedly(Return(1));

    //BSS node and path may not exist
    EXPECT_FALSE(m_db->get_radio_by_uid(tlvf::mac_from_string(g_radio_mac_1)));

    //expectations for add_radio
    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_radio_mac_1)).WillRepeatedly(Return(1));
    EXPECT_CALL(*m_ambiorix, add_instance(std::string(g_device_path) + ".1.Radio"))
        .WillOnce(Return(std::string(g_device_path) + ".1.Radio.1"));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_radio_path_1))
        .WillOnce(Invoke(dummy_transaction));

    //prepare scenario
    EXPECT_TRUE(
        m_db->add_radio(tlvf::mac_from_string(g_radio_mac_1), tlvf::mac_from_string(g_bridge_mac)));
    EXPECT_TRUE(m_db->get_radio_by_uid(tlvf::mac_from_string(g_radio_mac_1)));
    EXPECT_EQ(std::string(g_device_path) + ".1.Radio.1",
              m_db->get_radio_data_model_path(tlvf::mac_from_string(g_radio_mac_1)));

    //expectations for add_hostap_supported_operating_class
    EXPECT_CALL(*m_ambiorix, add_instance(std::string(operating_classes)))
        .WillOnce(Return(std::string(operating_classes) + ".1"));
    EXPECT_CALL(*m_ambiorix, create_transaction(std::string(operating_classes) + ".1"))
        .WillOnce(Invoke(dummy_transaction));
    EXPECT_CALL(*m_ambiorix, add_instance(std::string(non_operable)))
        .WillOnce(Return(std::string(non_operable) + ".1"))
        .WillOnce(Return(std::string(non_operable) + ".2"))
        .WillOnce(Return(std::string(non_operable) + ".3"));
    EXPECT_CALL(*m_ambiorix, set(std::string(non_operable) + ".1", "NonOpChannelNumber",
                                 Matcher<const uint8_t &>(0x01)))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, set(std::string(non_operable) + ".2", "NonOpChannelNumber",
                                 Matcher<const uint8_t &>(0x02)))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, set(std::string(non_operable) + ".3", "NonOpChannelNumber",
                                 Matcher<const uint8_t &>(0x03)))
        .WillOnce(Return(true));

    //execute test
    EXPECT_TRUE(m_db->add_hostap_supported_operating_class(
        tlvf::mac_from_string(g_radio_mac_1), 0xFF, 0x01, std::vector<uint8_t>{0x01, 0x02, 0x03}));
}

TEST_F(DbTest, test_add_current_op_class)
{
    const std::string radio_path_1_operating_classes =
        std::string(g_radio_path_1) + ".CurrentOperatingClassProfile";

    //device always exists
    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_bridge_mac)).WillRepeatedly(Return(1));

    // must fail because path is empty
    EXPECT_FALSE(m_db->add_current_op_class("", 0x01, 0x02, 10));

    //expectations for add_radio
    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_radio_mac_1)).WillRepeatedly(Return(1));
    EXPECT_CALL(*m_ambiorix, add_instance(std::string(g_device_path) + ".1.Radio"))
        .WillOnce(Return(g_radio_path_1));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_radio_path_1))
        .WillOnce(Invoke(dummy_transaction));

    //prepare scenario
    EXPECT_TRUE(
        m_db->add_radio(tlvf::mac_from_string(g_radio_mac_1), tlvf::mac_from_string(g_bridge_mac)));
    EXPECT_TRUE(m_db->get_radio_by_uid(tlvf::mac_from_string(g_radio_mac_1)));
    EXPECT_EQ(std::string(g_device_path) + ".1.Radio.1",
              m_db->get_radio_data_model_path(tlvf::mac_from_string(g_radio_mac_1)));

    //expectations for add_current_op_class
    EXPECT_CALL(*m_ambiorix,
                set_current_time(std::string(radio_path_1_operating_classes + ".1"), _))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, create_transaction(std::string(radio_path_1_operating_classes) + ".1"))
        .WillOnce(Invoke(dummy_transaction));

    //execute test
    EXPECT_TRUE(m_db->add_current_op_class(radio_path_1_operating_classes + ".1", 0x01, 0x02, 10));
}

TEST_F(DbTestRadio1, test_ignore_regressive_csa_unexpected_after_operating_channel_report)
{
    auto radio_mac = tlvf::mac_from_string(g_radio_mac_1);

    beerocks::WifiChannel operating_channel(36, 5250, beerocks::eWiFiBandwidth::BANDWIDTH_160);
    beerocks::WifiChannel deferred_channel(104, 5520, beerocks::eWiFiBandwidth::BANDWIDTH_20);

    EXPECT_TRUE(m_db->set_radio_wifi_channel(radio_mac, operating_channel,
                                             "operating_channel_report mid[743]"));
    EXPECT_TRUE(m_db->set_radio_wifi_channel(radio_mac, deferred_channel, "csa_unexpected_notif"));

    auto actual_channel = m_db->get_radio_wifi_channel(radio_mac);
    EXPECT_EQ(operating_channel.get_channel(), actual_channel.get_channel());
    EXPECT_EQ(operating_channel.get_center_frequency(), actual_channel.get_center_frequency());
    EXPECT_EQ(operating_channel.get_bandwidth(), actual_channel.get_bandwidth());
}

TEST_F(DbTestRadio1, test_ignore_regressive_slave_joined_after_operating_channel_report)
{
    auto radio_mac = tlvf::mac_from_string(g_radio_mac_1);

    beerocks::WifiChannel operating_channel(36, 5250, beerocks::eWiFiBandwidth::BANDWIDTH_160);
    beerocks::WifiChannel deferred_channel(104, 5520, beerocks::eWiFiBandwidth::BANDWIDTH_20);

    EXPECT_TRUE(m_db->set_radio_wifi_channel(radio_mac, operating_channel,
                                             "operating_channel_report mid[743]"));
    EXPECT_TRUE(m_db->set_radio_wifi_channel(radio_mac, deferred_channel, "slave_joined"));

    auto actual_channel = m_db->get_radio_wifi_channel(radio_mac);
    EXPECT_EQ(operating_channel.get_channel(), actual_channel.get_channel());
    EXPECT_EQ(operating_channel.get_center_frequency(), actual_channel.get_center_frequency());
    EXPECT_EQ(operating_channel.get_bandwidth(), actual_channel.get_bandwidth());
}

TEST_F(DbTestRadio1, test_operating_channel_report_overrides_deferred_radio_state)
{
    auto radio_mac = tlvf::mac_from_string(g_radio_mac_1);

    beerocks::WifiChannel deferred_channel(104, 5520, beerocks::eWiFiBandwidth::BANDWIDTH_20);
    beerocks::WifiChannel operating_channel(36, 5250, beerocks::eWiFiBandwidth::BANDWIDTH_160);

    EXPECT_TRUE(m_db->set_radio_wifi_channel(radio_mac, deferred_channel, "slave_joined"));
    EXPECT_TRUE(m_db->set_radio_wifi_channel(radio_mac, operating_channel,
                                             "operating_channel_report mid[743]"));

    auto actual_channel = m_db->get_radio_wifi_channel(radio_mac);
    EXPECT_EQ(operating_channel.get_channel(), actual_channel.get_channel());
    EXPECT_EQ(operating_channel.get_center_frequency(), actual_channel.get_center_frequency());
    EXPECT_EQ(operating_channel.get_bandwidth(), actual_channel.get_bandwidth());
}

TEST_F(DbTestRadio1Sta1, test_set_sta_stats_info)
{

    //expectations for dm_set_sta_extended_link_metrics
    wfa_map::tlvAssociatedStaExtendedLinkMetrics::sMetrics metrics;
    metrics.bssid                    = tlvf::mac_from_string(g_bssid_1);
    metrics.last_data_down_link_rate = 1;
    metrics.last_data_up_link_rate   = 2;
    metrics.utilization_receive      = 3;
    metrics.utilization_transmit     = 4;

    //expectations for dm_set_sta_traffic_stats
    son::db::sAssociatedStaTrafficStats stats;
    stats.m_byte_received        = 5;
    stats.m_byte_sent            = 6;
    stats.m_packets_received     = 7;
    stats.m_packets_sent         = 8;
    stats.m_retransmission_count = 9;
    stats.m_rx_packets_error     = 10;
    stats.m_tx_packets_error     = 11;

    EXPECT_CALL(*m_ambiorix, create_transaction(g_sta_path_1))
        .Times(2)
        .WillRepeatedly(Invoke(dummy_transaction));

    EXPECT_CALL(*m_ambiorix, set_current_time(g_sta_path_1, _)).WillOnce(Return(true));

    EXPECT_TRUE(m_db->dm_set_sta_extended_link_metrics(
        tlvf::mac_from_string(g_bridge_mac), tlvf::mac_from_string(g_client_mac), metrics));
    EXPECT_TRUE(m_db->dm_set_sta_traffic_stats(tlvf::mac_from_string(g_bridge_mac),
                                               tlvf::mac_from_string(g_client_mac), stats));
}

TEST_F(DbTest, test_set_vap_stats_info)
{
    const std::string radio_path = std::string(g_device_path) + ".1.Radio";
    const std::string bss_path   = radio_path + ".1.BSS";

    //device always exists
    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_bridge_mac)).WillRepeatedly(Return(1));

    //must fail because VAD does not exists
    EXPECT_FALSE(m_db->set_vap_stats_info(tlvf::mac_from_string(g_bssid_1), 1, 2, 3, 4, 5, 6));

    //expectations for add_radio
    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_radio_mac_1)).WillRepeatedly(Return(1));
    EXPECT_CALL(*m_ambiorix, add_instance(std::string(radio_path)))
        .WillOnce(Return(std::string(radio_path) + ".1"));
    EXPECT_CALL(*m_ambiorix, create_transaction(std::string(radio_path) + ".1"))
        .WillOnce(Invoke(dummy_transaction));

    //prepare scenario
    EXPECT_TRUE(
        m_db->add_radio(tlvf::mac_from_string(g_radio_mac_1), tlvf::mac_from_string(g_bridge_mac)));
    EXPECT_TRUE(m_db->get_radio_by_uid(tlvf::mac_from_string(g_radio_mac_1)));
    EXPECT_EQ(std::string(radio_path) + ".1",
              m_db->get_radio_data_model_path(tlvf::mac_from_string(g_radio_mac_1)));

    //expectations for add_bss
    EXPECT_CALL(*m_ambiorix, add_instance(bss_path)).WillOnce(Return(bss_path + ".1"));
    EXPECT_CALL(*m_ambiorix, create_transaction(bss_path + ".1"))
        .WillOnce(Invoke(dummy_transaction));
    EXPECT_CALL(*m_ambiorix, set_current_time(_, _)).WillOnce(Return(true));

    //add virtual AP to radio
    auto radio =
        m_db->get_radio(tlvf::mac_from_string(g_bridge_mac), tlvf::mac_from_string(g_radio_mac_1));
    if (radio) {
        EXPECT_TRUE(m_db->add_bss(*radio, tlvf::mac_from_string(g_bssid_1), g_ssid_1, g_vap_id_1) !=
                    nullptr);
    }

    //expectations for set_vap_stats_info
    EXPECT_CALL(*m_ambiorix, get_instance_index(_, g_bssid_1)).WillRepeatedly(Return(1));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_radio_1_bss_path_1))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_CALL(*m_ambiorix, set_current_time(_, _)).WillOnce(Return(true));

    //execute test
    EXPECT_TRUE(m_db->set_vap_stats_info(tlvf::mac_from_string(g_bssid_1), 1, 2, 3, 4, 5, 6));
}

TEST_F(DbTestRadio1Sta1, test_set_sta_capabilities)
{
    std::string ht_capabilities1  = std::string(g_sta_path_1) + ".HTCapabilities.";
    std::string vht_capabilities1 = std::string(g_sta_path_1) + ".VHTCapabilities.";
    std::string he_capabilities1  = std::string(g_sta_path_1) + ".WiFi6Capabilities.";
    std::string ht_capabilities2  = std::string(g_assoc_event_path_1) + ".HTCapabilities.";
    std::string vht_capabilities2 = std::string(g_assoc_event_path_1) + ".VHTCapabilities.";
    std::string he_capabilities2  = std::string(g_assoc_event_path_1) + ".WiFi6Capabilities.";

    //expectations for set_sta_stats_info
    beerocks::message::sRadioCapabilities sta_cap;
    //hint: set ht_bw and vht_bw to add HT and VHT mibs
    sta_cap.ht_bw         = beerocks::BANDWIDTH_20;
    sta_cap.vht_bw        = beerocks::BANDWIDTH_80;
    sta_cap.he_bw         = beerocks::BANDWIDTH_160;
    sta_cap.wifi_standard = beerocks::STANDARD_N | beerocks::STANDARD_AC | beerocks::STANDARD_AX;

    EXPECT_CALL(*m_ambiorix, remove_optional_subobject(g_sta_path_1 + '.', "HTCapabilities"))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, remove_optional_subobject(g_sta_path_1 + '.', "VHTCapabilities"))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, remove_optional_subobject(g_sta_path_1 + '.', "WiFi6Capabilities"))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, add_optional_subobject(g_sta_path_1 + '.', "HTCapabilities"))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, add_optional_subobject(g_sta_path_1 + '.', "VHTCapabilities"))
        .WillOnce(Return(true));
    EXPECT_CALL(*m_ambiorix, add_optional_subobject(g_sta_path_1 + '.', "WiFi6Capabilities"))
        .WillOnce(Return(true));

    EXPECT_CALL(*m_ambiorix, create_transaction(ht_capabilities1))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_CALL(*m_ambiorix, create_transaction(vht_capabilities1))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_CALL(*m_ambiorix, create_transaction(he_capabilities1))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_CALL(*m_ambiorix,
                remove_optional_subobject(g_assoc_event_path_1 + '.', "HTCapabilities"))
        .WillRepeatedly(Return(true));
    EXPECT_CALL(*m_ambiorix,
                remove_optional_subobject(g_assoc_event_path_1 + '.', "VHTCapabilities"))
        .WillRepeatedly(Return(true));
    EXPECT_CALL(*m_ambiorix,
                remove_optional_subobject(g_assoc_event_path_1 + '.', "WiFi6Capabilities"))
        .WillRepeatedly(Return(true));

    EXPECT_CALL(*m_ambiorix, add_optional_subobject(g_assoc_event_path_1 + '.', "HTCapabilities"))
        .WillRepeatedly(Return(true));
    EXPECT_CALL(*m_ambiorix, add_optional_subobject(g_assoc_event_path_1 + '.', "VHTCapabilities"))
        .WillRepeatedly(Return(true));
    EXPECT_CALL(*m_ambiorix,
                add_optional_subobject(g_assoc_event_path_1 + '.', "WiFi6Capabilities"))
        .WillRepeatedly(Return(true));

    EXPECT_CALL(*m_ambiorix, create_transaction(ht_capabilities2))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_CALL(*m_ambiorix, create_transaction(vht_capabilities2))
        .WillOnce(Invoke(dummy_transaction));
    EXPECT_CALL(*m_ambiorix, set_current_time(g_assoc_event_path_1, _)).WillOnce(Return(true));

    EXPECT_CALL(*m_ambiorix, create_transaction(he_capabilities2))
        .WillOnce(Invoke(dummy_transaction));

    //execute test
    EXPECT_TRUE(m_db->set_sta_capabilities(g_client_mac, sta_cap));
    auto cur_sta_caps = m_db->get_sta_current_capabilities(g_client_mac);
    EXPECT_NE(cur_sta_caps, nullptr);
    EXPECT_EQ(m_db->dm_add_association_event(tlvf::mac_from_string(g_radio_mac_1),
                                             tlvf::mac_from_string(g_client_mac)),
              std::string(g_assoc_event_path_1));
    EXPECT_TRUE(m_db->dm_add_assoc_event_sta_caps(g_assoc_event_path_1, *cur_sta_caps));
}

TEST_F(DbTestRadio1Sta1, test_set_sta_link_metrics)
{
    EXPECT_CALL(*m_ambiorix, create_transaction(g_sta_path_1)).WillOnce(Invoke(dummy_transaction));

    //execute test
    EXPECT_TRUE(m_db->dm_set_sta_link_metrics(tlvf::mac_from_string(g_bridge_mac),
                                              tlvf::mac_from_string(g_client_mac),
                                              tlvf::mac_from_string(g_bssid_1), 1, 2, 3));
}

TEST_F(DbTestRadio1StaMld, test_set_affiliated_sta_link_metrics_when_link_mac_is_mld_mac)
{
    EXPECT_CALL(*m_ambiorix, create_transaction(g_affiliated_sta_path))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_TRUE(m_db->dm_set_sta_link_metrics(tlvf::mac_from_string(g_bridge_mac),
                                              tlvf::mac_from_string(g_client_mac),
                                              tlvf::mac_from_string(g_bssid_1), 1, 2, 3));

    wfa_map::tlvAssociatedStaExtendedLinkMetrics::sMetrics metrics;
    metrics.bssid                    = tlvf::mac_from_string(g_bssid_1);
    metrics.last_data_down_link_rate = 4;
    metrics.last_data_up_link_rate   = 5;
    metrics.utilization_receive      = 6;
    metrics.utilization_transmit     = 7;

    EXPECT_CALL(*m_ambiorix, create_transaction(g_affiliated_sta_path))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_TRUE(m_db->dm_set_sta_extended_link_metrics(
        tlvf::mac_from_string(g_bridge_mac), tlvf::mac_from_string(g_client_mac), metrics));
}

TEST_F(DbTestRadio1StaMld, test_set_mld_aggregate_traffic_stats_without_station)
{
    auto agent = m_db->m_agents.get(tlvf::mac_from_string(g_bridge_mac));
    ASSERT_TRUE(agent);

    auto &ap_mld = agent->ap_mlds[tlvf::mac_from_string(g_ap_mld_mac)];
    auto sta_mld = ap_mld.sta_mlds.add(tlvf::mac_from_string(g_sta_mld_mac_2));
    ASSERT_TRUE(sta_mld);
    sta_mld->dm_path = g_sta_mld_path_2;
    ASSERT_FALSE(m_db->has_station(tlvf::mac_from_string(g_sta_mld_mac_2)));

    son::db::sAssociatedStaTrafficStats stats;
    stats.m_byte_sent            = 1;
    stats.m_byte_received        = 2;
    stats.m_packets_sent         = 3;
    stats.m_packets_received     = 4;
    stats.m_retransmission_count = 5;
    stats.m_tx_packets_error     = 6;
    stats.m_rx_packets_error     = 7;

    EXPECT_CALL(*m_ambiorix, create_transaction(g_sta_mld_path_2))
        .WillOnce(Invoke(dummy_transaction));
    EXPECT_CALL(*m_ambiorix, set_current_time(g_sta_mld_path_2, _)).Times(0);

    EXPECT_TRUE(m_db->dm_set_sta_traffic_stats(tlvf::mac_from_string(g_bridge_mac),
                                               tlvf::mac_from_string(g_sta_mld_mac_2), stats));
}

TEST_F(DbTestRadio1StaMld, test_set_mld_aggregate_and_affiliated_traffic_metrics)
{
    son::db::sAffiliatedStaMetrics metrics;
    metrics.bytes_sent          = 1;
    metrics.bytes_received      = 2;
    metrics.packets_sent        = 3;
    metrics.packets_received    = 4;
    metrics.packets_sent_errors = 5;

    EXPECT_CALL(*m_ambiorix, create_transaction(g_affiliated_sta_path_2))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_TRUE(m_db->dm_set_affiliated_sta_metrics(
        tlvf::mac_from_string(g_bridge_mac), tlvf::mac_from_string(g_affiliated_sta_mac), metrics));

    son::db::sAssociatedStaTrafficStats stats;
    stats.m_byte_sent            = 1;
    stats.m_byte_received        = 2;
    stats.m_packets_sent         = 3;
    stats.m_packets_received     = 4;
    stats.m_retransmission_count = 5;
    stats.m_tx_packets_error     = 6;
    stats.m_rx_packets_error     = 7;

    EXPECT_CALL(*m_ambiorix, create_transaction(g_sta_mld_path))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_TRUE(m_db->dm_set_sta_traffic_stats(tlvf::mac_from_string(g_bridge_mac),
                                               tlvf::mac_from_string(g_client_mac), stats));
}

TEST_F(DbTestRadio1StaMld, test_clear_mld_stats)
{
    EXPECT_CALL(*m_ambiorix, create_transaction(g_sta_path_1))
        .Times(2)
        .WillRepeatedly(Invoke(dummy_transaction));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_affiliated_sta_path))
        .Times(3)
        .WillRepeatedly(Invoke(dummy_transaction));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_affiliated_sta_path_2))
        .Times(3)
        .WillRepeatedly(Invoke(dummy_transaction));
    EXPECT_CALL(*m_ambiorix, create_transaction(g_sta_mld_path))
        .WillOnce(Invoke(dummy_transaction));

    EXPECT_TRUE(m_db->dm_clear_sta_stats(tlvf::mac_from_string(g_client_mac)));
}

TEST_F(DbTestRadio1Sta1, test_add_sta_twice_with_same_mac)
{

    //expectations for add_station second time
    EXPECT_CALL(*m_ambiorix, create_transaction(g_assoc_event_path_1))
        .WillRepeatedly(Invoke(dummy_transaction));
    EXPECT_CALL(*m_ambiorix, set_current_time(std::string(g_assoc_event_path_1), _))
        .WillRepeatedly(Return(true));
    //prepare scenario
    EXPECT_TRUE(m_db->add_station(tlvf::mac_from_string(g_client_mac),
                                  tlvf::mac_from_string(g_client_mac),
                                  tlvf::mac_from_string(g_radio_mac_1)));
    EXPECT_TRUE(m_db->has_station(tlvf::mac_from_string(g_client_mac)));
    EXPECT_EQ(std::string(g_radio_1_bss_path_1) + ".STA.1",
              m_db->get_sta_data_model_path(tlvf::mac_from_string(g_client_mac)));
}

TEST_F(DbTestRadio1Sta1, test_remove_sta)
{

    //expectations for add_station second time
    EXPECT_CALL(*m_ambiorix, remove_instance(std::string(g_radio_1_bss_path_1) + ".STA", 1))
        .WillRepeatedly(Return(true));

    //prepare scenario
    auto sta = m_db->get_station(tlvf::mac_from_string(g_client_mac));
    EXPECT_TRUE(m_db->dm_remove_sta(*sta));
}

TEST_F(DbTestRadio1Sta1, test_dhcp_v4_lease_sta)
{

    //expectations for set_sta_dhcp_v4_lease
    constexpr char host_name[] = "IPv4_HOST";
    constexpr char ip_addr[]   = "192.168.1.100";

    EXPECT_CALL(*m_ambiorix, create_transaction(g_sta_path_1)).WillOnce(Invoke(dummy_transaction));

    //execute test
    EXPECT_TRUE(
        m_db->set_sta_dhcp_v4_lease(tlvf::mac_from_string(g_client_mac), host_name, ip_addr));
}

TEST_F(DbTestRadio1Sta1, test_dhcp_v6_lease_sta)
{

    //expectations for set_sta_dhcp_v6_lease
    constexpr char host_name[] = "IPv6_HOST";
    constexpr char ip_addr[]   = "fe80::b6a9:cccc:aaaa:bbbb";

    EXPECT_CALL(*m_ambiorix, create_transaction(g_sta_path_1)).WillOnce(Invoke(dummy_transaction));

    //execute test
    EXPECT_TRUE(
        m_db->set_sta_dhcp_v6_lease(tlvf::mac_from_string(g_client_mac), host_name, ip_addr));
}

TEST_F(DbTestInterface1, test_interface_1_creation)
{
    EXPECT_TRUE(m_db->get_interface_on_agent(tlvf::mac_from_string(g_bridge_mac),
                                             tlvf::mac_from_string(g_interface_mac_1)));

    EXPECT_TRUE(m_db->get_interface_on_agent(tlvf::mac_from_string(g_bridge_mac),
                                             tlvf::mac_from_string(g_interface_mac_2)));

    // Remove Interface.1
    std::vector<sMacAddr> remaining_interfaces = {tlvf::mac_from_string(g_interface_mac_2)};
    EXPECT_CALL(*m_ambiorix, remove_instance(std::string(g_device_path) + ".1.Interface", 1))
        .WillOnce(Return(true));
    EXPECT_TRUE(m_db->dm_update_interface_elements(tlvf::mac_from_string(g_bridge_mac),
                                                   remaining_interfaces));

    EXPECT_TRUE(m_db->get_interface_on_agent(tlvf::mac_from_string(g_bridge_mac),
                                             tlvf::mac_from_string(g_interface_mac_2)));

    EXPECT_FALSE(m_db->get_interface_on_agent(tlvf::mac_from_string(g_bridge_mac),
                                              tlvf::mac_from_string(g_interface_mac_1)));
}

} // namespace
