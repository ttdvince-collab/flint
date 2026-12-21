#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DOT11_HEADER 24

size_t dot11_auth(uint8_t *out, const uint8_t own[6], const uint8_t bssid[6]);
size_t dot11_assoc_request(uint8_t *out, const uint8_t own[6], const uint8_t bssid[6], const char *ssid, bool rsn,
                           bool high_band, uint16_t capability);
size_t dot11_from_ethernet(uint8_t *out, const uint8_t *frame, size_t length, const uint8_t own[6],
                           const uint8_t bssid[6], bool qos);
size_t dot11_to_ethernet(uint8_t *out, size_t size, const uint8_t *frame, size_t length, size_t crypto_header);
int dot11_auth_status(const uint8_t *frame, size_t length);
int dot11_assoc_status(const uint8_t *frame, size_t length, uint16_t *aid);
