#include <stdlib.h>
#include <string.h>

#include "tls13.h"

#define RECORD_CHANGE_CIPHER 20
#define RECORD_ALERT 21
#define RECORD_HANDSHAKE 22
#define RECORD_DATA 23

#define CLIENT_HELLO 1
#define SERVER_HELLO 2
#define NEW_SESSION_TICKET 4
#define ENCRYPTED_EXTENSIONS 8
#define CERTIFICATE 11
#define CERTIFICATE_REQUEST 13
#define CERTIFICATE_VERIFY 15
#define FINISHED 20
#define KEY_UPDATE 24

#define SUITE_AES128 0x1301
#define SUITE_AES256 0x1302
#define SUITE_CHACHA20 0x1303

#define EXTENSION_SERVER_NAME 0
#define EXTENSION_GROUPS 10
#define EXTENSION_SIGNATURES 13
#define EXTENSION_VERSIONS 43
#define EXTENSION_KEY_SHARE 51

#define GROUP_P256 0x0017
#define GROUP_X25519 0x001d
#define P256_POINT 65
#define X25519_POINT 32

#define TAG_LENGTH 16
#define HASH_MAX 48
#define HANDSHAKE_LIMIT (256 * 1024)
#define EMPTY_RECORDS_MAX 32
#define RSA_MAX 512

struct key_pair {
    unsigned char storage[BR_EC_KBUF_PRIV_MAX_SIZE];
    unsigned char point[P256_POINT];
    br_ec_private_key key;
};

struct message {
    int type;
    const unsigned char *raw;
    size_t raw_length;
    const unsigned char *body;
    size_t length;
};

struct reader {
    const unsigned char *data;
    size_t left;
    bool failed;
};

static bool fail(struct tls13 *tls, enum tls13_error error, int detail)
{
    if (tls->error == TLS13_OK) {
        tls->error = error;
        tls->detail = detail;
    }
    return false;
}

static void put16(unsigned char *p, size_t value)
{
    p[0] = (unsigned char)(value >> 8);
    p[1] = (unsigned char)value;
}

static size_t get16(const unsigned char *p)
{
    return (size_t)p[0] << 8 | p[1];
}

static const unsigned char *take(struct reader *r, size_t length)
{
    if (r->failed || length > r->left) {
        r->failed = true;
        return 0;
    }
    const unsigned char *data = r->data;
    r->data += length;
    r->left -= length;
    return data;
}

static size_t take_number(struct reader *r, int bytes)
{
    const unsigned char *p = take(r, (size_t)bytes);
    size_t value = 0;
    for (int i = 0; p && i < bytes; i++)
        value = value << 8 | p[i];
    return value;
}

static struct reader take_block(struct reader *r, int length_bytes)
{
    size_t length = take_number(r, length_bytes);
    const unsigned char *data = take(r, length);
    return (struct reader){ data, data ? length : 0, r->failed };
}

static bool same_bytes(const unsigned char *a, const unsigned char *b, size_t length)
{
    unsigned char difference = 0;
    for (size_t i = 0; i < length; i++)
        difference |= a[i] ^ b[i];
    return difference == 0;
}

static void transcript_add(struct tls13 *tls, const void *data, size_t length)
{
    br_sha256_update(&tls->transcript256, data, length);
    br_sha384_update(&tls->transcript384, data, length);
}

static void transcript_hash(const struct tls13 *tls, unsigned char *out)
{
    if (tls->hash == &br_sha384_vtable)
        br_sha384_out(&tls->transcript384, out);
    else
        br_sha256_out(&tls->transcript256, out);
}

static void hmac(const struct tls13 *tls, const void *key, size_t key_length, const void *data, size_t length,
                 unsigned char *out)
{
    br_hmac_key_context key_context;
    br_hmac_context context;
    br_hmac_key_init(&key_context, tls->hash, key, key_length);
    br_hmac_init(&context, &key_context, 0);
    br_hmac_update(&context, data, length);
    br_hmac_out(&context, out);
}

static void expand(const struct tls13 *tls, const unsigned char *secret, const char *label,
                   const unsigned char *context, size_t context_length, unsigned char *out, size_t length)
{
    unsigned char info[2 + 1 + 32 + 1 + HASH_MAX + 1];
    unsigned char block[HASH_MAX];
    size_t label_length = strlen(label);
    size_t at = 0;
    put16(info, length);
    at += 2;
    info[at++] = (unsigned char)(6 + label_length);
    memcpy(info + at, "tls13 ", 6);
    at += 6;
    memcpy(info + at, label, label_length);
    at += label_length;
    info[at++] = (unsigned char)context_length;
    memcpy(info + at, context, context_length);
    at += context_length;
    info[at++] = 1;
    hmac(tls, secret, tls->hash_length, info, at, block);
    memcpy(out, block, length);
}

static void derive(const struct tls13 *tls, const unsigned char *secret, const char *label, unsigned char *out)
{
    unsigned char hash[HASH_MAX];
    transcript_hash(tls, hash);
    expand(tls, secret, label, hash, tls->hash_length, out, tls->hash_length);
}

static void next_stage(const struct tls13 *tls, unsigned char *secret, const unsigned char *input, size_t length)
{
    unsigned char empty[HASH_MAX];
    unsigned char salt[HASH_MAX];
    br_hash_compat_context context;
    tls->hash->init(&context.vtable);
    tls->hash->out(&context.vtable, empty);
    expand(tls, secret, "derived", empty, tls->hash_length, salt, tls->hash_length);
    hmac(tls, salt, tls->hash_length, input, length, secret);
}

static void load_keys(const struct tls13 *tls, struct tls13_keys *keys)
{
    size_t key_length = tls->suite == SUITE_AES128 ? 16 : 32;
    expand(tls, keys->secret, "key", 0, 0, keys->key, key_length);
    expand(tls, keys->secret, "iv", 0, 0, keys->iv, sizeof(keys->iv));
    keys->sequence = 0;
}

static void crypt_record(const struct tls13 *tls, struct tls13_keys *keys, const unsigned char header[5],
                         unsigned char *data, size_t length, unsigned char tag[TAG_LENGTH], bool encrypt)
{
    unsigned char nonce[12];
    memcpy(nonce, keys->iv, sizeof(nonce));
    for (int i = 0; i < 8; i++)
        nonce[11 - i] ^= (unsigned char)(keys->sequence >> (8 * i));
    keys->sequence++;
    if (tls->suite == SUITE_CHACHA20) {
        br_poly1305_ctmul_run(keys->key, nonce, data, length, header, 5, tag, br_chacha20_ct_run, encrypt);
        return;
    }
    br_aes_ct64_ctr_keys aes;
    br_gcm_context gcm;
    br_aes_ct64_ctr_init(&aes, keys->key, tls->suite == SUITE_AES128 ? 16 : 32);
    br_gcm_init(&gcm, &aes.vtable, br_ghash_ctmul64);
    br_gcm_reset(&gcm, nonce, sizeof(nonce));
    br_gcm_aad_inject(&gcm, header, 5);
    br_gcm_flip(&gcm);
    br_gcm_run(&gcm, encrypt, data, length);
    br_gcm_get_tag(&gcm, tag);
}

static bool write_all(struct tls13 *tls, const unsigned char *data, size_t length)
{
    while (length) {
        int count = tls->io.write(tls->io.context, data, length);
        if (count <= 0)
            return fail(tls, TLS13_ERR_IO, 0);
        data += count;
        length -= (size_t)count;
    }
    return true;
}

static bool write_record(struct tls13 *tls, int type, const unsigned char *data, size_t length)
{
    unsigned char *out = tls->output;
    memcpy(out + 5, data, length);
    out[1] = 3;
    out[2] = 3;
    if (!tls->encrypted_out) {
        out[0] = (unsigned char)type;
        put16(out + 3, length);
        return write_all(tls, out, 5 + length);
    }
    out[0] = RECORD_DATA;
    out[5 + length++] = (unsigned char)type;
    put16(out + 3, length + TAG_LENGTH);
    crypt_record(tls, &tls->out, out, out + 5, length, out + 5 + length, true);
    return write_all(tls, out, 5 + length + TAG_LENGTH);
}

static bool write_handshake(struct tls13 *tls, const unsigned char *data, size_t length)
{
    transcript_add(tls, data, length);
    return write_record(tls, RECORD_HANDSHAKE, data, length);
}

static void send_alert(struct tls13 *tls, int description)
{
    unsigned char alert[2] = { description ? 2 : 1, (unsigned char)description };
    write_record(tls, RECORD_ALERT, alert, sizeof(alert));
}

static bool read_all(struct tls13 *tls, unsigned char *data, size_t length)
{
    while (length) {
        int count = tls->io.read(tls->io.context, data, length);
        if (count <= 0)
            return fail(tls, TLS13_ERR_IO, 0);
        data += count;
        length -= (size_t)count;
    }
    return true;
}

static bool take_alert(struct tls13 *tls, const unsigned char *data, size_t length)
{
    if (length != 2)
        return fail(tls, TLS13_ERR_PROTOCOL, RECORD_ALERT);
    if (data[1] == 0) {
        tls->closed = true;
        return false;
    }
    return fail(tls, TLS13_ERR_ALERT, data[1]);
}

static bool read_record(struct tls13 *tls, int *type, unsigned char **data, size_t *length)
{
    unsigned char *header = tls->record;
    unsigned char *body = header + 5;
    for (int skipped = 0; skipped < EMPTY_RECORDS_MAX; skipped++) {
        if (!read_all(tls, header, 5))
            return false;
        size_t size = get16(header + 3);
        size_t limit = tls->encrypted_in ? TLS13_RECORD_MAX : 16384;
        if (header[1] != 3 || size > limit)
            return fail(tls, TLS13_ERR_PROTOCOL, header[0]);
        if (!read_all(tls, body, size))
            return false;
        *type = header[0];
        if (*type == RECORD_CHANGE_CIPHER && size == 1 && body[0] == 1)
            continue;
        if (tls->encrypted_in) {
            unsigned char tag[TAG_LENGTH];
            if (*type != RECORD_DATA || size < TAG_LENGTH + 1)
                return fail(tls, TLS13_ERR_PROTOCOL, *type);
            size -= TAG_LENGTH;
            crypt_record(tls, &tls->in, header, body, size, tag, false);
            if (!same_bytes(tag, body + size, TAG_LENGTH))
                return fail(tls, TLS13_ERR_DECRYPT, 0);
            while (size && !body[size - 1])
                size--;
            if (!size)
                return fail(tls, TLS13_ERR_PROTOCOL, 0);
            *type = body[--size];
        }
        if (*type == RECORD_ALERT)
            return take_alert(tls, body, size);
        if (!size) {
            if (*type != RECORD_DATA)
                return fail(tls, TLS13_ERR_PROTOCOL, *type);
            continue;
        }
        *data = body;
        *length = size;
        return true;
    }
    return fail(tls, TLS13_ERR_PROTOCOL, 0);
}

static bool keep_handshake(struct tls13 *tls, const unsigned char *data, size_t length)
{
    if (tls->handshake_start) {
        memmove(tls->handshake, tls->handshake + tls->handshake_start, tls->handshake_length);
        tls->handshake_start = 0;
    }
    size_t needed = tls->handshake_length + length;
    if (needed > HANDSHAKE_LIMIT)
        return fail(tls, TLS13_ERR_PROTOCOL, RECORD_HANDSHAKE);
    if (needed > tls->handshake_capacity) {
        size_t capacity = needed * 2;
        unsigned char *grown = realloc(tls->handshake, capacity);
        if (!grown)
            return fail(tls, TLS13_ERR_MEMORY, 0);
        tls->handshake = grown;
        tls->handshake_capacity = capacity;
    }
    memcpy(tls->handshake + tls->handshake_length, data, length);
    tls->handshake_length = needed;
    return true;
}

static bool next_message(struct tls13 *tls, struct message *message)
{
    const unsigned char *raw = tls->handshake + tls->handshake_start;
    if (tls->handshake_length < 4)
        return false;
    size_t length = (size_t)raw[1] << 16 | get16(raw + 2);
    if (tls->handshake_length < 4 + length)
        return false;
    *message = (struct message){ raw[0], raw, 4 + length, raw + 4, length };
    tls->handshake_start += 4 + length;
    tls->handshake_length -= 4 + length;
    return true;
}

static bool read_message(struct tls13 *tls, struct message *message)
{
    while (!next_message(tls, message)) {
        int type;
        unsigned char *data;
        size_t length;
        if (!read_record(tls, &type, &data, &length))
            return fail(tls, TLS13_ERR_IO, 0);
        if (type != RECORD_HANDSHAKE)
            return fail(tls, TLS13_ERR_PROTOCOL, type);
        if (!keep_handshake(tls, data, length))
            return false;
    }
    return true;
}

static bool expect_message(struct tls13 *tls, struct message *message, int type)
{
    return read_message(tls, message) && (message->type == type || fail(tls, TLS13_ERR_PROTOCOL, message->type));
}

static bool make_key(struct key_pair *pair, const br_prng_class **random, int curve)
{
    const br_ec_impl *ec = br_ec_get_default();
    return br_ec_keygen(random, ec, &pair->key, pair->storage, curve) &&
           br_ec_compute_pub(ec, 0, pair->point, &pair->key);
}

static bool is_address(const char *host)
{
    for (; *host; host++)
        if (*host != '.' && *host != ':' && (*host < '0' || *host > '9'))
            return false;
    return true;
}

static size_t extension(unsigned char *out, int type, const void *data, size_t length)
{
    put16(out, (size_t)type);
    put16(out + 2, length);
    memcpy(out + 4, data, length);
    return 4 + length;
}

static bool send_client_hello(struct tls13 *tls, const char *host, const unsigned char session[32],
                              const unsigned char random[32], const struct key_pair *x25519, const struct key_pair *p256)
{
    static const unsigned char suites[] = { 0, 6, 0x13, 0x03, 0x13, 0x01, 0x13, 0x02 };
    static const unsigned char versions[] = { 2, 3, 4 };
    static const unsigned char groups[] = { 0, 4, 0x00, 0x1d, 0x00, 0x17 };
    static const unsigned char signatures[] = { 0,    16,   0x04, 0x03, 0x05, 0x03, 0x08, 0x04, 0x08,
                                                0x05, 0x08, 0x06, 0x04, 0x01, 0x05, 0x01, 0x06, 0x01 };
    unsigned char hello[1024];
    unsigned char block[300];
    size_t host_length = strlen(host);
    if (host_length > 253)
        return fail(tls, TLS13_ERR_PROTOCOL, CLIENT_HELLO);
    size_t at = 4;
    hello[at++] = 3;
    hello[at++] = 3;
    memcpy(hello + at, random, 32);
    at += 32;
    hello[at++] = 32;
    memcpy(hello + at, session, 32);
    at += 32;
    memcpy(hello + at, suites, sizeof(suites));
    at += sizeof(suites);
    hello[at++] = 1;
    hello[at++] = 0;
    size_t extensions = at;
    at += 2;
    if (!is_address(host)) {
        put16(block, host_length + 3);
        block[2] = 0;
        put16(block + 3, host_length);
        memcpy(block + 5, host, host_length);
        at += extension(hello + at, EXTENSION_SERVER_NAME, block, host_length + 5);
    }
    at += extension(hello + at, EXTENSION_VERSIONS, versions, sizeof(versions));
    at += extension(hello + at, EXTENSION_GROUPS, groups, sizeof(groups));
    at += extension(hello + at, EXTENSION_SIGNATURES, signatures, sizeof(signatures));
    size_t share = 2;
    put16(block + share, GROUP_X25519);
    put16(block + share + 2, X25519_POINT);
    memcpy(block + share + 4, x25519->point, X25519_POINT);
    share += 4 + X25519_POINT;
    put16(block + share, GROUP_P256);
    put16(block + share + 2, P256_POINT);
    memcpy(block + share + 4, p256->point, P256_POINT);
    share += 4 + P256_POINT;
    put16(block, share - 2);
    at += extension(hello + at, EXTENSION_KEY_SHARE, block, share);
    put16(hello + extensions, at - extensions - 2);
    hello[0] = CLIENT_HELLO;
    hello[1] = 0;
    put16(hello + 2, at - 4);
    return write_handshake(tls, hello, at);
}

static bool shared_secret(struct tls13 *tls, const struct key_pair *pair, struct reader share, unsigned char out[32])
{
    const br_ec_impl *ec = br_ec_get_default();
    unsigned char point[P256_POINT];
    size_t length = pair->key.curve == BR_EC_curve25519 ? X25519_POINT : P256_POINT;
    if (share.failed || share.left != length)
        return fail(tls, TLS13_ERR_PROTOCOL, EXTENSION_KEY_SHARE);
    memcpy(point, share.data, length);
    if (!ec->mul(point, length, pair->key.x, pair->key.xlen, pair->key.curve))
        return fail(tls, TLS13_ERR_PROTOCOL, EXTENSION_KEY_SHARE);
    size_t x_length;
    size_t x = ec->xoff(pair->key.curve, &x_length);
    static const unsigned char zero[32];
    if (x_length != 32 || same_bytes(point + x, zero, 32))
        return fail(tls, TLS13_ERR_PROTOCOL, EXTENSION_KEY_SHARE);
    memcpy(out, point + x, 32);
    return true;
}

static bool take_server_hello(struct tls13 *tls, const unsigned char session[32], const struct key_pair *x25519,
                              const struct key_pair *p256, unsigned char shared[32])
{
    static const unsigned char retry[32] = { 0xcf, 0x21, 0xad, 0x74, 0xe5, 0x9a, 0x61, 0x11, 0xbe, 0x1d, 0x8c,
                                             0x02, 0x1e, 0x65, 0xb8, 0x91, 0xc2, 0xa2, 0x11, 0x16, 0x7a, 0xbb,
                                             0x8c, 0x5e, 0x07, 0x9e, 0x09, 0xe2, 0xc8, 0xa8, 0x33, 0x9c };
    struct message message;
    if (!expect_message(tls, &message, SERVER_HELLO))
        return false;
    struct reader r = { message.body, message.length, false };
    size_t legacy_version = take_number(&r, 2);
    const unsigned char *random = take(&r, 32);
    struct reader echo = take_block(&r, 1);
    size_t suite = take_number(&r, 2);
    size_t compression = take_number(&r, 1);
    if (r.failed || legacy_version != 0x0303)
        return fail(tls, TLS13_ERR_VERSION, (int)legacy_version);
    struct reader extensions = { 0, 0, false };
    if (r.left)
        extensions = take_block(&r, 2);
    bool have_version = false;
    size_t group = 0;
    struct reader share = { 0, 0, true };
    while (extensions.left && !extensions.failed) {
        size_t type = take_number(&extensions, 2);
        struct reader value = take_block(&extensions, 2);
        if (type == EXTENSION_VERSIONS) {
            have_version = take_number(&value, 2) == 0x0304;
        } else if (type == EXTENSION_KEY_SHARE) {
            group = take_number(&value, 2);
            share = take_block(&value, 2);
        }
    }
    if (!have_version)
        return fail(tls, TLS13_ERR_VERSION, 0x0303);
    if (extensions.failed || r.left || compression || echo.left != 32 || memcmp(echo.data, session, 32) ||
        !memcmp(random, retry, 32) || tls->handshake_length)
        return fail(tls, TLS13_ERR_PROTOCOL, SERVER_HELLO);
    if (suite != SUITE_AES128 && suite != SUITE_AES256 && suite != SUITE_CHACHA20)
        return fail(tls, TLS13_ERR_PROTOCOL, (int)suite);
    tls->suite = (uint16_t)suite;
    tls->hash = suite == SUITE_AES256 ? &br_sha384_vtable : &br_sha256_vtable;
    tls->hash_length = suite == SUITE_AES256 ? 48 : 32;
    transcript_add(tls, message.raw, message.raw_length);
    if (group != GROUP_X25519 && group != GROUP_P256)
        return fail(tls, TLS13_ERR_PROTOCOL, EXTENSION_KEY_SHARE);
    return shared_secret(tls, group == GROUP_X25519 ? x25519 : p256, share, shared);
}

static bool check_chain(struct tls13 *tls, const struct message *message, const char *host,
                        const struct tls13_trust *trust, br_x509_minimal_context *x509)
{
    br_x509_minimal_init_full(x509, trust->anchors, trust->count);
    br_x509_minimal_set_time(x509, trust->days, trust->seconds);
    const br_x509_class **engine = &x509->vtable;
    struct reader r = { message->body, message->length, false };
    struct reader context = take_block(&r, 1);
    struct reader list = take_block(&r, 3);
    if (r.failed || context.left || r.left || !list.left)
        return fail(tls, TLS13_ERR_PROTOCOL, CERTIFICATE);
    (*engine)->start_chain(engine, host);
    while (list.left) {
        struct reader certificate = take_block(&list, 3);
        take_block(&list, 2);
        if (list.failed || !certificate.left)
            return fail(tls, TLS13_ERR_PROTOCOL, CERTIFICATE);
        (*engine)->start_cert(engine, (uint32_t)certificate.left);
        (*engine)->append(engine, certificate.data, certificate.left);
        (*engine)->end_cert(engine);
    }
    unsigned result = (*engine)->end_chain(engine);
    return result == 0 || fail(tls, TLS13_ERR_CERTIFICATE, (int)result);
}

static void mask_xor(const br_hash_class *hash, size_t hash_length, const unsigned char *seed, unsigned char *data,
                     size_t length)
{
    unsigned char block[64];
    for (uint32_t counter = 0; length; counter++) {
        unsigned char number[4] = { (unsigned char)(counter >> 24), (unsigned char)(counter >> 16),
                                    (unsigned char)(counter >> 8), (unsigned char)counter };
        br_hash_compat_context context;
        hash->init(&context.vtable);
        hash->update(&context.vtable, seed, hash_length);
        hash->update(&context.vtable, number, sizeof(number));
        hash->out(&context.vtable, block);
        size_t count = length < hash_length ? length : hash_length;
        for (size_t i = 0; i < count; i++)
            data[i] ^= block[i];
        data += count;
        length -= count;
    }
}

static bool verify_pss(const br_rsa_public_key *key, const br_hash_class *hash, size_t hash_length,
                       const unsigned char *digest, const unsigned char *signature, size_t length)
{
    unsigned char em[RSA_MAX];
    const unsigned char *n = key->n;
    size_t n_length = key->nlen;
    while (n_length && !*n) {
        n++;
        n_length--;
    }
    if (n_length < 256 || n_length > sizeof(em) || length != n_length)
        return false;
    memcpy(em, signature, length);
    if (!br_rsa_public_get_default()(em, length, key))
        return false;
    unsigned bits = (unsigned)n_length * 8;
    for (unsigned top = n[0]; !(top & 0x80); top <<= 1)
        bits--;
    bits--;
    unsigned char *encoded = em;
    size_t encoded_length = (bits + 7) / 8;
    if (encoded_length < n_length) {
        if (em[0])
            return false;
        encoded++;
    }
    unsigned char top_mask = (unsigned char)(0xff >> (8 * encoded_length - bits));
    if (encoded_length < 2 * hash_length + 2 || encoded[encoded_length - 1] != 0xbc || (encoded[0] & ~top_mask))
        return false;
    size_t block_length = encoded_length - hash_length - 1;
    const unsigned char *check = encoded + block_length;
    mask_xor(hash, hash_length, check, encoded, block_length);
    encoded[0] &= top_mask;
    size_t padding = block_length - hash_length - 1;
    for (size_t i = 0; i < padding; i++)
        if (encoded[i])
            return false;
    if (encoded[padding] != 1)
        return false;
    static const unsigned char zero[8];
    unsigned char expected[64];
    br_hash_compat_context context;
    hash->init(&context.vtable);
    hash->update(&context.vtable, zero, sizeof(zero));
    hash->update(&context.vtable, digest, hash_length);
    hash->update(&context.vtable, encoded + padding + 1, hash_length);
    hash->out(&context.vtable, expected);
    return same_bytes(expected, check, hash_length);
}

static bool check_signature(struct tls13 *tls, const struct message *message, const unsigned char *transcript,
                            br_x509_minimal_context *x509)
{
    static const char label[] = "TLS 1.3, server CertificateVerify";
    struct reader r = { message->body, message->length, false };
    size_t scheme = take_number(&r, 2);
    struct reader signature = take_block(&r, 2);
    if (r.failed || r.left)
        return fail(tls, TLS13_ERR_PROTOCOL, CERTIFICATE_VERIFY);
    const br_hash_class *hash;
    size_t hash_length;
    int curve = 0;
    switch (scheme) {
    case 0x0403:
        curve = BR_EC_secp256r1;
        __attribute__((fallthrough));
    case 0x0804:
        hash = &br_sha256_vtable;
        hash_length = 32;
        break;
    case 0x0503:
        curve = BR_EC_secp384r1;
        __attribute__((fallthrough));
    case 0x0805:
        hash = &br_sha384_vtable;
        hash_length = 48;
        break;
    case 0x0806:
        hash = &br_sha512_vtable;
        hash_length = 64;
        break;
    default:
        return fail(tls, TLS13_ERR_SIGNATURE, (int)scheme);
    }
    unsigned char spaces[64];
    unsigned char digest[64];
    memset(spaces, ' ', sizeof(spaces));
    br_hash_compat_context context;
    hash->init(&context.vtable);
    hash->update(&context.vtable, spaces, sizeof(spaces));
    hash->update(&context.vtable, label, sizeof(label));
    hash->update(&context.vtable, transcript, tls->hash_length);
    hash->out(&context.vtable, digest);
    unsigned usages = 0;
    const br_x509_pkey *key = x509->vtable->get_pkey(&x509->vtable, &usages);
    if (!key || !(usages & BR_KEYTYPE_SIGN))
        return fail(tls, TLS13_ERR_SIGNATURE, (int)scheme);
    bool valid;
    if (curve)
        valid = key->key_type == BR_KEYTYPE_EC && key->key.ec.curve == curve &&
                br_ecdsa_vrfy_asn1_get_default()(br_ec_get_default(), digest, hash_length, &key->key.ec,
                                                 signature.data, signature.left);
    else
        valid = key->key_type == BR_KEYTYPE_RSA &&
                verify_pss(&key->key.rsa, hash, hash_length, digest, signature.data, signature.left);
    return valid || fail(tls, TLS13_ERR_SIGNATURE, (int)scheme);
}

static void finished_mac(const struct tls13 *tls, const struct tls13_keys *keys, unsigned char *out)
{
    unsigned char key[HASH_MAX];
    unsigned char hash[HASH_MAX];
    expand(tls, keys->secret, "finished", 0, 0, key, tls->hash_length);
    transcript_hash(tls, hash);
    hmac(tls, key, tls->hash_length, hash, tls->hash_length, out);
}

static bool send_empty_certificate(struct tls13 *tls, const unsigned char *context, size_t context_length)
{
    unsigned char message[4 + 1 + 255 + 3];
    size_t length = 4 + context_length;
    message[0] = CERTIFICATE;
    message[1] = 0;
    put16(message + 2, length);
    message[4] = (unsigned char)context_length;
    memcpy(message + 5, context, context_length);
    memset(message + 5 + context_length, 0, 3);
    return write_handshake(tls, message, 4 + length);
}

static bool authenticate(struct tls13 *tls, const char *host, const struct tls13_trust *trust, bool *requested,
                         unsigned char *context, size_t *context_length)
{
    struct message message;
    if (!expect_message(tls, &message, ENCRYPTED_EXTENSIONS))
        return false;
    transcript_add(tls, message.raw, message.raw_length);
    if (!read_message(tls, &message))
        return false;
    if (message.type == CERTIFICATE_REQUEST) {
        struct reader r = { message.body, message.length, false };
        struct reader value = take_block(&r, 1);
        if (r.failed)
            return fail(tls, TLS13_ERR_PROTOCOL, CERTIFICATE_REQUEST);
        *requested = true;
        *context_length = value.left;
        memcpy(context, value.data, value.left);
        transcript_add(tls, message.raw, message.raw_length);
        if (!read_message(tls, &message))
            return false;
    }
    if (message.type != CERTIFICATE)
        return fail(tls, TLS13_ERR_PROTOCOL, message.type);
    br_x509_minimal_context x509;
    if (!check_chain(tls, &message, host, trust, &x509))
        return false;
    transcript_add(tls, message.raw, message.raw_length);
    unsigned char transcript[HASH_MAX];
    transcript_hash(tls, transcript);
    if (!expect_message(tls, &message, CERTIFICATE_VERIFY) || !check_signature(tls, &message, transcript, &x509))
        return false;
    transcript_add(tls, message.raw, message.raw_length);
    unsigned char expected[HASH_MAX];
    finished_mac(tls, &tls->in, expected);
    if (!expect_message(tls, &message, FINISHED))
        return false;
    if (message.length != tls->hash_length || !same_bytes(message.body, expected, tls->hash_length))
        return fail(tls, TLS13_ERR_FINISHED, 0);
    transcript_add(tls, message.raw, message.raw_length);
    return !tls->handshake_length || fail(tls, TLS13_ERR_PROTOCOL, FINISHED);
}

static bool handshake(struct tls13 *tls, const char *host, const struct tls13_trust *trust,
                      const unsigned char seed[64])
{
    br_hmac_drbg_context random;
    struct key_pair x25519;
    struct key_pair p256;
    unsigned char session[32];
    unsigned char hello_random[32];
    unsigned char shared[32];
    br_hmac_drbg_init(&random, &br_sha256_vtable, seed, 64);
    br_hmac_drbg_generate(&random, session, sizeof(session));
    br_hmac_drbg_generate(&random, hello_random, sizeof(hello_random));
    if (!make_key(&x25519, &random.vtable, BR_EC_curve25519) || !make_key(&p256, &random.vtable, BR_EC_secp256r1))
        return fail(tls, TLS13_ERR_PROTOCOL, CLIENT_HELLO);
    bool agreed = send_client_hello(tls, host, session, hello_random, &x25519, &p256) &&
                  take_server_hello(tls, session, &x25519, &p256, shared);
    memset(&x25519, 0, sizeof(x25519));
    memset(&p256, 0, sizeof(p256));
    if (!agreed)
        return false;

    static const unsigned char zero[HASH_MAX];
    unsigned char secret[HASH_MAX];
    hmac(tls, zero, tls->hash_length, zero, tls->hash_length, secret);
    next_stage(tls, secret, shared, sizeof(shared));
    memset(shared, 0, sizeof(shared));
    derive(tls, secret, "c hs traffic", tls->out.secret);
    derive(tls, secret, "s hs traffic", tls->in.secret);
    load_keys(tls, &tls->in);
    load_keys(tls, &tls->out);
    tls->encrypted_in = true;

    static const unsigned char change = 1;
    if (!write_record(tls, RECORD_CHANGE_CIPHER, &change, 1))
        return false;
    tls->encrypted_out = true;
    bool requested = false;
    unsigned char context[255];
    size_t context_length = 0;
    if (!authenticate(tls, host, trust, &requested, context, &context_length))
        return false;

    unsigned char client_secret[HASH_MAX];
    unsigned char server_secret[HASH_MAX];
    next_stage(tls, secret, zero, tls->hash_length);
    derive(tls, secret, "c ap traffic", client_secret);
    derive(tls, secret, "s ap traffic", server_secret);
    memset(secret, 0, sizeof(secret));
    if (requested && !send_empty_certificate(tls, context, context_length))
        return false;
    unsigned char finished[4 + HASH_MAX] = { FINISHED, 0, 0, (unsigned char)tls->hash_length };
    finished_mac(tls, &tls->out, finished + 4);
    if (!write_handshake(tls, finished, 4 + tls->hash_length))
        return false;
    memcpy(tls->out.secret, client_secret, sizeof(client_secret));
    memcpy(tls->in.secret, server_secret, sizeof(server_secret));
    load_keys(tls, &tls->in);
    load_keys(tls, &tls->out);
    return true;
}

bool tls13_connect(struct tls13 *tls, const char *host, const struct tls13_io *io, const struct tls13_trust *trust,
                   const unsigned char seed[64])
{
    memset(tls, 0, sizeof(*tls));
    tls->io = *io;
    br_sha256_init(&tls->transcript256);
    br_sha384_init(&tls->transcript384);
    if (handshake(tls, host, trust, seed))
        return true;
    if (tls->error != TLS13_ERR_IO && tls->error != TLS13_ERR_ALERT)
        send_alert(tls, tls->error == TLS13_ERR_CERTIFICATE ? 42 : tls->error == TLS13_ERR_VERSION ? 70 : 40);
    return false;
}

static void update_keys(struct tls13 *tls, struct tls13_keys *keys)
{
    unsigned char next[HASH_MAX];
    expand(tls, keys->secret, "traffic upd", 0, 0, next, tls->hash_length);
    memcpy(keys->secret, next, sizeof(next));
    load_keys(tls, keys);
}

static bool after_handshake(struct tls13 *tls, const unsigned char *data, size_t length)
{
    struct message message;
    if (!keep_handshake(tls, data, length))
        return false;
    while (next_message(tls, &message)) {
        if (message.type == NEW_SESSION_TICKET)
            continue;
        if (message.type != KEY_UPDATE || message.length != 1 || message.body[0] > 1 || tls->handshake_length)
            return fail(tls, TLS13_ERR_PROTOCOL, message.type);
        update_keys(tls, &tls->in);
        if (message.body[0]) {
            static const unsigned char reply[] = { KEY_UPDATE, 0, 0, 1, 0 };
            if (!write_record(tls, RECORD_HANDSHAKE, reply, sizeof(reply)))
                return false;
            update_keys(tls, &tls->out);
        }
    }
    return true;
}

bool tls13_write(struct tls13 *tls, const void *data, size_t length)
{
    const unsigned char *bytes = data;
    while (length) {
        size_t count = length < TLS13_WRITE_MAX ? length : TLS13_WRITE_MAX;
        if (tls->error != TLS13_OK || !write_record(tls, RECORD_DATA, bytes, count))
            return false;
        bytes += count;
        length -= count;
    }
    return true;
}

long tls13_read(struct tls13 *tls, void *data, size_t length)
{
    while (!tls->data_length) {
        int type;
        if (tls->closed)
            return 0;
        if (tls->error != TLS13_OK)
            return -1;
        unsigned char *bytes;
        size_t count;
        if (!read_record(tls, &type, &bytes, &count))
            continue;
        if (type == RECORD_DATA && !tls->handshake_length) {
            tls->data = bytes;
            tls->data_length = count;
        } else if (type != RECORD_HANDSHAKE) {
            fail(tls, TLS13_ERR_PROTOCOL, type);
        } else {
            after_handshake(tls, bytes, count);
        }
    }
    size_t count = length < tls->data_length ? length : tls->data_length;
    memcpy(data, tls->data, count);
    tls->data += count;
    tls->data_length -= count;
    return (long)count;
}

void tls13_free(struct tls13 *tls)
{
    free(tls->handshake);
    memset(tls, 0, sizeof(*tls));
}

bool tls13_downgraded(const unsigned char server_random[32])
{
    return !memcmp(server_random + 24, "DOWNGRD\1", 8) || !memcmp(server_random + 24, "DOWNGRD", 8);
}
