// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "link.h"
#include "connector.h"
#include "eapol.h"
#include <algorithm>
#include <chrono>
#include <fcntl.h>
#include <cstdio>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <sstream>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace mesh_dpp {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using Context = std::unique_ptr<connector, decltype(&connector_free)>;
constexpr Mac group{0x01, 0x80, 0xc2, 0, 0, 0x13};
constexpr uint16_t search = 7, response = 8, renew = 0x000a, direct = 0x802a, eapol = 0x8030;
constexpr uint8_t chirp = 0xd3, dpp_frame = 0xd1, eapol_frame = 0xce;

struct File {
    int fd;
    ~File()
    {
        if (fd >= 0) {
            close(fd);
        }
    }
};

bool trusted_directory(const std::string &path, bool create)
{
    struct stat st{};
    return (!create || mkdir(path.c_str(), 0700) == 0 || errno == EEXIST) &&
           !lstat(path.c_str(), &st) && S_ISDIR(st.st_mode) && st.st_uid == geteuid() &&
           !(st.st_mode & 0022);
}

struct Identity {
    char hex[513]{};
    ~Identity() { OPENSSL_cleanse(hex, sizeof(hex)); }

    bool load(const std::string &path, bool create)
    {
        struct stat st{};
        auto slash = path.find_last_of('/');
        if ((slash != std::string::npos && slash > 0 &&
             !trusted_directory(path.substr(0, slash), create)) ||
            !trusted_directory(path, create)) {
            return false;
        }
        auto file = path + "/key";
        int fd = open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0 && errno == ENOENT && create) {
            std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
                EVP_EC_gen("prime256v1"), EVP_PKEY_free);
            unsigned char *der = nullptr;
            int len = key ? i2d_PrivateKey(key.get(), &der) : -1;
            if (len <= 0 || len > 256) {
                OPENSSL_clear_free(der, len > 0 ? len : 0);
                return false;
            }
            fd = open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            bool ok = fd >= 0 && write(fd, der, len) == len && !fsync(fd);
            OPENSSL_clear_free(der, len);
            if (fd < 0 || close(fd) || !ok) {
                return false;
            }
            return load(path, false);
        }
        if (fd < 0) {
            return false;
        }
        unsigned char der[256]{};
        bool valid = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
                     st.st_nlink == 1 && !(st.st_mode & 0077) && st.st_size > 0 && st.st_size <= 256 &&
                     read(fd, der, sizeof(der)) == st.st_size;
        close(fd);
        if (valid) {
            for (off_t i = 0; i < st.st_size; ++i) {
                snprintf(hex + 2 * i, 3, "%02x", der[i]);
            }
        }
        OPENSSL_cleanse(der, sizeof(der));
        return valid;
    }
};

bool parse_mac(const std::string &s, Mac &mac)
{
    if (s.size() != 17) {
        return false;
    }
    for (size_t i = 0; i < 6; ++i) {
        unsigned int octet;
        if ((i && s[3*i-1] != ':') || !isxdigit(static_cast<unsigned char>(s[3*i])) ||
            !isxdigit(static_cast<unsigned char>(s[3*i+1])) ||
            sscanf(s.c_str() + 3*i, "%2x", &octet) != 1) {
            return false;
        }
        mac[i] = octet;
    }
    return mac != Mac{} && !(mac[0] & 1);
}

std::string mac_string(const Mac &mac)
{
    char text[18];
    snprintf(text, sizeof(text), "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return text;
}

// The QR parser accepts trailing data. Keep each pin to one complete URI
// and let hostap check the key, curve and whether it is our own identity.
bool valid_uri(const std::string &uri)
{
    if (uri.size() > 1024 || uri.compare(0, 4, "DPP:") || uri.find(";;") != uri.size() - 2 ||
        !std::all_of(uri.begin(), uri.end(), [](unsigned char c) { return c > 32 && c < 127; })) {
        return false;
    }
    bool key = false;
    for (size_t pos = 4; pos < uri.size() - 1;) {
        auto end = uri.find(';', pos);
        if (end - pos < 3 || uri[pos + 1] != ':') {
            return false;
        }
        if (uri[pos] == 'K') {
            // hostap ignores repeated key fields and non-base64 characters.
            static constexpr char alphabet[] =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            auto pad = uri.find_first_not_of(alphabet, pos + 2);
            if (key || pad + 2 < end || uri.find_first_not_of('=', pad) != end) {
                return false;
            }
            key = true;
        }
        pos = end + 1;
    }
    return key;
}

struct Pin {
    Mac fixed{};
    bool dynamic;
    Bytes hash;
    size_t start, size;
};

struct Inventory {
    std::map<std::string, Pin> pins;
    std::string text;
    ino_t inode = 0;

    bool read_file(const std::string &path, bool allow_missing)
    {
        File file{open((path + "/peers").c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
        if (file.fd < 0) {
            return allow_missing && errno == ENOENT;
        }
        struct stat st{};
        if (fstat(file.fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
            (st.st_mode & 0022) || st.st_nlink != 1 || st.st_size < 0 || st.st_size > 65536) {
            return false;
        }
        inode = st.st_ino;
        text.resize(st.st_size + 1);
        if (read(file.fd, text.data(), text.size()) != st.st_size) {
            return false;
        }
        text.resize(st.st_size);
        return true;
    }

    bool parse(const Identity &id, bool controller)
    {
        if (text.size() > 65536 || text.find('\0') != std::string::npos) {
            return false;
        }
        std::istringstream input(text);
        std::string line;
        size_t offset = 0;
        while (std::getline(input, line)) {
            size_t start = offset;
            offset += line.size() + 1;
            std::istringstream row(line);
            std::string address, uri, extra;
            Mac al{};
            if (!(row >> address) || address[0] == '#') {
                continue;
            }
            // A fixed pin starts unbound. Its first authenticated MAC replaces
            // "fixed", producing the same record as existing installations.
            if (!(row >> uri) || row >> extra || !valid_uri(uri) ||
                (address != "dynamic" && address != "fixed" && !parse_mac(address, al))) {
                return false;
            }
            Context ctx(connector_new(id.hex, uri.c_str(), controller), connector_free);
            if (!ctx) {
                return false;
            }
            const auto *digest = connector_chirp(ctx.get());
            Bytes hash{0x40, 32};
            hash.insert(hash.end(), digest, digest + 32);
            for (const auto &entry : pins) {
                if (entry.second.hash == hash || (al != Mac{} && entry.second.fixed == al)) {
                    return false;
                }
            }
            pins.emplace(uri, Pin{al, address == "dynamic", std::move(hash), start, offset - start});
        }
        return input.eof();
    }
};

// Readers keep seeing the previous complete file until the rename. The
// persistent inventory also needs the file and directory synced to flash.
bool replace_file(const std::string &path, const std::string &text, int directory = -1)
{
    std::string tmp = path + ".XXXXXX";
    int fd = mkstemp(tmp.data());
    if (fd < 0) {
        return false;
    }
    bool ok = write(fd, text.data(), text.size()) == ssize_t(text.size()) &&
              (directory < 0 || !fsync(fd));
    if (close(fd) || !ok || rename(tmp.c_str(), path.c_str())) {
        unlink(tmp.c_str());
        return false;
    }
    return directory < 0 || !fsync(directory);
}

uint16_t word(const Bytes &m, size_t i) { return uint16_t(m[i]) << 8 | m[i+1]; }

Bytes header(uint16_t type, uint16_t mid)
{
    return {0, 0, uint8_t(type >> 8), uint8_t(type), uint8_t(mid >> 8), uint8_t(mid),
            0, uint8_t(type == search ? 0xc0 : 0x80)};
}

void append(Bytes &m, uint8_t type, const Bytes &data)
{
    m.insert(m.end(), {type, uint8_t(data.size() >> 8), uint8_t(data.size())});
    m.insert(m.end(), data.begin(), data.end());
}

bool fields(const Bytes &m, uint8_t wanted, Bytes &value)
{
    if (m.size() < 11 || m[0] || m[1] || m[6] || (m[7] & 0xbf) != 0x80 ||
        m[m.size()-1] || m[m.size()-2] || m[m.size()-3]) {
        return false;
    }
    const size_t end = m.size() - 3;
    bool found = false;
    for (size_t off = 8; off < end;) {
        if (end - off < 3 || !m[off] || m[off] == 0x0b || m[off] == 0x11) {
            return false; // no vendor extensions or WSC
        }
        size_t next = off + 3 + word(m, off + 1);
        if (next > end) {
            return false;
        }
        if (m[off] == wanted) {
            if (found || next == off + 3) {
                return false;
            }
            found = true;
            value.assign(m.begin() + off + 3, m.begin() + next);
        }
        off = next;
    }
    return true;
}

bool permitted(const Bytes &m)
{
    Bytes ch;
    if (!fields(m, chirp, ch) || !ch.empty()) {
        return false;
    }
    switch (word(m, 2)) {
    case 0: case 1: case 2: case 3: case 5: case 6: case search: case response:
    case 0x000d: case 0x000e: case 0x8000: case 0x8001: case 0x8002: case 0x8008:
    case 0x800f: case 0x8010: case 0x8027: case 0x8028: case 0x8043:
    case 0x8009: case 0x800a: case 0x800b: case 0x800c: case 0x800d: case 0x800e:
    case 0x8011: case 0x8012: case 0x8014: case 0x8015: case 0x8017:
    case 0x8022: case 0x8024: case 0x8025: case 0x802c: case 0x802d: case 0x802e:
    case 0x8035:
        return true;
    case 0x8003: // Only metric reporting, with no second policy TLV.
        return m.size() >= 14 && m[8] == 0x8a && m.size() == size_t(14) + word(m, 9);
    default:
        return false;
    }
}
} // namespace

std::string bootstrap_uri(const std::string &path, bool create)
{
    Identity id;
    if (!id.load(path, create)) {
        return {};
    }
    Context ctx(connector_new(id.hex, nullptr, 0), connector_free);
    return ctx ? connector_uri(ctx.get()) : "";
}

bool update_peer(const std::string &path, const std::string &role, const std::string &action,
                 const std::string &uri, const std::string &previous, const std::string &policy)
{
    if ((role != "agent" && role != "controller") || !valid_uri(uri) ||
        (policy != "fixed" && policy != "dynamic") ||
        (action != "add" && action != "remove" && action != "replace" && action != "policy") ||
        (action == "replace" ? !valid_uri(previous) || previous == uri : previous != "-")) {
        return false;
    }

    // Lock the directory rather than the file that the rename replaces.
    File dir{open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
    Identity id;
    Inventory saved;
    // The controller view computes the remote chirp for every row, even
    // while removing excess pins after switching from controller to agent.
    if (dir.fd < 0 || flock(dir.fd, LOCK_EX | LOCK_NB) || !id.load(path, false) ||
        !saved.read_file(path, action == "add") || !saved.parse(id, true)) {
        return false;
    }
    auto row = saved.pins.find(action == "replace" ? previous : uri);
    auto line = policy + " " + uri + "\n";
    if (action == "add") {
        if (row != saved.pins.end()) {
            return false;
        }
        if (!saved.text.empty() && saved.text.back() != '\n') {
            saved.text += '\n';
        }
        saved.text += line;
    } else {
        if (row == saved.pins.end()) {
            return false;
        }
        if (policy == "fixed" && row->second.fixed != Mac{}) {
            line = mac_string(row->second.fixed) + " " + uri + "\n";
        }
        saved.text.replace(row->second.start, row->second.size, action == "remove" ? "" : line);
    }
    saved.pins.clear();
    if (!saved.parse(id, true) ||
        (role == "agent" && saved.pins.size() > 1 && action != "remove")) {
        return false;
    }
    return replace_file(path + "/peers", saved.text, dir.fd);
}

struct Link::Impl {
    struct Peer {
        std::string uri;
        // A chirp selects a key, but only the completed handshake binds an
        // address. Keep the existing session usable during reauthentication.
        Mac fixed{}, pending{}, active{};
        bool dynamic = false;
        Context ctx{nullptr, connector_free};
        std::unique_ptr<Eapol> exchange;
        Bytes hash;
        Clock::time_point retry{}, last{};
        time_t authenticated = 0;
        bool rotate = false;
        uint16_t mid = 0;
    };

    Mac local;
    bool controller;
    Identity id;
    Protection protection;
    Key gtk{};
    std::vector<Peer> peers;
    uint16_t mid = 0;
    bool valid = false;

    std::string directory, state;
    ino_t inode = 0;
    Clock::time_point next_report{};
    bool changed = false;

    Impl(const Mac &mac, bool master, const std::string &path, const std::string &state_path)
        : local(mac), controller(master), directory(path), state(state_path)
    {
        if (!state.empty()) {
            unlink(state.c_str());
        }
        if (local == Mac{} || local[0] & 1 || !id.load(path, false) ||
            !Protection::supported() || RAND_bytes(reinterpret_cast<unsigned char *>(&mid), sizeof(mid)) != 1 ||
            (master && RAND_bytes(gtk.data(), gtk.size()) != 1)) {
            return;
        }
        Inventory inventory;
        if (!inventory.read_file(path, false) || !inventory.parse(id, master) ||
            inventory.pins.empty() || (!master && inventory.pins.size() != 1)) {
            return;
        }
        for (auto &[uri, pin] : inventory.pins) {
            if (pin.fixed == local) {
                return;
            }
            auto &peer   = peers.emplace_back();
            peer.uri     = uri;
            peer.hash    = std::move(pin.hash);
            peer.fixed   = pin.fixed;
            peer.dynamic = pin.dynamic;
        }
        inode = inventory.inode;
        valid = true;
    }
    ~Impl()
    {
        OPENSSL_cleanse(gtk.data(), gtk.size());
        if (!state.empty()) {
            unlink(state.c_str());
        }
    }

    Peer *active_peer(const Mac &remote)
    {
        for (auto &p : peers) {
            if (p.active != Mac{} && p.active == remote) {
                return &p;
            }
        }
        return nullptr;
    }

    // /proc/uptime uses CLOCK_BOOTTIME too. The UI checks PID, local AL
    // and inventory inode before using any of the reported timestamps.
    void report()
    {
        if (!changed || state.empty()) {
            return;
        }
        std::string data = std::to_string(getpid()) + " " + mac_string(local) + " " +
                           std::to_string(inode) + "\n";
        for (const auto &peer : peers) {
            if (peer.active != Mac{} && peer.authenticated) {
                data += mac_string(peer.active) + " " + std::to_string(peer.authenticated) + " " +
                        peer.uri + "\n";
            }
        }
        if (!replace_file(state, data)) {
            unlink(state.c_str());
        }
        next_report = Clock::now() + 5s;
        changed = false;
    }

    void contact(Peer &peer)
    {
        peer.last = Clock::now();
        timespec now{};
        if (!state.empty() && !clock_gettime(CLOCK_BOOTTIME, &now) &&
            now.tv_sec != peer.authenticated) {
            peer.authenticated = now.tv_sec;
            changed = true;
        }
    }

    void announce(Peer &p, const Mac &dst, const Send &send)
    {
        Bytes m = header(controller ? response : search, p.mid);
        if (controller) {
            append(m, 0x0f, {0});
            append(m, 0x10, {0});
            append(m, 0x80, {1, 0});
            append(m, 0xa9, {0, 0, 0});
            append(m, 0xdd, {0x80});
        } else {
            append(m, 1, Bytes(local.begin(), local.end()));
            append(m, 0x0d, {0});
            append(m, 0x0e, {0});
            append(m, 0x80, {1, 1});
            append(m, 0x81, {1, 0});
        }
        append(m, 0xb3, {3});
        append(m, chirp, p.hash);
        append(m, 0, {});
        send(dst, m);
    }

    void frame(const Mac &dst, uint16_t type, const Bytes &payload, const Send &send)
    {
        auto m = header(type, ++mid);
        append(m, type == direct ? dpp_frame : eapol_frame, payload);
        append(m, 0, {});
        send(dst, m);
    }

    void begin(Peer &p)
    {
        p.exchange.reset();
        p.ctx.reset(connector_new(id.hex, p.uri.c_str(), controller));
        p.retry = Clock::now() + 10s;
        p.pending = {};
        p.rotate = false;
    }

    // Sealed with the pairwise key that the rotation is about to discard.
    void request_onboarding(const Peer &p, const Send &send)
    {
        if (p.active == Mac{}) {
            return;
        }
        auto m = header(renew, ++mid);
        append(m, 1, Bytes(local.begin(), local.end()));
        append(m, 0x0f, {0});
        append(m, 0x10, {0});
        append(m, 0, {});
        if (protection.seal(local, p.active, m)) {
            send(p.active, m);
        }
    }

    void authenticate(const Mac &src, Peer &p, const Bytes &in, const Send &send)
    {
        if (!p.ctx) {
            return;
        }
        Bytes out(4096);
        int n = connector_step(p.ctx.get(), in.empty() ? nullptr : in.data(), in.size(),
                               out.data(), out.size());
        if (n < 0) {
            p.ctx.reset();
            return;
        }
        out.resize(n);
        bool discover = !controller && n >= 8 && out[1] == 9 && out[7] == 11;
        Key pmk{};
        Pmkid pmkid{};
        if (!connector_pmk(p.ctx.get(), pmk.data(), pmkid.data())) {
            p.exchange = std::make_unique<Eapol>(controller ? local : src, controller ? src : local,
                                                  pmk, pmkid);
            OPENSSL_cleanse(pmk.data(), pmk.size());
            p.ctx.reset();
        }
        if (n) {
            frame(src, direct, out, send);
        }
        if (discover) {
            authenticate(src, p, {}, send);
        } else if (controller && p.exchange) {
            // A rebooted agent loses its multicast counter. Give the group
            // fresh key material before accepting its first new Search.
            Key next{};
            p.rotate = p.active != Mac{};
            if ((!p.rotate || RAND_bytes(next.data(), next.size()) == 1) &&
                p.exchange->start(p.rotate ? next : gtk, 1, out)) {
                frame(src, eapol, out, send);
            }
            OPENSSL_cleanse(next.data(), next.size());
        }
    }

    bool learn(Peer &p, const Mac &src)
    {
        // Serialize first-use pinning with LuCI. A concurrent inventory
        // update supersedes this session, even if it kept the same key.
        File dir{open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
        Inventory saved;
        if (dir.fd < 0 || flock(dir.fd, LOCK_EX | LOCK_NB) || !saved.read_file(directory, false) ||
            saved.inode != inode || !saved.parse(id, controller)) {
            return false;
        }
        auto row = saved.pins.find(p.uri);
        if (row == saved.pins.end() || row->second.dynamic || row->second.fixed != Mac{}) {
            return false;
        }
        saved.text.replace(row->second.start, row->second.size, mac_string(src) + " " + p.uri + "\n");
        struct stat st{};
        if (saved.text.size() > 65536 || !replace_file(directory + "/peers", saved.text, dir.fd) ||
            fstatat(dir.fd, "peers", &st, AT_SYMLINK_NOFOLLOW)) {
            return false;
        }
        inode = st.st_ino;
        p.fixed = src;
        return true;
    }

    void handshake(const Mac &src, Peer &p, const Bytes &in, const Send &send)
    {
        Bytes out;
        if (!p.exchange || !p.exchange->receive(in, out)) {
            return;
        }
        if (p.exchange->established()) {
            if (!p.dynamic && p.fixed == Mac{} && !learn(p, src)) {
                p.exchange.reset();
                return;
            }
            if (controller && p.rotate) {
                // Commit rotation only after a valid M4. Other agents must
                // repeat wired onboarding before resuming protected traffic.
                gtk = p.exchange->gtk();
                for (auto &other : peers) {
                    if (&other != &p) {
                        // Without this, a connected agent only notices after
                        // three minutes without contact.
                        request_onboarding(other, send);
                        protection.erase(other.active);
                        other.active = {};
                        other.pending = {};
                        other.exchange.reset();
                        other.ctx.reset();
                        other.retry = Clock::now();
                    }
                }
            }
            if (p.active != Mac{} && p.active != src) {
                protection.erase(p.active);
            }
            protection.install(src, p.exchange->tk(), p.exchange->gtk(), p.exchange->gtk_id());
            p.active = src;
            p.pending = {};
            contact(p);
            changed = true;
            report();
            p.retry = p.last + 1s;
            p.exchange.reset();
        }
        if (!out.empty()) {
            frame(src, eapol, out, send);
        }
    }
};

Link::Link(const Mac &local, bool controller, const std::string &path, const std::string &state_path)
    : impl(std::make_unique<Impl>(local, controller, path, state_path)) {}
Link::~Link() = default;
bool Link::ready() const { return impl->valid; }

bool Link::active(const Mac &remote) const
{
    return impl->active_peer(remote) != nullptr;
}

std::array<uint8_t, 24> Link::agent_identity(const Mac &remote) const
{
    std::array<uint8_t, 24> tag{};
    const auto *peer = impl->active_peer(remote);
    if (impl->controller && peer) {
        // Skip the chirp flags and length. Only an authenticated agent
        // contributes a stable local identity across AL address changes.
        std::copy_n(peer->hash.begin() + 2, tag.size(), tag.begin());
    }
    return tag;
}

void Link::tick(const Send &send)
{
    if (!ready()) {
        return;
    }
    auto now = Clock::now();
    if (impl->changed && now >= impl->next_report) {
        impl->report();
    }
    if (impl->controller) {
        for (auto &p : impl->peers) {
            if (now >= p.retry) {
                p.pending = {};
                p.ctx.reset();
                p.exchange.reset();
            }
        }
        return;
    }
    auto &p = impl->peers.front();
    if (now < p.retry || (p.active != Mac{} && now < p.last + 180s)) {
        return;
    }
    impl->begin(p);
    p.mid = ++impl->mid;
    if (p.ctx) {
        impl->announce(p, group, send);
    }
}

bool Link::receive(const Mac &src, const Mac &dst, Bytes &m, const Send &send)
{
    if (!ready() || src == Mac{} || src == impl->local || (src[0] & 1) ||
        (dst != impl->local && dst != group) ||
        m.size() < 11 || m.size() > UINT16_MAX) {
        return false;
    }
    auto &peers = impl->peers;
    auto type = word(m, 2);
    auto now = Clock::now();
    if (type == search || type == response) {
        Bytes hash;
        if (!fields(m, chirp, hash)) {
            return false;
        }
        if (!hash.empty()) {
            // Both the Search and its Response carry the agent's chirp.
            // An agent has exactly one pinned controller key.
            auto it = std::find_if(peers.begin(), peers.end(),
                                   [&](auto &p) { return p.hash == hash; });
            if (it == peers.end() || (it->fixed != Mac{} && it->fixed != src)) {
                return false;
            }
            auto &p = *it;
            for (const auto &other : peers) {
                if (&other != &p && (other.fixed == src || other.active == src ||
                                     (other.pending == src && now < other.retry))) {
                    return false;
                }
            }
            Bytes al, profile, security;
            if (!fields(m, 0xb3, profile) || profile != Bytes{3}) {
                return false;
            }
            if (impl->controller && type == search && dst == group && now >= p.retry &&
                fields(m, 1, al) && al == Bytes(src.begin(), src.end())) {
                impl->begin(p);
                p.pending = src;
                p.mid = word(m, 4);
                impl->announce(p, src, send);
                impl->authenticate(src, p, {}, send);
            } else if (!impl->controller && type == response && dst == impl->local &&
                       word(m, 4) == p.mid && now < p.retry && p.ctx && p.pending == Mac{} &&
                       fields(m, 0xa9, security) && security == Bytes{0, 0, 0}) {
                p.pending = src;
            }
            return false;
        }
    }
    if (type == direct || type == eapol) {
        auto it = std::find_if(peers.begin(), peers.end(),
                               [&](auto &p) { return p.pending == src && now < p.retry; });
        Bytes data;
        if (it == peers.end() || dst == group ||
            !fields(m, type == direct ? dpp_frame : eapol_frame, data) ||
            data.empty() || m.size() != data.size() + 14) {
            return false;
        }
        if (type == direct) {
            impl->authenticate(src, *it, data, send);
        } else {
            impl->handshake(src, *it, data, send);
        }
        return false;
    }
    auto *peer = impl->active_peer(src);
    if (type == renew) {
        // Only the controller can seal this for one agent. Group members share
        // the multicast key, so never accept a multicast Renew.
        Bytes al;
        if (!impl->controller && peer && dst == impl->local &&
            impl->protection.open(src, dst, m) && fields(m, 1, al) &&
            al == Bytes(src.begin(), src.end())) {
            peer->last  = now - 180s;
            peer->retry = now;
        }
        return false;
    }
    if (!peer || !impl->protection.open(src, dst, m) || !permitted(m)) {
        return false;
    }
    // A group member must never claim a different AL identity in discovery.
    if (type == search || type == 0 || type == 1) {
        Bytes al;
        if (!fields(m, 1, al) || al != Bytes(src.begin(), src.end())) {
            return false;
        }
    }
    if ((type == response && impl->controller) || (type == search && !impl->controller)) {
        return false;
    }
    // Only pairwise encrypted traffic proves this specific peer is live.
    // Reliable unicast copies of notifications are authenticated by the group.
    if (type != response && type != 1 && type != 0x8025 && dst != group) {
        impl->contact(*peer);
    }
    return true;
}

bool Link::transmit(const Mac &src, const Mac &dst, Bytes &m)
{
    if (!ready() || src != impl->local || !permitted(m)) {
        return false;
    }
    auto matches = [&dst](const auto &p) {
        return p.active != Mac{} && (dst == group || p.active == dst);
    };
    return std::any_of(impl->peers.begin(), impl->peers.end(), matches) &&
           impl->protection.seal(src, dst, m);
}
} // namespace mesh_dpp
