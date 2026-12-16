// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "eapol.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

namespace mesh_dpp {
namespace {

// IEEE 802.1X header followed by an RSN EAPOL-Key descriptor. DPP P-256
// selects descriptor version 0, a 16-byte MIC and 16-byte KCK and KEK.
constexpr size_t info = 5, key_length = 7, replay = 9, nonce = 17, mic = 81;
constexpr size_t mic_size = 16, data_length = mic + mic_size, data = data_length + 2;
constexpr uint16_t pairwise = 1 << 3, install_key = 1 << 6, ack = 1 << 7, has_mic = 1 << 8,
                   secure = 1 << 9, encrypted = 1 << 12;
constexpr uint16_t m1 = pairwise | ack, m2 = pairwise | has_mic, m4 = m2 | secure,
                   m3 = m4 | ack | install_key | encrypted;
constexpr uint8_t rsne = 0x30, vendor = 0xdd;
constexpr uint8_t pmkid_selector[] = {0x00, 0x0f, 0xac, 4};
constexpr uint8_t gtk_selector[]   = {0x50, 0x6f, 0x9a, 0};
using Ptk = std::array<uint8_t, 64>;

template <typename Buffer> struct Sensitive {
    Buffer bytes{};
    ~Sensitive() { OPENSSL_cleanse(bytes.data(), bytes.size()); }
};

uint16_t get16(const Bytes &frame, size_t offset)
{
    return (uint16_t(frame[offset]) << 8) | frame[offset + 1];
}

void put16(Bytes &frame, size_t offset, uint16_t value)
{
    frame[offset]     = uint8_t(value >> 8);
    frame[offset + 1] = uint8_t(value);
}

bool hmac(const uint8_t *key, size_t key_len, const Bytes &input, uint8_t *output)
{
    size_t written = 0;
    return EVP_Q_mac(nullptr, "HMAC", nullptr, "SHA256", nullptr, key, key_len, input.data(),
                     input.size(), output, 32, &written) && written == 32;
}

// EasyMesh 6.1 5.3.7.2, IEEE 802.11 KDF-SHA-256-512. Only the KDF counter
// and output bit length are little endian. There is no NUL after the label.
bool derive(const Key &pmk, const Mac &aa, const Mac &spa, const Key &anonce, const Key &snonce,
            Ptk &ptk)
{
    constexpr char label[] = "Pairwise key expansion";
    Bytes input{0, 0};
    input.insert(input.end(), label, label + sizeof(label) - 1);
    for (const auto &mac : {std::min(aa, spa), std::max(aa, spa)}) {
        input.insert(input.end(), mac.begin(), mac.end());
    }
    for (const auto &n : {std::min(anonce, snonce), std::max(anonce, snonce)}) {
        input.insert(input.end(), n.begin(), n.end());
    }
    input.insert(input.end(), {0, 2});
    for (uint8_t i = 0; i < 2; ++i) {
        input[0] = i + 1;
        if (!hmac(pmk.data(), pmk.size(), input, ptk.data() + 32 * i)) {
            return false;
        }
    }
    return true;
}

bool verify(const Bytes &frame, const Ptk &ptk)
{
    Bytes copy = frame;
    if (copy.size() < mic + mic_size) {
        return false;
    }
    std::fill_n(copy.begin() + mic, mic_size, 0);
    Sensitive<Key> digest;
    return hmac(ptk.data(), 16, copy, digest.bytes.data()) &&
           CRYPTO_memcmp(frame.data() + mic, digest.bytes.data(), mic_size) == 0;
}

bool build(Bytes &out, uint16_t flags, uint64_t counter, const Key &n, const Bytes &elements,
           const Ptk &ptk)
{
    Bytes frame(data, 0);
    frame[0] = 3; // IEEE 802.1X-2010
    frame[1] = 3; // EAPOL-Key
    frame[4] = 2; // RSN descriptor
    put16(frame, info, flags);
    put16(frame, key_length, flags & ack ? 32 : 0);
    for (size_t i = 0; i < 8; ++i) {
        frame[replay + 7 - i] = uint8_t(counter >> (8 * i));
    }
    std::copy(n.begin(), n.end(), frame.begin() + nonce);
    frame.insert(frame.end(), elements.begin(), elements.end());
    put16(frame, data_length, uint16_t(elements.size()));
    put16(frame, 2, uint16_t(frame.size() - 4));
    if (flags & has_mic) {
        Sensitive<Key> digest;
        if (!hmac(ptk.data(), 16, frame, digest.bytes.data())) {
            return false;
        }
        std::copy_n(digest.bytes.begin(), mic_size, frame.begin() + mic);
    }
    out.swap(frame);
    return true;
}

// RFC 3394. The key data is padded at the KDE layer, not by the cipher.
bool wrap(const Ptk &ptk, bool encrypt, const uint8_t *in, size_t len, Bytes &out)
{
    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),
                                                                       EVP_CIPHER_CTX_free);
    if (!ctx || len < (encrypt ? 16U : 24U) || len % 8 || len > UINT16_MAX) {
        return false;
    }
    EVP_CIPHER_CTX_set_flags(ctx.get(), EVP_CIPHER_CTX_FLAG_WRAP_ALLOW);
    out.resize(len + EVP_MAX_BLOCK_LENGTH);
    int written = 0, last = 0;
    if (EVP_CipherInit_ex(ctx.get(), EVP_aes_128_wrap(), nullptr, ptk.data() + 16, nullptr,
                          encrypt) != 1 ||
        EVP_CipherUpdate(ctx.get(), out.data(), &written, in, int(len)) != 1 ||
        EVP_CipherFinal_ex(ctx.get(), out.data() + written, &last) != 1 ||
        written + last != int(len) + (encrypt ? 8 : -8)) {
        return false;
    }
    out.resize(size_t(written + last));
    return true;
}

// Ignore RSNEs as required by 5.3.7.2. A GTK must appear exactly once in
// wrapped M3 data. A PMKID KDE, when present in M1, must identify this PMK.
bool parse_elements(const uint8_t *p, size_t len, const Pmkid *pmkid = nullptr,
                    Key *gtk = nullptr, uint8_t *id = nullptr)
{
    bool found = false;
    while (len) {
        if (gtk && len < 8 && p[0] == vendor &&
            std::all_of(p + 1, p + len, [](uint8_t b) { return b == 0; })) {
            break;
        }
        if (len < 2 || p[1] > len - 2) {
            return false;
        }
        const auto size = p[1];
        if (p[0] != rsne) {
            if (found || p[0] != vendor) {
                return false;
            }
            if (pmkid && size == 20 && !std::memcmp(p + 2, pmkid_selector, 4)) {
                if (CRYPTO_memcmp(p + 6, pmkid->data(), pmkid->size())) {
                    return false;
                }
            } else if (gtk && id && size == 37 && !std::memcmp(p + 2, gtk_selector, 4)) {
                *id = p[6] & 3;
                if (!*id) {
                    return false;
                }
                std::copy_n(p + 7, gtk->size(), gtk->begin());
            } else {
                return false;
            }
            found = true;
        }
        p += 2 + size;
        len -= 2 + size;
    }
    return !gtk || found;
}

} // namespace

Eapol::Eapol(const Mac &authenticator, const Mac &supplicant, const Key &pmk, const Pmkid &pmkid)
    : authenticator_(authenticator), supplicant_(supplicant), pmk_(pmk), pmkid_(pmkid)
{
}

Eapol::~Eapol()
{
    OPENSSL_cleanse(pmk_.data(), pmk_.size());
    OPENSSL_cleanse(ptk_.data(), ptk_.size());
    OPENSSL_cleanse(tk_.data(), tk_.size());
    OPENSSL_cleanse(gtk_.data(), gtk_.size());
}

void Eapol::install()
{
    std::copy_n(ptk_.begin() + 32, tk_.size(), tk_.begin());
    OPENSSL_cleanse(ptk_.data(), ptk_.size());
    OPENSSL_cleanse(pmk_.data(), pmk_.size());
    state_ = State::Established;
}

bool Eapol::start(const Key &gtk, uint8_t gtk_id, Bytes &frame)
{
    frame.clear();
    if (state_ != State::Initial || !gtk_id || gtk_id > 3 || authenticator_ == supplicant_ ||
        RAND_bytes(anonce_.data(), anonce_.size()) != 1) {
        return false;
    }
    Bytes kde{vendor, 20};
    kde.insert(kde.end(), pmkid_selector, pmkid_selector + 4);
    kde.insert(kde.end(), pmkid_.begin(), pmkid_.end());
    replay_ = 1;
    if (!build(frame, m1, replay_, anonce_, kde, ptk_)) {
        return false;
    }
    gtk_    = gtk;
    gtk_id_ = gtk_id;
    state_  = State::WaitM2;
    return true;
}

bool Eapol::receive(const Bytes &in, Bytes &reply)
{
    if (&in == &reply) {
        return receive(Bytes(in), reply);
    }
    reply.clear();
    if (state_ == State::Established || authenticator_ == supplicant_ || in.size() < data ||
        (in[0] != 2 && in[0] != 3) || in[1] != 3 || in[4] != 2 ||
        get16(in, 2) != in.size() - 4 || get16(in, data_length) != in.size() - data) {
        return false;
    }
    const auto flags = get16(in, info);
    if (get16(in, key_length) != (flags & ack ? 32 : 0)) {
        return false;
    }
    uint64_t counter = 0;
    for (size_t i = 0; i < 8; ++i) {
        counter = (counter << 8) | in[replay + i];
    }
    Key n;
    std::copy_n(in.begin() + nonce, n.size(), n.begin());
    auto elements = in.data() + data;
    auto len      = in.size() - data;
    switch (state_) {
    case State::Initial: {
        Key snonce;
        if (flags != m1 || n == Key{} || counter == UINT64_MAX ||
            !parse_elements(elements, len, &pmkid_) ||
            RAND_bytes(snonce.data(), snonce.size()) != 1 ||
            !derive(pmk_, authenticator_, supplicant_, n, snonce, ptk_) ||
            !build(reply, m2, counter, snonce, {}, ptk_)) {
            return false;
        }
        replay_ = counter;
        anonce_ = n;
        state_  = State::WaitM3;
        return true;
    }
    case State::WaitM2: {
        if (flags != m2 || counter != replay_ || n == Key{} || n == anonce_ ||
            !parse_elements(elements, len) ||
            !derive(pmk_, authenticator_, supplicant_, anonce_, n, ptk_) || !verify(in, ptk_)) {
            return false;
        }
        // EasyMesh tables 11-12. WFA selector, Key ID, 32-byte GTK, one padding octet.
        Sensitive<std::array<uint8_t, 40>> kde;
        kde.bytes[0] = vendor;
        kde.bytes[1] = 37;
        std::copy_n(gtk_selector, 4, kde.bytes.begin() + 2);
        kde.bytes[6] = gtk_id_;
        std::copy(gtk_.begin(), gtk_.end(), kde.bytes.begin() + 7);
        kde.bytes[39] = vendor;
        Bytes wrapped;
        if (!wrap(ptk_, true, kde.bytes.data(), kde.bytes.size(), wrapped) ||
            !build(reply, m3, replay_ + 1, anonce_, wrapped, ptk_)) {
            return false;
        }
        ++replay_;
        state_ = State::WaitM4;
        return true;
    }
    case State::WaitM3: {
        Sensitive<Bytes> plain;
        Sensitive<Key> gtk;
        uint8_t id = 0;
        if (flags != m3 || counter <= replay_ || n != anonce_ || !verify(in, ptk_) ||
            !wrap(ptk_, false, elements, len, plain.bytes) ||
            !parse_elements(plain.bytes.data(), plain.bytes.size(), nullptr, &gtk.bytes, &id) ||
            !build(reply, m4, counter, {}, {}, ptk_)) {
            return false;
        }
        gtk_    = gtk.bytes;
        gtk_id_ = id;
        install();
        return true;
    }
    case State::WaitM4:
        if (flags != m4 || counter != replay_ || n != Key{} || !parse_elements(elements, len) ||
            !verify(in, ptk_)) {
            return false;
        }
        install();
        return true;
    case State::Established:
        return false;
    }
    return false;
}

} // namespace mesh_dpp
