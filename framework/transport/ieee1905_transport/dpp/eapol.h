// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace mesh_dpp {

using Mac   = std::array<uint8_t, 6>;
using Bytes = std::vector<uint8_t>;
using Key   = std::array<uint8_t, 32>;
using Pmkid = std::array<uint8_t, 16>;

// One initial 1905 four-way exchange per DPP peer introduction. The controller
// calls start() first. Only the agent accepts an incoming frame on a new object.
// The transport owns peer binding, timeouts and the installed-key counters.
class Eapol {
public:
    Eapol(const Mac &authenticator, const Mac &supplicant, const Key &pmk, const Pmkid &pmkid);
    ~Eapol();
    Eapol(const Eapol &)            = delete;
    Eapol &operator=(const Eapol &) = delete;

    bool start(const Key &gtk, uint8_t gtk_id, Bytes &frame);
    bool receive(const Bytes &in, Bytes &reply);
    bool established() const { return state_ == State::Established; }
    const Key &tk() const { return tk_; }
    const Key &gtk() const { return established() ? gtk_ : empty_; }
    uint8_t gtk_id() const { return established() ? gtk_id_ : 0; }

private:
    enum class State { Initial, WaitM2, WaitM3, WaitM4, Established };
    void install();
    static constexpr Key empty_{};
    State state_ = State::Initial;
    Mac authenticator_, supplicant_;
    Key pmk_, anonce_{}, tk_{}, gtk_{};
    Pmkid pmkid_;
    std::array<uint8_t, 64> ptk_{};
    uint64_t replay_ = 0;
    uint8_t gtk_id_  = 0;
};

} // namespace mesh_dpp
