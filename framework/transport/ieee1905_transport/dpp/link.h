// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

#include "protection.h"
#include <functional>
#include <memory>
#include <string>

namespace mesh_dpp {
std::string bootstrap_uri(const std::string &path, bool create = true);
bool update_peer(const std::string &path, const std::string &role, const std::string &local,
                 const std::string &action, const std::string &peer, const std::string &uri,
                 const std::string &previous);
class Link {
public:
    using Send = std::function<void(const Mac &, const Bytes &)>;
    Link(const Mac &local, bool controller, const std::string &path,
         const std::string &state_path = "/var/run/prplmesh-dpp.state");
    ~Link();
    bool ready() const;
    void tick(const Send &send);
    bool receive(const Mac &src, const Mac &dst, Bytes &cmdu, const Send &send);
    bool transmit(const Mac &src, const Mac &dst, Bytes &cmdu);
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
