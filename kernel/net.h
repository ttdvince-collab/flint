#pragma once

#include "kernel.h"

#define IP_PROTOCOL_TCP 6
#define IP_PROTOCOL_UDP 17
#define ETHERNET_HEADER 14
#define IP_HEADER 20
#define MAX_FRAME 1514
#define MAX_IP_PAYLOAD (MAX_FRAME - ETHERNET_HEADER - IP_HEADER)

static inline uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static inline uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static inline void put16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static inline void put32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

uint32_t checksum_add(uint32_t sum, const void *data, size_t length);
uint16_t checksum_finish(uint32_t sum);
uint32_t net_local_ip(void);
bool ip_send(uint32_t destination, uint8_t protocol, const uint8_t *payload, size_t length);
void tcp_receive(uint32_t source, const uint8_t *segment, size_t length);
void tcp_timer(void);
