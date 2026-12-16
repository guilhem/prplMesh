// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapter to the private hostap DPP instance used for wired 1905 onboarding.
#include "utils/includes.h"
#include "utils/common.h"
#include "common/ieee802_11_defs.h"
#include "common/gas.h"
#include "common/dpp.h"
#include "common/dpp_i.h"
#include "connector.h"

struct connector {
    struct dpp_global *ctx;
    struct dpp_bootstrap_info *own, *peer;
    struct dpp_authentication *auth, *local;
    struct dpp_introduction intro;
    int controller;
    enum { START, REQUEST, RESPONSE, CONFIRM, CONFIG_REQ, CONFIG_RESP, RESULT,
           DISCOVER, INTRO_REQ, INTRO_RESP, DONE, FAILED } phase;
};

void connector_free(struct connector *c)
{
    if (!c)
        return;
    dpp_peer_intro_deinit(&c->intro);
    if (c->auth)
        dpp_auth_deinit(c->auth);
    if (c->local)
        dpp_auth_deinit(c->local);
    if (c->ctx)
        dpp_global_deinit(c->ctx);
    bin_clear_free(c, sizeof(*c));
}

struct connector *connector_new(const char *key_hex, const char *peer_uri, int controller)
{
    struct dpp_global_config config = {0};
    struct connector *c = os_zalloc(sizeof(*c));
    char cmd[560];
    if (!c || !key_hex || !*key_hex || strlen(key_hex) > 512 ||
        strspn(key_hex, "0123456789abcdefABCDEF") != strlen(key_hex))
        goto fail;
    c->controller = controller;
    c->phase = controller ? START : REQUEST;
    c->ctx = dpp_global_init(&config);
    if (!c->ctx)
        goto fail;
    snprintf(cmd, sizeof(cmd), "type=qrcode key=%s", key_hex);
    int id = dpp_bootstrap_gen(c->ctx, cmd);
    forced_memzero(cmd, sizeof(cmd));
    if (id < 0 || !(c->own = dpp_bootstrap_get_id(c->ctx, id)) || c->own->curve->ike_group != 19)
        goto fail;
    if (peer_uri) {
        c->peer = dpp_add_qr_code(c->ctx, peer_uri);
        if (!c->peer || c->peer->curve != c->own->curve ||
            !memcmp(c->own->pubkey_hash, c->peer->pubkey_hash, 32))
            goto fail;
    }
    return c;
fail:
    connector_free(c);
    return NULL;
}

const char *connector_uri(const struct connector *c)
{
    return c->own->uri;
}

const uint8_t *connector_chirp(const struct connector *c)
{
    return (c->controller ? c->peer : c->own)->pubkey_hash_chirp;
}

static int configure(struct connector *c)
{
    // One ephemeral signing authority per pinned pair and transaction.
    int id = dpp_configurator_add(c->ctx, "");
    char param[64];
    if (id < 0)
        return -1;
    snprintf(param, sizeof(param), "configurator=%d", id);
    c->local = dpp_alloc_auth(c->ctx, NULL);
    if (!c->local || dpp_set_configurator(c->local, param) ||
        dpp_set_configurator(c->auth, param))
        return -1;
    c->local->peer_version = 2;
    c->local->conf_ap = dpp_configuration_alloc("dpp");
    c->auth->conf_sta = dpp_configuration_alloc("dpp");
    if (!c->local->conf_ap || !c->auth->conf_sta)
        return -1;
    c->local->conf_ap->netrole = DPP_NETROLE_AP;
    c->auth->conf_sta->netrole = DPP_NETROLE_STA;
    return dpp_configurator_own_config(c->local, "P-256", 1);
}

static int action(const u8 *in, size_t n, u8 type)
{
    const u8 header[] = {4, 9, 0x50, 0x6f, 0x9a, 0x1a, 1, type};
    return n >= sizeof(header) && !memcmp(in, header, sizeof(header)) &&
           !dpp_check_attrs(in + 8, n - 8);
}

static int matches(const u8 *in, size_t n, u16 type, const u8 *expected, size_t size)
{
    u16 len;
    const u8 *val = dpp_get_attr(in + 8, n - 8, type, &len);
    return val && len == size && !memcmp(val, expected, size);
}

static int gas(const u8 *in, size_t n, int response)
{
    const u8 adv[] = {108, 8, 127, 221, 5, 0x50, 0x6f, 0x9a, 0x1a, 1};
    size_t off = response ? 7 : 3;
    return n >= off + 12 && in[0] == 4 && in[1] == 10 + response &&
           (!response || (in[2] == 0 && WPA_GET_LE32(in + 3) == 0)) &&
           !memcmp(in + off, adv, sizeof(adv)) &&
           WPA_GET_LE16(in + off + 10) == n - off - 12 &&
           !dpp_check_attrs(in + off + 12, n - off - 12);
}

static struct wpabuf *discovery(struct connector *c, u8 token)
{
    struct dpp_authentication *a = c->controller ? c->local : c->auth;
    const char *signed_connector = a->conf_obj[0].connector;
    if (!signed_connector)
        return NULL;
    size_t len = strlen(signed_connector);
    struct wpabuf *buf = dpp_alloc_msg(c->controller ? DPP_PA_PEER_DISCOVERY_RESP :
                                                      DPP_PA_PEER_DISCOVERY_REQ, len + 19);
    if (!buf)
        return NULL;
    wpabuf_put_le16(buf, DPP_ATTR_TRANSACTION_ID);
    wpabuf_put_le16(buf, 1);
    wpabuf_put_u8(buf, token);
    if (c->controller) {
        wpabuf_put_le16(buf, DPP_ATTR_STATUS);
        wpabuf_put_le16(buf, 1);
        wpabuf_put_u8(buf, DPP_STATUS_OK);
    }
    wpabuf_put_le16(buf, DPP_ATTR_CONNECTOR);
    wpabuf_put_le16(buf, len);
    wpabuf_put_str(buf, signed_connector);
    wpabuf_put_le16(buf, DPP_ATTR_PROTOCOL_VERSION);
    wpabuf_put_le16(buf, 1);
    wpabuf_put_u8(buf, 2);
    return buf;
}

static int introduce(struct connector *c, const u8 *in, size_t n)
{
    struct dpp_authentication *a = c->controller ? c->local : c->auth;
    struct wpabuf *nak = a->net_access_key, *cs = a->conf_obj[0].c_sign_key;
    u16 len;
    const u8 *peer = dpp_get_attr(in + 8, n - 8, DPP_ATTR_CONNECTOR, &len);
    os_time_t expiry;
    return peer && nak && cs && a->conf_obj[0].connector &&
           dpp_peer_intro(&c->intro, a->conf_obj[0].connector, wpabuf_head(nak), wpabuf_len(nak),
                          wpabuf_head(cs), wpabuf_len(cs), peer, len, &expiry, NULL) == DPP_STATUS_OK &&
           c->intro.pmk_len == 32;
}

int connector_step(struct connector *c, const u8 *in, size_t n, u8 *out, size_t cap)
{
    struct wpabuf *msg = NULL, *owned = NULL;
    const u8 version = 2, success = DPP_STATUS_OK, token = 1;
    if (!c || !c->peer || (!in && n) || !out || n > 65535)
        return -1;
    int phase = c->phase;
    c->phase = FAILED;
    switch (phase) {
    case START:
        if (in)
            return -1;
        c->auth = dpp_auth_init(c->ctx, NULL, c->peer, c->own, DPP_CAPAB_CONFIGURATOR, 0, NULL, 0);
        if (!c->auth || configure(c))
            return -1;
        msg = c->auth->req_msg;
        c->phase = RESPONSE;
        break;
    case REQUEST:
        if (!action(in, n, DPP_PA_AUTHENTICATION_REQ) ||
            !matches(in, n, DPP_ATTR_I_BOOTSTRAP_KEY_HASH, c->peer->pubkey_hash, 32) ||
            !matches(in, n, DPP_ATTR_R_BOOTSTRAP_KEY_HASH, c->own->pubkey_hash, 32) ||
            !matches(in, n, DPP_ATTR_PROTOCOL_VERSION, &version, 1))
            return -1;
        c->auth = dpp_auth_req_rx(c->ctx, NULL, DPP_CAPAB_ENROLLEE, 1, c->peer, c->own,
                                  0, in + 2, in + 8, n - 8);
        if (!c->auth)
            return -1;
        msg = c->auth->resp_msg;
        c->phase = CONFIRM;
        break;
    case RESPONSE:
        if (!action(in, n, DPP_PA_AUTHENTICATION_RESP) ||
            !matches(in, n, DPP_ATTR_I_BOOTSTRAP_KEY_HASH, c->own->pubkey_hash, 32) ||
            !matches(in, n, DPP_ATTR_PROTOCOL_VERSION, &version, 1))
            return -1;
        msg = owned = dpp_auth_resp_rx(c->auth, in + 2, in + 8, n - 8);
        if (!c->auth->auth_success)
            goto fail;
        c->phase = CONFIG_REQ;
        break;
    case CONFIRM:
        if (!action(in, n, DPP_PA_AUTHENTICATION_CONF) ||
            dpp_auth_conf_rx(c->auth, in + 2, in + 8, n - 8) || !c->auth->auth_success)
            return -1;
        msg = owned = dpp_build_conf_req(c->auth, "{\"name\":\"prplMesh\",\"wi-fi_tech\":\"map\","
                                                  "\"netRole\":\"mapAgent\",\"akm\":\"506F9A02\"}");
        c->phase = CONFIG_RESP;
        break;
    case CONFIG_REQ: {
        if (!gas(in, n, 0))
            return -1;
        struct wpabuf *query = dpp_conf_req_rx(c->auth, in + 15, n - 15);
        if (!query)
            return -1;
        msg = owned = gas_build_initial_resp(in[2], 0, 0, 12 + wpabuf_len(query));
        if (msg) {
            dpp_write_adv_proto(msg);
            dpp_write_gas_query(msg, query);
        }
        wpabuf_free(query);
        c->phase = RESULT;
        break;
    }
    case CONFIG_RESP: {
        if (!gas(in, n, 1))
            return -1;
        struct wpabuf query;
        wpabuf_set(&query, in + 19, n - 19);
        if (dpp_conf_resp_rx(c->auth, &query) || c->auth->num_conf_obj != 1 ||
            !c->auth->conf_obj[0].connector || !c->auth->net_access_key)
            return -1;
        msg = owned = dpp_build_conf_result(c->auth, DPP_STATUS_OK);
        c->phase = DISCOVER;
        break;
    }
    case RESULT:
        if (!action(in, n, DPP_PA_CONFIGURATION_RESULT) ||
            dpp_conf_result_rx(c->auth, in + 2, in + 8, n - 8) != DPP_STATUS_OK)
            return -1;
        c->phase = INTRO_REQ;
        return 0;
    case DISCOVER:
        if (in)
            return -1;
        msg = owned = discovery(c, token);
        c->phase = INTRO_RESP;
        break;
    case INTRO_REQ: {
        if (!action(in, n, DPP_PA_PEER_DISCOVERY_REQ) || !introduce(c, in, n))
            return -1;
        u16 len;
        const u8 *id = dpp_get_attr(in + 8, n - 8, DPP_ATTR_TRANSACTION_ID, &len);
        if (!id || len != 1)
            return -1;
        msg = owned = discovery(c, *id);
        c->phase = DONE;
        break;
    }
    case INTRO_RESP:
        if (!action(in, n, DPP_PA_PEER_DISCOVERY_RESP) ||
            !matches(in, n, DPP_ATTR_TRANSACTION_ID, &token, 1) ||
            !matches(in, n, DPP_ATTR_STATUS, &success, 1) || !introduce(c, in, n))
            return -1;
        c->phase = DONE;
        return 0;
    default:
        return -1;
    }
    if (!msg || wpabuf_len(msg) > cap)
        goto fail;
    int bytes = wpabuf_len(msg);
    memcpy(out, wpabuf_head(msg), bytes);
    wpabuf_free(owned);
    return bytes;
fail:
    c->phase = FAILED;
    wpabuf_free(owned);
    return -1;
}

int connector_pmk(struct connector *c, u8 pmk[32], u8 pmkid[16])
{
    if (c->phase != DONE)
        return -1;
    memcpy(pmk, c->intro.pmk, 32);
    memcpy(pmkid, c->intro.pmkid, 16);
    return 0;
}
