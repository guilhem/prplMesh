/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef VOLUNTARY_STEERING_TASK_H
#define VOLUNTARY_STEERING_TASK_H

#include "../db/db.h"
#include "steering_policy.h"
#include "task.h"
#include <functional>

namespace son {

// The PHY model only has calibration for 2.4 and 5 GHz. Both the uplink and
// beacon estimators must route a 6 GHz candidate to the measured path.
enum class BandPath { Unsupported, PhyEstimate };
inline BandPath band_path(beerocks::eFreqType from, beerocks::eFreqType to)
{
    return (from == beerocks::FREQ_24G || from == beerocks::FREQ_5G) &&
                   (to == beerocks::FREQ_24G || to == beerocks::FREQ_5G)
               ? BandPath::PhyEstimate
               : BandPath::Unsupported;
}

class VoluntarySteeringTask final : public task {
public:
    using Clock = std::chrono::steady_clock;
    using Send  = std::function<bool(const sMacAddr &)>;
    using Now   = std::function<Clock::time_point()>;

    VoluntarySteeringTask(db &database, ieee1905_1::CmduMessageTx &tx, Send send,
                          Now now = Clock::now, SteeringPolicy policy = {});
    bool handle_ieee1905_1_msg(const sMacAddr &src, ieee1905_1::CmduMessageRx &rx) override;
    void work() override;
    unsigned successes() const { return m_successes; }

private:
    struct Round {
        Clock::time_point started{};
        uint16_t source_mid = 0;
        uint16_t target_mid = 0;
        uint8_t source_load = 0;
        uint8_t target_load = 0;
        uint8_t source_rcpi = 0;
    };

    using Bss = Agent::sRadio::sBss;
    struct Candidate {
        sMacAddr sta{};
        sMacAddr source{};
        sMacAddr target{};
    };
    struct Destination {
        sMacAddr agent;
        sMacAddr bssid;
    };
    struct Failure {
        sMacAddr bssid;
        Clock::time_point expires;
    };
    bool eligible(Station &sta, const Bss &source, const Bss &target, const Agent &remote) const;
    bool select_candidate(bool skip_previous);
    bool select_target(const Destination &dest);
    bool next_probe(Clock::time_point now);
    void release();
    void update_offers(Clock::time_point now);
    void check_transition(Clock::time_point now);
    int evaluate(Clock::time_point now);
    uint16_t next_mid();
    uint16_t query_load(const sMacAddr &agent, const sMacAddr &bssid);
    bool query_beacon(const Bss &target);
    bool offer();
    void cooldown(const char *reason);
    void check_traffic(ieee1905_1::CmduMessageRx &rx);

    db &m_db;
    SteeringPolicy m_policy;
    Candidate m_candidate;
    std::vector<Destination> m_targets;
    size_t m_index  = 0;
    int m_best_gain = 0;
    Destination m_best{};
    std::unordered_map<sMacAddr, Failure> m_failures;
    ieee1905_1::CmduMessageTx &m_tx;
    Send m_send;
    Now m_now;
    uint16_t m_mid = 0x8000;
    Clock::time_point m_next{};
    Round m_round;
    sMacAddr m_source_agent{};
    sMacAddr m_target_agent{};
    std::weak_ptr<Station> m_sta;
    uint32_t m_generation    = 0;
    uint8_t m_source_channel = 0;
    uint8_t m_source_class   = 0;
    uint8_t m_primary_class  = 0;
    uint8_t m_target_channel = 0;
    uint8_t m_target_class   = 0;
    uint8_t m_target_number  = 0;
    unsigned m_hits          = 0;
    uint16_t m_offer_mid = 0;
    Clock::time_point m_deadline{};
    bool m_baseline      = false;
    uint64_t m_packets   = 0;
    unsigned m_successes = 0;
};

} // namespace son
#endif
