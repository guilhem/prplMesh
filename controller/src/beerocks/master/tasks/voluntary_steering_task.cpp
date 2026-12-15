/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "voluntary_steering_task.h"

#include <algorithm>
#include <easylogging++.h>
#include <tlvf/wfa_map/tlvApMetricQuery.h>
#include <tlvf/wfa_map/tlvAssociatedStaTrafficStats.h>
#include <tlvf/wfa_map/tlvBeaconMetricsQuery.h>
#include <tlvf/wfa_map/tlvSteeringBTMReport.h>
#include <tlvf/wfa_map/tlvSteeringRequest.h>

namespace son {
using namespace beerocks;
using namespace std::chrono;
using Message = ieee1905_1::eMessageType;

namespace {
constexpr seconds interval{10};
constexpr uint8_t primary_class = 131;

// Operational BSS reports do not advertise the key. Resolve the operator's
// enrolled BSSes against the controller's per-agent (or global) profiles.
const wireless_utils::sBssInfoConf *profile(db &database, const sMacAddr &agent,
                                            const std::string &ssid, uint8_t op_class)
{
    const wireless_utils::sBssInfoConf *match = nullptr;
    for (const auto &info : database.get_bss_info_configuration(agent)) {
        const auto &classes = info.operating_class;
        if (!info.fronthaul || info.ssid != ssid ||
            std::find(classes.begin(), classes.end(), op_class) == classes.end()) {
            continue;
        }
        if (match || info.teardown || info.network_key.empty() ||
            info.encryption_type != WSC::eWscEncr::WSC_ENCR_AES ||
            (info.authentication_type != WSC::WSC_AUTH_SAE &&
             info.authentication_type != (WSC::WSC_AUTH_SAE | WSC::WSC_AUTH_WPA2PSK))) {
            return nullptr;
        }
        match = &info;
    }
    return match;
}
} // namespace

VoluntarySteeringTask::VoluntarySteeringTask(db &database, ieee1905_1::CmduMessageTx &tx, Send send,
                                             Now now)
    : task("voluntary 6 GHz"), m_db(database), m_config(database.config.voluntary), m_tx(tx),
      m_send(std::move(send)), m_now(std::move(now))
{
    TASK_LOG(INFO) << (m_config.suggest ? "suggest" : "observe") << " client " << m_config.sta
                   << " from " << m_config.source << " to " << m_config.target;
}

bool VoluntarySteeringTask::refresh_candidate(Station &sta, const Bss &source, const Bss &target)
{
    const auto &from = source.radio.wifi_channel;
    const auto &to   = target.radio.wifi_channel;
    if (sta.state != STATE_CONNECTED || sta.is_bSta() || sta.is_mld || sta.confined ||
        sta.stay_on_initial_radio == eTriStateBool::TRUE ||
        sta.is_unfriendly == eTriStateBool::TRUE || !(sta.selected_bands & FREQ_6G) ||
        !sta.supports_6ghz || m_db.get_sta_handoff_flag(sta) ||
        !m_db.get_node_11v_capability(sta) || !source.enabled || !target.enabled ||
        !source.fronthaul || !target.fronthaul || source.ssid.empty() ||
        source.ssid != target.ssid || source.radio.state != STATE_CONNECTED ||
        target.radio.state != STATE_CONNECTED || !m_db.is_vap_on_steer_list(source.bssid) ||
        !m_db.is_vap_on_steer_list(target.bssid) ||
        band_path(from.get_freq_type(), to.get_freq_type()) != BandPath::Voluntary ||
        !wireless_utils::is_channel_in_operating_class(primary_class, to.get_channel())) {
        return false;
    }

    auto local  = m_db.m_agents.get(sta.al_mac);
    auto remote = m_db.get_agent_by_bssid(target.bssid);
    if (!local || !remote || local == remote || local->state != STATE_CONNECTED ||
        remote->state != STATE_CONNECTED || (m_config.suggest && !local->is_prplmesh) ||
        m_db.get_bss(source.bssid, sta.al_mac) != sta.get_bss()) {
        return false;
    }

    auto target_class   = wireless_utils::get_operating_class_by_channel(to);
    auto source_profile = profile(m_db, local->al_mac, source.ssid,
                                  wireless_utils::get_operating_class_by_channel(from));
    auto target_profile = profile(m_db, remote->al_mac, target.ssid, target_class);
    if (!source_profile || !target_profile ||
        target_profile->authentication_type != WSC::WSC_AUTH_SAE ||
        source_profile->network_key != target_profile->network_key) {
        return false;
    }

    if (m_sta.lock().get() != &sta || m_generation != sta.association_generation() ||
        m_source_agent != local->al_mac || m_target_agent != remote->al_mac ||
        m_source_channel != from.get_channel() || m_target_channel != to.get_channel() ||
        m_target_class != target_class) {
        m_round          = {};
        m_hits           = 0;
        m_sta            = m_db.m_stations.get(sta.mac);
        m_generation     = sta.association_generation();
        m_source_agent   = local->al_mac;
        m_target_agent   = remote->al_mac;
        m_source_channel = from.get_channel();
        m_target_channel = to.get_channel();
        m_target_class   = target_class;
    }
    return true;
}

uint16_t VoluntarySteeringTask::next_mid()
{
    // Zero asks the broker to assign a MID. The agent reserves UINT16_MAX
    // for periodic metrics, whose responses cannot be correlated to a query.
    if (++m_mid == UINT16_MAX) {
        m_mid = 0x8000;
    }
    return m_mid;
}

uint16_t VoluntarySteeringTask::query_load(const sMacAddr &agent, const sMacAddr &bssid)
{
    auto mid = next_mid();
    if (!m_tx.create(mid, Message::AP_METRICS_QUERY_MESSAGE)) {
        return 0;
    }
    auto query = m_tx.addClass<wfa_map::tlvApMetricQuery>();
    if (!query || !query->alloc_bssid_list(1)) {
        return 0;
    }
    std::get<1>(query->bssid_list(0)) = bssid;
    return m_send(agent) ? mid : 0;
}

bool VoluntarySteeringTask::query_beacon(const Bss &target)
{
    if (!m_tx.create(next_mid(), Message::BEACON_METRICS_QUERY_MESSAGE)) {
        return false;
    }
    auto query = m_tx.addClass<wfa_map::tlvBeaconMetricsQuery>();
    if (!query || !query->set_ssid(target.ssid)) {
        return false;
    }
    query->associated_sta_mac()     = m_config.sta;
    query->operating_class()        = primary_class;
    query->channel_number()         = m_target_channel;
    query->bssid()                  = target.bssid;
    query->reporting_detail_value() = 0;
    return m_send(m_source_agent);
}

bool VoluntarySteeringTask::suggest(uint8_t number)
{
    using Request = wfa_map::tlvSteeringRequest;
    if (!wireless_utils::is_channel_in_operating_class(m_target_class, number) ||
        !m_tx.create(next_mid(), Message::CLIENT_STEERING_REQUEST_MESSAGE)) {
        return false;
    }
    auto request = m_tx.addClass<Request>();
    if (!request || !request->alloc_sta_list(1) || !request->alloc_target_bssid_list(1)) {
        return false;
    }
    request->bssid()                      = m_config.source;
    request->request_flags().request_mode = Request::REQUEST_IS_A_STEERING_OPPORTUNITY;
    request->request_flags().btm_disassociation_imminent_bit = 0;
    request->request_flags().btm_abridged_bit                = 0;
    request->btm_disassociation_timer_ms()                   = 0;
    request->steering_opportunity_window_sec()               = interval.count();
    std::get<1>(request->sta_list(0))                        = m_config.sta;
    auto &candidate                      = std::get<1>(request->target_bssid_list(0));
    candidate.target_bssid               = m_config.target;
    candidate.target_bss_operating_class = m_target_class;
    candidate.target_bss_channel_number  = number;
    return m_send(m_source_agent);
}

void VoluntarySteeringTask::cooldown(const char *reason)
{
    m_deadline = {};
    m_round    = {};
    m_hits     = 0;
    m_baseline = false;
    m_cooldown = m_now() + minutes(5);
    TASK_LOG(INFO) << m_config.sta << " " << reason << ", successes=" << m_successes
                   << ", cooldown=300s";
}

void VoluntarySteeringTask::work()
{
    const auto now = m_now();
    if (now < m_next) {
        return;
    }
    auto sta       = m_db.m_stations.get(m_config.sta);
    auto bss       = sta && sta->state == STATE_CONNECTED ? sta->get_bss() : nullptr;
    bool on_target = bss && bss->bssid == m_config.target;
    // Also remember independent or late roams. They cannot count as a
    // successful offer, but a return to the source must still cool down.
    if (on_target && now >= m_deadline) {
        m_on_target = true;
    }
    if (m_on_target && bss && bss->bssid == m_config.source) {
        m_on_target = false;
        cooldown("returned to source");
    }
    if (m_deadline != Clock::time_point{}) {
        m_next = now + seconds(3);
        if (now >= m_deadline) {
            cooldown("unconfirmed");
        } else if (on_target && sta->al_mac == m_target_agent &&
                   bss == m_db.get_bss(m_config.target, m_target_agent) &&
                   bss->radio.wifi_channel.get_freq_type() == FREQ_6G) {
            if (!m_on_target || m_sta.lock() != sta ||
                m_generation != sta->association_generation()) {
                m_baseline   = false;
                m_on_target  = true;
                m_sta        = sta;
                m_generation = sta->association_generation();
            }
            m_round.target_mid = query_load(m_target_agent, m_config.target);
        } else {
            m_baseline         = false;
            m_round.target_mid = 0;
        }
        return;
    }
    m_next      = now + interval;
    auto target = bss && bss->bssid == m_config.source && now >= m_cooldown
                      ? m_db.get_bss(m_config.target)
                      : nullptr;
    if (!target || !refresh_candidate(*sta, *bss, *target)) {
        m_round = {};
        m_hits  = 0;
        return;
    }

    if (m_round.source_mid) {
        auto beacon      = sta->get_6ghz_beacon_since(m_round.started);
        const auto load  = m_round.source_load;
        const auto other = m_round.target_load;
        // A fresh report proves the client measured the enrolled 6 GHz BSS.
        // The source agent must still verify live 11v and SAE before sending BTM.
        auto number = m_target_channel;
        if (wireless_utils::is_operating_class_using_central_channel(m_target_class)) {
            number = wireless_utils::get_center_channel(number, m_target_class,
                                                        target->radio.wifi_channel.get_bandwidth());
        }
        const bool valid =
            now - m_round.started <= seconds(15) && beacon && beacon->received > m_round.started &&
            beacon->received <= now && beacon->bssid == m_config.target && load && other &&
            ((beacon->op_class == primary_class && beacon->channel == m_target_channel) ||
             (beacon->op_class == m_target_class && beacon->channel == number));
        // Trial thresholds: -65 dBm or better, >=50% busy and >=20 points of headroom.
        const bool benefit = valid && beacon->rcpi >= 90 && load >= 128 && load >= other + 51;
        m_hits             = benefit ? std::min(m_hits + 1, 3U) : 0;
        TASK_LOG(INFO) << "sta=" << sta->mac << " load5=" << int(load) << " load6=" << int(other)
                       << " rcpi=" << (beacon ? int(beacon->rcpi) : -1) << " consecutive=" << m_hits
                       << " candidate=" << (m_hits == 3);
        if (m_hits == 3 && m_config.suggest) {
            m_round = {};
            m_hits  = 0;
            if (suggest(number)) {
                m_deadline = now + seconds(30);
                m_next     = now + seconds(3);
                TASK_LOG(INFO) << "offered " << m_config.target << " to " << sta->mac;
            } else {
                cooldown("could not send opportunity");
            }
            return;
        }
    }

    m_round            = {};
    m_round.started    = now;
    m_round.source_mid = query_load(m_source_agent, m_config.source);
    m_round.target_mid = query_load(m_target_agent, m_config.target);
    if (!m_round.source_mid || !m_round.target_mid || !query_beacon(*target)) {
        m_round = {};
        m_hits  = 0;
    }
}

void VoluntarySteeringTask::check_traffic(ieee1905_1::CmduMessageRx &rx)
{
    auto sta = m_sta.lock();
    if (!m_on_target || !sta || sta != m_db.m_stations.get(m_config.sta) ||
        sta->state != STATE_CONNECTED || sta->al_mac != m_target_agent ||
        sta->association_generation() != m_generation || !sta->get_bss() ||
        sta->get_bss()->bssid != m_config.target || m_now() >= m_deadline) {
        return;
    }
    for (auto &stats : rx.getClassList<wfa_map::tlvAssociatedStaTrafficStats>()) {
        if (stats->sta_mac() != m_config.sta) {
            continue;
        }
        const auto packets = uint64_t(stats->packets_sent()) + stats->packets_received();
        if (m_baseline && packets > m_packets) {
            ++m_successes;
            cooldown("associated and traffic resumed");
            return;
        }
        m_packets  = packets;
        m_baseline = true;
        return;
    }
}

bool VoluntarySteeringTask::handle_ieee1905_1_msg(const sMacAddr &src,
                                                  ieee1905_1::CmduMessageRx &rx)
{
    if (rx.getMessageType() == Message::CLIENT_STEERING_BTM_REPORT_MESSAGE &&
        src == m_source_agent && m_now() < m_deadline) {
        auto report = rx.getClass<wfa_map::tlvSteeringBTMReport>();
        if (report && report->bssid() == m_config.source && report->sta_mac() == m_config.sta &&
            report->btm_status_code() != wfa_map::tlvSteeringBTMReport::ACCEPT) {
            cooldown("declined");
            return true;
        }
        return false;
    }
    auto mid = rx.getMessageId();
    if (!mid || rx.getMessageType() != Message::AP_METRICS_RESPONSE_MESSAGE) {
        return false;
    }
    bool source = src == m_source_agent && mid == m_round.source_mid;
    if (!source && (src != m_target_agent || mid != m_round.target_mid)) {
        return false;
    }
    for (auto &metric : rx.getClassList<wfa_map::tlvApMetrics>()) {
        if (metric->bssid() != (source ? m_config.source : m_config.target)) {
            continue;
        }
        if (source) {
            m_round.source_load = metric->channel_utilization();
        } else if (m_deadline != Clock::time_point{}) {
            m_round.target_mid = 0;
            check_traffic(rx);
        } else {
            m_round.target_load = metric->channel_utilization();
        }
        return true;
    }
    return false;
}
} // namespace son
