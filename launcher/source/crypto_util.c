/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "crypto_util.h"

#include <stdio.h>
#include <string.h>

static inline uint32_t rotr32(uint32_t x, unsigned n)
{
	return (x >> n) | (x << (32u - n));
}

static inline uint32_t rotl32(uint32_t x, unsigned n)
{
	return (x << n) | (x >> (32u - n));
}

static inline uint32_t be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static const uint32_t sha256_k[64] = {
	0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
	0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
	0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
	0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
	0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
	0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
	0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
	0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
	0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
	0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
	0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
	0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
	0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
	0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
	0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
	0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static void sha256_transform(L3dsSha256Ctx *ctx, const uint8_t block[64])
{
	uint32_t w[64];
	for (int i = 0; i < 16; i++)
		w[i] = be32(block + i * 4);
	for (int i = 16; i < 64; i++) {
		uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}

	uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
	uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];
	for (int i = 0; i < 64; i++) {
		uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
		uint32_t ch = (e & f) ^ ((~e) & g);
		uint32_t t1 = h + S1 + ch + sha256_k[i] + w[i];
		uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
		uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
		uint32_t t2 = S0 + maj;
		h = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
	ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

void l3ds_sha256_init(L3dsSha256Ctx *ctx)
{
	ctx->state[0] = 0x6a09e667u; ctx->state[1] = 0xbb67ae85u;
	ctx->state[2] = 0x3c6ef372u; ctx->state[3] = 0xa54ff53au;
	ctx->state[4] = 0x510e527fu; ctx->state[5] = 0x9b05688cu;
	ctx->state[6] = 0x1f83d9abu; ctx->state[7] = 0x5be0cd19u;
	ctx->bitlen = 0;
	ctx->buflen = 0;
}

void l3ds_sha256_update(L3dsSha256Ctx *ctx, const void *data, size_t len)
{
	const uint8_t *p = (const uint8_t *)data;
	while (len > 0) {
		size_t take = 64 - ctx->buflen;
		if (take > len)
			take = len;
		memcpy(ctx->buf + ctx->buflen, p, take);
		ctx->buflen += take;
		ctx->bitlen += (uint64_t)take * 8u;
		p += take;
		len -= take;
		if (ctx->buflen == 64) {
			sha256_transform(ctx, ctx->buf);
			ctx->buflen = 0;
		}
	}
}

void l3ds_sha256_final(L3dsSha256Ctx *ctx, uint8_t out[L3DS_SHA256_LEN])
{
	ctx->buf[ctx->buflen++] = 0x80;
	if (ctx->buflen > 56) {
		memset(ctx->buf + ctx->buflen, 0, 64 - ctx->buflen);
		sha256_transform(ctx, ctx->buf);
		ctx->buflen = 0;
	}
	memset(ctx->buf + ctx->buflen, 0, 56 - ctx->buflen);
	put_be32(ctx->buf + 56, (uint32_t)(ctx->bitlen >> 32));
	put_be32(ctx->buf + 60, (uint32_t)(ctx->bitlen & 0xFFFFFFFFu));
	sha256_transform(ctx, ctx->buf);
	for (int i = 0; i < 8; i++)
		put_be32(out + i * 4, ctx->state[i]);
	l3ds_memzero(ctx, sizeof(*ctx));
}

void l3ds_sha256(const void *data, size_t len, uint8_t out[L3DS_SHA256_LEN])
{
	L3dsSha256Ctx ctx;
	l3ds_sha256_init(&ctx);
	l3ds_sha256_update(&ctx, data, len);
	l3ds_sha256_final(&ctx, out);
}

void l3ds_hex_encode(const uint8_t *in, size_t len, char *out)
{
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < len; i++) {
		out[i * 2] = hex[in[i] >> 4];
		out[i * 2 + 1] = hex[in[i] & 0x0F];
	}
	out[len * 2] = '\0';
}

int l3ds_sha256_file(const char *path, char hex_out[L3DS_SHA256_HEX_LEN],
		     size_t *size_out)
{
	static uint8_t buf[16384];
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	L3dsSha256Ctx ctx;
	l3ds_sha256_init(&ctx);
	size_t total = 0;
	for (;;) {
		size_t n = fread(buf, 1, sizeof(buf), f);
		if (n > 0) {
			l3ds_sha256_update(&ctx, buf, n);
			total += n;
		}
		if (n < sizeof(buf)) {
			if (ferror(f)) {
				fclose(f);
				return -1;
			}
			break;
		}
	}
	fclose(f);
	uint8_t digest[L3DS_SHA256_LEN];
	l3ds_sha256_final(&ctx, digest);
	l3ds_hex_encode(digest, sizeof(digest), hex_out);
	if (size_out)
		*size_out = total;
	return 0;
}

typedef struct {
	uint32_t state[5];
	uint64_t bitlen;
	uint8_t buf[64];
	size_t buflen;
} Sha1Ctx;

static void sha1_transform(Sha1Ctx *ctx, const uint8_t block[64])
{
	uint32_t w[80];
	for (int i = 0; i < 16; i++)
		w[i] = be32(block + i * 4);
	for (int i = 16; i < 80; i++)
		w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

	uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2];
	uint32_t d = ctx->state[3], e = ctx->state[4];
	for (int i = 0; i < 80; i++) {
		uint32_t f, k;
		if (i < 20) {
			f = (b & c) | ((~b) & d);
			k = 0x5A827999u;
		} else if (i < 40) {
			f = b ^ c ^ d;
			k = 0x6ED9EBA1u;
		} else if (i < 60) {
			f = (b & c) | (b & d) | (c & d);
			k = 0x8F1BBCDCu;
		} else {
			f = b ^ c ^ d;
			k = 0xCA62C1D6u;
		}
		uint32_t t = rotl32(a, 5) + f + e + k + w[i];
		e = d; d = c; c = rotl32(b, 30); b = a; a = t;
	}
	ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c;
	ctx->state[3] += d; ctx->state[4] += e;
}

static void sha1_init(Sha1Ctx *ctx)
{
	ctx->state[0] = 0x67452301u; ctx->state[1] = 0xEFCDAB89u;
	ctx->state[2] = 0x98BADCFEu; ctx->state[3] = 0x10325476u;
	ctx->state[4] = 0xC3D2E1F0u;
	ctx->bitlen = 0;
	ctx->buflen = 0;
}

static void sha1_update(Sha1Ctx *ctx, const uint8_t *p, size_t len)
{
	while (len > 0) {
		size_t take = 64 - ctx->buflen;
		if (take > len)
			take = len;
		memcpy(ctx->buf + ctx->buflen, p, take);
		ctx->buflen += take;
		ctx->bitlen += (uint64_t)take * 8u;
		p += take;
		len -= take;
		if (ctx->buflen == 64) {
			sha1_transform(ctx, ctx->buf);
			ctx->buflen = 0;
		}
	}
}

static void sha1_final(Sha1Ctx *ctx, uint8_t out[L3DS_SHA1_LEN])
{
	ctx->buf[ctx->buflen++] = 0x80;
	if (ctx->buflen > 56) {
		memset(ctx->buf + ctx->buflen, 0, 64 - ctx->buflen);
		sha1_transform(ctx, ctx->buf);
		ctx->buflen = 0;
	}
	memset(ctx->buf + ctx->buflen, 0, 56 - ctx->buflen);
	put_be32(ctx->buf + 56, (uint32_t)(ctx->bitlen >> 32));
	put_be32(ctx->buf + 60, (uint32_t)(ctx->bitlen & 0xFFFFFFFFu));
	sha1_transform(ctx, ctx->buf);
	for (int i = 0; i < 5; i++)
		put_be32(out + i * 4, ctx->state[i]);
	l3ds_memzero(ctx, sizeof(*ctx));
}

void l3ds_sha1(const void *data, size_t len, uint8_t out[L3DS_SHA1_LEN])
{
	Sha1Ctx ctx;
	sha1_init(&ctx);
	sha1_update(&ctx, (const uint8_t *)data, len);
	sha1_final(&ctx, out);
}

void l3ds_hmac_sha1(const uint8_t *key, size_t key_len,
		    const uint8_t *msg, size_t msg_len,
		    uint8_t out[L3DS_SHA1_LEN])
{
	uint8_t kpad[64];
	memset(kpad, 0, sizeof(kpad));
	if (key_len > 64)
		l3ds_sha1(key, key_len, kpad);
	else
		memcpy(kpad, key, key_len);

	uint8_t ipad[64], opad[64];
	for (int i = 0; i < 64; i++) {
		ipad[i] = kpad[i] ^ 0x36u;
		opad[i] = kpad[i] ^ 0x5Cu;
	}

	uint8_t inner[L3DS_SHA1_LEN];
	Sha1Ctx ctx;
	sha1_init(&ctx);
	sha1_update(&ctx, ipad, 64);
	sha1_update(&ctx, msg, msg_len);
	sha1_final(&ctx, inner);

	sha1_init(&ctx);
	sha1_update(&ctx, opad, 64);
	sha1_update(&ctx, inner, sizeof(inner));
	sha1_final(&ctx, out);

	l3ds_memzero(kpad, sizeof(kpad));
	l3ds_memzero(ipad, sizeof(ipad));
	l3ds_memzero(opad, sizeof(opad));
	l3ds_memzero(inner, sizeof(inner));
}

void l3ds_pbkdf2_sha1(const uint8_t *pass, size_t pass_len,
		      const uint8_t *salt, size_t salt_len,
		      unsigned int iterations,
		      uint8_t *out, size_t out_len)
{
	/* Stack buffer handles standard WPA SSID salt (<=32 bytes) cleanly. */
	uint8_t sb[128];
	if (salt_len + 4 > sizeof(sb) || iterations == 0) {
		memset(out, 0, out_len);
		return;
	}
	memcpy(sb, salt, salt_len);

	uint32_t block_idx = 1;
	size_t written = 0;
	while (written < out_len) {
		uint8_t u[L3DS_SHA1_LEN], t[L3DS_SHA1_LEN];
		put_be32(sb + salt_len, block_idx++);
		l3ds_hmac_sha1(pass, pass_len, sb, salt_len + 4, u);
		memcpy(t, u, sizeof(t));
		for (unsigned int it = 1; it < iterations; it++) {
			l3ds_hmac_sha1(pass, pass_len, u, sizeof(u), u);
			for (size_t j = 0; j < sizeof(t); j++)
				t[j] ^= u[j];
		}
		size_t take = out_len - written;
		if (take > sizeof(t))
			take = sizeof(t);
		memcpy(out + written, t, take);
		written += take;
		l3ds_memzero(u, sizeof(u));
		l3ds_memzero(t, sizeof(t));
	}
	l3ds_memzero(sb, sizeof(sb));
}

uint16_t l3ds_crc16_arc(const void *data, size_t len)
{
	const uint8_t *p = (const uint8_t *)data;
	uint16_t crc = 0x0000u;
	for (size_t i = 0; i < len; i++) {
		crc ^= (uint16_t)p[i];
		for (int b = 0; b < 8; b++) {
			if (crc & 1u)
				crc = (uint16_t)((crc >> 1) ^ 0xA001u);
			else
				crc = (uint16_t)(crc >> 1);
		}
	}
	return crc;
}

void l3ds_memzero(void *ptr, size_t len)
{
	volatile uint8_t *p = (volatile uint8_t *)ptr;
	while (len--)
		*p++ = 0;
}
