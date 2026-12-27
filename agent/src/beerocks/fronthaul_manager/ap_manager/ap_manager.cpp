/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "ap_manager.h"
#include "../../client_association.h"

#include <bwl/base_wlan_hal_types.h>

#include <bcl/beerocks_qos_utils.h>
#include <bcl/beerocks_string_utils.h>
#include <bcl/beerocks_utils.h>
#include <bcl/network/network_utils.h>
#include <bcl/son/son_wireless_utils.h>
#include <bcl/transaction.h>
#include <easylogging++.h>

#include <beerocks/tlvf/beerocks_message.h>
#include <beerocks/tlvf/beerocks_message_apmanager.h>

#include "tlvf/wfa_map/tlvClientInfo.h"
#include <tlvf/ieee_1905_1/tlvEndOfMessage.h>
#include <tlvf/tlvftypes.h>
#include <tlvf/wfa_map/tlv1905EncapDpp.h>
#include <tlvf/wfa_map/tlvBeaconMetricsResponse.h>
#include <tlvf/wfa_map/tlvBssid.h>
#include <tlvf/wfa_map/tlvChannelPreference.h>
#include <tlvf/wfa_map/tlvClientAssociationControlRequest.h>
#include <tlvf/wfa_map/tlvClientCapabilityReport.h>
#include <tlvf/wfa_map/tlvClientInfo.h>
#include <tlvf/wfa_map/tlvClientSecurityContext.h>
#include <tlvf/wfa_map/tlvDppCceIndication.h>
#include <tlvf/wfa_map/tlvDppChirpValue.h>
#include <tlvf/wfa_map/tlvProfile2ReasonCode.h>
#include <tlvf/wfa_map/tlvProfile2StatusCode.h>
#include <tlvf/wfa_map/tlvQoSManagementDescriptor.h>
#include <tlvf/wfa_map/tlvQoSManagementPolicy.h>
#include <tlvf/wfa_map/tlvStaMacAddressType.h>
#include <tlvf/wfa_map/tlvTriggerChannelSwitchAnnouncement.h>
#include <tlvf/wfa_map/tlvTunnelledData.h>
#include <tlvf/wfa_map/tlvTunnelledProtocolType.h>
#include <tlvf/wfa_map/tlvTunnelledSourceInfo.h>
#include <tlvf/wfa_map/tlvVirtualBssCreation.h>
#include <tlvf/wfa_map/tlvVirtualBssDestruction.h>
#include <tlvf/wfa_map/tlvVirtualBssEvent.h>

#include <algorithm>
#include <iterator>
#include <limits>
#include <numeric>
#include <type_traits>
#include <utility>

//////////////////////////////////////////////////////////////////////////////
////////////////////////// Local Module Definitions //////////////////////////
//////////////////////////////////////////////////////////////////////////////

/**
 * Time between successive timer executions of the FSM timer
 */
constexpr auto fsm_timer_period = std::chrono::milliseconds(1000);

constexpr auto vaps_refresh_retry_period        = std::chrono::seconds(5);
// hostapd also waits three seconds for a polled client before disconnecting it.
constexpr auto departed_client_probe_period     = std::chrono::seconds(3);

#define SELECT_TIMEOUT_MSC 1000
#define ACS_READ_SLEEP_USC 1000
#define READ_ACS_ATTEMPT_MAX 5
#define DISABLE_BACKHAUL_VAP_TIMEOUT_SEC 30
#define OPERATION_SUCCESS 0
#define OPERATION_FAIL -1
#define MAX_RADIO_DISABLED_TIMEOUT_SEC 4
#define MAX_CANCEL_CAC_TIMEOUT_SEC 10

//////////////////////////////////////////////////////////////////////////////
/////////////////////////// Local Module Functions ///////////////////////////
//////////////////////////////////////////////////////////////////////////////

static void copy_vaps_info_and_type(std::shared_ptr<bwl::ap_wlan_hal> &ap_wlan_hal,
                                    beerocks_message::sVapInfo vaps[],
                                    beerocks_message::sVapType vap_types[],
                                    beerocks_message::sVapMldUnit vap_mld_units[])
{
    const auto &radio_vaps = ap_wlan_hal->get_radio_info().available_vaps;

    // Copy the VAPs
    for (int vap_id = beerocks::IFACE_VAP_ID_MIN, i = 0; vap_id <= beerocks::IFACE_VAP_ID_MAX;
         vap_id++, i++) {

        // init / clear
        vaps[i]                   = {};
        vap_types[i]              = {};
        vap_types[i].vap_id       = vap_id;
        vap_types[i].vap_type     = eVapType::OTHER;
        vap_mld_units[i]          = {};
        vap_mld_units[i].vap_id   = vap_id;
        vap_mld_units[i].mld_unit = beerocks::DISABLED_MLDUNIT;

        // If the VAP ID exists
        if (radio_vaps.find(vap_id) == radio_vaps.end()) {
            continue;
        }
        const auto &curr_vap = radio_vaps.at(vap_id);

        LOG(DEBUG) << "vap_id=" << int(vap_id) << ", iface_name=" << curr_vap.bss
                   << ", mac=" << curr_vap.mac << ", ssid=" << curr_vap.ssid
                   << ", fronthaul=" << curr_vap.fronthaul << ", backhaul=" << curr_vap.backhaul
                   << ", vap_type=" << eVapType_str(curr_vap.vap_type)
                   << ", vap_label=" << curr_vap.vap_label;

        if (curr_vap.backhaul) {
            LOG(DEBUG) << "disallow_profile1="
                       << curr_vap.profile1_backhaul_sta_association_disallowed
                       << ", disallow_profile2="
                       << curr_vap.profile2_backhaul_sta_association_disallowed;
        }

        // copy sVapInfo
        beerocks::string_utils::copy_string(vaps[i].iface_name, curr_vap.bss.c_str(),
                                            beerocks::message::IFACE_NAME_LENGTH);
        vaps[i].mac = tlvf::mac_from_string(curr_vap.mac);
        beerocks::string_utils::copy_string(vaps[i].ssid, curr_vap.ssid.c_str(),
                                            beerocks::message::WIFI_SSID_MAX_LENGTH);

        vaps[i].fronthaul_vap = curr_vap.fronthaul;
        vaps[i].sae_mode       = curr_vap.sae_mode;
        vaps[i].backhaul_vap  = curr_vap.backhaul;
        vaps[i].profile1_backhaul_sta_association_disallowed =
            curr_vap.profile1_backhaul_sta_association_disallowed;
        vaps[i].profile2_backhaul_sta_association_disallowed =
            curr_vap.profile2_backhaul_sta_association_disallowed;
        vaps[i].ap_mld_mac = tlvf::mac_from_string(curr_vap.ap_mld_mac);
        vaps[i].link_id    = curr_vap.link_id;

        vap_mld_units[i].mld_unit = curr_vap.mld_id;
        beerocks::string_utils::copy_string(
            vap_mld_units[i].configured_ssid,
            (curr_vap.configured_ssid.empty() ? curr_vap.ssid : curr_vap.configured_ssid).c_str(),
            beerocks::message::WIFI_SSID_MAX_LENGTH);

        // copy sVapType
        vap_types[i].vap_type = curr_vap.vap_type;
        beerocks::string_utils::copy_string(vap_types[i].vap_label, curr_vap.vap_label.c_str(),
                                            beerocks::message::VAP_LABEL_MAX_LENGTH);
    }
}

static void build_channels_list(ieee1905_1::CmduMessageTx &cmdu_tx,
                                const std::map<uint8_t, bwl::sChannelInfo> &channels_list,
                                std::shared_ptr<beerocks_message::cChannelList> &channel_list_class)
{
    // Rank container for multiap preference calculation.
    // Key - rank average, value - rank average elements
    std::map<int32_t, std::set<int32_t>> ranks;

    // Copy the Rank from the channels list to a helper container "ranks" that will be used to
    // convert the rank to multi-ap preference.
    for (const auto &channel_element : channels_list) {
        const auto &channel_info = channel_element.second;
        for (const auto &bw_info : channel_info.bw_info_list) {
            auto rank = bw_info.second;
            if (rank == -1 && channel_info.dfs_state == beerocks::eDfsState::UNAVAILABLE) {
                continue;
            }

            // Copy rank to helper container that will help to convert the rank to multi-ap preference
            ranks[rank].insert(rank);
        }
    }

    // Multi-AP allows only 15 options of preference whereas the ranking from the ACS-Report has
    // 2^31 options.
    // To scale the rank to 1-14 (0 is not operable and represented by a rank of  -1), group
    // rankings with small delta until only 14 groups are left:
    // {group_rank_average, { rank1, rank2, rank3}}.
    // Note: Since "std::map" is ordered container, we don't have to sort it.
    LOG(DEBUG) << "Narrow ranks to groups, ranks.size()=" << ranks.size();
    constexpr uint8_t max_score = wfa_map::cPreferenceOperatingClasses::ePreference::PREFERRED14;
    while (ranks.size() > max_score) {
        auto min_delta = INT32_MAX;

        // Key = Min delta ranks group ID, Value: Min delta ranks
        std::unordered_map<uint16_t, std::set<int32_t>> min_delta_ranks_groups;
        uint16_t group_id = 0;
        for (auto it = std::next(ranks.begin()); it != ranks.end(); it++) {
            auto this_rank = it->first;
            auto prev_rank = std::prev(it)->first;
            auto delta     = this_rank - prev_rank;
            if (delta <= min_delta) {
                if (delta < min_delta) {
                    min_delta_ranks_groups.clear();
                    min_delta = delta;
                }
                min_delta_ranks_groups[group_id].insert(this_rank);
                min_delta_ranks_groups[group_id].insert(prev_rank);
                continue;
            }
            group_id++;
        }

        // Unify the original ranks which are under the same group, and add the unified group to
        // the ranks list. The two separated groups that that made the new group are removed.
        for (const auto &min_delta_ranks_group : min_delta_ranks_groups) {
            std::set<int32_t> unified_rank_elements;
            auto &min_delta_ranks_on_group = min_delta_ranks_group.second;
            for (const auto &min_delta_rank : min_delta_ranks_on_group) {
                unified_rank_elements.insert(ranks[min_delta_rank].begin(),
                                             ranks[min_delta_rank].end());
                ranks.erase(min_delta_rank);
            }
            auto average_rank =
                std::accumulate(unified_rank_elements.begin(), unified_rank_elements.end(), 0) /
                unified_rank_elements.size();

            ranks.emplace(average_rank, unified_rank_elements);
        }
    }

    // Fill the channels list on the CMDU using the helper container.
    LOG(DEBUG) << "Channels list: ";
    for (const auto &channel_info_pair : channels_list) {
        auto channel_info_tlv = channel_list_class->create_channels_list();
        if (!channel_info_tlv) {
            LOG(ERROR) << "Failed to allocate cChannel!";
            return;
        }
        const auto &channel_info           = channel_info_pair.second;
        channel_info_tlv->beacon_channel() = channel_info_pair.first;
        channel_info_tlv->tx_power_dbm()   = channel_info.tx_power_dbm;
        channel_info_tlv->dfs_state()      = [](const beerocks::eDfsState bwl_dfs_state) {
            switch (bwl_dfs_state) {
            case beerocks::eDfsState::USABLE: {
                return beerocks_message::eDfsState::USABLE;
            }
            case beerocks::eDfsState::UNAVAILABLE: {
                return beerocks_message::eDfsState::UNAVAILABLE;
            }
            case beerocks::eDfsState::AVAILABLE: {
                return beerocks_message::eDfsState::AVAILABLE;
            }
            default: {
                break;
            }
            }
            return beerocks_message::eDfsState::NOT_DFS;
        }(channel_info.dfs_state);

        if (!channel_info_tlv->alloc_supported_bandwidths(
                channel_info_pair.second.bw_info_list.size())) {
            LOG(ERROR) << "Failed to allocate sSupportedBandwidth list!";
            return;
        }

        for (uint8_t i = 0; i < channel_info_tlv->supported_bandwidths_length(); i++) {
            auto &supported_bw_info_tlv = std::get<1>(channel_info_tlv->supported_bandwidths(i));
            auto bw_it                  = std::next(channel_info.bw_info_list.begin(), i);
            supported_bw_info_tlv.bandwidth = bw_it->first;
            supported_bw_info_tlv.rank      = bw_it->second;

            auto print_channel_info = [&]() {
                auto dfs_state_to_string = [](beerocks_message::eDfsState dfs_state) {
                    if (dfs_state == beerocks_message::eDfsState::NOT_DFS) {
                        return "NOT_DFS";
                    } else if (dfs_state == beerocks_message::eDfsState::AVAILABLE) {
                        return "AVAILABLE";
                    } else if (dfs_state == beerocks_message::eDfsState::USABLE) {
                        return "USABLE";
                    } else if (dfs_state == beerocks_message::eDfsState::UNAVAILABLE) {
                        return "UNAVAILABLE";
                    }
                    return "Unknown_State";
                };

                LOG(DEBUG) << "channel=" << int(channel_info_pair.first) << ", bw="
                           << beerocks::utils::convert_bandwidth_to_string(
                                  beerocks::eWiFiBandwidth(bw_it->first))
                           << ", rank=" << supported_bw_info_tlv.rank << ", multiap_preference="
                           << int(supported_bw_info_tlv.multiap_preference)
                           << ", dfs_state=" << dfs_state_to_string(channel_info_tlv->dfs_state());
            };

            // If channel's DFS State is unavailable, set the channel preference to "Not Usable" (0).
            if (channel_info_tlv->dfs_state() == beerocks_message::eDfsState::UNAVAILABLE) {
                supported_bw_info_tlv.multiap_preference = 0;
                supported_bw_info_tlv.rank               = -1;
                continue;
            }

            // If the ACS_REPORT's ranking map is empty, set the preference score
            // to the lowest value, as the channel is valid, but not preferable.
            if (ranks.size() == 0) {
                supported_bw_info_tlv.multiap_preference = 1;
                print_channel_info();
                continue;
            }

            // The ranks are sorted since they are on an ordered container. Therefore, use the
            // the index of each element to calculate the Multi-AP preference by subtracting
            // the rank element index from 15 (Best rank).
            for (uint8_t rank_idx = 0; rank_idx < ranks.size(); rank_idx++) {
                auto &rank_group_set = std::next(ranks.begin(), rank_idx)->second;
                if (rank_group_set.find(supported_bw_info_tlv.rank) != rank_group_set.end()) {
                    supported_bw_info_tlv.multiap_preference = max_score - rank_idx;
                    break;
                }
            }
            print_channel_info();
        }

        channel_list_class->add_channels_list(channel_info_tlv);
    }
}

//////////////////////////////////////////////////////////////////////////////
/////////////////////////////// Implementation ///////////////////////////////
//////////////////////////////////////////////////////////////////////////////

using namespace beerocks;
using namespace son;

#define EACH_AP_MAN_STATE(DO)                                                                      \
    DO(INIT)                                                                                       \
    DO(WAIT_FOR_CONFIGURATION)                                                                     \
    DO(ATTACHING)                                                                                  \
    DO(ATTACHED)                                                                                   \
    DO(OPERATIONAL)                                                                                \
    DO(TERMINATED)

enum class ApManager::eApManagerState {
#define DEFINE_eApManagerState(X) X,
    EACH_AP_MAN_STATE(DEFINE_eApManagerState)
#undef DEFINE_eApManagerState
};

auto ApManager::sApManagerState::operator=(eApManagerState state) -> eApManagerState
{
    cur = state;
    max = std::min(eApManagerState::OPERATIONAL, std::max(max, cur));

    // The UDS server does not expect messages yet
    if (cur == eApManagerState::INIT || cur == eApManagerState::TERMINATED) {
        return cur;
    }

    auto to_string = [](eApManagerState e) {
        const char *arr[] = {
#define eApManagerState_to_string(x) #x " (",
            EACH_AP_MAN_STATE(eApManagerState_to_string)
#undef eApManagerState_to_string
        };
        auto i = (std::underlying_type<eApManagerState>::type)e;

        return arr[i] + std::to_string(i) + ')';
    };

    auto request = beerocks::message_com::create_vs_message<
        beerocks_message::cACTION_APMANAGER_STATE_NOTIFICATION>(parent->cmdu_tx);
    if (!request) {
        LOG(ERROR) << "Failed building message!";
        return cur;
    }

    request->set_curstate(to_string(cur));
    request->set_maxstate(to_string(max));
    parent->send_cmdu(parent->cmdu_tx);

    return cur;
}

#undef EACH_AP_MAN_STATE

ApManager::ApManager(const std::string &iface, beerocks::logging &logger,
                     std::shared_ptr<beerocks::CmduClientFactory> slave_cmdu_client_factory,
                     std::shared_ptr<beerocks::TimerManager> timer_manager,
                     std::shared_ptr<beerocks::EventLoop> event_loop)
    : cmdu_tx(m_tx_buffer, sizeof(m_tx_buffer)), m_logger(logger),
      m_state({this, eApManagerState::TERMINATED}),
      m_slave_cmdu_client_factory(slave_cmdu_client_factory), m_timer_manager(timer_manager),
      m_event_loop(event_loop)
{
    LOG_IF(!m_slave_cmdu_client_factory, FATAL) << "CMDU client factory is a null pointer!";
    LOG_IF(!m_timer_manager, FATAL) << "Timer manager is a null pointer!";
    LOG_IF(!m_event_loop, FATAL) << "Event loop is a null pointer!";

    m_iface = iface;
}

bool ApManager::create_ap_wlan_hal(const bwl::hal_conf_t &hal_conf)
{
    using namespace std::placeholders; // for `_1`

    // Create a new AP HAL instance
    ap_wlan_hal = bwl::ap_wlan_hal_create(m_iface, hal_conf,
                                          std::bind(&ApManager::hal_event_handler, this, _1));

    LOG_IF(!ap_wlan_hal, FATAL) << "Failed creating HAL instance!";

    return true;
}

bool ApManager::start()
{
    if (m_slave_client) {
        LOG(ERROR) << "AP manager is already started";
        return false;
    }

    // In case of error in one of the steps of this method, we have to undo all the previous steps
    // (like when rolling back a database transaction, where either all steps get executed or none
    // of them gets executed)
    beerocks::Transaction transaction;

    // Create a timer to run the FSM periodically
    m_fsm_timer = m_timer_manager->add_timer("AP Manager FSM", fsm_timer_period, fsm_timer_period,
                                             [&](int fd, beerocks::EventLoop &loop) {
                                                 bool continue_processing = true;
                                                 while (continue_processing) {
                                                     if (!ap_manager_fsm(continue_processing)) {
                                                         return false;
                                                     }
                                                 }

                                                 return true;
                                             });
    if (m_fsm_timer == beerocks::net::FileDescriptor::invalid_descriptor) {
        LOG(ERROR) << "Failed to create the FSM timer";
        return false;
    }
    LOG(DEBUG) << "FSM timer created with fd = " << m_fsm_timer;
    transaction.add_rollback_action([&]() { m_timer_manager->remove_timer(m_fsm_timer); });

    // Create an instance of a CMDU client connected to the CMDU server that is running in the slave
    m_slave_client = m_slave_cmdu_client_factory->create_instance();
    if (!m_slave_client) {
        LOG(ERROR) << "Failed to create instance of CMDU client";
        return false;
    }
    transaction.add_rollback_action([&]() { m_slave_client.reset(); });

    beerocks::CmduClient::EventHandlers handlers;
    // Install a CMDU-received event handler for CMDU messages received from the slave.
    handlers.on_cmdu_received = [&](uint32_t iface_index, const sMacAddr &dst_mac,
                                    const sMacAddr &src_mac,
                                    ieee1905_1::CmduMessageRx &cmdu_rx) { handle_cmdu(cmdu_rx); };

    // Install a connection-closed event handler.
    handlers.on_connection_closed = [&]() {
        LOG(ERROR) << "Slave socket disconnected!";
        // Don't put here a "m_slave_client.reset()" since it will destruct this function before it
        // ends, and will lead to a crash.
        m_state = eApManagerState::TERMINATED;
    };

    m_slave_client->set_handlers(handlers);
    transaction.add_rollback_action([&]() { m_slave_client->clear_handlers(); });

    m_state = eApManagerState::INIT;

    transaction.commit();

    LOG(DEBUG) << "started";

    return true;
}

bool ApManager::stop()
{
    bool ok = true;

    m_state = eApManagerState::TERMINATED;

    if (m_cancel_cac_timer != beerocks::net::FileDescriptor::invalid_descriptor) {
        if (!m_timer_manager->remove_timer(m_cancel_cac_timer)) {
            ok = false;
        }
    }

    if (m_slave_client) {
        m_slave_client.reset();
    }

    if (!m_timer_manager->remove_timer(m_fsm_timer)) {
        ok = false;
    }

    if (ap_wlan_hal) {
        for (auto &fd : m_ap_hal_ext_events) {
            if (fd > 0) {
                m_event_loop->remove_handlers(fd);
            }
        }
        m_dynamic_bss_ext_events_fds.clear();

        if (m_ap_hal_int_events > 0) {
            m_event_loop->remove_handlers(m_ap_hal_int_events);
        }

        ap_wlan_hal->detach();
        ap_wlan_hal.reset();
    }

    LOG(DEBUG) << "stopped";

    return ok;
}

bool ApManager::send_cmdu(ieee1905_1::CmduMessageTx &cmdu_tx)
{
    return m_slave_client->send_cmdu(cmdu_tx);
}

bool ApManager::ap_manager_fsm(bool &continue_processing)
{
    // Continue processing events if the state machine is in a transient state.
    // Transient states are INIT and ATTACHED. All other states are steady states.
    continue_processing = false;

    switch (m_state) {
    case eApManagerState::INIT: {
        auto request =
            message_com::create_vs_message<beerocks_message::cACTION_APMANAGER_UP_NOTIFICATION>(
                cmdu_tx);

        if (!request) {
            LOG(ERROR) << "Failed building message!";
            break;
        }
        request->set_iface_name(m_iface);

        send_cmdu(cmdu_tx);

        m_state = eApManagerState::WAIT_FOR_CONFIGURATION;

        continue_processing = true;

        // Set the timout to next select cycle
        m_state_timeout =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(SELECT_TIMEOUT_MSC);
        break;
    }
    case eApManagerState::WAIT_FOR_CONFIGURATION: {
        // On ACTION_APMANAGER_CONFIGURE handler, the ap_hal will be created, and the state will
        // change to ATTACHING state.
        if (std::chrono::steady_clock::now() > m_state_timeout) {
            LOG(ERROR) << "Agent did not send configuration message";
            return false;
        }
        break;
    }
    case eApManagerState::ATTACHING: {
        auto attach_state = ap_wlan_hal->attach();

        if (attach_state == bwl::HALState::Operational) {
            LOG(DEBUG) << "Move to ATTACHED state";
            m_state = eApManagerState::ATTACHED;
            break;
        }

        if (attach_state == bwl::HALState::Failed) {
            LOG(ERROR) << "Failed attaching to WLAN HAL";
            return false;
        }

        LOG(INFO) << "waiting to attach to " << ap_wlan_hal->get_radio_info().iface_name;
        break;
    }
    case eApManagerState::ATTACHED: {
        // External events
        int ext_event_fd_max = -1;
        m_ap_hal_ext_events  = ap_wlan_hal->get_ext_events_fds();
        if (m_ap_hal_ext_events.empty()) {
            ext_event_fd_max = 0;
        } else {
            for (auto &ext_event_fd : m_ap_hal_ext_events) {
                if (ext_event_fd < 0) {
                    ext_event_fd = beerocks::net::FileDescriptor::invalid_descriptor;
                    continue;
                }
                if (!register_ext_events_handlers(ext_event_fd)) {
                    return false;
                }
                LOG(DEBUG) << "External events queue with fd = " << ext_event_fd;
                ext_event_fd_max = std::max(ext_event_fd_max, ext_event_fd);
            }
        }
        if (ext_event_fd_max == 0) {
            LOG(DEBUG)
                << "No external event FD is available, periodic polling will be done instead.";
        } else if (ext_event_fd_max < 0) {
            LOG(ERROR) << "Invalid external event file descriptors: " << ext_event_fd_max;
            return false;
        }

        // Internal events
        m_ap_hal_int_events = ap_wlan_hal->get_int_events_fd();
        if (m_ap_hal_int_events > 0) {
            beerocks::EventLoop::EventHandlers int_events_handlers{
                .name = "ap_hal_int_events",
                .on_read =
                    [&](int fd, EventLoop &loop) {
                        if (!ap_wlan_hal->process_int_events()) {
                            LOG(ERROR) << "process_int_events() failed!";
                            return false;
                        }
                        return true;
                    },
                .on_write = nullptr,
                .on_disconnect =
                    [&](int fd, EventLoop &loop) {
                        LOG(ERROR) << "ap_hal_int_events disconnected!";
                        m_ap_hal_int_events = beerocks::net::FileDescriptor::invalid_descriptor;
                        return false;
                    },
                .on_error =
                    [&](int fd, EventLoop &loop) {
                        LOG(ERROR) << "ap_hal_int_events error!";
                        m_ap_hal_int_events = beerocks::net::FileDescriptor::invalid_descriptor;
                        return false;
                    },
            };
            if (!m_event_loop->register_handlers(m_ap_hal_int_events, int_events_handlers)) {
                LOG(ERROR) << "Unable to register handlers for internal events queue!";
                return false;
            }
            LOG(DEBUG) << "Internal events queue with fd = " << m_ap_hal_int_events;
        } else {
            LOG(ERROR) << "Invalid internal event file descriptor: " << m_ap_hal_int_events;
            return false;
        }

        // Set the time for the next heartbeat notification
        next_heartbeat_notification_timestamp =
            std::chrono::steady_clock::now() +
            std::chrono::seconds(HEARTBEAT_NOTIFICATION_DELAY_SEC);

        m_ap_support_zwdfs = ap_wlan_hal->is_zwdfs_supported();

        LOG(DEBUG) << "Move to OPERATIONAL state";
        m_state = eApManagerState::OPERATIONAL;

        continue_processing = true;

        break;
    }
    case eApManagerState::OPERATIONAL: {
        // Process external events
        auto itFdMax =
            std::max_element(std::begin(m_ap_hal_ext_events), std::end(m_ap_hal_ext_events));
        if (itFdMax == std::end(m_ap_hal_ext_events) || *itFdMax == 0) {
            // There is no socket for external events, so we simply try
            // to process any available periodically
            if (!ap_wlan_hal->process_ext_events()) {
                LOG(ERROR) << "process_ext_events() failed!";
                return false;
            }
        }

        auto now = std::chrono::steady_clock::now();
        // Send the VAP list first: the Agent ignores AP-enabled for BSSIDs it does not know.
        if (m_vaps_list_update_pending && now >= m_next_vaps_refresh_attempt) {
            handle_aps_update_list();
        }

        if (!m_pending_ap_enabled_notifications.empty() &&
            now >= m_next_ap_enabled_notification_attempt) {
            for (auto pending_it = m_pending_ap_enabled_notifications.begin();
                 pending_it != m_pending_ap_enabled_notifications.end();) {
                const int vap_id = *pending_it++;
                handle_ap_enabled(vap_id);
            }
            if (!m_pending_ap_enabled_notifications.empty()) {
                m_next_ap_enabled_notification_attempt = now + vaps_refresh_retry_period;
            }
        }

        // Send Heartbeat notification if needed
        if (now > next_heartbeat_notification_timestamp) {
            send_heartbeat();
            next_heartbeat_notification_timestamp =
                now + std::chrono::seconds(HEARTBEAT_NOTIFICATION_DELAY_SEC);
        }

        forget_departed_clients();

        // Long running operations prevent the event loop from doing anything else (i.e.: the
        // event loop is not able to react to any incoming request in the meantime).
        // Therefore, limit the maximum amount of time that the following method can run,
        // instead of letting it run non-stop for what could be quite a long time if there
        // are many clients already connected.
        auto max_iteration_timeout = std::chrono::steady_clock::now() + fsm_timer_period / 2;

        if (m_generate_connected_clients_events &&
            (m_next_generate_connected_events_time < std::chrono::steady_clock::now())) {
            bool is_finished_all_clients = false;
            // If there is not enough time to generate all events, the method will be called in the
            // next FSM iteration, and so on until all connected clients are eventually reported.
            auto max_generate_timeout =
                (std::chrono::steady_clock::now() +
                 std::chrono::milliseconds(GENERATE_CONNECTED_EVENTS_WORK_TIME_LIMIT_MSEC));
            max_generate_timeout = std::min(max_generate_timeout, max_iteration_timeout);
            // If there is not enough time to generate all events, the method will be called in the
            // next FSM iteration, and so on until all connected clients are eventually reported.
            if (!ap_wlan_hal->generate_connected_clients_events(is_finished_all_clients,
                                                                max_generate_timeout)) {
                LOG(ERROR) << "Failed to generate connected clients events";
                return false;
            }
            m_next_generate_connected_events_time =
                std::chrono::steady_clock::now() +
                std::chrono::milliseconds(GENERATE_CONNECTED_EVENTS_DELAY_MSEC);
            // Reset the flag if finished to generate all clients' events
            m_generate_connected_clients_events = !is_finished_all_clients;
        }

        // Allow clients with expired blocking period timer
        allow_expired_clients();
        break;
    }
    case eApManagerState::TERMINATED: {
        LOG(DEBUG) << "State TERMINATED, removing Agent client";
        if (m_slave_client) {
            m_slave_client.reset();
        }
        return false;
    }
    default:
        break;
    }

    return true;
}

void ApManager::handle_cmdu_ieee1905_1_message(ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto cmdu_message_type = cmdu_rx.getMessageType();

    switch (cmdu_message_type) {
    case ieee1905_1::eMessageType::UNASSOCIATED_STA_LINK_METRICS_QUERY_MESSAGE: {
        handle_unassoc_sta_link_metrics_query_message(cmdu_rx);
        break;
    }
    default:
        LOG(ERROR) << "Unknown CMDU message type: " << std::hex << int(cmdu_message_type);
    }
}

void ApManager::handle_unassoc_sta_link_metrics_query_message(ieee1905_1::CmduMessageRx &cmdu_rx)
{
    const auto mid = cmdu_rx.getMessageId();
    LOG(DEBUG) << "Received UNASSOCIATED_STA_LINK_METRICS_QUERY_MESSAGE, mid=" << std::hex << mid;
    auto unassoc_sta_link_metric_query =
        cmdu_rx.getClass<wfa_map::tlvUnassociatedStaLinkMetricsQuery>();
    if (!unassoc_sta_link_metric_query) {
        LOG(ERROR) << "Unassoc sta link metric query cmdu mid =" << mid << " get class failed";
        return;
    }

    // Send Ack for the Unassociated STA Link Metrics Query
    auto cmdu_tx_header = cmdu_tx.create(mid, ieee1905_1::eMessageType::ACK_MESSAGE);
    if (!cmdu_tx_header) {
        LOG(ERROR) << "cmdu creation of type ACK_MESSAGE, has failed";
        return;
    }
    send_cmdu(cmdu_tx);
    ap_wlan_hal->send_unassoc_sta_link_metric_query(unassoc_sta_link_metric_query);
}

void ApManager::handle_cmdu(ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto beerocks_header = message_com::parse_intel_vs_message(cmdu_rx);
    if (beerocks_header == nullptr) {
        handle_cmdu_ieee1905_1_message(cmdu_rx);
        return;
    }

    if (beerocks_header->action() != beerocks_message::ACTION_APMANAGER) {
        LOG(ERROR) << "Unsupported action: " << int(beerocks_header->action())
                   << " op=" << int(beerocks_header->action_op());
        return;
    }

    // Ignore configuration message if already configured.
    if (ap_wlan_hal &&
        (beerocks_header->action_op() == beerocks_message::ACTION_APMANAGER_CONFIGURE)) {
        LOG(ERROR) << "Already configured. Ignoring configuration message";
        return;
    }

    // Ignore messages other than the configuration message if not yet configured.
    if (!ap_wlan_hal &&
        (beerocks_header->action_op() != beerocks_message::ACTION_APMANAGER_CONFIGURE)) {
        LOG(ERROR) << "Not configured. Ignoring message with op="
                   << int(beerocks_header->action_op());
        return;
    }

    switch (beerocks_header->action_op()) {
    case beerocks_message::ACTION_APMANAGER_CONFIGURE: {
        LOG(TRACE) << "ACTION_APMANAGER_CONFIGURE";

        auto config = beerocks_header->addClass<beerocks_message::cACTION_APMANAGER_CONFIGURE>();
        if (!config) {
            LOG(ERROR) << "addClass cACTION_APMANAGER_CONFIGURE failed";
            return;
        }

        bwl::hal_conf_t hal_conf;
        hal_conf.ap_acs_enabled     = config->channel() == 0;
        hal_conf.certification_mode = config->certification_mode();
        hal_conf.multi_ap_profile   = config->multi_ap_profile();
        hal_conf.wpa_ctrl_path      = config->hostapd_ctrl_path_str();
        m_clients_measurement_mode  = config->clients_measurement_mode();
        m_bridge_iface              = config->bridge_iface().iface_name;

        for (size_t index = 0; index < config->monitored_vap_ifaces_size(); ++index) {
            auto monitored_vap = config->monitored_vap_ifaces(index);
            hal_conf.monitored_BSSs.emplace(std::get<1>(monitored_vap).iface_name);
        }

        if (create_ap_wlan_hal(hal_conf)) {
            LOG(DEBUG) << "Move to ATTACHING state";
            m_state = eApManagerState::ATTACHING;
        } else {
            m_state = eApManagerState::TERMINATED;
        }

        break;
    }
    case beerocks_message::ACTION_APMANAGER_ENABLE_APS_REQUEST: {
        LOG(TRACE) << "ACTION_APMANAGER_ENABLE_APS_REQUEST";

        auto notification =
            beerocks_header->addClass<beerocks_message::cACTION_APMANAGER_ENABLE_APS_REQUEST>();
        if (!notification) {
            LOG(ERROR) << "addClass cACTION_APMANAGER_ENABLE_APS_REQUEST failed";
            return;
        }

        auto response =
            message_com::create_vs_message<beerocks_message::cACTION_APMANAGER_ENABLE_APS_RESPONSE>(
                cmdu_tx);

        if (!response) {
            LOG(ERROR) << "Failed building message!";
            return;
        }

        // OpenWrt starts the AP. This handshake only snapshots the live channel.
        response->success() = ap_wlan_hal->refresh_radio_info() &&
                              ap_wlan_hal->get_radio_info().radio_state == bwl::eRadioState::ENABLED;
        const bool ready = response->success();
        send_cmdu(cmdu_tx);
        if (ready) {
            auto csa_notification = message_com::create_vs_message<
                beerocks_message::cACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION>(cmdu_tx);
            if (!csa_notification) {
                LOG(ERROR) << "Failed building message!";
                return;
            }
            fill_cs_params(csa_notification->cs_params());
            send_cmdu(cmdu_tx);
        }
        break;
    }
    case beerocks_message::ACTION_APMANAGER_CHANNELS_LIST_REQUEST: {

        // Read supported_channels (From Netlink HW Features)
        // Refreshing the radio info updates the DFS State of each channel on the channels list.
        if (!ap_wlan_hal->refresh_radio_info()) {
            LOG(ERROR) << "Failed to refresh_radio_info";
            return;
        }

        // Update channels ranking (From ACS Report)
        if (!ap_wlan_hal->read_acs_report()) {

            // If the ACS report is available, it is used to evaluate the ranks of the channels.
            // If it is not available or fails, the default procedure is followed.
            // In either case, the function does not return early even if read_acs_report fails.
            LOG(ERROR) << "Failed to read acs report";
        }

        auto response = beerocks::message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_CHANNELS_LIST_RESPONSE>(cmdu_tx,
                                                                        beerocks_header->id());
        if (!response) {
            LOG(ERROR) << "Failed building message!";
            return;
        }

        auto channel_list_class = response->create_channel_list();

        build_channels_list(cmdu_tx, ap_wlan_hal->get_radio_info().channels_list,
                            channel_list_class);

        response->add_channel_list(channel_list_class);

        send_cmdu(cmdu_tx);
        break;
    }
    case beerocks_message::ACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_REQUEST: {
        auto request = beerocks_header->addClass<
            beerocks_message::cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_REQUEST>();
        if (request == nullptr) {
            LOG(ERROR) << "addClass cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_REQUEST failed";
            return;
        }
        std::string sta_mac = tlvf::mac_to_string(request->params().mac);
        LOG(DEBUG) << "APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_REQUEST cross, curr id="
                   << sta_unassociated_rssi_measurement_header_id
                   << " request id=" << int(beerocks_header->id());
        bool ap_busy   = false;
        bool bwl_error = false;
        if (sta_unassociated_rssi_measurement_header_id == -1) {
            auto response = message_com::create_vs_message<
                beerocks_message::cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_CMD_RESPONSE>(
                cmdu_tx, beerocks_header->id());
            if (response == nullptr) {
                LOG(ERROR) << "Failed building message!";
                return;
            }

            response->mac() = tlvf::mac_from_string(sta_mac);
            send_cmdu(cmdu_tx);
            LOG(DEBUG)
                << "send sACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_CMD_RESPONSE, sta_mac = "
                << sta_mac;

            auto bandwidth = (beerocks::eWiFiBandwidth)request->params().bandwidth;
            if (ap_wlan_hal->sta_unassoc_rssi_measurement(
                    sta_mac, request->params().channel, bandwidth,
                    request->params().vht_center_frequency, request->params().measurement_delay,
                    request->params().mon_ping_burst_pkt_num)) {
            } else {
                bwl_error = true;
                LOG(ERROR) << "sta_unassociated_rssi_measurement failed!";
            }

            sta_unassociated_rssi_measurement_header_id = beerocks_header->id();
            LOG(DEBUG) << "CLIENT_RX_RSSI_MEASUREMENT_REQUEST, mac = " << sta_mac
                       << " channel = " << int(request->params().channel)
                       << " bandwidth = " << beerocks::utils::convert_bandwidth_to_string(bandwidth)
                       << " vht_center_frequency = " << int(request->params().vht_center_frequency)
                       << " id = " << sta_unassociated_rssi_measurement_header_id;
        } else {
            ap_busy = true;
            LOG(WARNING)
                << "busy!, send response to retry CLIENT_RX_RSSI_MEASUREMENT_REQUEST, mac = "
                << sta_mac;
        }

        if (ap_busy || bwl_error) {
            auto response = message_com::create_vs_message<
                beerocks_message::cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE>(
                cmdu_tx, beerocks_header->id());
            if (response == nullptr) {
                LOG(ERROR) << "Failed building message!";
                return;
            }
            response->params().result.mac = request->params().mac;
            response->params().rx_rssi    = beerocks::RSSI_INVALID;
            response->params().rx_snr     = beerocks::SNR_INVALID;
            response->params().rx_packets = -1;

            send_cmdu(cmdu_tx);
        }
        break;
    }
    case beerocks_message::ACTION_APMANAGER_CLIENT_DISCONNECT_REQUEST: {
        auto request =
            beerocks_header
                ->addClass<beerocks_message::cACTION_APMANAGER_CLIENT_DISCONNECT_REQUEST>();
        if (!request) {
            LOG(ERROR) << "addClass cACTION_APMANAGER_CLIENT_DISCONNECT_REQUEST failed";
            return;
        }
        // The client may have returned, or the other AP may have replayed an old association.
        // Only its silence after a probe proves that it left.
        // Read the clock first: the client can answer before probe_sta() returns.
        const auto probed = std::chrono::steady_clock::now();
        if (ap_wlan_hal->probe_sta(request->vap_id(), request->mac())) {
            m_departed_clients.insert({request->mac(), {request->vap_id(), probed}});
        }
        break;
    }
    case beerocks_message::ACTION_APMANAGER_CLIENT_BSS_STEER_REQUEST: {
        auto request =
            beerocks_header
                ->addClass<beerocks_message::cACTION_APMANAGER_CLIENT_BSS_STEER_REQUEST>();
        if (request == nullptr) {
            LOG(ERROR) << "addClass cACTION_APMANAGER_CLIENT_BSS_STEER_REQUEST failed";
            return;
        }

        auto bssid                    = tlvf::mac_to_string(request->params().cur_bssid);
        const auto &vap_unordered_map = ap_wlan_hal->get_radio_info().available_vaps;
        auto it = std::find_if(vap_unordered_map.begin(), vap_unordered_map.end(),
                               [&](const std::pair<int, bwl::VAPElement> &element) {
                                   return element.second.mac == bssid;
                               });

        if (it == vap_unordered_map.end()) {
            //AP does not have the requested vap, probably will be handled on the other AP
            return;
        }
        if (!request->params().voluntary || request->params().disassoc_imminent ||
            request->params().disassoc_timer_ms || request->params().abridged ||
            !ap_wlan_hal->can_suggest_transition(it->first, request->params().mac)) {
            LOG(INFO) << "Skipping BTM request for " << request->params().mac;
            return;
        }

        bwl::ap_wlan_hal::sBtmRequestParams btm_params;
        btm_params.vap_id     = it->first;
        btm_params.mac        = request->params().mac;
        btm_params.bssid      = request->params().target.bssid;
        btm_params.oper_class = request->params().target.operating_class;
        btm_params.chan       = request->params().target.channel;
        btm_params.disassoc_timer_btt = 0;
        btm_params.valid_int_btt      = bss_steer_valid_int;
        btm_params.reason             = request->params().target.reason;
        btm_params.pref_list_included = true; // since a valid target BSSID is always assumed
        btm_params.abridged           = request->params().abridged;
        btm_params.disassoc_imminent  = request->params().disassoc_imminent;

        LOG(DEBUG) << "CLIENT_BSS_STEER (802.11v) for sta_mac = "
                   << tlvf::mac_to_string(btm_params.mac)
                   << " to bssid = " << tlvf::mac_to_string(btm_params.bssid)
                   << " channel = " << btm_params.chan << " op_class = " << btm_params.oper_class;

        ap_wlan_hal->sta_bss_steer(btm_params);
        break;
    }
    case beerocks_message::ACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_REQUEST: {
        LOG(INFO) << "handle ACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_REQUEST";
        if (!handle_aps_update_list()) {
            LOG(ERROR) << "Failed notifying vaps list update!";
            return;
        }

        break;
    }
    case beerocks_message::
        ACTION_APMANAGER_HOSTAP_GENERATE_CLIENT_ASSOCIATION_NOTIFICATIONS_REQUEST: {
        m_generate_connected_clients_events = true;
        if (!ap_wlan_hal->pre_generate_connected_clients_events()) {
            LOG(WARNING) << "Failed to prepare for generate of clients connected events";
        }
        break;
    }
    case beerocks_message::ACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE: {
        auto msg = beerocks_header
                       ->addClass<beerocks_message::cACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE>();
        if (!msg) {
            LOG(ERROR) << "addClass has failed";
            return;
        }
        m_multiap_controller_profile = msg->profile();
        break;
    }
    case beerocks_message::ACTION_APMANAGER_MULTI_CHAN_BEACON_11K_REQUEST: {
        LOG(DEBUG) << "Received ACTION_APMANAGER_MULTI_CHAN_BEACON_11K_REQUEST";

        auto msg =
            beerocks_header
                ->addClass<beerocks_message::cACTION_APMANAGER_MULTI_CHAN_BEACON_11K_REQUEST>();
        if (!msg) {
            LOG(ERROR) << "addClass has failed";
            return;
        }

        std::chrono::milliseconds timer_interval(msg->timeout());
        sBeaconMetricsResponse beacon_metrics_response = {};

        // Replace an orphaned collection after a reset or delayed timeout.
        cancel_beacon_response(msg->sta_mac());
        beacon_metrics_response.sta_mac = msg->sta_mac();
        beacon_metrics_response.collection_id = beerocks_header->id();

        /* Set a timer to send the stored beacon reports for target STA */
        beacon_metrics_response.resp_timer = m_timer_manager->add_timer(
            tlvf::mac_to_string(msg->sta_mac()) + " - Beacon Metrics Response", timer_interval,
            timer_interval, [&](int fd, beerocks::EventLoop &loop) {
                beacon_metrics_response_cb(fd);
                return true;
            });

        if (beacon_metrics_response.resp_timer ==
            beerocks::net::FileDescriptor::invalid_descriptor) {
            LOG(ERROR) << "Failed to create the beacon metrics response timer";
            return;
        }

        m_beacon_metrics_response.push_back(beacon_metrics_response);

        LOG(DEBUG) << "Beacon Metrics Response scheduled, sta_mac: "
                   << beacon_metrics_response.sta_mac;

        break;
    }
    default: {
        LOG(ERROR) << "Unsupported header action_op: " << int(beerocks_header->action_op());
        break;
    }
    }
}

void ApManager::cancel_beacon_response(const sMacAddr &sta_mac)
{
    auto it = std::find_if(m_beacon_metrics_response.begin(), m_beacon_metrics_response.end(),
                           [&](const sBeaconMetricsResponse &response) {
                               return response.sta_mac == sta_mac;
                           });
    if (it != m_beacon_metrics_response.end()) {
        m_timer_manager->remove_timer(it->resp_timer);
        m_beacon_metrics_response.erase(it);
    }
}

void ApManager::beacon_metrics_response_cb(int fd)
{
    auto it = std::find_if(
        m_beacon_metrics_response.begin(), m_beacon_metrics_response.end(),
        [&fd](const sBeaconMetricsResponse &response) { return response.resp_timer == fd; });

    m_timer_manager->remove_timer(fd);

    if (it == m_beacon_metrics_response.end()) {
        LOG(DEBUG) << "Queued beacon response not found!";
        return;
    }

    auto response = std::move(*it);
    m_beacon_metrics_response.erase(it);

    // Respond separately to each received report frame. Transport fragments only between
    // TLVs, so split an unusually large frame's results into additional bounded responses.
    auto send_reports = [this, &response](const std::vector<sBeaconReport> &reports) {
        auto next_report       = reports.cbegin();
        const auto report_size = wfa_map::cMeasurementReportElement::get_initial_size();
        const auto max_size = tlvf::MAX_TLV_SIZE - ieee1905_1::tlvEndOfMessage::get_initial_size();
        do {
            if (!cmdu_tx.create(response.collection_id,
                                ieee1905_1::eMessageType::BEACON_METRICS_RESPONSE_MESSAGE)) {
                LOG(ERROR) << "cmdu creation of type BEACON_METRICS_RESPONSE_MESSAGE failed!";
                return false;
            }

            auto tlv = cmdu_tx.addClass<wfa_map::tlvBeaconMetricsResponse>();
            if (!tlv) {
                LOG(ERROR) << "addClass tlvBeaconMetricsResponse failed!";
                return false;
            }
            tlv->associated_sta_mac() = response.sta_mac;

            while (next_report != reports.cend() && tlv->getLen() + report_size <= max_size &&
                   tlv->measurement_report_list_length() < std::numeric_limits<uint8_t>::max()) {
                if (!append_beacon_report(*tlv, next_report->params)) {
                    LOG(ERROR) << "Failed to add beacon measurement report";
                    return false;
                }
                ++next_report;
            }

            if (tlv->measurement_report_list_length() == 0) {
                if (next_report != reports.cend()) {
                    LOG(ERROR) << "Beacon measurement report does not fit in a response";
                    return false;
                }
                tlv->reserved() = wfa_map::cMeasurementReportElement::BEACON_REPORT_RESP_NO_REPORT;
            }

            LOG(DEBUG) << "Sending BEACON_METRICS_RESPONSE_MESSAGE with "
                       << unsigned(tlv->measurement_report_list_length()) << " of "
                       << reports.size() << " report(s) from one frame for " << response.sta_mac;
            if (!send_cmdu(cmdu_tx)) {
                LOG(ERROR) << "Failed to send Beacon Metrics Response batch for "
                           << response.sta_mac;
                return false;
            }
        } while (next_report != reports.cend());
        return true;
    };

    if (response.beacon_report_frames.empty()) {
        send_reports({});
        return;
    }
    for (const auto &reports : response.beacon_report_frames) {
        if (!send_reports(reports)) {
            return;
        }
    }
}

void ApManager::fill_cs_params(beerocks_message::sApChannelSwitch &params)
{
    params.tx_power                  = static_cast<int8_t>(ap_wlan_hal->get_radio_info().tx_power);
    params.channel                   = ap_wlan_hal->get_radio_info().channel;
    params.bandwidth                 = ap_wlan_hal->get_radio_info().bandwidth;
    params.channel_ext_above_primary = ap_wlan_hal->get_radio_info().channel_ext_above;
    params.vht_center_frequency      = ap_wlan_hal->get_radio_info().vht_center_freq;
    params.switch_reason             = uint8_t(ap_wlan_hal->get_radio_info().last_csa_sw_reason);
    params.is_dfs_channel            = ap_wlan_hal->get_radio_info().is_dfs_channel;
}

void ApManager::fill_sr_params(beerocks_message::sSpatialReuseParams &params)
{
    son::wireless_utils::sSpatialReuseParams spatial_reuse_params;

    if (!ap_wlan_hal->get_spatial_reuse_config(spatial_reuse_params)) {
        LOG(ERROR) << "get_spatial_reuse_config failed";
    }

    params.bss_color         = spatial_reuse_params.bss_color;
    params.partial_bss_color = spatial_reuse_params.partial_bss_color;
    params.hesiga_spatial_reuse_value15_allowed =
        spatial_reuse_params.hesiga_spatial_reuse_value15_allowed;
    params.srg_information_valid     = spatial_reuse_params.srg_information_valid;
    params.non_srg_offset_valid      = spatial_reuse_params.non_srg_offset_valid;
    params.psr_disallowed            = spatial_reuse_params.psr_disallowed;
    params.non_srg_obsspd_max_offset = spatial_reuse_params.non_srg_obsspd_max_offset;
    params.srg_obsspd_min_offset     = spatial_reuse_params.srg_obsspd_min_offset;
    params.srg_obsspd_max_offset     = spatial_reuse_params.srg_obsspd_max_offset;
    params.srg_bss_color_bitmap      = spatial_reuse_params.srg_bss_color_bitmap;
    params.srg_partial_bssid_bitmap  = spatial_reuse_params.srg_partial_bssid_bitmap;
}

bool ApManager::hal_event_handler(bwl::base_wlan_hal::hal_event_ptr_t event_ptr)
{
    if (!event_ptr) {
        LOG(ERROR) << "Invalid event!";
        return false;
    }

    if (!m_slave_client) {
        LOG(ERROR) << "Not connected to slave!";
        return false;
    }

    // AP Event & Data
    typedef bwl::ap_wlan_hal::Event Event;
    auto event = (Event)(event_ptr->first);
    auto data  = event_ptr->second.get();

    switch (event) {

    case Event::AP_Attached: {
        handle_hostapd_attached();
    } break;

    case Event::Interface_Connected_OK:
    case Event::Interface_Reconnected_OK:
    case Event::AP_Enabled: {
        if (!data) {
            LOG(ERROR) << "AP_Enabled without data!";
            return false;
        }

        auto msg = static_cast<bwl::sHOSTAP_ENABLED_NOTIFICATION *>(data);
        if (msg->vap_id < beerocks::IFACE_VAP_ID_MIN || msg->vap_id > beerocks::IFACE_VAP_ID_MAX) {
            LOG(ERROR) << "Ignoring AP-enabled with invalid vap_id=" << int(msg->vap_id);
            break;
        }
        if (!handle_ap_enabled(msg->vap_id)) {
            schedule_ap_enabled_notification(msg->vap_id);
        }

    } break;

    case Event::APS_update_list: {
        handle_aps_update_list();
    } break;

    // ACS/CSA Completed
    case Event::ACS_Completed:
    case Event::CSA_Finished: {

        ap_wlan_hal->read_acs_report();
        ap_wlan_hal->refresh_radio_info();

        LOG(INFO) << ((event == Event::ACS_Completed) ? "ACS_Completed" : "CSA_Finished:")
                  << " channel = " << int(ap_wlan_hal->get_radio_info().channel)
                  << " bandwidth = " << ap_wlan_hal->get_radio_info().bandwidth
                  << " channel_ext_above_primary = "
                  << int(ap_wlan_hal->get_radio_info().channel_ext_above)
                  << " vht_center_frequency = "
                  << int(ap_wlan_hal->get_radio_info().vht_center_freq)
                  << " last_csa_switch_reason enum = "
                  << int(ap_wlan_hal->get_radio_info().last_csa_sw_reason);

        if (event == Event::ACS_Completed) {
            auto notification = message_com::create_vs_message<
                beerocks_message::cACTION_APMANAGER_HOSTAP_ACS_NOTIFICATION>(cmdu_tx);
            if (notification == nullptr) {
                LOG(ERROR) << "Failed building message!";
                return false;
            }
            fill_cs_params(notification->cs_params());
            acs_completed_vap_update = true;

            send_cmdu(cmdu_tx);
        } else if (!csa_notification_timer_on()) {
            LOG(DEBUG) << "csa_notification_timer isn't enabled. CSA notification can be sent";
            auto notification = message_com::create_vs_message<
                beerocks_message::cACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION>(cmdu_tx);
            if (!notification) {
                LOG(ERROR) << "Failed building message!";
                return false;
            }
            fill_cs_params(notification->cs_params());
            send_cmdu(cmdu_tx);
        }
    } break;

    // STA Connected
    case Event::STA_Connected: {

        if (!data) {
            LOG(ERROR) << "STA_Connected without data!";
            return false;
        }

        auto msg = static_cast<bwl::sACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION *>(data);

        auto notification = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION>(cmdu_tx);
        if (notification == nullptr) {
            LOG(ERROR) << "Failed building message!";
            return false;
        }

        auto vap_node = ap_wlan_hal->get_radio_info().available_vaps.find(msg->params.vap_id);
        if (vap_node == ap_wlan_hal->get_radio_info().available_vaps.end()) {
            LOG(ERROR) << "Can't find vap with id " << int(msg->params.vap_id);
            return false;
        }

        if (!association::set_identity(*notification, msg->params, vap_node->second.mac)) {
            LOG(WARNING) << "Ignoring inconsistent association on VAP " << int(msg->params.vap_id)
                         << " for " << msg->params.mac << " BSSID=" << msg->params.bssid;
            return true;
        }

        cancel_beacon_response(msg->params.mac);
        m_departed_clients.erase(msg->params.mac);
        LOG(INFO) << "STA_Connected mac = " << notification->mac()
                  << " BSSID = " << notification->bssid();

        notification->capabilities()       = msg->params.capabilities;
        notification->multi_ap_profile()   = msg->params.multi_ap_profile;
        notification->mlo_modes()          = msg->params.mlo_modes;
        notification->num_affiliated_sta() = 0;

        if (msg->params.num_affiliated_sta > 0) {
            LOG(INFO) << "Processing " << int(msg->params.num_affiliated_sta)
                      << " affiliated STAs, notification APMLD=" << notification->bssid();
            for (size_t idx = 0; idx < msg->params.num_affiliated_sta; ++idx) {
                auto affiliated_sta_ptr = notification->create_affiliated_sta();
                if (!affiliated_sta_ptr) {
                    LOG(ERROR) << "Failed to create affiliated_sta_ptr for index " << idx;
                    continue;
                }
                affiliated_sta_ptr->bssid() = msg->params.affiliated_sta[idx].bssid;
                affiliated_sta_ptr->mac()   = msg->params.affiliated_sta[idx].affiliated_sta_mac;

                if (!notification->add_affiliated_sta(std::move(affiliated_sta_ptr))) {
                    LOG(ERROR) << "Failed to add affiliated_sta[" << idx << "] to notification";
                }
            }
        }

        const auto length = msg->params.association_frame_length;
        if (length > sizeof(msg->params.association_frame) ||
            (length && !notification->set_association_frame(msg->params.association_frame, length))) {
            LOG(ERROR) << "Failed to attach association frame of length " << length;
            return false;
        }

        send_cmdu(cmdu_tx);
    } break;

    case Event::STA_WDS_Iface_Ready: {

        if (!data) {
            LOG(ERROR) << "STA_WDS_Iface_Ready without data!";
            return false;
        }

        auto msg = static_cast<bwl::sACTION_APMANAGER_WDS_IFACE_NOTIFICATION *>(data);

        auto notification = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_WDS_IFACE_NOTIFICATION>(cmdu_tx);
        if (notification == nullptr) {
            LOG(ERROR) << "Failed building message!";
            return false;
        }

        notification->mac()    = msg->params.mac;
        notification->bssid()  = msg->params.bssid;
        notification->vap_id() = msg->params.vap_id;
        notification->set_wds_iface_name(msg->params.wds_iface_name);

        LOG(INFO) << "STA_WDS_Iface_Ready mac = " << msg->params.mac
                  << " BSSID = " << msg->params.bssid << " iface = " << msg->params.wds_iface_name;

        send_cmdu(cmdu_tx);
    } break;

    // STA Disconnected
    case Event::STA_Disconnected: {

        if (!data) {
            LOG(ERROR) << "STA_Disconnected without data!";
            return false;
        }

        auto msg = static_cast<bwl::sACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION *>(data);
        std::string mac = tlvf::mac_to_string(msg->params.mac);
        cancel_beacon_response(msg->params.mac);
        m_departed_clients.erase(msg->params.mac);
        LOG(INFO) << "STA_Disconnected client " << mac;

        auto it = std::find_if(
            pending_disable_vaps.begin(), pending_disable_vaps.end(),
            [&](pending_disable_vap_t vap) { return (vap.vap_id == msg->params.vap_id); });

        if (it == pending_disable_vaps.end()) {
            pending_disable_vaps.push_back({
                .vap_id  = msg->params.vap_id,
                .timeout = std::chrono::steady_clock::now() +
                           std::chrono::seconds(DISABLE_BACKHAUL_VAP_TIMEOUT_SEC),
            });
        }

        auto notification = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION>(cmdu_tx);

        if (notification == nullptr) {
            LOG(ERROR) << "Failed building message!";
            return false;
        }
        auto vap_node = ap_wlan_hal->get_radio_info().available_vaps.find(msg->params.vap_id);
        if (vap_node == ap_wlan_hal->get_radio_info().available_vaps.end()) {
            LOG(ERROR) << "Can't find vap with id " << int(msg->params.vap_id);
            return false;
        }

        notification->params().mac    = msg->params.mac;
        notification->params().bssid  = tlvf::mac_from_string(vap_node->second.mac);
        notification->params().vap_id = msg->params.vap_id;
        notification->params().reason = msg->params.reason;
        notification->params().source = msg->params.source;
        notification->params().type   = msg->params.type;

        send_cmdu(cmdu_tx);
    } break;

    case Event::STA_Affiliated_Link_Changed: {

        if (!data) {
            LOG(ERROR) << " STA_Affiliated_Link_Changed without data!";
            return false;
        }

        auto msg = static_cast<bwl::sACTION_APMANAGER_AFFILIATED_LINK_CHANGED_NOTIFICATION *>(data);
        auto notification = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_AFFILIATED_LINK_CHANGED_NOTIFICATION>(cmdu_tx);
        if (notification == nullptr) {
            LOG(ERROR) << "Failed building STA_Affiliated_Link_Changed message!";
            return false;
        }

        notification->sta_mld_mac()        = msg->sta_mld_mac;
        notification->affiliated_sta_mac() = msg->affiliated_sta_mac;
        notification->bssid()              = msg->bssid;
        notification->action()             = static_cast<uint8_t>(msg->action);

        LOG(DEBUG) << " Sending CMDU to son_slave_thread"
                   << " | sta_mld_mac = " << notification->sta_mld_mac()
                   << " | affiliated_sta_mac = " << notification->affiliated_sta_mac()
                   << " | bssid = " << notification->bssid()
                   << " | action = " << int(notification->action());
        send_cmdu(cmdu_tx);
    } break;

    // BSS Transition (802.11v)
    case Event::BSS_TM_Response: {

        if (!data) {
            LOG(ERROR) << "BSS_TM_Response without data!";
            return false;
        }

        auto msg = static_cast<bwl::sACTION_APMANAGER_CLIENT_BSS_STEER_RESPONSE *>(data);
        LOG(INFO) << "BSS_STEER_RESPONSE client " << msg->params.mac
                  << " status_code=" << int(msg->params.status_code);

        auto response = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_CLIENT_BSS_STEER_RESPONSE>(cmdu_tx);

        if (response == nullptr) {
            LOG(ERROR) << "Failed building message!";
            return false;
        }

        response->params().mac          = msg->params.mac;
        response->params().status_code  = msg->params.status_code;
        response->params().source_bssid = msg->params.source_bssid;
        response->params().target_bssid = msg->params.target_bssid;

        send_cmdu(cmdu_tx);

    } break;

    // Unassociated STA Measurement
    case Event::STA_Unassoc_RSSI: {

        if (!data) {
            LOG(ERROR) << "STA_Unassoc_RSSI without data!";
            return false;
        }

        auto msg = static_cast<bwl::sACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE *>(data);

        LOG(INFO) << "CLIENT_RX_RSSI_MEASUREMENT_RESPONSE for mac " << msg->params.result.mac
                  << " id=" << sta_unassociated_rssi_measurement_header_id;

        if (sta_unassociated_rssi_measurement_header_id > -1) {
            // Build the response message
            auto response = message_com::create_vs_message<
                beerocks_message::cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE>(
                cmdu_tx, sta_unassociated_rssi_measurement_header_id);
            if (response == nullptr) {
                LOG(ERROR) << "Failed building "
                              "cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE message!";
                break;
            }

            response->params().result.mac        = msg->params.result.mac;
            response->params().rx_phy_rate_100kb = msg->params.rx_phy_rate_100kb;
            response->params().tx_phy_rate_100kb = msg->params.tx_phy_rate_100kb;
            response->params().rx_rssi           = msg->params.rx_rssi;
            response->params().rx_packets        = msg->params.rx_packets;
            response->params().src_module        = msg->params.src_module;

            send_cmdu(cmdu_tx);
        } else {
            LOG(ERROR) << "sta_unassociated_rssi_measurement_header_id == -1";
            return false;
        }

        // Clear the ID
        sta_unassociated_rssi_measurement_header_id = -1;

    } break;

    case Event::STA_Unassoc_Link_Metrics: {
        // Create Unassoc STA Link Metrics Response Message
        auto cmdu_tx_header = cmdu_tx.create(
            0, ieee1905_1::eMessageType::UNASSOCIATED_STA_LINK_METRICS_RESPONSE_MESSAGE);
        if (!cmdu_tx_header) {
            LOG(ERROR)
                << "cmdu creation of type UNASSOCIATED_STA_LINK_METRICS_RESPONSE_MESSAGE failed!";
            return false;
        }
        auto tlvUnassociatedStaLinkMetricsResponse =
            cmdu_tx.addClass<wfa_map::tlvUnassociatedStaLinkMetricsResponse>();
        if (!tlvUnassociatedStaLinkMetricsResponse) {
            LOG(ERROR) << "addClass tlvUnassociatedStaLinkMetricsResponse failed!";
            return false;
        }

        // Fill the response data
        if (!ap_wlan_hal->prepare_unassoc_sta_link_metrics_response(
                tlvUnassociatedStaLinkMetricsResponse)) {
            LOG(ERROR) << " prepare_unassoc_sta_link_metrics_response failed!";
            return false;
        }

        LOG(DEBUG)
            << "Sending ieee1905_1::eMessageType::UNASSOCIATED_STA_LINK_METRICS_RESPONSE_MESSAGE";
        // Send Unassoc Sta link metrics report
        send_cmdu(cmdu_tx);

    } break;

    // STA Softblock Message Dropped
    case Event::STA_Steering_Probe_Req: {

        if (!data) {
            LOG(ERROR) << "STA_Steering_Probe_Req without data!";
            return false;
        }

        auto msg =
            static_cast<bwl::sACTION_APMANAGER_STEERING_EVENT_PROBE_REQ_NOTIFICATION *>(data);

        LOG(INFO) << "CLIENT_SOFTBLOCK_NOTIFICATION for client mac " << msg->params.client_mac;

        // Build the response message
        auto notification = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_STEERING_EVENT_PROBE_REQ_NOTIFICATION>(cmdu_tx);
        if (notification == nullptr) {
            LOG(ERROR) << "Failed building cACTION_APMANAGER_STEERING_EVENT_PROBE_REQ_NOTIFICATION "
                          "message!";
            break;
        }

        notification->params().client_mac = msg->params.client_mac;
        notification->params().bssid      = msg->params.bssid;
        notification->params().rx_snr     = msg->params.rx_snr;
        notification->params().blocked    = msg->params.blocked;
        notification->params().broadcast  = msg->params.broadcast;

        send_cmdu(cmdu_tx);

    } break;

    case Event::STA_Steering_Auth_Fail: {

        if (!data) {
            LOG(ERROR) << "STA_Steering_Auth_Fail without data!";
            return false;
        }

        auto msg =
            static_cast<bwl::sACTION_APMANAGER_STEERING_EVENT_AUTH_FAIL_NOTIFICATION *>(data);

        LOG(INFO) << "CLIENT_SOFTBLOCK_NOTIFICATION for client mac " << msg->params.client_mac;

        // Build the response message
        auto notification = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_STEERING_EVENT_AUTH_FAIL_NOTIFICATION>(cmdu_tx);
        if (notification == nullptr) {
            LOG(ERROR) << "Failed building cACTION_APMANAGER_STEERING_EVENT_AUTH_FAIL_NOTIFICATION "
                          "message!";
            break;
        }

        notification->params().client_mac = msg->params.client_mac;
        notification->params().bssid      = msg->params.bssid;
        notification->params().rx_snr     = msg->params.rx_snr;
        notification->params().blocked    = msg->params.blocked;
        notification->params().reject     = msg->params.reject;
        notification->params().reason     = msg->params.reason;

        send_cmdu(cmdu_tx);

    } break;

    case Event::DFS_CAC_Started: {

        if (!data) {
            LOG(ERROR) << "DFS_CAC_Started without data!";
            return false;
        }

        auto msg = static_cast<bwl::sACTION_APMANAGER_HOSTAP_DFS_CAC_STARTED_NOTIFICATION *>(data);
        LOG(INFO) << "DFS_EVENT_CAC_STARTED channel: " << msg->params.channel
                  << " secondary_channel: " << msg->params.secondary_channel
                  << " bandwidth: " << msg->params.bandwidth
                  << " cac_duration_sec: " << msg->params.cac_duration_sec;

        auto response = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_HOSTAP_DFS_CAC_STARTED_NOTIFICATION>(cmdu_tx);
        if (!response) {
            LOG(ERROR) << "Failed building cACTION_APMANAGER_HOSTAP_DFS_CAC_STARTED_NOTIFICATION "
                          "message!";
            break;
        }

        response->params().channel           = msg->params.channel;
        response->params().secondary_channel = msg->params.secondary_channel;
        response->params().bandwidth         = msg->params.bandwidth;
        response->params().cac_duration_sec  = msg->params.cac_duration_sec;

        send_cmdu(cmdu_tx);

    } break;

    // DFS CAC Completed
    case Event::DFS_CAC_Completed: {

        if (!data) {
            LOG(ERROR) << "DFS_CAC_Completed without data!";
            return false;
        }

        auto msg =
            static_cast<bwl::sACTION_APMANAGER_HOSTAP_DFS_CAC_COMPLETED_NOTIFICATION *>(data);
        LOG(INFO) << "DFS_EVENT_CAC_COMPLETED success = " << int(msg->params.success);

        auto response = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_HOSTAP_DFS_CAC_COMPLETED_NOTIFICATION>(cmdu_tx);
        if (response == nullptr) {
            LOG(ERROR) << "Failed building ACTION_APMANAGER_HOSTAP_DFS_CAC_COMPLETED_NOTIFICATION "
                          "message!";
            break;
        }

        response->params().timeout           = msg->params.timeout;
        response->params().frequency         = msg->params.frequency;
        response->params().center_frequency1 = msg->params.center_frequency1;
        response->params().center_frequency2 = msg->params.center_frequency2;
        response->params().success           = msg->params.success;
        response->params().channel           = msg->params.channel;
        response->params().bandwidth         = msg->params.bandwidth;

        send_cmdu(cmdu_tx);

    } break;

    // DFS NOP Finished
    case Event::DFS_NOP_Finished: {

        if (!data) {
            LOG(ERROR) << "DFS_CAC_Completed without data!";
            return false;
        }

        auto msg =
            static_cast<bwl::sACTION_APMANAGER_HOSTAP_DFS_CHANNEL_AVAILABLE_NOTIFICATION *>(data);
        LOG(INFO) << "DFS_EVENT_NOP_FINISHED "
                  << " channel = " << int(msg->params.channel) << " bw = "
                  << beerocks::utils::convert_bandwidth_to_string(
                         (beerocks::eWiFiBandwidth)msg->params.bandwidth)
                  << " vht_center_frequency = " << int(msg->params.vht_center_frequency);

        auto response = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_HOSTAP_DFS_CHANNEL_AVAILABLE_NOTIFICATION>(cmdu_tx);
        if (response == nullptr) {
            LOG(ERROR) << "Failed building "
                          "ACTION_APMANAGER_HOSTAP_DFS_CHANNEL_AVAILABLE_NOTIFICATION message!";
            break;
        }

        response->params().frequency            = msg->params.frequency;
        response->params().channel              = msg->params.channel;
        response->params().bandwidth            = msg->params.bandwidth;
        response->params().vht_center_frequency = msg->params.vht_center_frequency;

        send_cmdu(cmdu_tx);

    } break;

    // AP/Interface Disabled
    case Event::Interface_Disconnected:
    case Event::AP_Disabled: {
        if (!data) {
            LOG(ERROR) << "AP_Disabled without data!";
            return false;
        }

        auto msg = static_cast<bwl::sHOSTAP_DISABLED_NOTIFICATION *>(data);
        LOG(INFO) << "AP_Disabled on vap_id = " << int(msg->vap_id);

        if (msg->vap_id == beerocks::IFACE_RADIO_ID) {
            auto timeout = std::chrono::steady_clock::now() +
                           std::chrono::seconds(MAX_RADIO_DISABLED_TIMEOUT_SEC);
            auto notify_disabled = true;

            while (std::chrono::steady_clock::now() < timeout) {
                if (!ap_wlan_hal->refresh_radio_info()) {
                    LOG(WARNING) << "Radio could be temporary disabled, wait grace time "
                                 << std::chrono::duration_cast<std::chrono::seconds>(
                                        timeout - std::chrono::steady_clock::now())
                                        .count()
                                 << " sec.";
                    UTILS_SLEEP_MSEC(500);
                    continue;
                }

                auto state = ap_wlan_hal->get_radio_info().radio_state;
                if ((state != bwl::eRadioState::DISABLED) &&
                    (state != bwl::eRadioState::UNINITIALIZED)) {
                    LOG(DEBUG) << "Radio is not disabled (state=" << state
                               << "), not forwarding disabled notification.";
                    notify_disabled = false;
                    break;
                }
                UTILS_SLEEP_MSEC(500);
            }

            if (!notify_disabled) {
                break;
            }
        }

        if (msg->vap_id == beerocks::IFACE_RADIO_ID) {
            m_pending_ap_enabled_notifications.clear();
        } else {
            m_pending_ap_enabled_notifications.erase(msg->vap_id);
        }

        // Pure-FH TS updates are per-VAP, so forward single-BSS disables as
        // well. Waiting for a full radio disable would miss
        // AccessPoint.Enable=0 on one FH VAP.
        auto response = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_HOSTAP_AP_DISABLED_NOTIFICATION>(cmdu_tx);
        if (response == nullptr) {
            LOG(ERROR) << "Failed building "
                          "cACTION_APMANAGER_HOSTAP_AP_DISABLED_NOTIFICATION "
                          "message!";
            break;
        }

        response->vap_id() = msg->vap_id;

        send_cmdu(cmdu_tx);
    } break;
    case Event::Interface_Disabled: {

        LOG(ERROR) << "Interface_Disabled event!";
        m_state = eApManagerState::TERMINATED;

    } break;

    case Event::ACS_Failed: {
        LOG(INFO) << "ACS_Failed event!";

    } break;
    case Event::MGMT_Frame: {
        if (!data) {
            LOG(ERROR) << "MGMT_Frame without data!";
            // That's indeed an error, but no reason to terminate the AP Manager in this case.
            // Return "true" to ignore the event and continue operating.
            return true;
        }

        auto mgmt_frame = static_cast<bwl::sMGMT_FRAME_NOTIFICATION *>(data);

        if (mgmt_frame->type == bwl::eManagementFrameType::RADIO_MEASUREMENT_REPORT) {
            LOG(DEBUG) << "Received RADIO_MEASUREMENT_REPORT from " << mgmt_frame->mac;

            auto it =
                std::find_if(m_beacon_metrics_response.begin(), m_beacon_metrics_response.end(),
                             [&](const sBeaconMetricsResponse &response) {
                                 return response.sta_mac == mgmt_frame->mac;
                             });
            if (it == m_beacon_metrics_response.end()) {
                LOG(DEBUG) << "No scheduled Beacon Metrics Response found";
                return true;
            }

            auto reports = parse_beacon_reports(mgmt_frame->data, mgmt_frame->mac);
            if (!reports.empty()) {
                LOG(DEBUG) << "Received " << reports.size() << " beacon reports for "
                           << mgmt_frame->mac;
                it->beacon_report_frames.push_back(std::move(reports));
            }
            return true;
        } else if (mgmt_frame->type == bwl::eManagementFrameType::SCS_REQUEST ||
                   mgmt_frame->type == bwl::eManagementFrameType::MSCS_REQUEST) {
            constexpr size_t qos_management_descriptor_offset       = 3;
            constexpr size_t qos_management_descriptor_header_size  = 2;
            constexpr size_t minimum_qos_management_descriptor_size = 4;

            const bool is_scs_request =
                (mgmt_frame->type == bwl::eManagementFrameType::SCS_REQUEST);
            const bool is_mscs_request =
                mgmt_frame->type == bwl::eManagementFrameType::MSCS_REQUEST;
            const auto &radio_info = ap_wlan_hal->get_radio_info();

            if ((is_scs_request && !radio_info.scs_supported) ||
                (is_mscs_request && !radio_info.mscs_supported)) {
                LOG(WARNING) << "Ignoring " << (is_scs_request ? "SCS" : "MSCS")
                             << " request on radio without advertised support";
                return true;
            }

            LOG(DEBUG) << "Received SCS|MSCS request from " << mgmt_frame->mac;

            auto cmdu_tx_header = message_com::create_vs_message<
                beerocks_message::cACTION_APMANAGER_QOS_MANAGEMENT_DESCRIPTOR_REQUEST>(cmdu_tx);
            if (!cmdu_tx_header) {
                LOG(ERROR) << "cmdu creation of type QOS_MANAGEMENT_NOTIFICATION_MESSAGE failed!";
                return false;
            }

            bool has_qos_management_descriptor = false;
            if (mgmt_frame->type == bwl::eManagementFrameType::SCS_REQUEST) {
                if (mgmt_frame->data.size() < qos_management_descriptor_offset) {
                    LOG(ERROR) << "Malformed SCS request: missing fixed fields";
                    return true;
                }

                // SCS Descriptor element (as described in 9.4.2.121 of IEEE 802.11-2020)
                const std::vector<uint8_t> scs_descriptor_element_list(
                    mgmt_frame->data.begin() + qos_management_descriptor_offset,
                    mgmt_frame->data.end());
                size_t offset              = 0;
                bool malformed_scs_request = false;
                while (offset + qos_management_descriptor_header_size <=
                       scs_descriptor_element_list.size()) {
                    const auto element_id = scs_descriptor_element_list[offset];

                    // The Length field indicates the number of octets in the element
                    // excluding the Element ID and Length fields (as described in 9.4.2.1 of IEEE 802.11-2020)
                    const auto length = scs_descriptor_element_list[offset + 1];
                    const size_t descriptor_len =
                        static_cast<size_t>(length) + qos_management_descriptor_header_size;

                    if (element_id != qos_management::scs_descriptor_element_id) {
                        LOG(ERROR) << "Malformed descriptor: invalid element ID " << element_id;
                        malformed_scs_request = true;
                        break;
                    }

                    if (offset + descriptor_len > scs_descriptor_element_list.size()) {
                        LOG(ERROR) << "Malformed descriptor: exceeds buffer at offset " << offset;
                        malformed_scs_request = true;
                        break;
                    }

                    if (descriptor_len < minimum_qos_management_descriptor_size) {
                        LOG(ERROR) << "Malformed descriptor: too short at offset " << offset;
                        malformed_scs_request = true;
                        break;
                    }

                    const auto *descriptor = &scs_descriptor_element_list[offset];

                    LOG(TRACE) << "SCS Descriptor found at offset " << offset
                               << " | Element ID: " << static_cast<int>(descriptor[0])
                               << " | Length: " << static_cast<int>(length)
                               << " | SCSID: " << static_cast<int>(descriptor[2])
                               << " | RequestType: " << static_cast<int>(descriptor[3]);

                    const auto descriptor_info =
                        qos_management::parse_qos_management_descriptor_element(descriptor,
                                                                                descriptor_len);
                    if (!descriptor_info.is_valid() ||
                        descriptor_info.element_type !=
                            qos_management::eDescriptorElementType::Scs) {
                        LOG(ERROR)
                            << "Malformed SCS request: invalid descriptor at offset " << offset;
                        malformed_scs_request = true;
                        break;
                    }

                    offset += descriptor_len;

                    // --- Pack SCS Descriptor elements ---
                    auto qos_mgmt_desc_tlv =
                        cmdu_tx.addClass<wfa_map::tlvQoSManagementDescriptor>();
                    if (!qos_mgmt_desc_tlv) {
                        LOG(ERROR) << "addClass "
                                      "wfa_map::tlvQoSManagementDescriptor failed!";
                        return false;
                    }
                    qos_mgmt_desc_tlv->bssid()      = mgmt_frame->bssid;
                    qos_mgmt_desc_tlv->client_mac() = mgmt_frame->mac;

                    // QMID should be set by Controller when QoS rules is approved and is sent on Agent to apply
                    // at this point it's just reserved value
                    qos_mgmt_desc_tlv->qmid() = {};

                    // SCS Descriptor element
                    if (!qos_mgmt_desc_tlv->set_descriptor_element(descriptor, descriptor_len)) {
                        LOG(ERROR) << "set_descriptor_element failed";
                        return false;
                    }
                    has_qos_management_descriptor = true;
                }

                if (!malformed_scs_request && offset != scs_descriptor_element_list.size()) {
                    LOG(ERROR) << "Malformed descriptor: incomplete trailing header at offset "
                               << offset;
                    malformed_scs_request = true;
                }

                if (malformed_scs_request) {
                    LOG(DEBUG) << "Ignoring malformed SCS request from " << mgmt_frame->mac;
                    return true;
                }
            } else if (mgmt_frame->type == bwl::eManagementFrameType::MSCS_REQUEST) {
                if (mgmt_frame->data.size() < qos_management_descriptor_offset) {
                    LOG(ERROR) << "Malformed MSCS request: missing fixed fields";
                    return true;
                }

                // MSCS Descriptor element (as described in 9.4.2.243 of IEEE 802.11-2020)
                const std::vector<uint8_t> mscs_descriptor_element(
                    mgmt_frame->data.begin() + qos_management_descriptor_offset,
                    mgmt_frame->data.end());
                if (mscs_descriptor_element.empty()) {
                    LOG(DEBUG) << "No QoS management descriptors were extracted from the request";
                    return true;
                }

                if (mscs_descriptor_element.size() < qos_management_descriptor_header_size) {
                    LOG(ERROR) << "Malformed MSCS request: missing descriptor header";
                    return true;
                }

                const size_t descriptor_len = static_cast<size_t>(mscs_descriptor_element[1]) +
                                              qos_management_descriptor_header_size;
                if (descriptor_len < minimum_qos_management_descriptor_size) {
                    LOG(ERROR) << "Malformed MSCS request: descriptor too short";
                    return true;
                }
                if (descriptor_len != mscs_descriptor_element.size()) {
                    LOG(ERROR) << "Malformed MSCS request: descriptor length mismatch";
                    return true;
                }
                const auto descriptor_info =
                    qos_management::parse_qos_management_descriptor_element(
                        mscs_descriptor_element);
                if (!descriptor_info.is_valid() ||
                    descriptor_info.element_type != qos_management::eDescriptorElementType::Mscs) {
                    LOG(ERROR) << "Malformed MSCS request: invalid descriptor";
                    return true;
                }

                // Add the tlvQoSManagementDescriptor (could be only one)
                auto qos_mgmt_desc_tlv = cmdu_tx.addClass<wfa_map::tlvQoSManagementDescriptor>();
                if (!qos_mgmt_desc_tlv) {
                    LOG(ERROR) << "addClass wfa_map::tlvQoSManagementDescriptor failed!";
                    return false;
                }

                qos_mgmt_desc_tlv->bssid()      = mgmt_frame->bssid;
                qos_mgmt_desc_tlv->client_mac() = mgmt_frame->mac;

                // QMID should be set by Controller when QoS rules is approved and is sent on Agent to apply
                // at this point it's just reserved value
                qos_mgmt_desc_tlv->qmid() = {};

                if (!qos_mgmt_desc_tlv->set_descriptor_element(mscs_descriptor_element.data(),
                                                               mscs_descriptor_element.size())) {
                    LOG(ERROR) << "set_descriptor_element failed";
                    return false;
                }
                has_qos_management_descriptor = true;
            }

            if (!has_qos_management_descriptor) {
                LOG(DEBUG) << "No QoS management descriptors were extracted from the request";
                return true;
            }

            return send_cmdu(cmdu_tx);
        }

        // Convert the BWL type to a tunnelled message type
        wfa_map::tlvTunnelledProtocolType::eTunnelledProtocolType tunnelled_proto_type;
        switch (mgmt_frame->type) {
        case bwl::eManagementFrameType::ASSOCIATION_REQUEST: {
            tunnelled_proto_type =
                wfa_map::tlvTunnelledProtocolType::eTunnelledProtocolType::ASSOCIATION_REQUEST;
        } break;
        case bwl::eManagementFrameType::REASSOCIATION_REQUEST: {
            tunnelled_proto_type =
                wfa_map::tlvTunnelledProtocolType::eTunnelledProtocolType::REASSOCIATION_REQUEST;
        } break;
        case bwl::eManagementFrameType::BTM_QUERY: {
            tunnelled_proto_type =
                wfa_map::tlvTunnelledProtocolType::eTunnelledProtocolType::BTM_QUERY;
        } break;
        case bwl::eManagementFrameType::WNM_REQUEST: {
            tunnelled_proto_type =
                wfa_map::tlvTunnelledProtocolType::eTunnelledProtocolType::WNM_REQUEST;
        } break;
        case bwl::eManagementFrameType::ANQP_REQUEST: {
            tunnelled_proto_type =
                wfa_map::tlvTunnelledProtocolType::eTunnelledProtocolType::ANQP_REQUEST;
        } break;
        default: {
            LOG(DEBUG) << "Unsupported 802.11 management frame: " << std::hex
                       << int(mgmt_frame->type);

            // Not supporting a specific frame is not really an error, so just stop processing
            return true;
        }
        }

        LOG(DEBUG) << "Processing management frame from " << mgmt_frame->mac
                   << ", of type: " << std::hex << int(mgmt_frame->type)
                   << " (tunnelled: " << int(tunnelled_proto_type) << ")"
                   << ", data length: " << std::dec << mgmt_frame->data.size();

        // Create a tunnelled message
        auto cmdu_tx_header = cmdu_tx.create(0, ieee1905_1::eMessageType::TUNNELLED_MESSAGE);
        if (!cmdu_tx_header) {
            LOG(ERROR) << "cmdu creation of type TUNNELLED_MESSAGE failed!";
            return false;
        }

        // Add the Source Info TLV
        auto source_info_tlv = cmdu_tx.addClass<wfa_map::tlvTunnelledSourceInfo>();
        if (!source_info_tlv) {
            LOG(ERROR) << "addClass ieee1905_1::tlvTunnelledSourceInfo failed!";
            return false;
        }

        // Store the MAC address of the transmitting station
        source_info_tlv->mac() = mgmt_frame->mac;

        // Add the Type TLV
        auto type_tlv = cmdu_tx.addClass<wfa_map::tlvTunnelledProtocolType>();
        if (!type_tlv) {
            LOG(ERROR) << "addClass ieee1905_1::tlvTunnelledProtocolType failed!";
            return false;
        }

        // Store the tunnelled message type and length
        type_tlv->protocol_type() = tunnelled_proto_type;

        // Add the Data TLV
        auto data_tlv = cmdu_tx.addClass<wfa_map::tlvTunnelledData>();
        if (!data_tlv) {
            LOG(ERROR) << "addClass ieee1905_1::tlvTunnelledData failed!";
            return false;
        }

        // Copy the frame body
        if (!data_tlv->set_data(mgmt_frame->data.data(), mgmt_frame->data.size())) {
            LOG(ERROR) << "Failed copying " << mgmt_frame->data.size()
                       << " bytes into the tunnelled message data tlv!";

            return false;
        }

        // Send the tunnelled message
        send_cmdu(cmdu_tx);

    } break;
    case Event::WPA_Event_EAP_Failure:
    case Event::WPA_Event_EAP_Failure2:
    case Event::WPA_Event_EAP_Timeout_Failure:
    case Event::WPA_Event_EAP_Timeout_Failure2:
    case Event::WPS_Event_Timeout:
    case Event::WPS_Event_Fail:
    case Event::WPA_Event_SAE_Unknown_Password_Identifier:
    case Event::WPS_Event_Cancel:
    case Event::AP_Sta_Possible_Psk_Mismatch:
    case Event::ACL_DENY: {
        LOG(DEBUG) << "STA Connection failure";
        auto sta_conn_fail = static_cast<bwl::sStaConnectionFail *>(data);
        // Create a Failed Connection Message
        auto cmdu_tx_header =
            cmdu_tx.create(0, ieee1905_1::eMessageType::FAILED_CONNECTION_MESSAGE);
        if (!cmdu_tx_header) {
            LOG(ERROR) << "cmdu creation of type FAILED_CONNECTION_MESSAGE failed!";
            return false;
        }

        // add BSSID
        auto bssid_tlv = cmdu_tx.addClass<wfa_map::tlvBssid>();
        if (!bssid_tlv) {
            LOG(ERROR) << "addClass wfa_map::tlvBssid!";
            return false;
        }
        bssid_tlv->bssid() = sta_conn_fail->bssid;

        // add STA
        auto sta_mac_tlv = cmdu_tx.addClass<wfa_map::tlvStaMacAddressType>();
        if (!sta_mac_tlv) {
            LOG(ERROR) << "addClass wfa_map::tlvStaMacAddressType!";
            return false;
        }
        sta_mac_tlv->sta_mac() = sta_conn_fail->sta_mac;
        // add status code
        auto profile2_status_code_tlv = cmdu_tx.addClass<wfa_map::tlvProfile2StatusCode>();
        if (!profile2_status_code_tlv) {
            LOG(ERROR) << "addClass wfa_map::tlvProfile2StatusCode!";
            return false;
        }
        profile2_status_code_tlv->status_code() = sta_conn_fail->status;
        auto profile2_reason_code_tlv = cmdu_tx.addClass<wfa_map::tlvProfile2ReasonCode>();
        if (!profile2_reason_code_tlv) {
            LOG(ERROR) << "addClass wfa_map::tlvProfile2ReasonCode!";
            return false;
        }
        profile2_reason_code_tlv->reason_code() =
            static_cast<wfa_map::tlvProfile2ReasonCode::eReasonCode>(sta_conn_fail->reason);
        // Send the mismatched message
        send_cmdu(cmdu_tx);
    } break;
    case Event::DPP_PRESENCE_ANNOUNCEMENT: {
        LOG(DEBUG) << "DPP Presence Announcement";
        auto dpp_presence = static_cast<bwl::sACTION_APMANAGER_DPP_PRESENCE_ANNOUNCEMENT *>(data);

        auto cmdu_tx_header =
            cmdu_tx.create(0, ieee1905_1::eMessageType::CHIRP_NOTIFICATION_MESSAGE);
        if (!cmdu_tx_header) {
            LOG(ERROR) << "cmdu creation of type CHIRP_NOTIFICATION_MESSAGE failed!";
            return false;
        }

        auto chirp_value_tlv = cmdu_tx.addClass<wfa_map::tlvDppChirpValue>();
        if (!chirp_value_tlv) {
            LOG(ERROR) << "addClass wfa_map::tlvDppChirpValue!";
            return false;
        }

        chirp_value_tlv->set_hash(dpp_presence->hash, sizeof(dpp_presence->hash));
        chirp_value_tlv->hash_length() = sizeof(dpp_presence->hash);
        // establish
        chirp_value_tlv->flags().hash_validity                = true;
        chirp_value_tlv->flags().enrollee_mac_address_present = true;
        chirp_value_tlv->set_dest_sta_mac(dpp_presence->enrollee_mac);
        send_cmdu(cmdu_tx);
    } break;
    case Event::DPP_AUTHENTICATION_RESPONSE: {
        LOG(DEBUG) << "DPP Authentication Response";
        auto dpp_authentication_response =
            static_cast<bwl::sACTION_APMANAGER_DPP_AUTHENTICATION_RESPONSE *>(data);

        auto cmdu_tx_header =
            cmdu_tx.create(0, ieee1905_1::eMessageType::PROXIED_ENCAP_DPP_MESSAGE);
        if (!cmdu_tx_header) {
            LOG(ERROR) << "cmdu creation of type PROXIED_ENCAP_DPP_MESSAGE failed!";
            return false;
        }

        auto encap_1905_dpp_tlv = cmdu_tx.addClass<wfa_map::tlv1905EncapDpp>();
        if (!encap_1905_dpp_tlv) {
            LOG(ERROR) << "addClass wfa_map::tlv1905EncapDpp!";
            return false;
        }

        encap_1905_dpp_tlv->frame_type() =
            wfa_map::tlv1905EncapDpp::eFrameType::DPP_PUBLIC_ACTION_FRAME;
        encap_1905_dpp_tlv->frame_flags().dpp_frame_indicator          = false;
        encap_1905_dpp_tlv->frame_flags().enrollee_mac_address_present = true;
        encap_1905_dpp_tlv->set_dest_sta_mac(dpp_authentication_response->enrollee_mac);
        send_cmdu(cmdu_tx);
    } break;
    case Event::DPP_CONFIGURATION_REQUEST: {
        LOG(DEBUG) << "DPP Configuration Request";
        auto dpp_configuration_request =
            static_cast<bwl::sACTION_APMANAGER_DPP_CONFIGURATION_REQUEST *>(data);

        auto cmdu_tx_header =
            cmdu_tx.create(0, ieee1905_1::eMessageType::PROXIED_ENCAP_DPP_MESSAGE);
        if (!cmdu_tx_header) {
            LOG(ERROR) << "cmdu creation of type PROXIED_ENCAP_DPP_MESSAGE failed!";
            return false;
        }

        auto encap_1905_dpp_tlv = cmdu_tx.addClass<wfa_map::tlv1905EncapDpp>();
        if (!encap_1905_dpp_tlv) {
            LOG(ERROR) << "addClass wfa_map::tlv1905EncapDpp!";
            return false;
        }

        encap_1905_dpp_tlv->frame_type() = wfa_map::tlv1905EncapDpp::eFrameType::GAS_FRAME;
        encap_1905_dpp_tlv->frame_flags().dpp_frame_indicator          = true;
        encap_1905_dpp_tlv->frame_flags().enrollee_mac_address_present = true;
        encap_1905_dpp_tlv->set_dest_sta_mac(dpp_configuration_request->enrollee_mac);
        send_cmdu(cmdu_tx);
    } break;
    // Unhandled events
    default:
        LOG(ERROR) << "Unhandled event: " << int(event);
        break;
    }

    return true;
}

void ApManager::handle_hostapd_attached()
{
    LOG(DEBUG) << "handling enabled hostapd";

    if (ap_wlan_hal->get_hal_conf().ap_acs_enabled) {
        LOG(DEBUG) << "retrieving ACS report";
        int read_acs_attempt = 0;
        while (!ap_wlan_hal->read_acs_report()) {
            read_acs_attempt++;
            if (read_acs_attempt >= READ_ACS_ATTEMPT_MAX) {
                LOG(ERROR) << "retrieving ACS report fails " << int(READ_ACS_ATTEMPT_MAX)
                           << " times - stop ApManager";
                m_state = eApManagerState::TERMINATED;
                break;
            }

            usleep(ACS_READ_SLEEP_USC);
        }
    }

    // A failed refresh keeps the last complete snapshot; send it and retry the VAP list later.
    if (!ap_wlan_hal->refresh_vaps_info()) {
        LOG(WARNING) << "Failed to refresh VAPs info, sending the last complete VAP list";
        schedule_aps_update_list();
    }

    auto notification =
        message_com::create_vs_message<beerocks_message::cACTION_APMANAGER_JOINED_NOTIFICATION>(
            cmdu_tx);

    if (notification == nullptr) {
        LOG(ERROR) << "Failed building message!";
        return;
    }

    string_utils::copy_string(notification->params().iface_name,
                              ap_wlan_hal->get_iface_name().c_str(), message::IFACE_NAME_LENGTH);

    notification->params().iface_type = uint8_t(ap_wlan_hal->get_iface_type());
    notification->params().iface_mac  = tlvf::mac_from_string(ap_wlan_hal->get_radio_mac());
    notification->params().ant_num    = ap_wlan_hal->get_radio_info().ant_num;
    notification->params().tx_power   = ap_wlan_hal->get_radio_info().tx_power;

    notification->params().frequency_band = ap_wlan_hal->get_radio_info().frequency_band;
    notification->params().max_bandwidth  = ap_wlan_hal->get_radio_info().max_bandwidth;
    string_utils::copy_string(notification->params().supported_standards,
                              ap_wlan_hal->get_radio_info().supported_standards.c_str(),
                              message::WIFI_GENERIC_STRING_LENGTH);

    notification->params().ht_supported  = ap_wlan_hal->get_radio_info().ht_supported;
    notification->params().ht_capability = ap_wlan_hal->get_radio_info().ht_capability;
    std::copy_n(ap_wlan_hal->get_radio_info().ht_mcs_set.data(), beerocks::message::HT_MCS_SET_SIZE,
                notification->params().ht_mcs_set);
    notification->params().vht_supported  = ap_wlan_hal->get_radio_info().vht_supported;
    notification->params().vht_capability = ap_wlan_hal->get_radio_info().vht_capability;
    std::copy_n(ap_wlan_hal->get_radio_info().vht_mcs_set.data(),
                beerocks::message::VHT_MCS_SET_SIZE, notification->params().vht_mcs_set);
    notification->params().he_supported     = ap_wlan_hal->get_radio_info().he_supported;
    notification->params().he_capability    = ap_wlan_hal->get_radio_info().he_capability;
    notification->params().wifi6_capability = ap_wlan_hal->get_radio_info().wifi6_capability;
    std::copy_n(ap_wlan_hal->get_radio_info().he_mcs_set.data(), beerocks::message::HE_MCS_SET_SIZE,
                notification->params().he_mcs_set);
    notification->params().eht_supported = ap_wlan_hal->get_radio_info().eht_supported;

    uint8_t bsta_modes_support = 0, ap_modes_support = 0;
    if (ap_wlan_hal->get_radio_info().ap_modes_support.str_support) {
        ap_modes_support |= beerocks_message::eMLOModes::eMLOModes_str;
    }
    if (ap_wlan_hal->get_radio_info().ap_modes_support.nstr_support) {
        ap_modes_support |= beerocks_message::eMLOModes::eMLOModes_nstr;
    }
    if (ap_wlan_hal->get_radio_info().ap_modes_support.emlsr_support) {
        ap_modes_support |= beerocks_message::eMLOModes::eMLOModes_emlsr;
    }
    if (ap_wlan_hal->get_radio_info().ap_modes_support.emlmr_support) {
        ap_modes_support |= beerocks_message::eMLOModes::eMLOModes_emlmr;
    }
    notification->params().ap_modes_support = ap_modes_support;

    if (ap_wlan_hal->get_radio_info().bsta_modes_support.str_support) {
        bsta_modes_support |= beerocks_message::eMLOModes::eMLOModes_str;
    }
    if (ap_wlan_hal->get_radio_info().bsta_modes_support.nstr_support) {
        bsta_modes_support |= beerocks_message::eMLOModes::eMLOModes_nstr;
    }
    if (ap_wlan_hal->get_radio_info().bsta_modes_support.emlsr_support) {
        bsta_modes_support |= beerocks_message::eMLOModes::eMLOModes_emlsr;
    }
    if (ap_wlan_hal->get_radio_info().bsta_modes_support.emlmr_support) {
        bsta_modes_support |= beerocks_message::eMLOModes::eMLOModes_emlmr;
    }

    notification->params().bsta_modes_support = bsta_modes_support;
    LOG(DEBUG) << "[WiFi7]AP MLO Modes Support " << notification->params().ap_modes_support
               << "\n | BSTA Mode Support " << notification->params().bsta_modes_support;

    notification->params().max_num_mlds       = ap_wlan_hal->get_radio_info().max_num_mlds;
    notification->params().ap_maximum_links   = ap_wlan_hal->get_radio_info().ap_maximum_links;
    notification->params().bsta_maximum_links = ap_wlan_hal->get_radio_info().bsta_maximum_links;

    notification->params().zwdfs = m_ap_support_zwdfs;

    string_utils::copy_string(notification->params().chipset_vendor,
                              ap_wlan_hal->get_radio_info().chipset_vendor.c_str(),
                              beerocks::message::CHIPSET_VENDOR_LENGTH);

    notification->params().hybrid_mode_supported = ap_wlan_hal->hybrid_mode_supported();

    notification->radio_max_bss() = ap_wlan_hal->get_radio_info().radio_max_bss_supported;
    notification->radio_rsn_override_support() = ap_wlan_hal->get_radio_info().rsn_override_support;
    notification->radio_mscs_support()         = ap_wlan_hal->get_radio_info().mscs_supported;
    notification->radio_scs_support()          = ap_wlan_hal->get_radio_info().scs_supported;

    fill_cs_params(notification->cs_params());

    auto channel_list_class = notification->create_channel_list();
    build_channels_list(cmdu_tx, ap_wlan_hal->get_radio_info().channels_list, channel_list_class);
    notification->add_channel_list(std::move(channel_list_class));

    LOG(INFO) << "send ACTION_APMANAGER_JOINED_NOTIFICATION";
    LOG(INFO) << " iface = " << ap_wlan_hal->get_iface_name();
    LOG(INFO) << " mac = " << ap_wlan_hal->get_radio_mac();
    LOG(INFO) << " ant_num = " << ap_wlan_hal->get_radio_info().ant_num;
    LOG(INFO) << " tx_power = " << ap_wlan_hal->get_radio_info().tx_power;
    LOG(INFO) << " current channel = " << ap_wlan_hal->get_radio_info().channel;
    LOG(INFO) << " vht_center_frequency = " << ap_wlan_hal->get_radio_info().vht_center_freq;
    LOG(INFO) << " current bw = " << ap_wlan_hal->get_radio_info().bandwidth;
    LOG(INFO) << " frequency_band = "
              << beerocks::utils::convert_frequency_type_to_string(
                     ap_wlan_hal->get_radio_info().frequency_band);
    LOG(INFO) << " max_bandwidth = " << ap_wlan_hal->get_radio_info().max_bandwidth;
    LOG(INFO) << " ht_supported = " << ap_wlan_hal->get_radio_info().ht_supported;
    LOG(INFO) << " ht_capability = " << std::hex << ap_wlan_hal->get_radio_info().ht_capability;
    LOG(INFO) << " vht_supported = " << ap_wlan_hal->get_radio_info().vht_supported;
    LOG(INFO) << " vht_capability = " << std::hex << ap_wlan_hal->get_radio_info().vht_capability;
    LOG(INFO) << " he_supported = " << ap_wlan_hal->get_radio_info().he_supported;
    LOG(INFO) << " he_capability = " << std::hex << ap_wlan_hal->get_radio_info().he_capability;
    LOG(INFO) << " wifi6_capability = " << std::hex
              << ap_wlan_hal->get_radio_info().wifi6_capability;
    LOG(INFO) << " eht_supported = " << ap_wlan_hal->get_radio_info().eht_supported;
    LOG(INFO) << " max_num_mld = " << ap_wlan_hal->get_radio_info().max_num_mlds;
    LOG(INFO) << " ap_maximum_links = " << ap_wlan_hal->get_radio_info().ap_maximum_links;
    LOG(INFO) << " bsta_maximum_links = " << ap_wlan_hal->get_radio_info().bsta_maximum_links;
    LOG(INFO) << " zwdfs = " << m_ap_support_zwdfs;
    LOG(INFO) << " radio_max_bss = " << ap_wlan_hal->get_radio_info().radio_max_bss_supported;
    LOG(INFO) << " mscs_supported = " << ap_wlan_hal->get_radio_info().mscs_supported;
    LOG(INFO) << " scs_supported = " << ap_wlan_hal->get_radio_info().scs_supported;
    LOG(INFO) << " chipset_vendor = " << ap_wlan_hal->get_radio_info().chipset_vendor;

    copy_vaps_info_and_type(ap_wlan_hal, notification->vap_list().vaps,
                            notification->vap_type_list().vap_types,
                            notification->vap_mld_unit_list().vap_mld_units);

    // Send CMDU
    send_cmdu(cmdu_tx);
}

void ApManager::send_heartbeat()
{
    //LOG(DEBUG) << "sending HEARTBEAT notification";
    auto request =
        message_com::create_vs_message<beerocks_message::cACTION_APMANAGER_HEARTBEAT_NOTIFICATION>(
            cmdu_tx);

    if (request == nullptr) {
        LOG(ERROR) << "Failed building cACTION_APMANAGER_HEARTBEAT_NOTIFICATION message!";
        return;
    }

    send_cmdu(cmdu_tx);
}

void ApManager::schedule_aps_update_list()
{
    if (!m_vaps_list_update_pending) {
        m_vaps_list_update_pending  = true;
        m_next_vaps_refresh_attempt = std::chrono::steady_clock::now();
    }
}

bool ApManager::handle_aps_update_list()
{
    auto now = std::chrono::steady_clock::now();
    if (!ap_wlan_hal->refresh_vaps_info()) {
        LOG(WARNING) << "Failed to refresh VAPs info, retrying in "
                     << vaps_refresh_retry_period.count() << " seconds";
    } else if (send_aps_update_list()) {
        m_vaps_list_update_pending = false;
        // Drop AP-enabled notifications of VAPs that the complete list no longer has.
        const auto &available_vaps = ap_wlan_hal->get_radio_info().available_vaps;
        for (auto pending_it = m_pending_ap_enabled_notifications.begin();
             pending_it != m_pending_ap_enabled_notifications.end();) {
            if (available_vaps.find(*pending_it) == available_vaps.end()) {
                pending_it = m_pending_ap_enabled_notifications.erase(pending_it);
            } else {
                ++pending_it;
            }
        }
        // Retry the AP-enabled notifications deferred until the list was sent.
        m_next_ap_enabled_notification_attempt = now;
        return true;
    }

    // Only a failed list waits for the FSM: delaying every list reorders it with later events.
    m_vaps_list_update_pending  = true;
    m_next_vaps_refresh_attempt = now + vaps_refresh_retry_period;
    return false;
}

bool ApManager::send_aps_update_list()
{
    auto notification = message_com::create_vs_message<
        beerocks_message::cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION>(cmdu_tx);
    if (notification == nullptr) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }

    copy_vaps_info_and_type(ap_wlan_hal, notification->params().vaps,
                            notification->vap_type_list().vap_types,
                            notification->vap_mld_unit_list().vap_mld_units);

    LOG(DEBUG) << "Sending Vap List update to controller";
    if (!send_cmdu(cmdu_tx)) {
        LOG(ERROR) << "Failed sending cmdu!";
        return false;
    }
    return true;
}

bool ApManager::handle_ap_enabled(int vap_id)
{
    LOG(INFO) << "AP_Enabled on vap_id = " << int(vap_id);

    // The VAP list must reach the Agent first, or it drops AP-enabled for a new BSSID.
    if (m_vaps_list_update_pending) {
        LOG(DEBUG) << "VAP list update pending, postponing AP-enabled notification for vap_id="
                   << vap_id;
        return false;
    }

    if (!ap_wlan_hal->refresh_vaps_info(vap_id)) {
        // Some backends drop a VAP they cannot read anymore: stop retrying once it is gone.
        const auto &available_vaps = ap_wlan_hal->get_radio_info().available_vaps;
        if (available_vaps.find(vap_id) == available_vaps.end()) {
            LOG(ERROR) << "Failed updating VAP info for vap_id=" << vap_id
                       << ", the VAP is gone, dropping AP-enabled notification";
            m_pending_ap_enabled_notifications.erase(vap_id);
            return true;
        }
        LOG(WARNING) << "Failed updating VAP info for vap_id=" << vap_id
                     << ", postponing AP-enabled notification";
        return false;
    }

    if (ap_wlan_hal->get_hal_conf().certification_mode) {
        if (!ap_wlan_hal->clear_blacklist()) {
            LOG(ERROR) << "Failed to clear blacklist!!!";
        } else {
            m_disallowed_clients.clear();
        }
    }

    auto vap_iter = ap_wlan_hal->get_radio_info().available_vaps.find(vap_id);
    if (vap_iter == ap_wlan_hal->get_radio_info().available_vaps.end()) {
        // The refresh succeeded without the VAP, so it was removed: stop retrying.
        LOG(ERROR) << "Received AP-ENABLED but can't get vap info";
        m_pending_ap_enabled_notifications.erase(vap_id);
        return true;
    }

    const auto vap_info = vap_iter->second;

    LOG(INFO) << "vap_id = " << int(vap_id) << ", bssid = " << vap_info.mac
              << ", ssid = " << vap_info.ssid << ", fronthaul = " << vap_info.fronthaul
              << ", backhaul = " << vap_info.backhaul << ", apmld mac = " << vap_info.ap_mld_mac
              << ", link_id = " << vap_info.link_id;

    if (vap_info.backhaul) {
        LOG(DEBUG) << "disallow_profile1=" << vap_info.profile1_backhaul_sta_association_disallowed
                   << ", disallow_profile2="
                   << vap_info.profile2_backhaul_sta_association_disallowed;
    }

    auto notification = message_com::create_vs_message<
        beerocks_message::cACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION>(cmdu_tx);
    if (!notification) {
        LOG(ERROR) << "Failed building cACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION message!";
        return false;
    }

    notification->vap_id() = vap_id;

    // Copy the VAP MAC and SSID
    string_utils::copy_string(notification->vap_info().iface_name, vap_info.bss.c_str(),
                              beerocks::message::IFACE_NAME_LENGTH);
    notification->vap_info().mac = tlvf::mac_from_string(vap_info.mac);
    string_utils::copy_string(notification->vap_info().ssid, vap_info.ssid.c_str(),
                              beerocks::message::WIFI_SSID_MAX_LENGTH);
    notification->vap_info().fronthaul_vap = vap_info.fronthaul;
    notification->vap_info().sae_mode      = vap_info.sae_mode;
    notification->vap_info().backhaul_vap  = vap_info.backhaul;

    notification->vap_info().profile1_backhaul_sta_association_disallowed =
        vap_info.profile1_backhaul_sta_association_disallowed;
    notification->vap_info().profile2_backhaul_sta_association_disallowed =
        vap_info.profile2_backhaul_sta_association_disallowed;

    notification->vap_info().link_id    = vap_info.link_id;
    notification->vap_info().ap_mld_mac = tlvf::mac_from_string(vap_info.ap_mld_mac);
    notification->mld_unit()            = vap_info.mld_id;
    string_utils::copy_string(
        notification->configured_ssid(),
        (vap_info.configured_ssid.empty() ? vap_info.ssid : vap_info.configured_ssid).c_str(),
        beerocks::message::WIFI_SSID_MAX_LENGTH);

    if (!send_cmdu(cmdu_tx)) {
        return false;
    }

    m_pending_ap_enabled_notifications.erase(vap_id);

    return true;
}

void ApManager::schedule_ap_enabled_notification(int vap_id)
{
    if (m_pending_ap_enabled_notifications.empty()) {
        m_next_ap_enabled_notification_attempt =
            std::chrono::steady_clock::now() + vaps_refresh_retry_period;
    }
    m_pending_ap_enabled_notifications.insert(vap_id);
}

void ApManager::send_steering_return_status(beerocks_message::eActionOp_APMANAGER ActionOp,
                                            int32_t status)
{
    switch (ActionOp) {
    case beerocks_message::ACTION_APMANAGER_CLIENT_DISCONNECT_RESPONSE: {
        auto response = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_CLIENT_DISCONNECT_RESPONSE>(cmdu_tx);
        if (response == nullptr) {
            LOG(ERROR) << "Failed building message!";
            break;
        }
        response->params().error_code = status;
        send_cmdu(cmdu_tx);
        break;
    }
    case beerocks_message::ACTION_APMANAGER_STEERING_CLIENT_SET_RESPONSE: {
        auto response = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_STEERING_CLIENT_SET_RESPONSE>(cmdu_tx);
        if (response == nullptr) {
            LOG(ERROR) << "Failed building message!";
            break;
        }
        response->params().error_code = status;
        send_cmdu(cmdu_tx);
        break;
    }
    default: {
        LOG(ERROR) << "UNKNOWN ActionOp was received, ActionOp = " << int(ActionOp);
        break;
    }
    }
    return;
}

void ApManager::remove_client_from_disallowed_list(const sMacAddr &mac, const sMacAddr &bssid)
{
    auto it = std::find_if(m_disallowed_clients.begin(), m_disallowed_clients.end(),
                           [&](const son::ApManager::disallowed_client_t &element) {
                               return ((element.mac == mac) && (element.bssid == bssid));
                           });

    if (it != m_disallowed_clients.end()) {
        // remove client from the disallow list
        it = m_disallowed_clients.erase(it);
    }
}

void ApManager::allow_expired_clients()
{
    // check if any client disallow period has expired and allow it.
    for (auto it = m_disallowed_clients.begin(); it != m_disallowed_clients.end();) {
        if (std::chrono::steady_clock::now() > it->timeout) {
            LOG(DEBUG) << "CLIENT_ALLOW: mac = " << it->mac << ", bssid = " << it->bssid;
            ap_wlan_hal->sta_association_control(
                it->mac, it->bssid, wfa_map::tlvClientAssociationControlRequest::UNBLOCK);
            it = m_disallowed_clients.erase(it);
        } else {
            it++;
        }
    }
}

void ApManager::forget_departed_clients()
{
    const auto now = std::chrono::steady_clock::now();
    for (auto it = m_departed_clients.begin(); it != m_departed_clients.end();) {
        if (now - it->second.probed < departed_client_probe_period) {
            ++it;
            continue;
        }
        const bool forgotten =
            ap_wlan_hal->forget_silent_sta(it->second.vap_id, it->first, it->second.probed);
        LOG(INFO) << (forgotten ? "Forgot" : "Kept") << " client " << it->first
                  << " reported on another AP";
        it = m_departed_clients.erase(it);
    }
}

bool ApManager::is_operational() const { return m_state == eApManagerState::OPERATIONAL; }

bool ApManager::zwdfs_ap() const
{
    if (m_state != eApManagerState::OPERATIONAL) {
        LOG(WARNING) << "Requested ZWDFS support status, but AP is not attached to BWL";
        return true;
    }

    return m_ap_support_zwdfs;
}

bool ApManager::register_ext_events_handlers(int fd)
{
    beerocks::EventLoop::EventHandlers ext_events_handlers{
        .name = "ap_hal_ext_events",
        .on_read =
            [&](int fd, EventLoop &loop) {
                if (!ap_wlan_hal->process_ext_events(fd)) {
                    LOG(ERROR) << "process_ext_events(" << fd << ") failed!";
                    return false;
                }
                return true;
            },
        .on_write = nullptr,
        .on_disconnect =
            [&](int fd, EventLoop &loop) {
                LOG(ERROR) << "ap_hal_ext_event disconnected! on fd " << fd;
                auto it = std::find(m_ap_hal_ext_events.begin(), m_ap_hal_ext_events.end(), fd);
                if (it != m_ap_hal_ext_events.end()) {
                    *it = beerocks::net::FileDescriptor::invalid_descriptor;
                }
                auto if_it = std::find_if(
                    m_dynamic_bss_ext_events_fds.begin(), m_dynamic_bss_ext_events_fds.end(),
                    [fd](const std::pair<std::string, int> &i) -> bool { return i.second == fd; });
                if (if_it != m_dynamic_bss_ext_events_fds.end()) {
                    m_dynamic_bss_ext_events_fds.erase(if_it);
                }
                return false;
            },
        .on_error =
            [&](int fd, EventLoop &loop) {
                LOG(ERROR) << "ap_hal_ext_events error! on fd " << fd;
                auto it = std::find(m_ap_hal_ext_events.begin(), m_ap_hal_ext_events.end(), fd);
                if (it != m_ap_hal_ext_events.end()) {
                    *it = beerocks::net::FileDescriptor::invalid_descriptor;
                }
                auto if_it = std::find_if(
                    m_dynamic_bss_ext_events_fds.begin(), m_dynamic_bss_ext_events_fds.end(),
                    [fd](const std::pair<std::string, int> &i) -> bool { return i.second == fd; });
                if (if_it != m_dynamic_bss_ext_events_fds.end()) {
                    m_dynamic_bss_ext_events_fds.erase(if_it);
                }
                return false;
            },
    };

    if (!m_event_loop->register_handlers(fd, ext_events_handlers)) {
        LOG(ERROR) << "Unable to register handlers for external event fd " << fd;
        return false;
    }

    return true;
}

void ApManager::csa_notification_timer_elapsed(
    std::shared_ptr<beerocks_message::cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START> request)
{
    struct OnReturn {
        int &csa_notification_timer;
        ~OnReturn() { csa_notification_timer = beerocks::net::FileDescriptor::invalid_descriptor; }
    } on_return{csa_notification_timer};

    uint8_t m_tx_buffer[beerocks::message::MESSAGE_BUFFER_LENGTH];
    ieee1905_1::CmduMessageTx cmdu_tx(m_tx_buffer, sizeof(m_tx_buffer));

    // Sends the cACTION_APMANAGER_HOSTAP_SPATIAL_REUSE_REPORT_NOTIFICATION event
    // to the son_slave_thread, which adds the fetched values to the radio structure of AgentDB
    auto spatial_reuse_report = message_com::create_vs_message<
        beerocks_message::cACTION_APMANAGER_HOSTAP_SPATIAL_REUSE_REPORT_NOTIFICATION>(cmdu_tx);
    if (!spatial_reuse_report) {
        LOG(ERROR) << "Failed building message!";
        return;
    }

    ap_wlan_hal->refresh_radio_info();
    fill_sr_params(spatial_reuse_report->sr_params());
    send_cmdu(cmdu_tx);

    LOG(DEBUG) << "Sending CSA notification to trigger operating channel report";

    // Sends the cACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION event to the son_slave_thread
    // to trigger the CSA notification
    auto notification =
        message_com::create_vs_message<beerocks_message::cACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION>(
            cmdu_tx);
    if (!notification) {
        LOG(ERROR) << "Failed building message!";
        return;
    }
    ap_wlan_hal->refresh_radio_info();
    fill_cs_params(notification->cs_params());
    send_cmdu(cmdu_tx);
}

void ApManager::send_cancel_cac_response(uint16_t message_id, bool success)
{
    auto response = message_com::create_vs_message<
        beerocks_message::cACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_RESPONSE>(cmdu_tx, message_id);
    if (!response) {
        LOG(ERROR) << "Failed building cACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_RESPONSE!";
        return;
    }
    response->success() = success;
    send_cmdu(cmdu_tx);

    // Hostapd may not send CSA when re-enabled on the previous channel. Publish
    // the restored configuration after the cancellation response updates the tasks.
    if (success) {
        auto notification = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION>(cmdu_tx);
        if (!notification) {
            LOG(ERROR) << "Failed building message!";
            return;
        }
        fill_cs_params(notification->cs_params());
        send_cmdu(cmdu_tx);
    }
}

void ApManager::start_csa_notification_timer(
    std::shared_ptr<beerocks_message::cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START> request)
{
    using namespace std::chrono_literals;
    // Start a timer for approximately 5 seconds (timer should be configurable based on the CSA count).
    // When the timer elapses, the "csa_notification_timer_elapsed" function will be called
    csa_notification_timer = m_timer_manager->add_timer(
        "csa_notification", 5s, 0s,
        [this, request = std::move(request)](int timerId, auto &) mutable {
            csa_notification_timer_elapsed(std::move(request));
            m_timer_manager->remove_timer(timerId);
            return true;
        });
}
