#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void wpa_hmac_sha1(const uint8_t *key, size_t key_length, const uint8_t *data, size_t length, uint8_t out[20]);
void wpa_psk(const char *passphrase, const uint8_t *ssid, size_t ssid_length, uint8_t psk[32]);
void wpa_prf(const uint8_t *key, size_t key_length, const char *label, const uint8_t *data, size_t length,
             uint8_t *out, size_t out_length);
void wpa_aes_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
void wpa_aes_decrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
bool wpa_unwrap(const uint8_t kek[16], const uint8_t *wrapped, size_t length, uint8_t *out);
void wpa_ptk(const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6], const uint8_t anonce[32],
             const uint8_t snonce[32], uint8_t ptk[48]);

#define WPA_RSN_IE_LENGTH 22

struct wpa_session {
    uint8_t pmk[32];
    uint8_t own[6];
    uint8_t peer[6];
    uint8_t snonce[32];
    uint8_t ptk[48];
    uint8_t gtk[32];
    int gtk_length;
    int gtk_index;
    bool ptk_ready;
    bool done;
    uint64_t replay;
};

struct wpa_network {
    char ssid[33];
    int ssid_length;
    bool secure;
    bool wpa2_psk;
    int channel;
};

extern const uint8_t wpa_rsn_ie[WPA_RSN_IE_LENGTH];

bool wpa_parse_beacon(const uint8_t *body, size_t length, struct wpa_network *out);
void wpa_session_start(struct wpa_session *session, const char *passphrase, const uint8_t *ssid, size_t ssid_length,
                       const uint8_t own[6], const uint8_t peer[6], const uint8_t snonce[32]);
int wpa_handle_eapol(struct wpa_session *session, const uint8_t *frame, size_t length, uint8_t *reply, size_t size);
