// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "protection.h"

#include <algorithm>
#include <memory>
#include <openssl/crypto.h>
#include <openssl/evp.h>

namespace mesh_dpp {
namespace {

// Wi-Fi EasyMesh 6.1 Tables 91 and 92. All fields are in network byte order.
constexpr size_t header = 8, tlv_header = 3, end = 3;
constexpr size_t mic_fields = 13, encrypted_fields = 18, tag = 16;
constexpr size_t mic_size = tlv_header + mic_fields + 2 + 32;
constexpr size_t enc_size = tlv_header + encrypted_fields + 2 + tag;
constexpr uint8_t mic_type = 0xab, enc_type = 0xac;
constexpr uint64_t counter_max = (uint64_t{1} << 48) - 1;
constexpr Mac multicast{0x01, 0x80, 0xc2, 0, 0, 0x13};

bool individual(const Mac &address) { return address != Mac{} && !(address[0] & 1); }

uint16_t read16(const uint8_t *p) { return uint16_t(p[0]) << 8 | p[1]; }

void write16(uint8_t *p, uint16_t n)
{
    p[0] = n >> 8;
    p[1] = n & 0xff;
}

uint64_t read_counter(const uint8_t *p)
{
    uint64_t value = 0;
    for (size_t i = 0; i < 6; ++i) {
        value = (value << 8) | p[i];
    }
    return value;
}

void write_counter(uint8_t *p, uint64_t value)
{
    for (size_t i = 6; i > 0; --i) {
        p[i - 1] = value & 0xff;
        value >>= 8;
    }
}

enum class Mode { invalid, bootstrap, search, integrity, encrypted };

Mode mode(const Mac &src, const Mac &dst, const Bytes &m)
{
    if (!individual(src) || src == dst || (dst != multicast && !individual(dst)) ||
        m.size() < header + end || m.size() > UINT16_MAX || m[0] || m[1] || m[6] ||
        (m[7] & 0xbf) != 0x80 || !std::all_of(m.end() - end, m.end(), [](uint8_t b) { return b == 0; })) {
        return Mode::invalid;
    }
    // The relay bit and Ethernet destination are outside the group MIC.
    // Table 22 restricts the transmission procedure for each message type.
    const bool group = dst == multicast, relay = (m[7] & 0x40) != 0;
    if (relay && !group) {
        return Mode::invalid;
    }
    switch (read16(m.data() + 2)) {
    case 0x0000: // Topology Discovery
        return group && !relay ? Mode::integrity : Mode::invalid;
    case 0x0007: // AP-Autoconfiguration Search
        return group && relay ? Mode::search : Mode::invalid;
    case 0x0008: // AP-Autoconfiguration Response
    case 0x802a: // Direct Encap DPP
    case 0x8030: // 1905 Encap EAPOL
        return group ? Mode::invalid : Mode::bootstrap;
    case 0x0001: // Topology Notification
    case 0x8025: // Association Status Notification
        // Reliable unicast copies also use the group MIC (§15.1).
        return group == relay ? Mode::integrity : Mode::invalid;
    case 0x000a: // AP-Autoconfiguration Renew
        return group && relay ? Mode::integrity : (!group ? Mode::encrypted : Mode::invalid);
    case 0x000b: // Push Button Event Notification
    case 0x000c: // Push Button Join Notification
        return group && relay ? Mode::integrity : Mode::invalid;
    case 0x0004: // Vendor Specific
        return group ? Mode::integrity : Mode::encrypted;
    default:
        return group ? Mode::invalid : Mode::encrypted;
    }
}

// A plaintext CMDU cannot hide another wrapper, early end or truncated TLV.
bool plaintext(const Bytes &m)
{
    const size_t limit = m.size() - end;
    for (size_t pos = header; pos < limit;) {
        if (limit - pos < tlv_header || m[pos] == 0 || m[pos] == mic_type || m[pos] == enc_type) {
            return false;
        }
        size_t len = tlv_header + read16(&m[pos + 1]);
        if (len > limit - pos) {
            return false;
        }
        pos += len;
    }
    return true;
}

// §13.2.2 includes the End of Message TLV in the MAC, excluding the MIC TLV.
bool mic(const Key &gtk, const Bytes &plain, const uint8_t *fields, Key &digest)
{
    Bytes input(plain.begin(), plain.begin() + 6);
    input.insert(input.end(), fields, fields + mic_fields);
    input.insert(input.end(), plain.begin() + header, plain.end());
    size_t written = 0;
    return EVP_Q_mac(nullptr, "HMAC", nullptr, "SHA256", nullptr, gtk.data(), gtk.size(),
                     input.data(), input.size(), digest.data(), digest.size(), &written) &&
           written == digest.size();
}

// §13.3.2 uses a 256-bit composite key for AES-128-SIV and four separate
// associated-data strings. OpenSSL exposes the synthetic IV as an AEAD tag.
bool crypt(bool encrypt, const Key &tk, Bytes &wrapped, Bytes &plain)
{
    using Cipher = std::unique_ptr<EVP_CIPHER, decltype(&EVP_CIPHER_free)>;
    using Ctx    = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;
    Cipher cipher(EVP_CIPHER_fetch(nullptr, "AES-128-SIV", nullptr), EVP_CIPHER_free);
    Ctx ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    auto *fields = wrapped.data() + header + tlv_header;
    auto *siv    = fields + encrypted_fields + 2;
    auto *data   = plain.data() + header;
    auto *out    = encrypt ? siv + tag : data;
    auto *in     = encrypt ? data : siv + tag;
    int len = static_cast<int>(plain.size() - header - end), n = 0;
    if (!cipher || !ctx ||
        EVP_CipherInit_ex2(ctx.get(), cipher.get(), tk.data(), nullptr, encrypt, nullptr) != 1 ||
        (!encrypt && EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_SET_TAG, tag, siv) != 1)) {
        return false;
    }
    for (auto *ad : {wrapped.data(), fields, fields + 6, fields + 12}) {
        if (EVP_CipherUpdate(ctx.get(), nullptr, &n, ad, 6) != 1) {
            return false;
        }
    }
    return EVP_CipherUpdate(ctx.get(), out, &n, in, len) == 1 && n == len &&
           EVP_CipherFinal_ex(ctx.get(), out + n, &n) == 1 && n == 0 &&
           (!encrypt || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_GET_TAG, tag, siv) == 1);
}

} // namespace

bool Protection::supported()
{
    // Providers can reject empty plaintext even when AES-SIV is present.
    // Verify a complete ACK with the independent vector in test_protection.
    constexpr Mac src{2, 0, 0, 0, 0, 1}, dst{2, 0, 0, 0, 0, 2};
    constexpr std::array<uint8_t, tag> expected{0x01, 0x81, 0x2f, 0x97, 0x09, 0x45, 0x17, 0x3f,
                                                0xdc, 0x60, 0x71, 0x4c, 0xf6, 0xed, 0xb8, 0x4a};
    Key tk{};
    for (size_t i = 0; i < tk.size(); ++i) {
        tk[i] = i;
    }
    Protection sender, receiver;
    sender.install(dst, tk, {}, 1);
    receiver.install(src, tk, {}, 1);
    const Bytes ack{0, 0, 0x80, 0, 0x12, 0x34, 0, 0x80, 0, 0, 0};
    auto wire = ack;
    return sender.seal(src, dst, wire) && wire.size() == ack.size() + enc_size &&
           std::equal(expected.begin(), expected.end(), wire.end() - end - tag) &&
           receiver.open(src, dst, wire) && wire == ack;
}

Protection::~Protection()
{
    while (!peers.empty()) {
        erase(peers.begin()->first);
    }
}

void Protection::install(const Mac &addr, const Key &tk, const Key &gtk, uint8_t id)
{
    if (!individual(addr) || id == 0 || id > 3) {
        erase(addr);
        return;
    }
    // Installing another peer or repeating a handshake must never reset a
    // counter for an unchanged key (§5.3.7).
    if (!group_id || CRYPTO_memcmp(gtk.data(), group_key.data(), gtk.size()) != 0) {
        group_key    = gtk;
        integrity_tx = 0;
        for (auto &entry : peers) {
            entry.second.integrity_rx = 0;
        }
    }
    group_id = id;
    auto &peer = peers[addr];
    if (CRYPTO_memcmp(tk.data(), peer.tk.data(), tk.size()) != 0) {
        peer.tk = tk;
        peer.tx = peer.rx = 0;
    }
}

void Protection::erase(const Mac &addr)
{
    auto peer = peers.find(addr);
    if (peer != peers.end()) {
        OPENSSL_cleanse(peer->second.tk.data(), peer->second.tk.size());
        peers.erase(peer);
    }
    if (peers.empty()) {
        OPENSSL_cleanse(group_key.data(), group_key.size());
        group_id = 0;
    }
}

bool Protection::seal(const Mac &src, const Mac &dst, Bytes &m)
{
    auto policy = mode(src, dst, m);
    if (policy == Mode::invalid || !plaintext(m)) {
        return false;
    }
    if (policy == Mode::bootstrap || (policy == Mode::search && !group_id)) {
        return true;
    }
    auto peer = peers.find(dst);
    if (!group_id || (dst != multicast && peer == peers.end())) {
        return false;
    }
    if (policy == Mode::encrypted) {
        if (m.size() > UINT16_MAX - enc_size || peer->second.tx == counter_max) {
            return false;
        }
        Bytes wrapped(m.size() + enc_size);
        std::copy_n(m.begin(), header, wrapped.begin());
        wrapped[header] = enc_type;
        write16(&wrapped[header + 1], wrapped.size() - header - tlv_header - end);
        auto *fields = &wrapped[header + tlv_header];
        write_counter(fields, peer->second.tx + 1);
        std::copy(src.begin(), src.end(), fields + 6);
        std::copy(dst.begin(), dst.end(), fields + 12);
        write16(fields + encrypted_fields, tag + m.size() - header - end);
        if (!crypt(true, peer->second.tk, wrapped, m)) {
            return false;
        }
        ++peer->second.tx;
        m.swap(wrapped);
        return true;
    }

    if (m.size() > UINT16_MAX - mic_size || integrity_tx == counter_max) {
        return false;
    }
    std::array<uint8_t, mic_size> tlv{};
    tlv[0] = mic_type;
    write16(&tlv[1], mic_size - tlv_header);
    auto *fields = &tlv[tlv_header];
    fields[0] = group_id << 6;
    write_counter(fields + 1, integrity_tx + 1);
    std::copy(src.begin(), src.end(), fields + 7);
    Key digest{};
    if (!mic(group_key, m, fields, digest)) {
        return false;
    }
    write16(fields + mic_fields, digest.size());
    std::copy(digest.begin(), digest.end(), fields + mic_fields + 2);
    m.insert(m.end() - end, tlv.begin(), tlv.end());
    ++integrity_tx;
    return true;
}

bool Protection::open(const Mac &src, const Mac &dst, Bytes &m)
{
    auto policy = mode(src, dst, m);
    if (policy == Mode::invalid) {
        return false;
    }
    auto peer = peers.find(src);
    if (policy == Mode::bootstrap || (policy == Mode::search && peer == peers.end())) {
        return plaintext(m);
    }
    if (peer == peers.end()) {
        return false;
    }
    if (policy == Mode::encrypted) {
        if (m.size() < header + enc_size + end || m[header] != enc_type ||
            read16(&m[header + 1]) != m.size() - header - tlv_header - end) {
            return false;
        }
        const auto *fields = &m[header + tlv_header];
        auto count = read_counter(fields);
        if (count <= peer->second.rx || !std::equal(src.begin(), src.end(), fields + 6) ||
            !std::equal(dst.begin(), dst.end(), fields + 12) ||
            read16(fields + encrypted_fields) != m.size() - header - enc_size - end + tag) {
            return false;
        }
        Bytes plain(m.size() - enc_size);
        std::copy_n(m.begin(), header, plain.begin());
        if (!crypt(false, peer->second.tk, m, plain) || !plaintext(plain)) {
            return false;
        }
        peer->second.rx = count;
        m.swap(plain);
        return true;
    }

    if (m.size() < header + mic_size + end) {
        return false;
    }
    auto *tlv = &m[m.size() - end - mic_size];
    const auto *fields = tlv + tlv_header;
    auto count = read_counter(fields + 1);
    if (tlv[0] != mic_type || read16(tlv + 1) != mic_size - tlv_header ||
        fields[0] != group_id << 6 || count <= peer->second.integrity_rx ||
        !std::equal(src.begin(), src.end(), fields + 7) || read16(fields + mic_fields) != 32) {
        return false;
    }
    Bytes plain(m.begin(), m.end() - mic_size);
    std::fill(plain.end() - end, plain.end(), 0);
    Key digest{};
    if (!plaintext(plain) || !mic(group_key, plain, fields, digest) ||
        CRYPTO_memcmp(digest.data(), fields + mic_fields + 2, digest.size()) != 0) {
        return false;
    }
    peer->second.integrity_rx = count;
    m.swap(plain);
    return true;
}

} // namespace mesh_dpp
