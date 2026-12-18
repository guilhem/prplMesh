// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

#include "protection.h"
#include <functional>
#include <memory>
#include <string>

namespace mesh_dpp {
std::string bootstrap_uri(const std::string &path, bool create = true);
bool update_peer(const std::string &path, const std::string &role, const std::string &action,
                 const std::string &uri, const std::string &previous, const std::string &policy);
class Link {
public:
    using Send = std::function<void(const Mac &, const Bytes &)>;
    Link(const Mac &local, bool controller, const std::string &path,
         const std::string &state_path = "/var/run/prplmesh-dpp.state");
    ~Link();
    bool ready() const;
    bool active(const Mac &remote) const;
    std::array<uint8_t, 24> agent_identity(const Mac &remote) const;
    void tick(const Send &send);
    bool receive(const Mac &src, const Mac &dst, Bytes &cmdu, const Send &send);
    bool transmit(const Mac &src, const Mac &dst, Bytes &cmdu);
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
