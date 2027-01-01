#pragma once

#include <bearssl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TLS13_RECORD_MAX (16384 + 256)
#define TLS13_WRITE_MAX 4096

enum tls13_error {
    TLS13_OK,
    TLS13_ERR_IO,
    TLS13_ERR_VERSION,
    TLS13_ERR_ALERT,
    TLS13_ERR_PROTOCOL,
    TLS13_ERR_DECRYPT,
    TLS13_ERR_SIGNATURE,
    TLS13_ERR_FINISHED,
    TLS13_ERR_MEMORY,
    TLS13_ERR_CERTIFICATE
};

struct tls13_io {
    void *context;
    int (*read)(void *context, unsigned char *data, size_t length);
    int (*write)(void *context, const unsigned char *data, size_t length);
};

struct tls13_trust {
    const br_x509_trust_anchor *anchors;
    size_t count;
    uint32_t days;
    uint32_t seconds;
};

struct tls13_keys {
    unsigned char secret[48];
    unsigned char key[32];
    unsigned char iv[12];
    uint64_t sequence;
};

struct tls13 {
    struct tls13_io io;
    enum tls13_error error;
    int detail;
    bool closed;
    bool encrypted_in;
    bool encrypted_out;
    uint16_t suite;
    const br_hash_class *hash;
    size_t hash_length;
    br_sha256_context transcript256;
    br_sha384_context transcript384;
    struct tls13_keys in;
    struct tls13_keys out;
    unsigned char *handshake;
    size_t handshake_start;
    size_t handshake_length;
    size_t handshake_capacity;
    unsigned char *data;
    size_t data_length;
    unsigned char record[5 + TLS13_RECORD_MAX];
    unsigned char output[5 + TLS13_WRITE_MAX + 17];
};

bool tls13_connect(struct tls13 *tls, const char *host, const struct tls13_io *io, const struct tls13_trust *trust,
                   const unsigned char seed[64]);
bool tls13_write(struct tls13 *tls, const void *data, size_t length);
long tls13_read(struct tls13 *tls, void *data, size_t length);
void tls13_free(struct tls13 *tls);
bool tls13_downgraded(const unsigned char server_random[32]);
