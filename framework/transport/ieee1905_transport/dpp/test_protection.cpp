// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "protection.h"
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <openssl/evp.h>
#include <string>

using namespace mesh_dpp;

namespace {
#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);                      \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)

constexpr Mac src{2, 0, 0, 0, 0, 1}, dst{2, 0, 0, 0, 0, 2}, other{2, 0, 0, 0, 0, 3};
constexpr Mac group{1, 0x80, 0xc2, 0, 0, 0x13};

Bytes hex(const std::string &input)
{
    Bytes result;
    for (size_t i = 0; i < input.size(); i += 2) {
        result.push_back(static_cast<uint8_t>(std::stoul(input.substr(i, 2), nullptr, 16)));
    }
    return result;
}

Key key(uint8_t first)
{
    Key result;
    std::iota(result.begin(), result.end(), first);
    return result;
}

const auto tk = key(0), gtk = key(32);
const auto topology = hex("0000000312340080010006020000000001000000");
const auto notification = hex("00000001123400c0010006020000000001000000");

// Independent known answers from Python cryptography.AESSIV and hmac.sha256,
// using the four §13.3.2 AD components, and §13.2.2 including End of Message.
void verify(const Bytes &plain, const Mac &to, const Bytes &expected)
{
    Protection sender, receiver;
    sender.install(dst, tk, gtk, 2);
    receiver.install(src, tk, gtk, 2);
    auto wire = plain;
    CHECK(sender.seal(src, to, wire));
    CHECK(wire == expected);
    CHECK(!sender.seal(src, to, wire));
    CHECK(wire == expected);

    auto clear = plain;
    CHECK(!receiver.open(src, to, clear));
    for (size_t i = 0; i < wire.size(); ++i) {
        auto changed = wire;
        changed[i] ^= 1;
        CHECK(!receiver.open(src, to, changed));
        CHECK(changed[i] == (wire[i] ^ 1));
        auto truncated = Bytes(wire.begin(), wire.begin() + i);
        CHECK(!receiver.open(src, to, truncated));
    }
    CHECK(!receiver.open(other, to, wire));
    if (to != group) {
        CHECK(!receiver.open(src, other, wire));
    }
    CHECK(receiver.open(src, to, wire));
    CHECK(wire == plain);
    receiver.install(src, tk, gtk, 2);
    auto replay = expected;
    CHECK(!receiver.open(src, to, replay));
    sender.install(dst, tk, gtk, 2);
    CHECK(sender.seal(src, to, wire));
    CHECK(wire != expected);
    CHECK(receiver.open(src, to, wire));
    CHECK(wire == plain);
}

void rekey()
{
    Protection sender, receiver;
    sender.install(dst, tk, gtk, 2);
    receiver.install(src, tk, gtk, 2);
    auto msg = notification;
    CHECK(sender.seal(src, group, msg));
    auto copy = msg;
    copy[7] = 0x80; // Reliable multicast copy changes only relayIndicator.
    CHECK(receiver.open(src, dst, copy));
    CHECK(!receiver.open(src, group, msg));
    sender.install(other, key(64), gtk, 2);
    receiver.install(other, key(64), gtk, 2);
    CHECK(!receiver.open(src, group, msg));
    CHECK(sender.seal(src, dst, copy));
    CHECK(copy[notification.size() - 3] == 0xab);
    CHECK(receiver.open(src, dst, copy));

    auto packet = topology;
    CHECK(sender.seal(src, dst, packet));
    receiver.install(src, key(96), gtk, 2);
    CHECK(!receiver.open(src, dst, packet));
    sender.install(dst, key(96), gtk, 2);
    packet = topology;
    CHECK(sender.seal(src, dst, packet));
    CHECK(receiver.open(src, dst, packet));
    CHECK(!receiver.open(src, group, msg)); // Pairwise rekey preserves GTK replay state.
    sender.install(dst, key(96), key(128), 3);
    receiver.install(src, key(96), key(128), 3);
    CHECK(!receiver.open(src, group, msg));
    msg = notification;
    CHECK(sender.seal(src, group, msg));
    CHECK(receiver.open(src, group, msg));
    receiver.erase(src);
    CHECK(!receiver.open(src, dst, packet));
    sender.install(dst, tk, gtk, 0);
    CHECK(!sender.seal(src, dst, packet));
}

void transmission_modes()
{
    Protection sender, receiver;
    sender.install(dst, tk, gtk, 2);
    receiver.install(src, tk, gtk, 2);
    auto request = topology;
    request[2] = 0x80;
    request[3] = 0x14;
    CHECK(!sender.seal(src, group, request));
    CHECK(sender.seal(src, dst, request));
    request[7] ^= 0x40;
    CHECK(!receiver.open(src, dst, request));

    auto discovery = topology;
    discovery[3] = 0;
    CHECK(!sender.seal(src, dst, discovery));
    CHECK(sender.seal(src, group, discovery));
    discovery[7] ^= 0x40;
    CHECK(!receiver.open(src, group, discovery));
    discovery[7] ^= 0x40;
    CHECK(receiver.open(src, group, discovery));

    auto status = notification;
    status[2] = 0x80;
    status[3] = 0x25;
    CHECK(sender.seal(src, group, status));
    CHECK(!receiver.open(src, dst, status));
    status[7] ^= 0x40;
    CHECK(!receiver.open(src, group, status));
    CHECK(receiver.open(src, dst, status));
}

void bootstrap()
{
    Protection sender, receiver;
    for (bool paired : {false, true}) {
        if (paired) {
            sender.install(dst, tk, gtk, 2);
            receiver.install(src, tk, gtk, 2);
        }
        for (auto type : {0x0008, 0x802a, 0x8030}) {
            auto msg = topology;
            msg[2] = type >> 8;
            msg[3] = type & 0xff;
            const auto before = msg;
            CHECK(sender.seal(src, dst, msg) && msg == before);
            CHECK(receiver.open(src, dst, msg) && msg == before);
        }
        auto search = notification;
        search[3] = 7;
        auto raw = search;
        CHECK(sender.seal(src, group, search));
        CHECK((search == raw) != paired);
        CHECK(receiver.open(src, group, search));
        CHECK(search == raw);
        CHECK(receiver.open(src, group, raw) != paired);
        auto ordinary = topology;
        CHECK(sender.seal(src, dst, ordinary) == paired);
    }
    for (auto malformed : {"0000000312340080010002000000", "0000000312340080000000000000",
                           "0000000312340080ac0000000000", "0000000312340080ab0000000000",
                           "0000000312340000000000", "0000000312340180000000"}) {
        auto msg = hex(malformed);
        CHECK(!sender.seal(src, dst, msg));
    }
}
} // namespace

int main()
{
    CHECK(Protection::supported());
    CHECK(EVP_set_default_properties(nullptr, "provider=unavailable") == 1);
    CHECK(!Protection::supported());
    CHECK(EVP_set_default_properties(nullptr, "") == 1);
    CHECK(Protection::supported());
    verify(topology, dst, hex("0000000312340080ac002d0000000000010200000000010200000000020019"
                              "5592fb0f36c5a8aa932a6dc33fd0dca47504a6fa8918bd1d88000000"));
    verify(hex("0000800012340080000000"), dst,
           hex("0000800012340080ac00240000000000010200000000010200000000020010"
               "01812f970945173fdc60714cf6edb84a000000"));
    verify(notification, group, hex("00000001123400c0010006020000000001ab002f800000000000010200000000010020"
                                    "8ba377bae42fcec8f150f7b5042d3a07fdb05bf73058b3a888060105845b6f5c000000"));
    rekey();
    transmission_modes();
    bootstrap();
    std::puts("1905 CMDU protection tests passed");
}
