/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "voluntary_steering_task.h"

#include <algorithm>
#include <bcl/son/steering_config.h>
#include <cstring>
#include <easylogging++.h>
#include <tlvf/wfa_map/tlvApMetricQuery.h>
#include <tlvf/wfa_map/tlvAssociatedStaLinkMetrics.h>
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
const char *band_name(eFreqType band)
{
    return band == FREQ_24G ? "2.4" : band == FREQ_5G ? "5" : "6";
}

int backhaul_score(const Agent &agent)
{
    if (agent.is_gateway || agent.backhaul.backhaul_iface_type == IFACE_TYPE_ETHERNET) {
        return 100;
    }
    if (agent.backhaul.wireless_backhaul_radio ||
        agent.backhaul.backhaul_iface_type == IFACE_TYPE_WIFI_INTEL ||
        agent.backhaul.backhaul_iface_type == IFACE_TYPE_WIFI_UNSPECIFIED) {
        return 25;
    }
    return 50;
}

bool before(const sMacAddr &a, const sMacAddr &b)
{
    return std::memcmp(a.oct, b.oct, sizeof(a.oct)) < 0;
}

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
                                             Now now, SteeringPolicy policy)
    : task("band steering"), m_db(database), m_policy(policy), m_tx(tx), m_send(std::move(send)),
      m_now(std::move(now))
{
}

bool VoluntarySteeringTask::eligible(Station &sta, const Bss &source, const Bss &target,
                                     const Agent &remote) const
{
    const auto &from     = source.radio.wifi_channel;
    const auto &to       = target.radio.wifi_channel;
    const auto band      = to.get_freq_type();
    const auto current   = from.get_freq_type();
    const bool supported = (band == FREQ_24G && sta.supports_24ghz) ||
                           (band == FREQ_5G && sta.supports_5ghz) ||
                           (band == FREQ_6G && sta.supports_6ghz);
    if (!supported || current == band ||
        (current != FREQ_24G && current != FREQ_5G && current != FREQ_6G) ||
        sta.state != STATE_CONNECTED || sta.is_bSta() || sta.is_mld || sta.confined ||
        !valid_steering_addresses(sta.mac, source.bssid, target.bssid) || source.is_vbss ||
        target.is_vbss || sta.stay_on_initial_radio == eTriStateBool::TRUE ||
        sta.is_unfriendly == eTriStateBool::TRUE || !(sta.selected_bands & band) ||
        m_db.get_sta_handoff_flag(sta) || !m_db.get_node_11v_capability(sta) || !source.enabled ||
        !target.enabled || !source.fronthaul || !target.fronthaul || source.ssid.empty() ||
        source.ssid != target.ssid || source.radio.state != STATE_CONNECTED ||
        target.radio.state != STATE_CONNECTED || !m_db.is_vap_on_steer_list(source.bssid) ||
        !m_db.is_vap_on_steer_list(target.bssid)) {
        return false;
    }

    auto local = m_db.m_agents.get(sta.al_mac);
    if (!local || !local->is_prplmesh || local->state != STATE_CONNECTED ||
        remote.state != STATE_CONNECTED || local->disallowed_btm_steering_stations.count(sta.mac) ||
        m_db.get_bss(source.bssid, sta.al_mac) != sta.get_bss()) {
        return false;
    }

    auto source_profile = profile(m_db, local->al_mac, source.ssid,
                                  wireless_utils::get_operating_class_by_channel(from));
    auto target_profile = profile(m_db, remote.al_mac, target.ssid,
                                  wireless_utils::get_operating_class_by_channel(to));
    return source_profile && target_profile &&
           (current != FREQ_6G || source_profile->authentication_type == WSC::WSC_AUTH_SAE) &&
           (band != FREQ_6G || target_profile->authentication_type == WSC::WSC_AUTH_SAE) &&
           source_profile->network_key == target_profile->network_key;
}

bool VoluntarySteeringTask::select_candidate(bool skip_previous)
{
    // Rotate by station, then rank every eligible BSS for that station.
    // The topology containers are unordered, so break ties by MAC.
    std::shared_ptr<Station> next;
    for (const auto &entry : m_db.m_stations) {
        auto sta    = entry.second;
        auto source = sta->get_bss();
        auto recent = m_db.m_steering_offers.find(sta->mac);
        if (!source || (recent != m_db.m_steering_offers.end() && m_now() < recent->second.until) ||
            (skip_previous && sta->mac == m_candidate.sta)) {
            continue;
        }
        if (next) {
            bool wraps      = !before(m_candidate.sta, sta->mac);
            bool next_wraps = !before(m_candidate.sta, next->mac);
            if (wraps == next_wraps ? !before(sta->mac, next->mac) : wraps) {
                continue;
            }
        }
        std::vector<Destination> options;
        for (const auto &agent : m_db.m_agents) {
            for (const auto &radio : agent.second->radios) {
                for (const auto &bss : radio.second->bsses) {
                    if (eligible(*sta, *source, *bss.second, *agent.second)) {
                        options.push_back({agent.first, bss.first});
                    }
                }
            }
        }
        if (!options.empty()) {
            next      = sta;
            m_targets = std::move(options);
        }
    }
    if (!next) {
        return false;
    }
    std::sort(m_targets.begin(), m_targets.end(),
              [](const Destination &a, const Destination &b) { return before(a.bssid, b.bssid); });
    const auto &from          = next->get_bss()->radio.wifi_channel;
    m_candidate               = {next->mac, next->get_bss()->bssid, {}};
    m_db.m_steering_candidate = next->mac;
    m_sta                     = next;
    m_generation              = next->association_generation();
    m_source_agent            = next->al_mac;
    m_source_channel          = from.get_channel();
    m_source_class            = wireless_utils::get_operating_class_by_channel(from);
    return select_target(m_targets.front());
}

bool VoluntarySteeringTask::select_target(const Destination &dest)
{
    auto sta    = m_sta.lock();
    auto source = sta ? sta->get_bss() : nullptr;
    auto agent  = m_db.m_agents.get(dest.agent);
    auto target = agent ? m_db.get_bss(dest.bssid, dest.agent) : nullptr;
    if (!source || !target || sta->association_generation() != m_generation ||
        !eligible(*sta, *source, *target, *agent)) {
        return false;
    }
    m_candidate.target = dest.bssid;
    m_target_agent     = dest.agent;
    const auto &to     = target->radio.wifi_channel;
    m_primary_class    = wireless_utils::get_operating_class_by_channel(
        WifiChannel(to.get_channel(), to.get_freq_type(), BANDWIDTH_20));
    m_target_channel = to.get_channel();
    m_target_class   = wireless_utils::get_operating_class_by_channel(to);
    m_target_number  = m_target_channel;
    if (wireless_utils::is_operating_class_using_central_channel(m_target_class)) {
        m_target_number = wireless_utils::get_center_channel(m_target_channel, m_target_class,
                                                             to.get_bandwidth());
    }
    return m_source_class && m_primary_class && m_target_class &&
           wireless_utils::is_channel_in_operating_class(m_target_class, m_target_number);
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
    query->operating_class()        = m_primary_class;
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
    m_db.m_steering_candidate = {};
    m_targets.clear();
    m_index     = 0;
    m_best_gain = 0;
    m_sta.reset();
    m_deadline = {};
    m_round    = {};
    m_hits     = 0;
    m_baseline = false;
}

void VoluntarySteeringTask::cooldown(const char *reason)
{
    auto &offer = m_db.m_steering_offers[m_candidate.sta];
    offer.until = m_now() + minutes(5);
    if (std::strcmp(reason, "declined") == 0 || std::strcmp(reason, "unconfirmed") == 0 ||
        std::strcmp(reason, "returned to source") == 0) {
        m_failures[m_candidate.sta] = {m_candidate.target, m_now() + minutes(30)};
    }
    TASK_LOG(INFO) << m_candidate.sta << " " << reason << ", successes=" << m_successes
                   << ", cooldown=300s";
    release();
}

void VoluntarySteeringTask::update_offers(Clock::time_point now)
{
    for (auto it = m_failures.begin(); it != m_failures.end();) {
        if (now >= it->second.expires) {
            it = m_failures.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_db.m_steering_offers.begin(); it != m_db.m_steering_offers.end();) {
        auto &offer = it->second;
        if (m_db.is_steering_candidate(it->first)) {
            ++it;
            continue;
        }
        // Keep tracking late returns while on target. Only the deadline prevents
        // a new offer, so a client can move in either direction after cooldown.
        auto sta = m_db.m_stations.get(it->first);
        auto bss = sta && sta->state == STATE_CONNECTED ? sta->get_bss() : nullptr;
        if (bss && bss->bssid == offer.target) {
            offer.on_target = true;
        } else if (offer.on_target && bss && bss->bssid == offer.source) {
            offer.on_target       = false;
            offer.until           = now + minutes(5);
            m_failures[it->first] = {offer.target, now + minutes(30)};
            TASK_LOG(INFO) << it->first << " returned to source, successes=" << m_successes
                           << ", cooldown=300s";
        }
        if (now >= offer.until && (!bss || bss->bssid != offer.target)) {
            it = m_db.m_steering_offers.erase(it);
            continue;
        }
        ++it;
    }
}

void VoluntarySteeringTask::check_transition(Clock::time_point now)
{
    m_next      = now + seconds(3);
    auto &offer = m_db.m_steering_offers.at(m_candidate.sta);
    auto sta    = m_db.m_stations.get(m_candidate.sta);
    auto bss    = sta && sta->state == STATE_CONNECTED ? sta->get_bss() : nullptr;
    if (now >= m_deadline) {
        cooldown("unconfirmed");
    } else if (offer.on_target && bss && bss->bssid == m_candidate.source) {
        offer.on_target = false;
        cooldown("returned to source");
    } else if (bss && bss->bssid == m_candidate.target && sta->al_mac == m_target_agent &&
               bss == m_db.get_bss(m_candidate.target, m_target_agent) &&
               wireless_utils::get_operating_class_by_channel(bss->radio.wifi_channel) ==
                   m_target_class &&
               bss->radio.wifi_channel.get_channel() == m_target_channel) {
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

int VoluntarySteeringTask::evaluate(Clock::time_point now)
{
    auto sta    = m_db.m_stations.get(m_candidate.sta);
    auto source = sta ? sta->get_bss() : nullptr;
    auto remote = m_db.m_agents.get(m_target_agent);
    auto target = remote ? m_db.get_bss(m_candidate.target, m_target_agent) : nullptr;
    if (!source || !target || m_sta.lock() != sta ||
        m_generation != sta->association_generation() || m_source_agent != sta->al_mac ||
        m_candidate.source != source->bssid ||
        m_source_channel != source->radio.wifi_channel.get_channel() ||
        m_source_class !=
            wireless_utils::get_operating_class_by_channel(source->radio.wifi_channel) ||
        m_target_channel != target->radio.wifi_channel.get_channel() ||
        m_target_class !=
            wireless_utils::get_operating_class_by_channel(target->radio.wifi_channel) ||
        !eligible(*sta, *source, *target, *remote)) {
        return 0;
    }

    auto beacon      = sta->get_steering_beacon_since(m_round.started);
    const auto load  = m_round.source_load;
    const auto other = m_round.target_load;
    // A fresh report proves visibility. The source agent separately checks live 11v and SAE.
    const bool valid =
        now - m_round.started <= seconds(15) && beacon && beacon->received > m_round.started &&
        beacon->received <= now && beacon->bssid == m_candidate.target && load && other &&
        ((beacon->op_class == m_primary_class && beacon->channel == m_target_channel) ||
         (beacon->op_class == m_target_class && beacon->channel == m_target_number));
    const auto &from    = source->radio.wifi_channel;
    const auto &to      = target->radio.wifi_channel;
    const bool measured = valid && m_round.source_rcpi > 0 && m_round.source_rcpi < RCPI_MAX;
    auto failure        = m_failures.find(sta->mac);
    const bool failed   = failure != m_failures.end() && failure->second.bssid == target->bssid;
    SteeringPolicy::Components parts{};
    int current = 0;
    if (measured) {
        current = m_policy.score(m_policy.components(
            from.get_freq_type(), from.get_bandwidth(), load, m_round.source_rcpi,
            backhaul_score(*m_db.m_agents.get(m_source_agent)), false));
        parts   = m_policy.components(to.get_freq_type(), to.get_bandwidth(), other, beacon->rcpi,
                                      backhaul_score(*remote), failed);
    }
    const int score    = m_policy.score(parts);
    const int gain     = score - current;
    const bool strong  = measured && beacon->rcpi >= min_steering_rcpi;
    const bool better  = strong && gain >= m_policy.min_gain;
    m_hits             = better ? m_hits + 1 : 0;
    const char *result = !measured     ? "missing"
                         : !strong     ? "weak"
                         : !better     ? "stay"
                         : m_hits == 3 ? "candidate"
                                       : "better";
    TASK_LOG(INFO) << "sta=" << sta->mac << " target=" << target->bssid
                   << " from=" << band_name(from.get_freq_type())
                   << " to=" << band_name(to.get_freq_type()) << " current=" << current
                   << " score=" << score << " capacity=" << parts.capacity
                   << " airtime=" << parts.airtime << " signal=" << parts.signal
                   << " band=" << parts.band << " backhaul=" << parts.backhaul
                   << " history=" << parts.history << " consecutive=" << m_hits
                   << " result=" << result;
    return better ? gain : 0;
}

bool VoluntarySteeringTask::next_probe(Clock::time_point now)
{
    int gain = evaluate(now);
    if (m_index == m_targets.size()) {
        // Confirmation uses fresh source and destination samples for the winner alone.
        return gain > 0;
    }
    if (gain > m_best_gain) {
        m_best_gain = gain;
        m_best      = m_targets[m_index];
    }
    if (++m_index < m_targets.size()) {
        m_hits = 0;
        return select_target(m_targets[m_index]);
    }
    if (!m_best_gain) {
        return false;
    }
    if (m_best.bssid != m_candidate.target) {
        // An intervening probe invalidates the first round and the agent's cached report.
        m_hits = 0;
        return select_target(m_best);
    }
    return true;
}

void VoluntarySteeringTask::work()
{
    const auto now = m_now();
    if (now < m_next) {
        return;
    }
    m_next = now + interval;
    update_offers(now);
    if (!m_db.config.scoring_enabled || !m_db.config.assoc_sta_traffic_stats_inclusion_policy ||
        !m_db.config.assoc_sta_link_metrics_inclusion_policy) {
        release();
        return;
    }
    if (m_deadline != Clock::time_point{}) {
        check_transition(now);
        return;
    }

    bool finished = m_round.source_mid && !next_probe(now);
    if (finished) {
        release();
    }
    if (!m_round.source_mid && !select_candidate(finished)) {
        release();
        return;
    }
    if (m_hits == 3) {
        m_round                                 = {};
        m_deadline                              = now + seconds(30);
        m_db.m_steering_offers[m_candidate.sta] = {m_source_agent, m_candidate.source,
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
            m_round.source_rcpi = 0;
            for (auto &link : rx.getClassList<wfa_map::tlvAssociatedStaLinkMetrics>()) {
                if (link->sta_mac() != m_candidate.sta) {
                    continue;
                }
                auto info = link->bssid_info_list(0);
                if (std::get<0>(info) && std::get<1>(info).bssid == m_candidate.source) {
                    m_round.source_rcpi = std::get<1>(info).sta_measured_uplink_rcpi_dbm_enc;
                    break;
                }
            }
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
