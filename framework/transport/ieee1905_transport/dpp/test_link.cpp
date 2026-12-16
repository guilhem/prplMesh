// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "link.h"
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

using namespace mesh_dpp;
namespace {
void check(bool ok, int line)
{
    if (!ok) {
        fprintf(stderr, "DPP link check failed at %d\n", line);
        std::abort();
    }
}
#define CHECK(expr) check((expr), __LINE__)
constexpr Mac ap{2, 0, 0, 0, 0, 1}, gateway{2, 0, 0, 0, 0, 2}, stranger{2, 0, 0, 0, 0, 3};
const Bytes query{0, 0, 0, 2, 0, 1, 0, 0x80, 0, 0, 0};

struct Directory {
    std::string dir, path, uri;
    Directory()
    {
        const char *root = getenv("TMPDIR");
        dir = std::string(root ? root : ".") + "/link-XXXXXX";
        CHECK(mkdtemp(dir.data()));
        path = dir + "/prplmesh/dpp";
        uri = bootstrap_uri(path);
        CHECK(uri.find("DPP:") == 0 && uri == bootstrap_uri(path));
    }
    void pin(const char *mac, const std::string &key)
    {
        std::ofstream(path + "/peers") << mac << " " << key << "\n";
        CHECK(chmod((path + "/peers").c_str(), 0600) == 0);
    }
    ~Directory()
    {
        unlink((path + "/peers").c_str());
        unlink((path + "/key").c_str());
        CHECK(rmdir(path.c_str()) == 0);
        CHECK(rmdir((dir + "/prplmesh").c_str()) == 0);
        CHECK(rmdir(dir.c_str()) == 0);
    }
};

struct Packet {
    Mac src, dst;
    Bytes data;
};

bool enroll(Link &agent, Link &controller, int corrupt)
{
    std::deque<Packet> wire;
    auto from_agent = [&](const Mac &dst, const Bytes &m) { wire.push_back({ap, dst, m}); };
    auto from_controller = [&](const Mac &dst, const Bytes &m) { wire.push_back({gateway, dst, m}); };
    agent.tick(from_agent);
    int index = 0;
    while (!wire.empty()) {
        auto pkt = wire.front();
        wire.pop_front();
        CHECK(++index <= 14);
        if (corrupt == index) {
            pkt.data[pkt.data.size() - 4] ^= 1;
        }
        if (pkt.src == ap) {
            CHECK(!controller.receive(pkt.src, pkt.dst, pkt.data, from_controller));
        } else {
            CHECK(!agent.receive(pkt.src, pkt.dst, pkt.data, from_agent));
        }
    }
    auto msg = query;
    return controller.transmit(gateway, ap, msg);
}
} // namespace

int main()
{
    Directory a, c, wrong;
    CHECK(!Link(ap, false, a.path).ready());
    c.pin("02:00:00:00:00:01", a.uri);
    a.pin("02:00:00:00:00:02", wrong.uri);
    {
        Link agent(ap, false, a.path), master(gateway, true, c.path);
        CHECK(agent.ready() && master.ready() && !enroll(agent, master, 0));
    }
    a.pin("02:00:00:00:00:02", c.uri);
    for (int i : {1, 2, 3, 4, 5, 6, 7, 8, 11, 12, 13, 14}) {
        Link agent(ap, false, a.path), master(gateway, true, c.path);
        CHECK(!enroll(agent, master, i));
    }
    Link agent(ap, false, a.path), master(gateway, true, c.path);
    auto msg = query;
    CHECK(!master.transmit(gateway, ap, msg));
    CHECK(enroll(agent, master, 0));
    auto drop = [](const Mac &, const Bytes &) { CHECK(false); };
    CHECK(!agent.receive(gateway, ap, msg, drop));
    CHECK(master.transmit(gateway, ap, msg) && msg[8] == 0xac);
    auto replay = msg;
    CHECK(!agent.receive(stranger, ap, msg, drop));
    msg[35] ^= 1;
    CHECK(!agent.receive(gateway, ap, msg, drop));
    msg = replay;
    CHECK(agent.receive(gateway, ap, msg, drop) && msg == query);
    CHECK(!agent.receive(gateway, ap, replay, drop));
    for (uint8_t type : {4, 9, 10}) {
        msg = query;
        msg[3] = type;
        CHECK(!agent.transmit(ap, gateway, msg));
    }
    msg = query;
    msg.insert(msg.begin()+8, {0x0b, 0, 3, 0, 0, 1});
    CHECK(!agent.transmit(ap, gateway, msg));
    const Mac group{1, 0x80, 0xc2, 0, 0, 0x13};
    const Bytes discovery{0, 0, 0, 7, 0, 1, 0, 0xc0, 1, 0, 6, 2, 0, 0, 0, 0, 1, 0, 0, 0};
    msg = discovery;
    CHECK(agent.transmit(ap, group, msg));
    CHECK(master.receive(ap, group, msg, drop) && msg == discovery);
    msg = discovery;
    CHECK(agent.transmit(ap, group, msg));
    auto previous_group = msg;
    // The restarted agent has lost its counters. Accept its first group
    // message, reject even a previously unseen frame with the old GTK.
    sleep(1);
    Link restarted(ap, false, a.path);
    CHECK(enroll(restarted, master, 0));
    msg = discovery;
    CHECK(restarted.transmit(ap, group, msg));
    CHECK(master.receive(ap, group, msg, drop) && msg == discovery);
    CHECK(!master.receive(ap, group, previous_group, drop));
    msg = {0, 0, 0x80, 3, 0, 1, 0, 0x80, 0x8a, 0, 2, 0, 0, 0x8b, 0, 0, 0, 0, 0};
    CHECK(!master.transmit(gateway, ap, msg));
    CHECK(chmod((a.path + "/key").c_str(), 0644) == 0);
    CHECK(!Link(ap, false, a.path).ready() && bootstrap_uri(a.path).empty());
}
