#include "hmac_wrapper.h"

#include <openssl/params.h>

#include <mapf/common/logger.h>

hmac_wrapper::hmac_wrapper(const uint8_t *key, size_t key_length)
    : m_ctx(nullptr, &EVP_MAC_CTX_free)
{
    std::unique_ptr<EVP_MAC, decltype(&EVP_MAC_free)> mac(EVP_MAC_fetch(nullptr, "HMAC", nullptr),
                                                          &EVP_MAC_free);
    if (!mac) {
        MAPF_ERR("EVP_MAC_fetch failed");
        return;
    }
    m_ctx.reset(EVP_MAC_CTX_new(mac.get()));
    if (!m_ctx) {
        MAPF_ERR("EVP_MAC_CTX_new failed");
        return;
    }

    OSSL_PARAM params[2];
    params[0] = OSSL_PARAM_construct_utf8_string("digest", (char *)"SHA256", 0);
    params[1] = OSSL_PARAM_construct_end();
    if (!EVP_MAC_init(m_ctx.get(), key, key_length, params)) {
        m_ctx.reset();
        MAPF_ERR("EVP_MAC_init failed");
        return;
    }
}

bool hmac_wrapper::update(const uint8_t *message, size_t message_length)
{
    if (!m_ctx) {
        MAPF_ERR("HMAC context not initialized");
        return false;
    }

    if (!EVP_MAC_update(m_ctx.get(), message, message_length)) {
        MAPF_ERR("EVP_MAC_update failed");
        return false;
    }

    return true;
}

bool hmac_wrapper::digest(uint8_t *digest, size_t digest_length)
{
    if (!m_ctx) {
        MAPF_ERR("HMAC context not initialized");
        return false;
    }

    if (!EVP_MAC_final(m_ctx.get(), digest, &digest_length, digest_length)) {
        MAPF_ERR("EVP_MAC_final failed");
        return false;
    }

    return true;
}
