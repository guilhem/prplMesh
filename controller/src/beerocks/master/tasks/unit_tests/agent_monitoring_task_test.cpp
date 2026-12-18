/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 */

#include "../agent_monitoring_task.h"
#include "../client_association_task.h"
#include "../../son_actions.h"
#include "ambiorix_mock.h"

#include <gmock/gmock.h>
#include <tlvf/CmduMessageRx.h>
#include <tlvf/CmduMessageTx.h>
#include <tlvf/ieee_1905_1/tlvDeviceInformation.h>
#include <tlvf/wfa_map/tlvClientAssociationEvent.h>

namespace son {
namespace {
using Message = ieee1905_1::eMessageType;
std::vector<Message> sent;
} // namespace

// Keep the real policy and inventory builders, substituting only the transport.
bool son_actions::send_cmdu_to_agent(const sMacAddr &, ieee1905_1::CmduMessageTx &tx, db &,
                                     const std::string &)
{
    sent.push_back(tx.getMessageType());
    return true;
}

bool son_actions::send_topology_query_msg(const sMacAddr &, ieee1905_1::CmduMessageTx &, db &)
{
    sent.push_back(Message::TOPOLOGY_QUERY_MESSAGE);
    return true;
}

TEST(AgentMonitoring, LocalAndRemoteAgentsWithoutDeviceInstances)
{
    db::sDbMasterConfig config{};
    beerocks::logging logger("logger", beerocks::config_file::SConfigLog{});
    auto local  = tlvf::mac_from_string("02:00:00:00:00:01");
    auto remote = tlvf::mac_from_string("02:00:00:00:00:02");
    db database(config, logger, local, std::make_shared<beerocks::nbapi::AmbiorixDummy>());
    auto gateway = database.add_gateway(local);
    auto agent   = database.add_agent(remote, local);
    ASSERT_TRUE(gateway);
    ASSERT_TRUE(agent);
    EXPECT_TRUE(gateway->is_gateway);
    EXPECT_EQ(local, agent->parent_mac);
    EXPECT_TRUE(gateway->dm_path.empty());
    EXPECT_TRUE(agent->dm_path.empty());
    EXPECT_TRUE(database.remove_agent(remote));
    EXPECT_TRUE(database.remove_agent(local));
}

TEST(AgentMonitoring, AddressChangeRetiresOnlyClientsStillOnThePreviousAgent)
{
    db::sDbMasterConfig config{};
    beerocks::logging logger("logger", beerocks::config_file::SConfigLog{});
    const auto local   = tlvf::mac_from_string("02:00:00:00:00:01");
    const auto old_al  = tlvf::mac_from_string("02:00:00:00:00:02");
    const auto new_al  = tlvf::mac_from_string("02:00:00:00:00:03");
    const auto ruid    = tlvf::mac_from_string("02:00:00:00:00:04");
    const auto bssid   = tlvf::mac_from_string("02:00:00:00:00:05");
    const auto returns = tlvf::mac_from_string("02:00:00:00:00:06");
    const auto absent  = tlvf::mac_from_string("02:00:00:00:00:07");
    const auto roamed  = tlvf::mac_from_string("02:00:00:00:00:08");
    db database(config, logger, local, std::make_shared<beerocks::nbapi::AmbiorixDummy>());
    auto old = database.m_agents.add(old_al);
    auto radio = old->radios.add(ruid);
    auto bss = radio->bsses.add(bssid, *radio);
    for (const auto &mac : {returns, absent, roamed}) {
        auto sta = database.m_stations.add(mac);
        sta->state = beerocks::STATE_CONNECTED;
        sta->al_mac = mac == roamed ? local : old_al;
        database.set_station_bss(sta, bss);
    }
    std::vector<std::string> retired;
    database.retire_agent_clients(*old, [&](const std::string &mac) { retired.push_back(mac); });
    EXPECT_THAT(retired, testing::UnorderedElementsAre(tlvf::mac_to_string(returns),
                                                       tlvf::mac_to_string(absent)));
    ASSERT_TRUE(database.remove_agent(old_al));
    auto replacement = database.m_agents.add(new_al)->radios.add(ruid);
    replacement->bsses.add(bssid, *replacement);
    auto restored = database.restore_station(new_al, returns, bssid);
    ASSERT_TRUE(restored);
    EXPECT_EQ(new_al, restored->al_mac);
    EXPECT_FALSE(database.m_stations.get(absent));
    ASSERT_TRUE(database.m_stations.get(roamed));
    EXPECT_EQ(local, database.m_stations.get(roamed)->al_mac);
}

TEST(AgentMonitoring, InventoryWithoutDataModelEvents)
{
    sent.clear();
    db::sDbMasterConfig config{};
    beerocks::logging logger("logger", beerocks::config_file::SConfigLog{});
    auto model = std::make_shared<testing::StrictMock<beerocks::nbapi::AmbiorixMock>>();
    auto mac   = tlvf::mac_from_string("02:00:00:00:00:01");
    db database(config, logger, mac, model);
    auto agent = database.m_agents.add(mac);
    ASSERT_TRUE(agent);
    agent->onboarding = Agent::Onboarding::OPERATIONAL;
    ASSERT_TRUE(agent->radios.add(tlvf::mac_from_string("02:00:00:00:00:02")));
    task_pool tasks;
    uint8_t bytes[2048]{};
    ieee1905_1::CmduMessageTx tx(bytes, sizeof(bytes));
    agent_monitoring_task monitor(database, tx, tasks);
    EXPECT_EQ(monitor.id, database.get_agent_monitoring_task_id());

    ASSERT_TRUE(tx.create(1, Message::BSS_CONFIGURATION_RESULT_MESSAGE));
    ASSERT_TRUE(tx.finalize());
    ieee1905_1::CmduMessageRx result(bytes, tx.getMessageLength());
    ASSERT_TRUE(result.parse());
    ASSERT_TRUE(monitor.handle_ieee1905_1_msg(mac, result));
    monitor.execute();
    EXPECT_THAT(sent, testing::Contains(Message::MULTI_AP_POLICY_CONFIG_REQUEST_MESSAGE));
    EXPECT_THAT(sent, testing::Contains(Message::TOPOLOGY_QUERY_MESSAGE));
    EXPECT_THAT(sent, testing::Contains(Message::AP_CAPABILITY_QUERY_MESSAGE));

    ASSERT_TRUE(tx.create(2, Message::TOPOLOGY_RESPONSE_MESSAGE));
    auto device = tx.addClass<ieee1905_1::tlvDeviceInformation>();
    ASSERT_TRUE(device);
    device->mac() = mac;
    ASSERT_TRUE(tx.addClass<wfa_map::tlvApOperationalBSS>());
    ASSERT_TRUE(tx.finalize());
    ieee1905_1::CmduMessageRx topology(bytes, tx.getMessageLength());
    ASSERT_TRUE(topology.parse());
    // Exceed the event history limit to exercise both creation and eviction on a regression.
    for (int i = 0; i < 10; ++i) {
        monitor.handle_ieee1905_1_msg(mac, topology);
    }
    auto address = tlvf::mac_to_string(mac);
    monitor.event_received(agent_monitoring_task::DISCONNECTED, &address);
    EXPECT_TRUE(agent->operational());

    client_association_task associations(database, tx, tasks);
    auto sta = database.m_stations.add(tlvf::mac_from_string("02:00:00:00:00:03"));
    ASSERT_TRUE(sta);
    ASSERT_TRUE(tx.create(3, Message::TOPOLOGY_NOTIFICATION_MESSAGE));
    auto event = tx.addClass<wfa_map::tlvClientAssociationEvent>();
    ASSERT_TRUE(event);
    event->client_mac()        = sta->mac;
    event->bssid()             = tlvf::mac_from_string("02:00:00:00:00:04");
    event->association_event() = wfa_map::tlvClientAssociationEvent::CLIENT_HAS_JOINED_THE_BSS;
    ASSERT_TRUE(tx.finalize());
    ieee1905_1::CmduMessageRx notification(bytes, tx.getMessageLength());
    ASSERT_TRUE(notification.parse());
    associations.handle_ieee1905_1_msg(mac, notification);
    EXPECT_TRUE(sta->assoc_event_path.empty());
}
} // namespace son
