/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "voluntary_steering_task.h"

#include <algorithm>
#include <bcl/son/prefer_6ghz.h>
#include <cstring>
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

// Operational BSS reports do not advertise the key. Resolve both BSSes
// against the controller's per-agent (or global) profiles.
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
    : task("voluntary 6 GHz"), m_db(database), m_tx(tx), m_send(std::move(send)),
      m_now(std::move(now))
{
}

bool VoluntarySteeringTask::Candidate::operator<(const Candidate &other) const
{
    // A stable order across topology updates. Visit other stations before
    // trying the next BSS, without materializing a list of all possible pairs.
    int order = std::memcmp(target.oct, other.target.oct, sizeof(target.oct));
    return order ? order < 0 : std::memcmp(sta.oct, other.sta.oct, sizeof(sta.oct)) < 0;
}

bool VoluntarySteeringTask::eligible(Station &sta, const Bss &source, const Bss &target,
                                     const Agent &remote) const
{
    const auto &from = source.radio.wifi_channel;
    const auto &to   = target.radio.wifi_channel;
    if (sta.state != STATE_CONNECTED || sta.is_bSta() || sta.is_mld || sta.confined ||
        !valid_steering_addresses(sta.mac, source.bssid, target.bssid) || source.is_vbss ||
        target.is_vbss || sta.stay_on_initial_radio == eTriStateBool::TRUE ||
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

    auto local = m_db.m_agents.get(sta.al_mac);
    if (!local || !local->is_prplmesh || local->al_mac == remote.al_mac ||
        local->state != STATE_CONNECTED || remote.state != STATE_CONNECTED ||
        local->disallowed_btm_steering_stations.count(sta.mac) ||
        m_db.get_bss(source.bssid, sta.al_mac) != sta.get_bss()) {
        return false;
    }

    auto source_profile = profile(m_db, local->al_mac, source.ssid,
                                  wireless_utils::get_operating_class_by_channel(from));
    auto target_profile = profile(m_db, remote.al_mac, target.ssid,
                                  wireless_utils::get_operating_class_by_channel(to));
    return source_profile && target_profile &&
           target_profile->authentication_type == WSC::WSC_AUTH_SAE &&
           source_profile->network_key == target_profile->network_key;
}

bool VoluntarySteeringTask::select_candidate(bool skip_previous)
{
    Candidate next;
    std::shared_ptr<Bss> target;
    for (const auto &agent : m_db.m_agents) {
        for (const auto &radio : agent.second->radios) {
            if (radio.second->wifi_channel.get_freq_type() != FREQ_6G) {
                continue;
            }
            for (const auto &bss : radio.second->bsses) {
                for (const auto &entry : m_db.m_stations) {
                    const auto &sta = entry.second;
                    auto source     = sta->get_bss();
                    if (!source || m_db.m_6ghz_offers.count(sta->mac)) {
                        continue;
                    }
                    Candidate candidate{sta->mac, source->bssid, bss.first};
                    // Prefer the smallest eligible pair after the cursor, wrapping at the end.
                    bool wraps      = !(m_candidate < candidate);
                    bool next_wraps = !(m_candidate < next);
                    if (target && (wraps == next_wraps ? !(candidate < next) : wraps)) {
                        continue;
                    }
                    if (eligible(*sta, *source, *bss.second, *agent.second)) {
                        next           = candidate;
                        target         = bss.second;
                        m_target_agent = agent.first;
                    }
                }
            }
        }
    }
    if (!target || (skip_previous && next.sta == m_candidate.sta)) {
        return false;
    }
    auto sta              = m_db.m_stations.get(next.sta);
    const auto &to        = target->radio.wifi_channel;
    m_candidate           = next;
    m_db.m_6ghz_candidate = next.sta;
    m_sta                 = sta;
    m_generation          = sta->association_generation();
    m_source_agent        = sta->al_mac;
    m_source_channel      = sta->get_bss()->radio.wifi_channel.get_channel();
    m_target_channel      = to.get_channel();
    m_target_class        = wireless_utils::get_operating_class_by_channel(to);
    m_target_number       = m_target_channel;
    if (wireless_utils::is_operating_class_using_central_channel(m_target_class)) {
        m_target_number = wireless_utils::get_center_channel(m_target_channel, m_target_class,
                                                             to.get_bandwidth());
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
    query->associated_sta_mac()     = m_candidate.sta;
    query->operating_class()        = primary_class;
    query->channel_number()         = m_target_channel;
    query->bssid()                  = target.bssid;
    query->reporting_detail_value() = 0;
    return m_send(m_source_agent);
}

bool VoluntarySteeringTask::offer()
{
    using Request = wfa_map::tlvSteeringRequest;
    if (!wireless_utils::is_channel_in_operating_class(m_target_class, m_target_number) ||
        !m_tx.create(next_mid(), Message::CLIENT_STEERING_REQUEST_MESSAGE)) {
        return false;
    }
    auto request = m_tx.addClass<Request>();
    if (!request || !request->alloc_sta_list(1) || !request->alloc_target_bssid_list(1)) {
        return false;
    }
    request->bssid()                      = m_candidate.source;
    request->request_flags().request_mode = Request::REQUEST_IS_A_STEERING_OPPORTUNITY;
    request->request_flags().btm_disassociation_imminent_bit = 0;
    request->request_flags().btm_abridged_bit                = 0;
    request->btm_disassociation_timer_ms()                   = 0;
    request->steering_opportunity_window_sec()               = interval.count();
    std::get<1>(request->sta_list(0))                        = m_candidate.sta;
    auto &candidate                      = std::get<1>(request->target_bssid_list(0));
    candidate.target_bssid               = m_candidate.target;
    candidate.target_bss_operating_class = m_target_class;
    candidate.target_bss_channel_number  = m_target_number;
    return m_send(m_source_agent);
}

void VoluntarySteeringTask::release()
{
    m_db.m_6ghz_candidate = {};
    m_sta.reset();
    m_deadline = {};
    m_round    = {};
    m_hits     = 0;
    m_baseline = false;
}

void VoluntarySteeringTask::cooldown(const char *reason)
{
    auto &offer = m_db.m_6ghz_offers[m_candidate.sta];
    offer.until = m_now() + minutes(5);
    TASK_LOG(INFO) << m_candidate.sta << " " << reason << ", successes=" << m_successes
                   << ", cooldown=300s";
    release();
}

void VoluntarySteeringTask::update_offers(Clock::time_point now)
{
    for (auto it = m_db.m_6ghz_offers.begin(); it != m_db.m_6ghz_offers.end();) {
        auto &offer = it->second;
        if (m_db.is_6ghz_candidate(it->first)) {
            ++it;
            continue;
        }
        // A late or independently completed roam is not a success. Remember it
        // while the station remains on the target to avoid steering it straight back.
        auto sta = m_db.m_stations.get(it->first);
        auto bss = sta && sta->state == STATE_CONNECTED ? sta->get_bss() : nullptr;
        if (bss && bss->bssid == offer.target) {
            offer.on_target = true;
        } else if (offer.on_target && bss && bss->bssid == offer.source) {
            offer.on_target = false;
            offer.until     = now + minutes(5);
            TASK_LOG(INFO) << it->first << " returned to source, successes=" << m_successes
                           << ", cooldown=300s";
        } else if (now >= offer.until) {
            it = m_db.m_6ghz_offers.erase(it);
            continue;
        }
        ++it;
    }
}

void VoluntarySteeringTask::check_transition(Clock::time_point now)
{
    m_next      = now + seconds(3);
    auto &offer = m_db.m_6ghz_offers.at(m_candidate.sta);
    auto sta    = m_db.m_stations.get(m_candidate.sta);
    auto bss    = sta && sta->state == STATE_CONNECTED ? sta->get_bss() : nullptr;
    if (now >= m_deadline) {
        cooldown("unconfirmed");
    } else if (offer.on_target && bss && bss->bssid == m_candidate.source) {
        offer.on_target = false;
        cooldown("returned to source");
    } else if (bss && bss->bssid == m_candidate.target && sta->al_mac == m_target_agent &&
               bss == m_db.get_bss(m_candidate.target, m_target_agent) &&
               bss->radio.wifi_channel.get_freq_type() == FREQ_6G) {
        if (!offer.on_target || m_sta.lock() != sta ||
            m_generation != sta->association_generation()) {
            m_baseline      = false;
            offer.on_target = true;
            m_sta           = sta;
            m_generation    = sta->association_generation();
        }
        m_round.target_mid = query_load(m_target_agent, m_candidate.target);
    } else {
        m_baseline         = false;
        m_round.target_mid = 0;
    }
}

bool VoluntarySteeringTask::evaluate(Clock::time_point now)
{
    auto sta    = m_db.m_stations.get(m_candidate.sta);
    auto source = sta ? sta->get_bss() : nullptr;
    auto remote = m_db.m_agents.get(m_target_agent);
    auto target = remote ? m_db.get_bss(m_candidate.target, m_target_agent) : nullptr;
    if (!source || !target || m_sta.lock() != sta ||
        m_generation != sta->association_generation() || m_source_agent != sta->al_mac ||
        m_candidate.source != source->bssid ||
        m_source_channel != source->radio.wifi_channel.get_channel() ||
        m_target_channel != target->radio.wifi_channel.get_channel() ||
        m_target_class !=
            wireless_utils::get_operating_class_by_channel(target->radio.wifi_channel) ||
        !eligible(*sta, *source, *target, *remote)) {
        return false;
    }

    auto beacon      = sta->get_6ghz_beacon_since(m_round.started);
    const auto load  = m_round.source_load;
    const auto other = m_round.target_load;
    // A fresh report proves visibility. The source agent separately checks live 11v and SAE.
    const bool valid =
        now - m_round.started <= seconds(15) && beacon && beacon->received > m_round.started &&
        beacon->received <= now && beacon->bssid == m_candidate.target && load && other &&
        ((beacon->op_class == primary_class && beacon->channel == m_target_channel) ||
         (beacon->op_class == m_target_class && beacon->channel == m_target_number));
    // Require at least -65 dBm, 50% source utilization and 20 points of headroom.
    const bool benefit =
        valid && beacon->rcpi >= min_6ghz_rcpi && load >= 128 && load >= other + 51;
    m_hits = benefit ? m_hits + 1 : 0;
    TASK_LOG(INFO) << "sta=" << sta->mac << " load5=" << int(load) << " load6=" << int(other)
                   << " rcpi=" << (beacon ? int(beacon->rcpi) : -1) << " consecutive=" << m_hits
                   << " candidate=" << (m_hits == 3);
    return benefit;
}

void VoluntarySteeringTask::work()
{
    const auto now = m_now();
    if (now < m_next) {
        return;
    }
    m_next = now + interval;
    update_offers(now);
    if (!m_db.config.prefer_6ghz || !m_db.config.assoc_sta_traffic_stats_inclusion_policy) {
        release();
        return;
    }
    if (m_deadline != Clock::time_point{}) {
        check_transition(now);
        return;
    }

    // One survey at a time, at most three consecutive rounds per station.
    // On missing evidence, immediately let another station have a turn.
    bool failed = m_round.source_mid && !evaluate(now);
    if (failed) {
        release();
    }
    if (!m_round.source_mid && !select_candidate(failed)) {
        return;
    }
    if (m_hits == 3) {
        m_round                             = {};
        m_deadline                          = now + seconds(30);
        m_db.m_6ghz_offers[m_candidate.sta] = {m_source_agent, m_candidate.source,
                                               m_candidate.target, m_deadline};
        if (offer()) {
            m_next = now + seconds(3);
            TASK_LOG(INFO) << "offered " << m_candidate.target << " to " << m_candidate.sta;
        } else {
            cooldown("could not send opportunity");
        }
        return;
    }

    auto target        = m_db.get_bss(m_candidate.target, m_target_agent);
    m_round            = {};
    m_round.started    = now;
    m_round.source_mid = query_load(m_source_agent, m_candidate.source);
    m_round.target_mid = query_load(m_target_agent, m_candidate.target);
    if (!target || !m_round.source_mid || !m_round.target_mid || !query_beacon(*target)) {
        release();
    }
}

void VoluntarySteeringTask::check_traffic(ieee1905_1::CmduMessageRx &rx)
{
    auto sta = m_sta.lock();
    if (!sta || sta != m_db.m_stations.get(m_candidate.sta) || sta->state != STATE_CONNECTED ||
        sta->al_mac != m_target_agent || sta->association_generation() != m_generation ||
        !sta->get_bss() || sta->get_bss()->bssid != m_candidate.target || m_now() >= m_deadline) {
        return;
    }
    for (auto &stats : rx.getClassList<wfa_map::tlvAssociatedStaTrafficStats>()) {
        if (stats->sta_mac() != m_candidate.sta) {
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
        if (report && report->bssid() == m_candidate.source &&
            report->sta_mac() == m_candidate.sta &&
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
        if (metric->bssid() != (source ? m_candidate.source : m_candidate.target)) {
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
