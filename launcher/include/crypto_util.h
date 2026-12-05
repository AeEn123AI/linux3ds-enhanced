/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef L3DS_CRYPTO_UTIL_H
#define L3DS_CRYPTO_UTIL_H

#include <stddef.h>
#include <stdint.h>

#define L3DS_SHA256_LEN 32
#define L3DS_SHA256_HEX_LEN 65
#define L3DS_SHA1_LEN 20

typedef struct {
	uint32_t state[8];
	uint64_t bitlen;
	uint8_t buf[64];
	size_t buflen;
} L3dsSha256Ctx;

void l3ds_sha256_init(L3dsSha256Ctx *ctx);
void l3ds_sha256_update(L3dsSha256Ctx *ctx, const void *data, size_t len);
void l3ds_sha256_final(L3dsSha256Ctx *ctx, uint8_t out[L3DS_SHA256_LEN]);
void l3ds_sha256(const void *data, size_t len, uint8_t out[L3DS_SHA256_LEN]);
void l3ds_hex_encode(const uint8_t *in, size_t len, char *out);
int l3ds_sha256_file(const char *path, char hex_out[L3DS_SHA256_HEX_LEN],
		     size_t *size_out);

void l3ds_sha1(const void *data, size_t len, uint8_t out[L3DS_SHA1_LEN]);
void l3ds_hmac_sha1(const uint8_t *key, size_t key_len,
		    const uint8_t *msg, size_t msg_len,
		    uint8_t out[L3DS_SHA1_LEN]);
void l3ds_pbkdf2_sha1(const uint8_t *pass, size_t pass_len,
		      const uint8_t *salt, size_t salt_len,
		      unsigned int iterations,
		      uint8_t *out, size_t out_len);

/* CRC-16/ARC (poly 0xA001 reflected, init 0x0000), matching libcrc crc_16()
 * as documented on 3dbrew Config Savegame (WiFi slot block). */
uint16_t l3ds_crc16_arc(const void *data, size_t len);

/* Wipe sensitive memory (passphrases, PSKs, proxy passwords). */
void l3ds_memzero(void *ptr, size_t len);

#endif
