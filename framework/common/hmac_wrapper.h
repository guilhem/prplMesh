#ifndef HMAC_WRAPPER_H
#define HMAC_WRAPPER_H

#include <memory>
#include <openssl/evp.h>

class hmac_wrapper {
public:
    hmac_wrapper(const uint8_t *key, size_t key_length);
    ~hmac_wrapper() = default;

    bool update(const uint8_t *message, size_t message_length);
    bool digest(uint8_t *digest, size_t digest_length);

private:
    std::unique_ptr<EVP_MAC_CTX, decltype(&EVP_MAC_CTX_free)> m_ctx;
};

#endif // HMAC_WRAPPER_H
