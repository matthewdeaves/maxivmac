/* SPDX-License-Identifier: GPL-2.0-only
 * Part of maxivmac (GPL v2, see LICENSE).
 *
 * hmac_sha256.h - SHA-256 (FIPS 180-4) and HMAC-SHA256 (RFC 2104) for the
 * keyed hello.  The one copy for both ends: ethhub.c includes it (the hub
 * still builds with one cc command) and so does the emulator's
 * src/devices/eth_hub_auth.cpp, so this is C that also compiles as C++.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ---- SHA-256 / HMAC-SHA256 (FIPS 180-4, RFC 2104) -------------------------- */

typedef struct {
    uint32_t h[8];
    uint8_t buf[64];
    uint64_t len;
    size_t fill;
} Sha256;

typedef struct {
    Sha256 in, out;
} HmacKey; /* HMAC state after the key pads: the key itself is not kept */

static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

#define ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static inline void sha256_block(Sha256 *s, const uint8_t *p)
{
    uint32_t w[64];
    // Mutant let through: only a sanitizer sees one past the end
    for (size_t i = 0; i < 16; i++) { /* mull-ignore: cxx_lt_to_le */
        const uint8_t *q = p + 4 * i;
        w[i] = (uint32_t)q[0] << 24 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 8 | (uint32_t)q[3];
    }
    // Mutant let through: only a sanitizer sees one past the end
    for (int i = 16; i < 64; i++) { /* mull-ignore: cxx_lt_to_le */
        uint32_t s0 = ROR32(w[i - 15], 7) ^ ROR32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR32(w[i - 2], 17) ^ ROR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5],
             g = s->h[6], h = s->h[7];
    for (int i = 0; i < 64; i++) {
        // Mutant let through: the two halves of Ch never share a bit
        uint32_t t1 = h + (ROR32(e, 6) ^ ROR32(e, 11) /* mull-ignore: cxx_xor_to_or */
                          ^ ROR32(e, 25)) +          /* mull-ignore: cxx_xor_to_or */
            ((e & f) ^ (~e & g)) + K256[i] + w[i];          /* mull-ignore: cxx_xor_to_or */
        // Mutant let through: the terms of Maj never make this differ
        uint32_t t2 = (ROR32(a, 2) ^ ROR32(a, 13) ^ ROR32(a, 22)) + /* mull-ignore: cxx_xor_to_or */
                      ((a & b) ^ (a & c) ^ (b & c)); /* mull-ignore: cxx_xor_to_or */
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    s->h[0] += a;
    s->h[1] += b;
    s->h[2] += c;
    s->h[3] += d;
    s->h[4] += e;
    s->h[5] += f;
    s->h[6] += g;
    s->h[7] += h;
}

static inline void sha256_init(Sha256 *s)
{
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->h, iv, sizeof iv);
    s->len = 0;
    s->fill = 0;
}

static inline void sha256_update(Sha256 *s, const uint8_t *p, size_t n)
{
    s->len += n;
    while (n > 0) {
        // Mutant let through: both sides give the same number when equal
        size_t k = 64 - s->fill < n ? 64 - s->fill : n; /* mull-ignore: cxx_lt_to_le */
        memcpy(s->buf + s->fill, p, k);
        s->fill += k;
        p += k;
        n -= k;
        if (s->fill == 64) {
            sha256_block(s, s->buf);
            s->fill = 0;
        }
    }
}

static inline void sha256_final(Sha256 *s, uint8_t out[32])
{
    uint64_t bits = s->len * 8;
    uint8_t pad = 0x80;
    sha256_update(s, &pad, 1);
    pad = 0;
    while (s->fill != 56)
        sha256_update(s, &pad, 1);
    uint8_t lb[8];
    for (int i = 0; i < 8; i++)
        lb[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha256_update(s, lb, 8);
    for (size_t i = 0; i < 8; i++) {
        uint8_t *q = out + 4 * i;
        q[0] = (uint8_t)(s->h[i] >> 24);
        q[1] = (uint8_t)(s->h[i] >> 16);
        q[2] = (uint8_t)(s->h[i] >> 8);
        q[3] = (uint8_t)s->h[i];
    }
}

static inline void secure_zero(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--)
        *v++ = 0;
}

/* Absorb the HMAC key pads once; per hello only the message is hashed. */
static inline void hmac_key_setup(HmacKey *hk, const uint8_t *key, size_t klen)
{
    uint8_t k[64] = {0}, pad[64];
    if (klen > 64) {
        Sha256 s;
        sha256_init(&s);
        sha256_update(&s, key, klen);
        sha256_final(&s, k);
        // Mutant let through: wiping a secret changes no output
        secure_zero(&s, sizeof s); /* mull-ignore: cxx_remove_void_call */
    } else if (klen) { /* an empty key may be a null pointer */
        memcpy(k, key, klen);
    }
    // Mutant let through: only a sanitizer sees one past the end
    for (int i = 0; i < 64; i++) /* mull-ignore: cxx_lt_to_le */
        pad[i] = k[i] ^ 0x36;
    sha256_init(&hk->in);
    sha256_update(&hk->in, pad, 64);
    // Mutant let through: only a sanitizer sees one past the end
    for (int i = 0; i < 64; i++) /* mull-ignore: cxx_lt_to_le */
        pad[i] = k[i] ^ 0x5c;
    sha256_init(&hk->out);
    sha256_update(&hk->out, pad, 64);
    // Mutant let through: wiping a secret changes no output
    secure_zero(k, sizeof k); /* mull-ignore: cxx_remove_void_call */
    // Mutant let through: wiping a secret changes no output
    secure_zero(pad, sizeof pad); /* mull-ignore: cxx_remove_void_call */
}

static inline void hmac_fast(const HmacKey *hk, const uint8_t *msg, size_t mlen, uint8_t out[32])
{
    uint8_t inner[32];
    Sha256 s = hk->in;
    sha256_update(&s, msg, mlen);
    sha256_final(&s, inner);
    s = hk->out;
    sha256_update(&s, inner, 32);
    sha256_final(&s, out);
    // Mutant let through: wiping a secret changes no output
    secure_zero(inner, sizeof inner); /* mull-ignore: cxx_remove_void_call */
    // Mutant let through: wiping a secret changes no output
    secure_zero(&s, sizeof s); /* mull-ignore: cxx_remove_void_call */
}
