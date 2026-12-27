// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "link.h"
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fcntl.h>
#include <fstream>
#include <sys/file.h>
#include <time.h>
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
const std::array<uint8_t, 24> no_identity{};
const Bytes query{0, 0, 0, 2, 0, 1, 0, 0x80, 0, 0, 0};

struct Directory {
    std::string dir, path, uri;
    Directory()
    {
        const char *root = getenv("TMPDIR");
        dir = std::string(root ? root : ".") + "/link-XXXXXX";
        CHECK(mkdtemp(dir.data()));
        path = dir + "/prplmesh/dpp";
        CHECK(bootstrap_uri(path, false).empty() && access(path.c_str(), F_OK) == -1);
        uri = bootstrap_uri(path);
        CHECK(uri.find("DPP:") == 0 && uri == bootstrap_uri(path, false));
    }
    void pin(const char *policy, const std::string &key)
    {
        std::ofstream(path + "/peers") << policy << " " << key << "\n";
        CHECK(chmod((path + "/peers").c_str(), 0600) == 0);
    }
    std::string record() const
    {
        std::string row;
        CHECK(std::getline(std::ifstream(path + "/peers"), row).good());
        return row;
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

void inventory()
{
    Directory local, first, second, third;
    auto file = local.path + "/peers";
    auto change = [&](const char *action, const std::string &uri,
                      const std::string &previous = "-", const char *role = "agent",
                      const char *policy = "fixed") {
        return update_peer(local.path, role, action, uri, previous, policy);
    };
    CHECK(!change("add", local.uri));
    CHECK(!change("add", first.uri + "\n#"));
    CHECK(!change("add", "DPP:K:invalid;;"));
    CHECK(!change("add", "DPP:K:!;" + first.uri.substr(4)));
    CHECK(!change("add", first.uri.substr(0, first.uri.size() - 1) + "K:a;;"));
    CHECK(!change("add", first.uri.substr(0, first.uri.size() - 2) + "!;;"));
    CHECK(!change("add", first.uri, "-", "invalid"));
    CHECK(!change("add", first.uri, "-", "agent", "unknown"));
    CHECK(!change("remove", first.uri));
    CHECK(access(file.c_str(), F_OK) == -1);
    CHECK(change("add", first.uri));
    struct stat saved{}, current{};
    CHECK(!stat(file.c_str(), &saved) && (saved.st_mode & 0777) == 0600);
    CHECK(!change("add", second.uri)); // agent has one controller
    CHECK(!change("policy", second.uri));
    CHECK(!change("add", first.uri, "-", "controller"));
    CHECK(!change("remove", second.uri));
    CHECK(!change("replace", third.uri, second.uri));
    CHECK(!stat(file.c_str(), &current) && current.st_ino == saved.st_ino);

    int lock = open(local.path.c_str(), O_DIRECTORY | O_RDONLY);
    CHECK(lock >= 0 && !flock(lock, LOCK_EX));
    CHECK(!change("replace", second.uri, first.uri));
    CHECK(!close(lock));
    CHECK(change("replace", second.uri, first.uri));
    CHECK(!stat(file.c_str(), &current) && current.st_ino != saved.st_ino);
    CHECK(!change("replace", third.uri, first.uri));
    CHECK(change("add", first.uri, "-", "controller"));
    CHECK(change("add", third.uri, "-", "controller"));
    CHECK(!Link(ap, false, local.path, "").ready());
    CHECK(Link(ap, true, local.path, "").ready());
    CHECK(change("remove", first.uri));
    CHECK(change("remove", third.uri));
    CHECK(Link(ap, false, local.path, "").ready());
    CHECK(change("remove", second.uri));
    CHECK(!Link(ap, false, local.path, "").ready());

    local.pin("02:00:00:00:00:02", first.uri);
    CHECK(Link(ap, false, local.path, "").ready());
    CHECK(!Link(gateway, false, local.path, "").ready());
    CHECK(change("replace", third.uri, first.uri));
    CHECK(local.record() == "02:00:00:00:00:02 " + third.uri);
    CHECK(change("policy", third.uri, "-", "agent", "dynamic"));
    CHECK(local.record() == "dynamic " + third.uri);
    CHECK(change("policy", third.uri));
    CHECK(local.record() == "fixed " + third.uri);
    local.pin("02:00:00:00:00:02", first.uri);
    std::ofstream(file, std::ios::app) << "02:00:00:00:00:02 " << second.uri << "\n";
    CHECK(!Link(ap, true, local.path, "").ready());
    local.pin("01:80:c2:00:00:13", first.uri);
    CHECK(!Link(ap, false, local.path, "").ready());

    std::ofstream(file) << "# local comment\nbroken\n";
    CHECK(!change("add", first.uri));
    std::ofstream(file) << "# local comment\n";
    CHECK(!chmod(file.c_str(), 0666) && !change("add", first.uri));
    CHECK(!chmod(file.c_str(), 0600) && change("add", first.uri));
    std::string comment;
    CHECK(std::getline(std::ifstream(file), comment) && comment == "# local comment");
    CHECK(!unlink(file.c_str()) && !symlink("key", file.c_str()));
    CHECK(!change("add", first.uri));
}

void verify_state(const std::string &path, const std::string &state, const std::string &uri,
                  const std::string &address = "02:00:00:00:00:01")
{
    struct stat pins{}, info{};
    CHECK(!stat((path + "/peers").c_str(), &pins));
    CHECK(!stat(state.c_str(), &info) && (info.st_mode & 0777) == 0600);
    std::ifstream input(state);
    long pid;
    unsigned long long inode;
    std::string local, peer, key, extra;
    time_t seen;
    timespec now{};
    CHECK(!clock_gettime(CLOCK_BOOTTIME, &now));
    CHECK((input >> pid >> local >> inode >> peer >> seen >> key) && key == uri && !(input >> extra));
    CHECK(pid == getpid() && inode == pins.st_ino && seen > 0 && seen <= now.tv_sec);
    CHECK(local == "02:00:00:00:00:02" && peer == address);
}

struct Packet {
    Mac src, dst;
    Bytes data;
};

bool enroll(Link &agent, Link &controller, int corrupt, Mac agent_mac = ap,
            Mac controller_mac = gateway, int switch_source = 0,
            const std::function<void()> &before_m4 = {})
{
    std::deque<Packet> wire;
    auto from_agent = [&](const Mac &dst, const Bytes &m) { wire.push_back({agent_mac, dst, m}); };
    auto from_controller = [&](const Mac &dst, const Bytes &m) {
        wire.push_back({controller_mac, dst, m});
    };
    agent.tick(from_agent);
    int index = 0;
    while (!wire.empty()) {
        auto pkt = wire.front();
        wire.pop_front();
        CHECK(++index <= 14);
        if (corrupt == index) {
            pkt.data[pkt.data.size() - 4] ^= 1;
        }
        if (index == switch_source) {
            pkt.src = stranger;
        }
        if (index == 14 && before_m4) {
            before_m4();
        }
        if (pkt.dst == controller_mac || (pkt.dst[0] & 1)) {
            CHECK(!controller.receive(pkt.src, pkt.dst, pkt.data, from_controller));
        } else {
            CHECK(!agent.receive(pkt.src, pkt.dst, pkt.data, from_agent));
        }
    }
    auto msg = query;
    return controller.transmit(controller_mac, agent_mac, msg);
}

void first_use()
{
    Directory a, c, other;
    const auto state = c.dir + "/state";
    a.pin("fixed", c.uri);
    c.pin("fixed", a.uri);
    {
        Link agent(ap, false, a.path, ""), master(gateway, true, c.path, state);
        CHECK(!enroll(agent, master, 13));
        CHECK(!master.active(ap) && !agent.active(gateway));
        CHECK(a.record() == "fixed " + c.uri && c.record() == "fixed " + a.uri);
        CHECK(access(state.c_str(), F_OK) == -1);
    }
    {
        Link agent(ap, false, a.path, ""), master(gateway, true, c.path, state);
        CHECK(enroll(agent, master, 0));
        CHECK(master.agent_identity(ap) != no_identity);
        CHECK(agent.agent_identity(gateway) == no_identity);
        CHECK(a.record() == "02:00:00:00:00:02 " + c.uri);
        CHECK(c.record() == "02:00:00:00:00:01 " + a.uri);
        verify_state(c.path, state, a.uri);
    }
    {
        Link moved(stranger, false, a.path, ""), master(gateway, true, c.path, "");
        CHECK(!enroll(moved, master, 0, stranger));
        Link agent(ap, false, a.path, ""), changed(stranger, true, c.path, "");
        CHECK(!enroll(agent, changed, 0, ap, stranger));
    }
    // A concurrent key replacement wins over an in-flight first pairing.
    c.pin("fixed", a.uri);
    Link agent(ap, false, a.path, ""), master(gateway, true, c.path, state);
    CHECK(update_peer(c.path, "controller", "replace", other.uri, a.uri, "fixed"));
    CHECK(!enroll(agent, master, 0));
    CHECK(!master.active(ap) && c.record() == "fixed " + other.uri);
    CHECK(access(state.c_str(), F_OK) == -1);
}

void dynamic_addresses()
{
    Directory a, c, other;
    const auto state = c.dir + "/state";
    a.pin("dynamic", c.uri);
    c.pin("dynamic", a.uri);
    for (int step : {1, 2, 3, 4, 11, 12, 13, 14}) {
        Link agent(ap, false, a.path, ""), master(gateway, true, c.path, state);
        CHECK(!enroll(agent, master, 0, ap, gateway, step));
        CHECK(!master.active(ap) && !master.active(stranger));
        CHECK(access(state.c_str(), F_OK) == -1);
    }
    // A different authorized key cannot use a reserved or active address.
    other.pin("dynamic", c.uri);
    CHECK(update_peer(c.path, "controller", "add", other.uri, "-", "dynamic"));
    {
        Link agent(ap, false, a.path, ""), master(gateway, true, c.path, "");
        CHECK(!enroll(agent, master, 4));
        Link conflict(ap, false, other.path, "");
        CHECK(!enroll(conflict, master, 0));
    }
    {
        Link agent(ap, false, a.path, ""), master(gateway, true, c.path, state);
        CHECK(enroll(agent, master, 0));
        const auto tag = master.agent_identity(ap);
        CHECK(tag != no_identity && master.agent_identity(stranger) == no_identity);
        Link conflict(ap, false, other.path, "");
        // The original link still transmits, but no second agent enrolled.
        CHECK(enroll(conflict, master, 0) && !conflict.active(gateway));
        CHECK(master.agent_identity(ap) == tag);
        sleep(1);
        Link moved(stranger, false, a.path, "");
        bool pending = false;
        auto before_m4 = [&] {
            pending = true;
            CHECK(master.active(ap) && !master.active(stranger));
            CHECK(master.agent_identity(stranger) == no_identity);
            verify_state(c.path, state, a.uri);
            auto msg = query;
            CHECK(agent.transmit(ap, gateway, msg));
            CHECK(master.receive(ap, gateway, msg, {}));
        };
        CHECK(enroll(moved, master, 0, stranger, gateway, 0, before_m4));
        CHECK(pending && !master.active(ap) && master.active(stranger));
        CHECK(master.agent_identity(ap) == no_identity && master.agent_identity(stranger) == tag);
        verify_state(c.path, state, a.uri, "02:00:00:00:00:03");
        auto msg = query;
        CHECK(!master.transmit(gateway, ap, msg));
        CHECK(agent.transmit(ap, gateway, msg) && !master.receive(ap, gateway, msg, {}));
        msg = query;
        CHECK(moved.transmit(stranger, gateway, msg) && master.receive(stranger, gateway, msg, {}));
    }
    Link agent(ap, false, a.path, ""), changed(stranger, true, c.path, "");
    CHECK(enroll(agent, changed, 0, ap, stranger));
    CHECK(agent.active(stranger) && !agent.active(gateway));
    CHECK(a.record() == "dynamic " + c.uri && c.record() == "dynamic " + a.uri);
}

// One controller and two agents. An agent restart rotates the group key, which
// must bring the other agent back at once and without another rotation.
void two_agents()
{
    const Mac group{1, 0x80, 0xc2, 0, 0, 0x13};
    Directory a, b, c;
    a.pin("fixed", c.uri);
    b.pin("fixed", c.uri);
    c.pin("fixed", a.uri);
    CHECK(update_peer(c.path, "controller", "add", b.uri, "-", "fixed"));
    Link first(ap, false, a.path, ""), second(stranger, false, b.path, "");
    Link master(gateway, true, c.path, "");
    std::deque<Packet> wire;
    auto from = [&wire](const Mac &src) {
        return [&wire, src](const Mac &dst, const Bytes &m) { wire.push_back({src, dst, m}); };
    };
    // Deliver everything in flight and return the last Renew.
    auto run = [&](Link &one, bool deliver_renew = true) {
        Packet seen{};
        for (int count = 0; !wire.empty(); wire.pop_front()) {
            CHECK(++count <= 40);
            auto pkt = wire.front();
            if (pkt.data[2] == 0 && pkt.data[3] == 0x0a) {
                CHECK(pkt.src == gateway && pkt.dst == stranger && pkt.data[8] == 0xac);
                seen = pkt;
                if (!deliver_renew) {
                    continue;
                }
            }
            if (pkt.dst == gateway || pkt.dst == group) {
                CHECK(!master.receive(pkt.src, pkt.dst, pkt.data, from(gateway)));
            } else {
                auto &agent = pkt.dst == ap ? one : second;
                CHECK(!agent.receive(pkt.src, pkt.dst, pkt.data, from(pkt.dst)));
            }
        }
        return seen;
    };
    auto works = [&](Link &agent, const Mac &mac) {
        auto msg = query;
        CHECK(master.transmit(gateway, mac, msg) && agent.receive(gateway, mac, msg, {}));
        Bytes discovery{0, 0, 0, 0, 0, 9, 0, 0x80, 1, 0, 6};
        discovery.insert(discovery.end(), mac.begin(), mac.end());
        discovery.insert(discovery.end(), {0, 0, 0});
        CHECK(agent.transmit(mac, group, discovery) &&
              master.receive(mac, group, discovery, {}));
    };
    first.tick(from(ap));
    CHECK(run(first).data.empty());
    second.tick(from(stranger));
    CHECK(run(first).data.empty());
    works(first, ap);
    works(second, stranger);

    sleep(1);
    Link restarted(ap, false, a.path, "");
    restarted.tick(from(ap));
    auto request = run(restarted, false);
    CHECK(!request.data.empty() && master.active(ap) && !master.active(stranger));
    // A changed, redirected or group copy must not restart onboarding.
    auto bad = request.data;
    bad[40] ^= 1;
    CHECK(!second.receive(gateway, stranger, bad, from(stranger)));
    bad = request.data;
    CHECK(!second.receive(gateway, group, bad, from(stranger)));
    bad = request.data;
    CHECK(!second.receive(ap, stranger, bad, from(stranger)));
    second.tick(from(stranger));
    CHECK(wire.empty());

    auto good = request.data;
    CHECK(!second.receive(gateway, stranger, good, from(stranger)) && wire.empty());
    second.tick(from(stranger));
    CHECK(!wire.empty() && run(restarted).data.empty()); // no second rotation
    works(restarted, ap);
    works(second, stranger);
    sleep(1);
    CHECK(!second.receive(gateway, stranger, request.data, from(stranger)));
    second.tick(from(stranger));
    CHECK(wire.empty());
}
} // namespace

int main()
{
    inventory();
    first_use();
    dynamic_addresses();
    two_agents();
    Directory a, c, wrong;
    const auto state = c.dir + "/state";
    CHECK(!Link(ap, false, a.path, "").ready());
    c.pin("02:00:00:00:00:01", a.uri);
    a.pin("02:00:00:00:00:02", wrong.uri);
    {
        Link agent(ap, false, a.path, ""), master(gateway, true, c.path, state);
        CHECK(agent.ready() && master.ready() && !enroll(agent, master, 0));
        CHECK(access(state.c_str(), F_OK) == -1);
    }
    a.pin("02:00:00:00:00:02", c.uri);
    for (int i : {1, 2, 3, 4, 5, 6, 7, 8, 11, 12, 13, 14}) {
        Link agent(ap, false, a.path, ""), master(gateway, true, c.path, "");
        CHECK(!enroll(agent, master, i));
    }
    Link agent(ap, false, a.path, ""), master(gateway, true, c.path, state);
    auto msg = query;
    CHECK(!master.transmit(gateway, ap, msg));
    CHECK(enroll(agent, master, 0));
    verify_state(c.path, state, a.uri);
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
    Link restarted(ap, false, a.path, "");
    CHECK(enroll(restarted, master, 0));
    msg = discovery;
    CHECK(restarted.transmit(ap, group, msg));
    CHECK(master.receive(ap, group, msg, drop) && msg == discovery);
    CHECK(!master.receive(ap, group, previous_group, drop));
    msg = {0, 0, 0x80, 3, 0, 1, 0, 0x80, 0x8a, 0, 2, 0, 0, 0x8b, 0, 0, 0, 0, 0};
    CHECK(!master.transmit(gateway, ap, msg));
    CHECK(chmod((a.path + "/key").c_str(), 0644) == 0);
    CHECK(!Link(ap, false, a.path, "").ready() && bootstrap_uri(a.path, false).empty());
}
