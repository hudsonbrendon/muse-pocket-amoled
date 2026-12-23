/*
 * The Sec-MS-GEC value Microsoft Edge's read-aloud service asks for.
 *
 * SPDX-License-Identifier: LGPL-3.0-only
 * A C port of generate_sec_ms_gec_v2() in src/edge_tts/drm.py, edge-tts 7.4.2
 * (https://github.com/rany2/edge-tts), under the GNU Lesser General Public
 * License version 3: LICENSE and gpl-3.0.txt in this directory. This file is
 * not under the Apache License the rest of the project is.
 *
 * SHA-256 from a precomputed state (a 57-byte prefix), plus a CS64 checksum.
 * Checked against edge-tts's own output by esp32/tests/test_edge_tts.py.
 */
#include "edge_tts_core.h"
#include <stdio.h>
#include <string.h>
#define TRUSTED_CLIENT_TOKEN EDGE_TTS_CLIENT_TOKEN
#define WIN_EPOCH 11644473600ULL

static const uint32_t SHA_INITIAL[8] = {0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
                                        0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19};
static const uint32_t SHA_STATE[8] = {0xFD9FBEA2, 0x91243CE7, 0xBE499094, 0xCD2E1E0A,
                                      0x6C006F49, 0x04BD35AB, 0xFEB0A7E4, 0x03EFFBD2};
static const uint32_t SHA_SCHEDULE[14] = {0xEB24BF9E, 0x1558691F, 0xA0C09EE2, 0x0CFA32BA, 0xA622EE8C,
                                          0xD1DD9491, 0xC0DD25A0, 0xF9E70AB6, 0xF0C31573, 0x7058CE4E,
                                          0x7188E606, 0x00E5AB33, 0xD258B060, 0x72766564};
static const uint32_t K[64] = {
    0x428A2F98, 0x71374491, 0xB5C0FBCF, 0xE9B5DBA5, 0x3956C25B, 0x59F111F1, 0x923F82A4, 0xAB1C5ED5,
    0xD807AA98, 0x12835B01, 0x243185BE, 0x550C7DC3, 0x72BE5D74, 0x80DEB1FE, 0x9BDC06A7, 0xC19BF174,
    0xE49B69C1, 0xEFBE4786, 0x0FC19DC6, 0x240CA1CC, 0x2DE92C6F, 0x4A7484AA, 0x5CB0A9DC, 0x76F988DA,
    0x983E5152, 0xA831C66D, 0xB00327C8, 0xBF597FC7, 0xC6E00BF3, 0xD5A79147, 0x06CA6351, 0x14292967,
    0x27B70A85, 0x2E1B2138, 0x4D2C6DFC, 0x53380D13, 0x650A7354, 0x766A0ABB, 0x81C2C92E, 0x92722C85,
    0xA2BFE8A1, 0xA81A664B, 0xC24B8B70, 0xC76C51A3, 0xD192E819, 0xD6990624, 0xF40E3585, 0x106AA070,
    0x19A4C116, 0x1E376C08, 0x2748774C, 0x34B0BCB5, 0x391C0CB3, 0x4ED8AA4A, 0x5B9CCA4F, 0x682E6FF3,
    0x748F82EE, 0x78A5636F, 0x84C87814, 0x8CC70208, 0x90BEFFFA, 0xA4506CEB, 0xBEF9A3F7, 0xC67178F2};
#define SHA_ADJ 0xC9DC06A7u
#define SIGMA0_ADJ 0x059C0B80u
#define SIGMA1_ADJ 0x000B92C0u

static const uint32_t CS64_COEF[14][2] = {
    {0xE82E91B1, 0xB32700D0}, {0x44DE24C6, 0x88DFF51D}, {0x3BEB65BC, 0x29514038}, {0xC89C5933, 0xB328CBDF},
    {0x8D1EC211, 0xD405B4D5}, {0x314EF5D5, 0x26E55F3C}, {0xE92491B1, 0x607801C6}, {0xF0A5B9D5, 0x82B2C1FB},
    {0x06064CF3, 0xFA51A3DA}, {0xDA79FA60, 0x207CC464}, {0xBED20560, 0x3C3C74F3}, {0x89F9C9F8, 0xD2D14B61},
    {0x35FA38C6, 0xBB04A2C1}, {0xCB49E3C6, 0xC5626167}};
#define CS64_FACTOR 0x82893933u
#define CS64_ADJ0 0xF2F90B1Au
#define CS64_ADJ1 0x0B1A0000u

static inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
static inline uint32_t rol16(uint32_t x) { return (x << 16) | (x >> 16); }
static inline uint32_t s0(uint32_t v) { return rotr(v, 7) ^ rotr(v, 18) ^ (v >> 3); }
static inline uint32_t s1(uint32_t v) { return rotr(v, 17) ^ rotr(v, 19) ^ (v >> 10); }
static inline uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static void expand(uint32_t w[64], int first) {
    for (int i = first; i < 64; i++) w[i] = s1(w[i - 2]) + w[i - 7] + s0(w[i - 15]) + w[i - 16];
}

// The standard SHA-256 rounds from `first` on (the initial state skips the first 14).
static void rounds(uint32_t st[8], const uint32_t w[64], int first, const uint32_t k[64]) {
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3], e = st[4], f = st[5], g = st[6], h = st[7];
    for (int i = first; i < 64; i++) {
        uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + (g ^ (e & (f ^ g))) + k[i] + w[i];
        uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) | (c & (a | b)));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    st[0] = a; st[1] = b; st[2] = c; st[3] = d; st[4] = e; st[5] = f; st[6] = g; st[7] = h;
}

static void sha_init(const uint8_t d7[7], uint32_t out[8]) {
    uint32_t w[64] = {0};
    w[14] = (uint32_t)d7[0] << 16 | d7[1] << 8 | d7[2];
    w[15] = be32(d7 + 3);
    for (int i = 16; i < 30; i++) {
        uint32_t v = SHA_SCHEDULE[i - 16];
        if (i - 2 >= 14) v += (i == 16) ? (s1(w[i - 2]) ^ SIGMA1_ADJ) : s1(w[i - 2]);
        if (i - 7 >= 14) v += w[i - 7];
        if (i - 15 >= 14) v += (i == 29) ? (s0(w[i - 15]) ^ SIGMA0_ADJ) : s0(w[i - 15]);
        w[i] = v;
    }
    w[30] = s1(w[28]) + w[23] + s0(w[15]) + w[14] + SHA_ADJ - K[14];
    expand(w, 31);
    uint32_t kb[64]; memcpy(kb, K, sizeof kb); kb[14] = SHA_ADJ;
    uint32_t st[8]; memcpy(st, SHA_STATE, sizeof st);
    rounds(st, w, 14, kb);
    for (int i = 0; i < 8; i++) out[i] = SHA_INITIAL[i] + st[i];
}

static void sha_digest(const uint8_t *data, size_t len, uint8_t out[32]) {
    uint32_t st[8]; sha_init(data, st);
    size_t total = 57 + len;
    size_t pad = (size_t)(((55 - (long)total) % 64 + 64) % 64);
    uint8_t buf[256];  // the data is ~50 bytes
    size_t n = 0;
    memcpy(buf, data + 7, len - 7); n = len - 7;
    buf[n++] = 0x80; memset(buf + n, 0, pad); n += pad;
    uint64_t bits = (uint64_t)total * 8;
    for (int i = 7; i >= 0; i--) buf[n++] = (uint8_t)(bits >> (8 * i));
    for (size_t off = 0; off < n; off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++) w[i] = be32(buf + off + 4 * i);
        expand(w, 16);
        uint32_t wk[8]; memcpy(wk, st, sizeof wk);
        rounds(wk, w, 0, K);
        for (int i = 0; i < 8; i++) st[i] += wk[i];
    }
    for (int i = 0; i < 8; i++) { out[4*i] = st[i] >> 24; out[4*i+1] = st[i] >> 16; out[4*i+2] = st[i] >> 8; out[4*i+3] = st[i]; }
}

static void cs64(const uint8_t *data, size_t len, const uint8_t dg[32], uint32_t res[2]) {
    uint32_t ka = (dg[0] | dg[1] << 8 | dg[2] << 16 | (uint32_t)dg[3] << 24) | 1;
    uint32_t kb = (dg[4] | dg[5] << 8 | dg[6] << 16 | (uint32_t)dg[7] << 24) | 1;
    uint32_t fac[2] = {ka * CS64_FACTOR, kb * CS64_FACTOR};
    uint32_t terms[96], offs[96]; size_t nt = 0;
    for (int i = 0; i < 14; i++) { terms[nt] = CS64_COEF[i][0] * fac[i % 2]; offs[nt] = CS64_COEF[i][1]; nt++; }
    // Little-endian words of "\0" + data, zero-padded to an even count.
    uint8_t tmp[256] = {0}; size_t tl = len + 1;
    memcpy(tmp + 1, data, len);
    size_t nw = (tl + 3) / 4; if (nw % 2) nw++;
    for (size_t i = 0; i < nw; i++) {
        uint32_t wd = tmp[4*i] | tmp[4*i+1] << 8 | tmp[4*i+2] << 16 | (uint32_t)tmp[4*i+3] << 24;
        uint32_t term = wd * ((i % 2 == 0) ? ka : kb);
        uint32_t off = rol16(wd) * ((i % 2 == 0) ? 0xEF0569FBu : 0xC31713DBu);
        if (i == 0) { term += CS64_ADJ0 * fac[0]; off += CS64_ADJ1; }
        terms[nt] = term; offs[nt] = off; nt++;
    }
    uint32_t swap_acc = 0, swap_last = 0, state = 0, acc = 0;
    for (size_t i = 0; i < nt; i += 2) {
        uint32_t x = terms[i], y = terms[i + 1];
        uint32_t t = rol16(offs[i] + x), q = t * 0x76F50F34u;
        swap_acc += rol16(q) * 0xC3EFEA97u + q;
        t = rol16(offs[i + 1] + y); q = t * 0x1881CE3Cu;
        swap_last = rol16(q) * 0x35BD1EC9u + q;
        swap_acc += swap_last;
        state = state * ka + x;
        state = rol16(state) * 0xCF98B111u;
        state = rol16(state) * 0x87085B9Fu;
        state = rol16(state) * 0x12CEB96Du;
        state = rol16(state) * 0x257E1D83u;
        acc += state;
        t = state * kb + y;
        t = rol16(t) * 0xA27416F5u;
        t = rol16(t) * 0xD38396FFu;
        state = rol16(rol16(t) * 0x7C932B89u) * 0xBFA49F69u;
        acc += state;
    }
    res[0] = swap_last ^ state; res[1] = swap_acc ^ acc;
}

void edge_tts_sec_ms_gec(uint64_t unix_seconds, char out[82]) {
    uint64_t ticks = unix_seconds + WIN_EPOCH;
    ticks -= ticks % 300;
    ticks *= 10000000ULL;  // 100 ns
    char s[64];
    int n = snprintf(s, sizeof s, "%llu" TRUSTED_CLIENT_TOKEN, (unsigned long long)ticks);
    uint8_t dg[32]; uint32_t c[2];
    sha_digest((const uint8_t *)s, (size_t)n, dg);
    cs64((const uint8_t *)s, (size_t)n, dg, c);
    char *p = out;
    for (int i = 0; i < 2; i++)
        for (int b = 0; b < 4; b++) p += sprintf(p, "%02X", (unsigned)((c[i] >> (8 * b)) & 0xff));
    *p++ = '-';
    for (int i = 0; i < 32; i++) p += sprintf(p, "%02X", dg[i]);
}
