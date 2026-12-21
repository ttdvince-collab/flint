#include "dot11.h"
#include "wpa.h"

#ifndef WPA_HOSTED
#include "kernel.h"
#else
#include <string.h>
#endif

static void put16le(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static uint16_t get16le(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static void header(uint8_t *out, uint16_t control, const uint8_t a1[6], const uint8_t a2[6], const uint8_t a3[6])
{
    memset(out, 0, DOT11_HEADER);
    put16le(out, control);
    memcpy(out + 4, a1, 6);
    memcpy(out + 10, a2, 6);
    memcpy(out + 16, a3, 6);
}

size_t dot11_auth(uint8_t *out, const uint8_t own[6], const uint8_t bssid[6])
{
    header(out, 0x00b0, bssid, own, bssid);
    put16le(out + 24, 0);
    put16le(out + 26, 1);
    put16le(out + 28, 0);
    return 30;
}

size_t dot11_assoc_request(uint8_t *out, const uint8_t own[6], const uint8_t bssid[6], const char *ssid, bool rsn,
                           bool high_band, uint16_t capability)
{
    header(out, 0x0000, bssid, own, bssid);
    size_t at = 24;
    put16le(out + at, (uint16_t)((capability & 0x0430) | 0x0001));
    put16le(out + at + 2, 10);
    at += 4;
    size_t ssid_length = strlen(ssid);
    if (ssid_length > 32)
        ssid_length = 32;
    out[at++] = 0;
    out[at++] = (uint8_t)ssid_length;
    memcpy(out + at, ssid, ssid_length);
    at += ssid_length;
    if (high_band) {
        static const uint8_t rates[] = { 0x01, 0x08, 0x8c, 0x12, 0x98, 0x24, 0xb0, 0x48, 0x60, 0x6c };
        memcpy(out + at, rates, sizeof(rates));
        at += sizeof(rates);
    } else {
        static const uint8_t rates[] = { 0x01, 0x08, 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24,
                                         0x32, 0x04, 0x30, 0x48, 0x60, 0x6c };
        memcpy(out + at, rates, sizeof(rates));
        at += sizeof(rates);
    }
    if (rsn) {
        memcpy(out + at, wpa_rsn_ie, WPA_RSN_IE_LENGTH);
        at += WPA_RSN_IE_LENGTH;
    }
    return at;
}

size_t dot11_from_ethernet(uint8_t *out, const uint8_t *frame, size_t length, const uint8_t own[6],
                           const uint8_t bssid[6], bool qos)
{
    if (length < 14)
        return 0;
    const uint8_t *destination = frame;
    const uint8_t *source = frame + 6;
    header(out, qos ? 0x0188 : 0x0108, bssid, source, destination);
    (void)own;
    size_t at = 24;
    if (qos) {
        out[at++] = 0;
        out[at++] = 0;
    }
    static const uint8_t snap[6] = { 0xaa, 0xaa, 0x03, 0x00, 0x00, 0x00 };
    memcpy(out + at, snap, 6);
    at += 6;
    memcpy(out + at, frame + 12, length - 12);
    return at + length - 12;
}

size_t dot11_to_ethernet(uint8_t *out, size_t size, const uint8_t *frame, size_t length, size_t crypto_header)
{
    if (length < 24)
        return 0;
    uint16_t control = get16le(frame);
    if ((control & 0x000c) != 0x0008)
        return 0;
    bool from_ds = (control & 0x0200) != 0;
    bool to_ds = (control & 0x0100) != 0;
    if (!from_ds || to_ds)
        return 0;
    size_t at = 24;
    if (control & 0x0080)
        at += 2;
    if (control & 0x4000)
        at += crypto_header;
    if (at + 8 > length)
        return 0;
    const uint8_t *body = frame + at;
    size_t body_length = length - at;
    if (!(body[0] == 0xaa && body[1] == 0xaa && body[2] == 0x03 && body[3] == 0 && body[4] == 0 &&
          (body[5] == 0 || body[5] == 0xf8)))
        return 0;
    size_t total = 12 + body_length - 6;
    if (total > size)
        return 0;
    memcpy(out, frame + 4, 6);
    memcpy(out + 6, frame + 16, 6);
    memcpy(out + 12, body + 6, body_length - 6);
    return total;
}

int dot11_auth_status(const uint8_t *frame, size_t length)
{
    if (length < 30 || (get16le(frame) & 0x00fc) != 0x00b0)
        return -1;
    if (get16le(frame + 26) != 2)
        return -1;
    return get16le(frame + 28);
}

int dot11_assoc_status(const uint8_t *frame, size_t length, uint16_t *aid)
{
    if (length < 30)
        return -1;
    uint16_t control = get16le(frame) & 0x00fc;
    if (control != 0x0010 && control != 0x0030)
        return -1;
    *aid = get16le(frame + 28) & 0x3fff;
    return get16le(frame + 26);
}
