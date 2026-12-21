#include "wpa.h"

#ifndef WPA_HOSTED
#include "kernel.h"
#else
#include <string.h>
#endif

static uint32_t rotl(uint32_t value, int bits)
{
    return value << bits | value >> (32 - bits);
}

static void sha1_block(uint32_t state[5], const uint8_t block[64])
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)block[i * 4] << 24 | (uint32_t)block[i * 4 + 1] << 16 | (uint32_t)block[i * 4 + 2] << 8 |
               block[i * 4 + 3];
    for (int i = 16; i < 80; i++)
        w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5a827999;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8f1bbcdc;
        } else {
            f = b ^ c ^ d;
            k = 0xca62c1d6;
        }
        uint32_t t = rotl(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rotl(b, 30);
        b = a;
        a = t;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

struct sha1 {
    uint32_t state[5];
    uint8_t buffer[64];
    uint64_t length;
    size_t used;
};

static void sha1_start(struct sha1 *s)
{
    s->state[0] = 0x67452301;
    s->state[1] = 0xefcdab89;
    s->state[2] = 0x98badcfe;
    s->state[3] = 0x10325476;
    s->state[4] = 0xc3d2e1f0;
    s->length = 0;
    s->used = 0;
}

static void sha1_add(struct sha1 *s, const uint8_t *data, size_t length)
{
    s->length += length;
    while (length) {
        size_t take = 64 - s->used < length ? 64 - s->used : length;
        memcpy(s->buffer + s->used, data, take);
        s->used += take;
        data += take;
        length -= take;
        if (s->used == 64) {
            sha1_block(s->state, s->buffer);
            s->used = 0;
        }
    }
}

static void sha1_finish(struct sha1 *s, uint8_t out[20])
{
    uint64_t bits = s->length * 8;
    uint8_t pad = 0x80;
    sha1_add(s, &pad, 1);
    uint8_t zero = 0;
    while (s->used != 56)
        sha1_add(s, &zero, 1);
    uint8_t length[8];
    for (int i = 0; i < 8; i++)
        length[i] = (uint8_t)(bits >> (56 - i * 8));
    sha1_add(s, length, 8);
    for (int i = 0; i < 5; i++) {
        out[i * 4] = (uint8_t)(s->state[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(s->state[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(s->state[i] >> 8);
        out[i * 4 + 3] = (uint8_t)s->state[i];
    }
}

void wpa_hmac_sha1(const uint8_t *key, size_t key_length, const uint8_t *data, size_t length, uint8_t out[20])
{
    uint8_t block[64];
    memset(block, 0, sizeof(block));
    if (key_length > 64) {
        struct sha1 s;
        sha1_start(&s);
        sha1_add(&s, key, key_length);
        sha1_finish(&s, block);
    } else {
        memcpy(block, key, key_length);
    }
    uint8_t pad[64];
    for (int i = 0; i < 64; i++)
        pad[i] = block[i] ^ 0x36;
    struct sha1 inner;
    sha1_start(&inner);
    sha1_add(&inner, pad, 64);
    sha1_add(&inner, data, length);
    uint8_t digest[20];
    sha1_finish(&inner, digest);
    for (int i = 0; i < 64; i++)
        pad[i] = block[i] ^ 0x5c;
    struct sha1 outer;
    sha1_start(&outer);
    sha1_add(&outer, pad, 64);
    sha1_add(&outer, digest, 20);
    sha1_finish(&outer, out);
}

void wpa_psk(const char *passphrase, const uint8_t *ssid, size_t ssid_length, uint8_t psk[32])
{
    size_t pass_length = strlen(passphrase);
    for (int block = 1; block <= 2; block++) {
        uint8_t salt[36];
        memcpy(salt, ssid, ssid_length);
        salt[ssid_length] = 0;
        salt[ssid_length + 1] = 0;
        salt[ssid_length + 2] = 0;
        salt[ssid_length + 3] = (uint8_t)block;
        uint8_t u[20], t[20];
        wpa_hmac_sha1((const uint8_t *)passphrase, pass_length, salt, ssid_length + 4, u);
        memcpy(t, u, 20);
        for (int i = 1; i < 4096; i++) {
            wpa_hmac_sha1((const uint8_t *)passphrase, pass_length, u, 20, u);
            for (int j = 0; j < 20; j++)
                t[j] ^= u[j];
        }
        memcpy(psk + (block - 1) * 20, t, block == 1 ? 20 : 12);
    }
}

void wpa_prf(const uint8_t *key, size_t key_length, const char *label, const uint8_t *data, size_t length,
             uint8_t *out, size_t out_length)
{
    size_t label_length = strlen(label);
    uint8_t input[256];
    if (label_length + 1 + length + 1 > sizeof(input))
        return;
    memcpy(input, label, label_length);
    input[label_length] = 0;
    memcpy(input + label_length + 1, data, length);
    size_t produced = 0;
    for (uint8_t counter = 0; produced < out_length; counter++) {
        input[label_length + 1 + length] = counter;
        uint8_t digest[20];
        wpa_hmac_sha1(key, key_length, input, label_length + 2 + length, digest);
        size_t take = out_length - produced < 20 ? out_length - produced : 20;
        memcpy(out + produced, digest, take);
        produced += take;
    }
}

static const uint8_t sbox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76, 0xca, 0x82, 0xc9,
    0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0, 0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f,
    0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15, 0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07,
    0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75, 0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3,
    0x29, 0xe3, 0x2f, 0x84, 0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58,
    0xcf, 0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8, 0x51, 0xa3,
    0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2, 0xcd, 0x0c, 0x13, 0xec, 0x5f,
    0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73, 0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88,
    0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb, 0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac,
    0x62, 0x91, 0x95, 0xe4, 0x79, 0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a,
    0xae, 0x08, 0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a, 0x70,
    0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e, 0xe1, 0xf8, 0x98, 0x11,
    0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf, 0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42,
    0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

static uint8_t xtime(uint8_t value)
{
    return (uint8_t)(value << 1 ^ (value & 0x80 ? 0x1b : 0));
}

static uint8_t multiply(uint8_t a, uint8_t b)
{
    uint8_t result = 0;
    while (b) {
        if (b & 1)
            result ^= a;
        a = xtime(a);
        b >>= 1;
    }
    return result;
}

static void expand_key(const uint8_t key[16], uint8_t round_keys[176])
{
    memcpy(round_keys, key, 16);
    uint8_t rcon = 1;
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4];
        memcpy(t, round_keys + i - 4, 4);
        if (i % 16 == 0) {
            uint8_t first = t[0];
            t[0] = sbox[t[1]] ^ rcon;
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[first];
            rcon = xtime(rcon);
        }
        for (int j = 0; j < 4; j++)
            round_keys[i + j] = round_keys[i - 16 + j] ^ t[j];
    }
}

void wpa_aes_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
    uint8_t keys[176];
    expand_key(key, keys);
    uint8_t s[16];
    for (int i = 0; i < 16; i++)
        s[i] = in[i] ^ keys[i];
    for (int round = 1; round <= 10; round++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++)
            t[i] = sbox[s[(i + 4 * (i % 4)) % 16]];
        if (round < 10) {
            for (int c = 0; c < 4; c++) {
                uint8_t *col = t + c * 4;
                uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                col[0] = xtime(a0) ^ (xtime(a1) ^ a1) ^ a2 ^ a3;
                col[1] = a0 ^ xtime(a1) ^ (xtime(a2) ^ a2) ^ a3;
                col[2] = a0 ^ a1 ^ xtime(a2) ^ (xtime(a3) ^ a3);
                col[3] = (xtime(a0) ^ a0) ^ a1 ^ a2 ^ xtime(a3);
            }
        }
        for (int i = 0; i < 16; i++)
            s[i] = t[i] ^ keys[round * 16 + i];
    }
    memcpy(out, s, 16);
}

static uint8_t inverse_sbox(uint8_t value)
{
    for (int i = 0; i < 256; i++)
        if (sbox[i] == value)
            return (uint8_t)i;
    return 0;
}

void wpa_aes_decrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
    uint8_t keys[176];
    expand_key(key, keys);
    uint8_t s[16];
    for (int i = 0; i < 16; i++)
        s[i] = in[i] ^ keys[160 + i];
    for (int round = 9; round >= 0; round--) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++)
            t[(i + 4 * (i % 4)) % 16] = inverse_sbox(s[i]);
        for (int i = 0; i < 16; i++)
            t[i] ^= keys[round * 16 + i];
        if (round > 0) {
            for (int c = 0; c < 4; c++) {
                uint8_t *col = t + c * 4;
                uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                col[0] = multiply(a0, 14) ^ multiply(a1, 11) ^ multiply(a2, 13) ^ multiply(a3, 9);
                col[1] = multiply(a0, 9) ^ multiply(a1, 14) ^ multiply(a2, 11) ^ multiply(a3, 13);
                col[2] = multiply(a0, 13) ^ multiply(a1, 9) ^ multiply(a2, 14) ^ multiply(a3, 11);
                col[3] = multiply(a0, 11) ^ multiply(a1, 13) ^ multiply(a2, 9) ^ multiply(a3, 14);
            }
        }
        memcpy(s, t, 16);
    }
    memcpy(out, s, 16);
}

bool wpa_unwrap(const uint8_t kek[16], const uint8_t *wrapped, size_t length, uint8_t *out)
{
    if (length < 24 || length % 8)
        return false;
    size_t blocks = length / 8 - 1;
    uint8_t a[8];
    memcpy(a, wrapped, 8);
    memcpy(out, wrapped + 8, blocks * 8);
    for (int j = 5; j >= 0; j--) {
        for (size_t i = blocks; i >= 1; i--) {
            uint64_t t = (uint64_t)blocks * (uint64_t)j + i;
            uint8_t block[16];
            memcpy(block, a, 8);
            for (int k = 0; k < 8; k++)
                block[7 - k] ^= (uint8_t)(t >> (k * 8));
            memcpy(block + 8, out + (i - 1) * 8, 8);
            uint8_t plain[16];
            wpa_aes_decrypt(kek, block, plain);
            memcpy(a, plain, 8);
            memcpy(out + (i - 1) * 8, plain + 8, 8);
        }
    }
    for (int k = 0; k < 8; k++)
        if (a[k] != 0xa6)
            return false;
    return true;
}

static int compare_bytes(const uint8_t *a, const uint8_t *b, size_t length)
{
    for (size_t i = 0; i < length; i++)
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    return 0;
}

void wpa_ptk(const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6], const uint8_t anonce[32],
             const uint8_t snonce[32], uint8_t ptk[48])
{
    uint8_t data[76];
    bool aa_low = compare_bytes(aa, spa, 6) < 0;
    memcpy(data, aa_low ? aa : spa, 6);
    memcpy(data + 6, aa_low ? spa : aa, 6);
    bool anonce_low = compare_bytes(anonce, snonce, 32) < 0;
    memcpy(data + 12, anonce_low ? anonce : snonce, 32);
    memcpy(data + 44, anonce_low ? snonce : anonce, 32);
    wpa_prf(pmk, 32, "Pairwise key expansion", data, sizeof(data), ptk, 48);
}

const uint8_t wpa_rsn_ie[WPA_RSN_IE_LENGTH] = { 0x30, 0x14, 0x01, 0x00, 0x00, 0x0f, 0xac, 0x04, 0x01, 0x00, 0x00,
                                                 0x0f, 0xac, 0x04, 0x01, 0x00, 0x00, 0x0f, 0xac, 0x02, 0x00, 0x00 };

static uint16_t get16be(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static void put16be(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static bool rsn_is_psk(const uint8_t *ie, size_t length)
{
    if (length < 8)
        return false;
    size_t offset = 2 + 4;
    if (offset + 2 > length)
        return false;
    size_t pairwise = (size_t)(ie[offset] | ie[offset + 1] << 8);
    offset += 2 + pairwise * 4;
    if (offset + 2 > length)
        return false;
    size_t akms = (size_t)(ie[offset] | ie[offset + 1] << 8);
    offset += 2;
    for (size_t i = 0; i < akms && offset + 4 <= length; i++, offset += 4)
        if (ie[offset] == 0x00 && ie[offset + 1] == 0x0f && ie[offset + 2] == 0xac && ie[offset + 3] == 0x02)
            return true;
    return false;
}

bool wpa_parse_beacon(const uint8_t *body, size_t length, struct wpa_network *out)
{
    memset(out, 0, sizeof(*out));
    if (length < 12)
        return false;
    out->secure = (body[10] & 0x10) != 0;
    size_t offset = 12;
    bool have_ssid = false;
    while (offset + 2 <= length) {
        uint8_t id = body[offset];
        uint8_t size = body[offset + 1];
        if (offset + 2 + size > length)
            break;
        const uint8_t *value = body + offset + 2;
        if (id == 0 && !have_ssid) {
            int take = size < 32 ? size : 32;
            memcpy(out->ssid, value, (size_t)take);
            out->ssid[take] = 0;
            out->ssid_length = take;
            have_ssid = true;
        } else if (id == 3 && size >= 1) {
            out->channel = value[0];
        } else if (id == 48) {
            out->wpa2_psk = rsn_is_psk(value, size);
        }
        offset += 2 + (size_t)size;
    }
    return have_ssid;
}

void wpa_session_start(struct wpa_session *session, const char *passphrase, const uint8_t *ssid, size_t ssid_length,
                       const uint8_t own[6], const uint8_t peer[6], const uint8_t snonce[32])
{
    memset(session, 0, sizeof(*session));
    wpa_psk(passphrase, ssid, ssid_length, session->pmk);
    memcpy(session->own, own, 6);
    memcpy(session->peer, peer, 6);
    memcpy(session->snonce, snonce, 32);
}

#define KEY_INFO_VERSION 0x0007
#define KEY_INFO_PAIRWISE 0x0008
#define KEY_INFO_INSTALL 0x0040
#define KEY_INFO_ACK 0x0080
#define KEY_INFO_MIC 0x0100
#define KEY_INFO_SECURE 0x0200
#define KEY_INFO_ENCRYPTED 0x1000
#define EAPOL_HEADER 4
#define KEY_FRAME 95

static void sign(struct wpa_session *session, uint8_t *frame, size_t length)
{
    uint8_t *mic = frame + EAPOL_HEADER + 77;
    memset(mic, 0, 16);
    uint8_t digest[20];
    wpa_hmac_sha1(session->ptk, 16, frame, length, digest);
    memcpy(mic, digest, 16);
}

static bool verify(struct wpa_session *session, const uint8_t *frame, size_t length)
{
    uint8_t copy[512];
    if (length > sizeof(copy))
        return false;
    memcpy(copy, frame, length);
    memset(copy + EAPOL_HEADER + 77, 0, 16);
    uint8_t digest[20];
    wpa_hmac_sha1(session->ptk, 16, copy, length, digest);
    return compare_bytes(digest, frame + EAPOL_HEADER + 77, 16) == 0;
}

static size_t build_reply(struct wpa_session *session, const uint8_t *request, uint16_t info, const uint8_t *nonce,
                          const uint8_t *data, size_t data_length, uint8_t *reply, size_t size)
{
    size_t total = EAPOL_HEADER + KEY_FRAME + data_length;
    if (total > size)
        return 0;
    memset(reply, 0, total);
    reply[0] = request[0];
    reply[1] = 3;
    put16be(reply + 2, (uint16_t)(total - EAPOL_HEADER));
    uint8_t *key = reply + EAPOL_HEADER;
    key[0] = 2;
    put16be(key + 1, info);
    memcpy(key + 5, request + EAPOL_HEADER + 5, 8);
    if (nonce)
        memcpy(key + 13, nonce, 32);
    put16be(key + 93, (uint16_t)data_length);
    if (data_length)
        memcpy(key + 95, data, data_length);
    sign(session, reply, total);
    return total;
}

static void take_gtk(struct wpa_session *session, const uint8_t *data, size_t length)
{
    for (size_t offset = 0; offset + 2 <= length;) {
        uint8_t id = data[offset];
        uint8_t size = data[offset + 1];
        if (id == 0xdd && size >= 6 && offset + 2 + size <= length && data[offset + 2] == 0x00 &&
            data[offset + 3] == 0x0f && data[offset + 4] == 0xac && data[offset + 5] == 0x01) {
            int gtk_length = size - 6;
            if (gtk_length > 32)
                gtk_length = 32;
            session->gtk_index = data[offset + 6] & 3;
            memcpy(session->gtk, data + offset + 8, (size_t)gtk_length);
            session->gtk_length = gtk_length;
            return;
        }
        if (id == 0xdd && size == 0)
            return;
        offset += 2 + (size_t)size;
    }
}

int wpa_handle_eapol(struct wpa_session *session, const uint8_t *frame, size_t length, uint8_t *reply, size_t size)
{
    if (length < EAPOL_HEADER + KEY_FRAME || frame[1] != 3 || frame[EAPOL_HEADER] != 2)
        return -1;
    const uint8_t *key = frame + EAPOL_HEADER;
    uint16_t info = get16be(key + 1);
    uint16_t version = info & KEY_INFO_VERSION;
    if (version != 2)
        return -1;
    size_t data_length = get16be(key + 93);
    if (EAPOL_HEADER + KEY_FRAME + data_length > length)
        return -1;
    const uint8_t *data = key + 95;
    if ((info & KEY_INFO_PAIRWISE) && (info & KEY_INFO_ACK) && !(info & KEY_INFO_MIC)) {
        wpa_ptk(session->pmk, session->peer, session->own, key + 13, session->snonce, session->ptk);
        session->ptk_ready = true;
        return (int)build_reply(session, frame, version | KEY_INFO_PAIRWISE | KEY_INFO_MIC, session->snonce,
                                wpa_rsn_ie, sizeof(wpa_rsn_ie), reply, size);
    }
    if (!session->ptk_ready || !(info & KEY_INFO_MIC) || !verify(session, frame, length))
        return -1;
    if ((info & KEY_INFO_ENCRYPTED) && data_length >= 24) {
        uint8_t plain[256];
        if (data_length - 8 > sizeof(plain) || !wpa_unwrap(session->ptk + 16, data, data_length, plain))
            return -1;
        take_gtk(session, plain, data_length - 8);
    }
    if (info & KEY_INFO_PAIRWISE) {
        session->done = true;
        return (int)build_reply(session, frame, version | KEY_INFO_PAIRWISE | KEY_INFO_MIC | KEY_INFO_SECURE, 0, 0,
                                0, reply, size);
    }
    return (int)build_reply(session, frame, version | KEY_INFO_MIC | KEY_INFO_SECURE, 0, 0, 0, reply, size);
}
