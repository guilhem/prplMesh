// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "eapol.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace {
using namespace mesh_dpp;

void check(bool valid, int line)
{
    if (!valid) {
        std::fprintf(stderr, "1905 EAPOL test failed at line %d\n", line);
        std::exit(1);
    }
}
#define CHECK(expr) check((expr), __LINE__)

constexpr Mac aa{0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
constexpr Mac spa{0x02, 0x11, 0x22, 0x33, 0x44, 0x10};
constexpr Key pmk{0x73, 0x11, 0x42};
constexpr Key gtk{0x59, 0x22, 0x87};
constexpr Pmkid id{0x30, 0x90};

void rejected(Eapol &peer, const Bytes &in)
{
    Bytes out{1};
    CHECK(!peer.receive(in, out));
    CHECK(out.empty());
    CHECK(!peer.established() && peer.gtk_id() == 0);
    CHECK(peer.gtk() == Key{} && peer.tk() == Key{});
}

void malformed(Eapol &peer, const Bytes &frame)
{
    for (size_t len = 0; len < frame.size(); ++len) {
        rejected(peer, Bytes(frame.begin(), frame.begin() + len));
    }
    // EAPOL header, RSN descriptor, flags, key length and key data length.
    for (auto offset : {0, 1, 2, 3, 4, 5, 6, 7, 8, 97, 98}) {
        auto bad = frame;
        bad[offset] ^= 0x80;
        rejected(peer, bad);
    }
}

Key exchange(uint8_t gtk_id)
{
    Eapol controller(aa, spa, pmk, id), agent(aa, spa, pmk, id);
    Bytes m1, m2, m3, m4, out;
    CHECK(!controller.start(gtk, 0, m1));
    CHECK(!controller.start(gtk, 4, m1));
    CHECK(controller.start(gtk, gtk_id, m1));
    CHECK(!controller.start(gtk, gtk_id, out));
    CHECK(controller.gtk() == Key{});
    CHECK(m1.size() == 121 && m1[5] == 0 && m1[6] == 0x88 && m1[8] == 32);
    CHECK(m1[16] == 1 && m1[98] == 22 && m1[99] == 0xdd && m1[100] == 20);
    CHECK(std::equal(id.begin(), id.end(), m1.begin() + 105));
    malformed(agent, m1);
    auto bad = m1;
    bad.back() ^= 1;
    rejected(agent, bad);
    bad = m1;
    bad[100] = 21; // KDE overruns the key data.
    rejected(agent, bad);
    rejected(controller, m1);

    // Per EasyMesh 5.3.7.2 an RSNE is ignored, even alongside the PMKID.
    m1.insert(m1.end(), {0x30, 2, 1, 0});
    m1[3] += 4;
    m1[98] += 4;
    CHECK(agent.receive(m1, m2));
    CHECK(m2.size() == 99 && m2[5] == 1 && m2[6] == 8 && m2[16] == 1);
    rejected(agent, m1);
    malformed(controller, m2);
    for (auto offset : {16, 17, 81}) {
        bad = m2;
        bad[offset] ^= 1;
        rejected(controller, bad);
    }
    CHECK(controller.receive(m2, m3));
    CHECK(m3.size() == 147 && m3[5] == 0x13 && m3[6] == 0xc8 && m3[16] == 2);
    CHECK(std::equal(m1.begin() + 17, m1.begin() + 49, m3.begin() + 17));
    CHECK(std::search(m3.begin(), m3.end(), gtk.begin(), gtk.end()) == m3.end());
    rejected(controller, m2);
    malformed(agent, m3);
    for (auto offset : {16, 17, 81, 99, 146}) {
        bad = m3;
        bad[offset] ^= 1;
        rejected(agent, bad);
    }
    CHECK(agent.receive(m3, m4));
    CHECK(agent.established() && agent.gtk() == gtk && agent.gtk_id() == gtk_id);
    CHECK(m4.size() == 99 && m4[5] == 3 && m4[6] == 8 && m4[16] == 2);
    CHECK(!agent.receive(m3, out));
    malformed(controller, m4);
    bad = m4;
    bad[96] ^= 1;
    rejected(controller, bad);
    CHECK(controller.receive(m4, out) && out.empty());
    CHECK(controller.established() && controller.gtk_id() == gtk_id);
    CHECK(controller.gtk() == gtk && controller.tk() == agent.tk() && agent.tk() != Key{});
    CHECK(!controller.receive(m4, out) && !controller.start(gtk, gtk_id, out));
    CHECK(controller.tk() == agent.tk());
    return controller.tk();
}

void mismatched_context()
{
    Eapol controller(aa, spa, pmk, id), wrong_key(aa, spa, Key{0x57}, id),
        wrong_peer(aa, Mac{0x02, 0x88}, pmk, id);
    Bytes first, second;
    CHECK(controller.start(gtk, 1, first));
    CHECK(wrong_key.receive(first, second));
    rejected(controller, second);
    CHECK(wrong_peer.receive(first, second));
    rejected(controller, second);
}
} // namespace

int main()
{
    mismatched_context();
    const auto first = exchange(1);
    CHECK(first != exchange(2));
    CHECK(first != exchange(3));
    return 0;
}
