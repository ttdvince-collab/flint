#include "net.h"

#define ETHERTYPE_IP 0x0800
#define ETHERTYPE_ARP 0x0806
#define ARP_ENTRIES 16
#define DHCP_CLIENT_PORT 68
#define DHCP_SERVER_PORT 67
#define DNS_PORT 53
#define DNS_PORT_BASE 20000
#define DNS_PORT_COUNT 20000
#define DNS_CACHE 8
#define BROADCAST 0xffffffffu

enum dhcp_state { DHCP_OFF, DHCP_SELECTING, DHCP_REQUESTING, DHCP_BOUND };
enum dns_state { DNS_IDLE, DNS_PENDING, DNS_DONE, DNS_FAILED };

struct arp_entry {
    uint32_t ip;
    uint8_t mac[6];
};

struct dns_entry {
    char name[FLINT_NAME_MAX];
    uint32_t ip;
};

static struct flint_net_info config;
static struct nic nic;
static struct arp_entry arp_table[ARP_ENTRIES];
static int arp_next;
static enum dhcp_state dhcp_state;
static uint32_t dhcp_xid;
static uint32_t dhcp_offer;
static uint32_t dhcp_server;
static uint64_t dhcp_sent;
static struct dns_entry dns_cache[DNS_CACHE];
static int dns_cache_next;
static char dns_name[FLINT_NAME_MAX];
static enum dns_state dns_state;
static uint16_t dns_id;
static uint16_t dns_port;
static uint64_t dns_sent;
static int dns_tries;
static uint8_t receive_frame[2048];
static uint64_t bad_checksums;

uint32_t checksum_add(uint32_t sum, const void *data, size_t length)
{
    const uint8_t *bytes = data;
    for (size_t i = 0; i + 1 < length; i += 2)
        sum += get16(bytes + i);
    if (length & 1)
        sum += (uint32_t)bytes[length - 1] << 8;
    return sum;
}

uint16_t checksum_finish(uint32_t sum)
{
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)~sum;
}

uint32_t net_local_ip(void)
{
    return config.ip;
}

static void ethernet_send(const uint8_t destination[6], uint16_t type, const uint8_t *payload, size_t length)
{
    uint8_t frame[MAX_FRAME];
    if (length > MAX_FRAME - ETHERNET_HEADER)
        return;
    memcpy(frame, destination, 6);
    memcpy(frame + 6, config.mac, 6);
    put16(frame + 12, type);
    memcpy(frame + ETHERNET_HEADER, payload, length);
    nic.send(frame, ETHERNET_HEADER + length);
}

static void arp_learn(uint32_t ip, const uint8_t mac[6])
{
    for (int i = 0; i < ARP_ENTRIES; i++) {
        if (arp_table[i].ip == ip) {
            memcpy(arp_table[i].mac, mac, 6);
            return;
        }
    }
    arp_table[arp_next].ip = ip;
    memcpy(arp_table[arp_next].mac, mac, 6);
    arp_next = (arp_next + 1) % ARP_ENTRIES;
}

static const uint8_t *arp_lookup(uint32_t ip)
{
    for (int i = 0; i < ARP_ENTRIES; i++)
        if (arp_table[i].ip == ip && ip)
            return arp_table[i].mac;
    return 0;
}

static void arp_send(uint16_t operation, const uint8_t target_mac[6], uint32_t target_ip)
{
    static const uint8_t broadcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    uint8_t packet[28];
    put16(packet, 1);
    put16(packet + 2, ETHERTYPE_IP);
    packet[4] = 6;
    packet[5] = 4;
    put16(packet + 6, operation);
    memcpy(packet + 8, config.mac, 6);
    put32(packet + 14, config.ip);
    memcpy(packet + 18, target_mac ? target_mac : (const uint8_t[6]){ 0 }, 6);
    put32(packet + 24, target_ip);
    ethernet_send(target_mac ? target_mac : broadcast, ETHERTYPE_ARP, packet, sizeof(packet));
}

static void arp_receive(const uint8_t *packet, size_t length)
{
    if (length < 28 || get16(packet + 6) > 2)
        return;
    uint32_t sender_ip = get32(packet + 14);
    uint32_t target_ip = get32(packet + 24);
    if (sender_ip)
        arp_learn(sender_ip, packet + 8);
    if (get16(packet + 6) == 1 && config.ip && target_ip == config.ip)
        arp_send(2, packet + 8, sender_ip);
}

bool ip_send(uint32_t destination, uint8_t protocol, const uint8_t *payload, size_t length)
{
    static const uint8_t broadcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    static uint16_t identification;
    uint8_t packet[MAX_FRAME - ETHERNET_HEADER];
    if (length > MAX_IP_PAYLOAD)
        return false;
    const uint8_t *mac = broadcast;
    if (destination != BROADCAST) {
        bool local = (destination & config.netmask) == (config.ip & config.netmask);
        uint32_t hop = local ? destination : config.gateway;
        mac = arp_lookup(hop);
        if (!mac) {
            arp_send(1, 0, hop);
            return false;
        }
    }
    memset(packet, 0, IP_HEADER);
    packet[0] = 0x45;
    put16(packet + 2, (uint16_t)(IP_HEADER + length));
    put16(packet + 4, identification++);
    packet[8] = 64;
    packet[9] = protocol;
    put32(packet + 12, config.ip);
    put32(packet + 16, destination);
    put16(packet + 10, checksum_finish(checksum_add(0, packet, IP_HEADER)));
    memcpy(packet + IP_HEADER, payload, length);
    ethernet_send(mac, ETHERTYPE_IP, packet, IP_HEADER + length);
    return true;
}

static bool udp_send(uint32_t destination, uint16_t source_port, uint16_t destination_port, const uint8_t *data,
                     size_t length)
{
    uint8_t datagram[MAX_IP_PAYLOAD];
    if (length + 8 > sizeof(datagram))
        return false;
    put16(datagram, source_port);
    put16(datagram + 2, destination_port);
    put16(datagram + 4, (uint16_t)(length + 8));
    put16(datagram + 6, 0);
    memcpy(datagram + 8, data, length);
    return ip_send(destination, IP_PROTOCOL_UDP, datagram, length + 8);
}

static size_t dhcp_option(uint8_t *out, uint8_t code, const void *data, uint8_t length)
{
    out[0] = code;
    out[1] = length;
    memcpy(out + 2, data, length);
    return 2u + length;
}

static void dhcp_send(uint8_t type)
{
    uint8_t message[300];
    memset(message, 0, sizeof(message));
    message[0] = 1;
    message[1] = 1;
    message[2] = 6;
    put32(message + 4, dhcp_xid);
    put16(message + 10, 0x8000);
    memcpy(message + 28, config.mac, 6);
    put32(message + 236, 0x63825363);
    size_t at = 240;
    at += dhcp_option(message + at, 53, &type, 1);
    if (type == 3) {
        uint8_t ip[4];
        put32(ip, dhcp_offer);
        at += dhcp_option(message + at, 50, ip, 4);
        put32(ip, dhcp_server);
        at += dhcp_option(message + at, 54, ip, 4);
    }
    at += dhcp_option(message + at, 55, (const uint8_t[]){ 1, 3, 6 }, 3);
    message[at] = 255;
    dhcp_sent = timer_ticks();
    udp_send(BROADCAST, DHCP_CLIENT_PORT, DHCP_SERVER_PORT, message, sizeof(message));
}

static void dhcp_receive(const uint8_t *message, size_t length)
{
    if (length < 240 || message[0] != 2 || get32(message + 4) != dhcp_xid || get32(message + 236) != 0x63825363)
        return;
    uint8_t type = 0;
    uint32_t netmask = 0, router = 0, dns = 0, server = 0;
    for (size_t at = 240; at + 1 < length && message[at] != 255;) {
        uint8_t code = message[at];
        if (code == 0) {
            at++;
            continue;
        }
        uint8_t size = message[at + 1];
        const uint8_t *value = message + at + 2;
        if (at + 2 + size > length)
            break;
        if (code == 53 && size >= 1)
            type = value[0];
        else if (code == 1 && size >= 4)
            netmask = get32(value);
        else if (code == 3 && size >= 4)
            router = get32(value);
        else if (code == 6 && size >= 4)
            dns = get32(value);
        else if (code == 54 && size >= 4)
            server = get32(value);
        at += 2u + size;
    }
    if (type == 2 && dhcp_state == DHCP_SELECTING) {
        dhcp_offer = get32(message + 16);
        dhcp_server = server;
        dhcp_state = DHCP_REQUESTING;
        dhcp_send(3);
    } else if (type == 5 && dhcp_state == DHCP_REQUESTING) {
        config.ip = get32(message + 16);
        config.netmask = netmask ? netmask : 0xffffff00;
        config.gateway = router;
        config.dns = dns ? dns : router;
        config.configured = 1;
        dhcp_state = DHCP_BOUND;
        arp_send(1, 0, config.gateway);
        kprintf("net: dhcp gave %u.%u.%u.%u, gateway %u.%u.%u.%u, dns %u.%u.%u.%u\n", config.ip >> 24,
                (config.ip >> 16) & 255, (config.ip >> 8) & 255, config.ip & 255, config.gateway >> 24,
                (config.gateway >> 16) & 255, (config.gateway >> 8) & 255, config.gateway & 255, config.dns >> 24,
                (config.dns >> 16) & 255, (config.dns >> 8) & 255, config.dns & 255);
    }
}

static bool dns_valid_name(const char *name)
{
    size_t label = 0;
    for (const char *c = name; *c; c++) {
        if (*c != '.') {
            if (++label > 63)
                return false;
            continue;
        }
        if (!label)
            return false;
        label = 0;
    }
    return name[0] != 0;
}

static void dns_send(void)
{
    uint8_t query[FLINT_NAME_MAX + 32];
    memset(query, 0, 12);
    put16(query, dns_id);
    put16(query + 2, 0x0100);
    put16(query + 4, 1);
    size_t at = 12;
    const char *label = dns_name;
    while (*label) {
        const char *end = label;
        while (*end && *end != '.')
            end++;
        query[at++] = (uint8_t)(end - label);
        memcpy(query + at, label, (size_t)(end - label));
        at += (size_t)(end - label);
        label = *end ? end + 1 : end;
    }
    query[at++] = 0;
    put16(query + at, 1);
    put16(query + at + 2, 1);
    at += 4;
    dns_sent = timer_ticks();
    dns_tries++;
    udp_send(config.dns, dns_port, DNS_PORT, query, at);
}

static size_t skip_name(const uint8_t *message, size_t length, size_t at)
{
    while (at < length) {
        uint8_t size = message[at];
        if (size == 0)
            return at + 1;
        if ((size & 0xc0) == 0xc0)
            return at + 2;
        at += 1u + size;
    }
    return length;
}

static void dns_finish(uint32_t ip)
{
    dns_state = ip ? DNS_DONE : DNS_FAILED;
    if (!ip)
        return;
    str_copy(dns_cache[dns_cache_next].name, dns_name, FLINT_NAME_MAX);
    dns_cache[dns_cache_next].ip = ip;
    dns_cache_next = (dns_cache_next + 1) % DNS_CACHE;
}

static void dns_receive(const uint8_t *message, size_t length)
{
    if (dns_state != DNS_PENDING || length < 12 || get16(message) != dns_id || !(message[2] & 0x80))
        return;
    int answers = get16(message + 6);
    size_t at = skip_name(message, length, 12) + 4;
    for (int i = 0; i < answers && at + 10 <= length; i++) {
        at = skip_name(message, length, at);
        if (at + 10 > length)
            break;
        uint16_t type = get16(message + at);
        uint16_t data_length = get16(message + at + 8);
        at += 10;
        if (type == 1 && data_length == 4 && at + 4 <= length) {
            dns_finish(get32(message + at));
            return;
        }
        at += data_length;
    }
    dns_finish(0);
}

static void udp_receive(uint32_t source, const uint8_t *datagram, size_t length)
{
    if (length < 8)
        return;
    uint16_t port = get16(datagram + 2);
    size_t size = get16(datagram + 4);
    if (size < 8 || size > length)
        return;
    if (port == DHCP_CLIENT_PORT)
        dhcp_receive(datagram + 8, size - 8);
    else if (dns_state == DNS_PENDING && port == dns_port && source == config.dns && get16(datagram) == DNS_PORT)
        dns_receive(datagram + 8, size - 8);
}

static void ip_receive(const uint8_t *packet, size_t length)
{
    if (length < IP_HEADER || (packet[0] >> 4) != 4)
        return;
    size_t header = (size_t)(packet[0] & 15) * 4;
    size_t total = get16(packet + 2);
    if (header < IP_HEADER || total < header || total > length)
        return;
    if (get16(packet + 6) & 0x3fff)
        return;
    uint32_t destination = get32(packet + 16);
    if (config.ip && destination != config.ip && destination != BROADCAST)
        return;
    if (checksum_finish(checksum_add(0, packet, header)) != 0) {
        bad_checksums++;
        return;
    }
    if (packet[9] == IP_PROTOCOL_TCP || (packet[9] == IP_PROTOCOL_UDP && get16(packet + header + 6))) {
        uint32_t sum = checksum_add(0, packet + 12, 8);
        sum += packet[9];
        sum += (uint32_t)(total - header);
        sum = checksum_add(sum, packet + header, total - header);
        if (checksum_finish(sum) != 0) {
            bad_checksums++;
            if (bad_checksums == 1 || bad_checksums % 100 == 0)
                kprintf("net: dropped %u packets with damaged data\n", (unsigned)bad_checksums);
            return;
        }
    }
    if (packet[9] == IP_PROTOCOL_UDP)
        udp_receive(get32(packet + 12), packet + header, total - header);
    else if (packet[9] == IP_PROTOCOL_TCP && config.ip)
        tcp_receive(get32(packet + 12), packet + header, total - header);
}

static void start_dhcp(void)
{
    memset(arp_table, 0, sizeof(arp_table));
    random_fill((uint8_t *)&dhcp_xid, sizeof(dhcp_xid));
    dhcp_state = DHCP_SELECTING;
    dhcp_send(1);
}

bool net_attach(struct nic *card, const uint8_t mac[6])
{
    if (config.present && config.configured)
        return false;
    nic = *card;
    memcpy(config.mac, mac, 6);
    config.present = 1;
    config.configured = 0;
    config.ip = 0;
    str_copy(config.card, nic.name, sizeof(config.card));
    kprintf("net: %s at %x:%x:%x:%x:%x:%x, asking dhcp\n", nic.name, config.mac[0], config.mac[1], config.mac[2],
            config.mac[3], config.mac[4], config.mac[5]);
    start_dhcp();
    return true;
}

void net_detach(void)
{
    kprintf("net: %s went away\n", config.card);
    config.present = 0;
    config.configured = 0;
    config.ip = 0;
}

void net_init(void)
{
    if (config.present)
        return;
    if (!e1000_init(config.mac, &nic) && !rtl8169_init(config.mac, &nic)) {
        kprintf("net: no network card yet, plug in a phone with usb tethering to get online\n");
        return;
    }
    config.present = 1;
    str_copy(config.card, nic.name, sizeof(config.card));
    kprintf("net: %s at %x:%x:%x:%x:%x:%x, asking dhcp\n", nic.name, config.mac[0], config.mac[1], config.mac[2],
            config.mac[3], config.mac[4], config.mac[5]);
    start_dhcp();
}

static void net_timer(void)
{
    uint64_t now = timer_ticks();
    if (dhcp_state != DHCP_BOUND && now - dhcp_sent > TIMER_HZ * 2) {
        dhcp_state = DHCP_SELECTING;
        dhcp_send(1);
    }
    if (dns_state == DNS_PENDING && now - dns_sent > TIMER_HZ) {
        if (dns_tries >= 4)
            dns_finish(0);
        else
            dns_send();
    }
    tcp_timer();
}

void net_tick(void)
{
    if (!config.present)
        return;
    size_t length;
    while ((length = nic.receive(receive_frame, sizeof(receive_frame))) > 0) {
        if (length < ETHERNET_HEADER)
            continue;
        entropy_add(length ^ get32(receive_frame + length - 4));
        uint16_t type = get16(receive_frame + 12);
        if (type == ETHERTYPE_ARP)
            arp_receive(receive_frame + ETHERNET_HEADER, length - ETHERNET_HEADER);
        else if (type == ETHERTYPE_IP)
            ip_receive(receive_frame + ETHERNET_HEADER, length - ETHERNET_HEADER);
    }
    if (timer_ticks() % 50 == 0)
        net_timer();
}

void net_info(struct flint_net_info *info)
{
    *info = config;
}

static bool parse_address(const char *text, uint32_t *ip)
{
    uint32_t value = 0;
    for (int part = 0; part < 4; part++) {
        if (*text < '0' || *text > '9')
            return false;
        uint32_t number = 0;
        while (*text >= '0' && *text <= '9')
            number = number * 10 + (uint32_t)(*text++ - '0');
        if (number > 255 || (part < 3 && *text++ != '.'))
            return false;
        value = value << 8 | number;
    }
    *ip = value;
    return *text == 0;
}

int net_resolve(const char *name, uint32_t *ip)
{
    if (parse_address(name, ip))
        return 1;
    for (int i = 0; i < DNS_CACHE; i++) {
        if (dns_cache[i].ip && !strcmp(dns_cache[i].name, name)) {
            *ip = dns_cache[i].ip;
            return 1;
        }
    }
    if (!dns_valid_name(name))
        return -1;
    if (!config.configured)
        return config.present ? 0 : -1;
    if (!strcmp(dns_name, name) && dns_state == DNS_FAILED) {
        dns_state = DNS_IDLE;
        dns_name[0] = 0;
        return -1;
    }
    if (dns_state == DNS_PENDING)
        return 0;
    str_copy(dns_name, name, sizeof(dns_name));
    dns_state = DNS_PENDING;
    dns_tries = 0;
    uint16_t random[2];
    random_fill((uint8_t *)random, sizeof(random));
    dns_id = random[0];
    dns_port = (uint16_t)(DNS_PORT_BASE + random[1] % DNS_PORT_COUNT);
    dns_send();
    return 0;
}
