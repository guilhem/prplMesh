// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

struct connector;
struct connector *connector_new(const char *key_hex, const char *peer_uri, int controller);
void connector_free(struct connector *c);
const char *connector_uri(const struct connector *c);
const uint8_t *connector_chirp(const struct connector *c);
// A null input initiates authentication or peer discovery. A zero return
// means no output is required. Discard the transaction on any error.
int connector_step(struct connector *c, const uint8_t *in, size_t n, uint8_t *out, size_t cap);
int connector_pmk(struct connector *c, uint8_t pmk[32], uint8_t pmkid[16]);

#ifdef __cplusplus
}
#endif
