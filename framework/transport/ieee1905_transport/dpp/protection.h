// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <vector>

namespace mesh_dpp {

using Mac   = std::array<uint8_t, 6>;
using Bytes = std::vector<uint8_t>;
using Key   = std::array<uint8_t, 32>;

// One AL entity on the transport event loop. Call after constructing a complete
// CMDU and before fragmentation, or after reassembly and before TLV dispatch.
// Addresses are AL addresses, not necessarily the Ethernet addresses of a relay.
class Protection {
public:
    static bool supported();
    Protection() = default;
    ~Protection();
    Protection(const Protection &) = delete;
    Protection &operator=(const Protection &) = delete;

    void install(const Mac &peer, const Key &tk, const Key &gtk, uint8_t gtk_id);
    void erase(const Mac &peer);
    bool seal(const Mac &src, const Mac &dst, Bytes &cmdu);
    bool open(const Mac &src, const Mac &dst, Bytes &cmdu);

private:
    struct Peer {
        Key tk{};
        uint64_t tx = 0, rx = 0, integrity_rx = 0;
    };

    std::map<Mac, Peer> peers;
    Key group_key{};
    uint8_t group_id      = 0;
    uint64_t integrity_tx = 0;
};

} // namespace mesh_dpp
