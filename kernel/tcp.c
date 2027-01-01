#include "net.h"

#define SOCKET_COUNT 8
#define RX_SIZE 65536
#define TX_SIZE 16384
#define MSS 1460
#define DEFAULT_MSS 536
#define MIN_MSS 64
#define TCP_HEADER 20
#define FLAG_FIN 0x01
#define FLAG_SYN 0x02
#define FLAG_RST 0x04
#define FLAG_PSH 0x08
#define FLAG_ACK 0x10
#define RETRANSMIT_TICKS ((uint64_t)TIMER_HZ / 2)
#define MAX_RETRIES 10
#define LINGER_TICKS (TIMER_HZ * 5)

struct tcp_socket {
    enum flint_tcp_state state;
    int owner;
    uint32_t remote_ip;
    uint16_t remote_port;
    uint16_t local_port;
    uint32_t send_unacked;
    uint32_t send_next;
    uint32_t receive_next;
    uint16_t peer_window;
    uint16_t mss;
    uint8_t *rx;
    size_t rx_start;
    size_t rx_count;
    uint8_t *tx;
    size_t tx_count;
    bool closing;
    bool fin_sent;
    bool peer_closed;
    uint64_t last_send;
    uint64_t closed_at;
    int retries;
};

static struct tcp_socket sockets[SOCKET_COUNT];
static uint16_t next_port = 49500;

static uint16_t receive_window(struct tcp_socket *s)
{
    size_t room = RX_SIZE - s->rx_count;
    return room > 0xffff ? 0xffff : (uint16_t)room;
}

static void send_segment(struct tcp_socket *s, uint8_t flags, uint32_t sequence, const uint8_t *data, size_t length)
{
    uint8_t segment[MAX_IP_PAYLOAD];
    size_t header = flags & FLAG_SYN ? TCP_HEADER + 4 : TCP_HEADER;
    memset(segment, 0, header);
    put16(segment, s->local_port);
    put16(segment + 2, s->remote_port);
    put32(segment + 4, sequence);
    put32(segment + 8, flags & FLAG_ACK ? s->receive_next : 0);
    segment[12] = (uint8_t)((header / 4) << 4);
    segment[13] = flags;
    put16(segment + 14, receive_window(s));
    if (flags & FLAG_SYN) {
        segment[20] = 2;
        segment[21] = 4;
        put16(segment + 22, MSS);
    }
    memcpy(segment + header, data, length);
    uint8_t pseudo[12];
    put32(pseudo, net_local_ip());
    put32(pseudo + 4, s->remote_ip);
    pseudo[8] = 0;
    pseudo[9] = IP_PROTOCOL_TCP;
    put16(pseudo + 10, (uint16_t)(header + length));
    uint32_t sum = checksum_add(checksum_add(0, pseudo, sizeof(pseudo)), segment, header + length);
    put16(segment + 16, checksum_finish(sum));
    ip_send(s->remote_ip, IP_PROTOCOL_TCP, segment, header + length);
}

static void send_ack(struct tcp_socket *s)
{
    send_segment(s, FLAG_ACK, s->send_next, 0, 0);
}

static void send_syn(struct tcp_socket *s)
{
    send_segment(s, FLAG_SYN, s->send_unacked, 0, 0);
    s->last_send = timer_ticks();
}

static void free_socket(struct tcp_socket *s)
{
    kfree(s->rx);
    kfree(s->tx);
    memset(s, 0, sizeof(*s));
}

static void transmit(struct tcp_socket *s)
{
    if (s->state != TCP_ESTABLISHED && s->state != TCP_CLOSE_WAIT && s->state != TCP_CLOSING)
        return;
    for (;;) {
        size_t in_flight = s->send_next - s->send_unacked;
        if (in_flight > s->tx_count)
            break;
        size_t unsent = s->tx_count - in_flight;
        size_t window = s->peer_window > in_flight ? s->peer_window - in_flight : 0;
        size_t length = unsent < s->mss ? unsent : s->mss;
        if (length > window)
            length = window;
        if (!length)
            break;
        send_segment(s, FLAG_ACK | FLAG_PSH, s->send_next, s->tx + in_flight, length);
        s->send_next += (uint32_t)length;
        s->last_send = timer_ticks();
    }
    if (s->closing && !s->fin_sent && s->send_next - s->send_unacked == s->tx_count) {
        send_segment(s, FLAG_FIN | FLAG_ACK, s->send_next, 0, 0);
        s->send_next++;
        s->fin_sent = true;
        s->last_send = timer_ticks();
    }
}

int tcp_connect(uint32_t ip, uint16_t port, int owner)
{
    if (!net_local_ip())
        return -1;
    for (int i = 0; i < SOCKET_COUNT; i++) {
        struct tcp_socket *s = &sockets[i];
        if (s->state != TCP_FREE)
            continue;
        s->rx = kmalloc(RX_SIZE);
        s->tx = kmalloc(TX_SIZE);
        if (!s->rx || !s->tx) {
            free_socket(s);
            return -1;
        }
        s->state = TCP_SYN_SENT;
        s->owner = owner;
        s->remote_ip = ip;
        s->remote_port = port;
        s->local_port = next_port++;
        if (next_port < 49500)
            next_port = 49500;
        s->mss = DEFAULT_MSS;
        random_fill((uint8_t *)&s->send_unacked, sizeof(s->send_unacked));
        s->send_next = s->send_unacked + 1;
        send_syn(s);
        return i;
    }
    return -1;
}

static struct tcp_socket *owned(int socket, int owner)
{
    if (socket < 0 || socket >= SOCKET_COUNT)
        return 0;
    struct tcp_socket *s = &sockets[socket];
    return s->state != TCP_FREE && s->owner == owner && !s->closing ? s : 0;
}

int tcp_status(int socket, int owner)
{
    struct tcp_socket *s = owned(socket, owner);
    return s ? (int)s->state : -1;
}

int64_t tcp_send(int socket, int owner, const void *data, size_t length)
{
    struct tcp_socket *s = owned(socket, owner);
    if (!s || s->state == TCP_RESET)
        return -1;
    if (s->state == TCP_SYN_SENT)
        return FLINT_AGAIN;
    size_t room = TX_SIZE - s->tx_count;
    if (length > room)
        length = room;
    if (!length)
        return FLINT_AGAIN;
    memcpy(s->tx + s->tx_count, data, length);
    s->tx_count += length;
    transmit(s);
    return (int64_t)length;
}

int64_t tcp_recv(int socket, int owner, void *buffer, size_t length)
{
    struct tcp_socket *s = owned(socket, owner);
    if (!s)
        return -1;
    if (!s->rx_count) {
        if (s->state == TCP_RESET)
            return -1;
        return s->peer_closed ? 0 : FLINT_AGAIN;
    }
    bool window_was_small = receive_window(s) < 2 * MSS;
    size_t count = length < s->rx_count ? length : s->rx_count;
    uint8_t *out = buffer;
    for (size_t i = 0; i < count; i++)
        out[i] = s->rx[(s->rx_start + i) % RX_SIZE];
    s->rx_start = (s->rx_start + count) % RX_SIZE;
    s->rx_count -= count;
    if (window_was_small && s->state != TCP_RESET)
        send_ack(s);
    return (int64_t)count;
}

int tcp_close(int socket, int owner)
{
    struct tcp_socket *s = owned(socket, owner);
    if (!s)
        return -1;
    if (s->state == TCP_ESTABLISHED || s->state == TCP_CLOSE_WAIT) {
        s->closing = true;
        s->state = TCP_CLOSING;
        s->closed_at = timer_ticks();
        transmit(s);
    } else {
        if (s->state == TCP_SYN_SENT)
            send_segment(s, FLAG_RST, s->send_next, 0, 0);
        free_socket(s);
    }
    return 0;
}

void tcp_release_owner(int owner)
{
    for (int i = 0; i < SOCKET_COUNT; i++)
        if (sockets[i].state != TCP_FREE && sockets[i].owner == owner && !sockets[i].closing)
            tcp_close(i, owner);
}

static void accept_data(struct tcp_socket *s, uint32_t sequence, const uint8_t *data, size_t length, bool fin)
{
    uint32_t behind = s->receive_next - sequence;
    if (behind && behind <= length) {
        data += behind;
        length -= behind;
        sequence = s->receive_next;
    }
    if (sequence != s->receive_next) {
        if (length || fin || behind == 1)
            send_ack(s);
        return;
    }
    size_t room = RX_SIZE - s->rx_count;
    size_t count = length < room ? length : room;
    for (size_t i = 0; i < count; i++)
        s->rx[(s->rx_start + s->rx_count + i) % RX_SIZE] = data[i];
    s->rx_count += count;
    s->receive_next += (uint32_t)count;
    if (fin && count == length && !s->peer_closed) {
        s->receive_next++;
        s->peer_closed = true;
        if (s->state == TCP_ESTABLISHED)
            s->state = TCP_CLOSE_WAIT;
    }
    if (length || fin)
        send_ack(s);
}

static void accept_ack(struct tcp_socket *s, uint32_t ack, uint16_t window)
{
    s->peer_window = window;
    if (!window)
        s->retries = 0;
    uint32_t acked = ack - s->send_unacked;
    if (!acked || acked > s->send_next - s->send_unacked)
        return;
    size_t data = acked < s->tx_count ? acked : s->tx_count;
    memmove(s->tx, s->tx + data, s->tx_count - data);
    s->tx_count -= data;
    s->send_unacked = ack;
    s->retries = 0;
}

static struct tcp_socket *find_socket(uint32_t source, uint16_t remote_port, uint16_t local_port)
{
    for (int i = 0; i < SOCKET_COUNT; i++) {
        struct tcp_socket *s = &sockets[i];
        if (s->state != TCP_FREE && s->remote_ip == source && s->remote_port == remote_port &&
            s->local_port == local_port)
            return s;
    }
    return 0;
}

static uint16_t peer_mss(const uint8_t *segment, size_t header)
{
    for (size_t at = TCP_HEADER; at < header && segment[at];) {
        if (segment[at] == 1) {
            at++;
            continue;
        }
        if (at + 1 >= header || segment[at + 1] < 2 || at + segment[at + 1] > header)
            break;
        if (segment[at] == 2 && segment[at + 1] == 4) {
            uint16_t mss = get16(segment + at + 2);
            return mss < MIN_MSS ? MIN_MSS : mss > MSS ? MSS : mss;
        }
        at += segment[at + 1];
    }
    return DEFAULT_MSS;
}

static bool valid_reset(struct tcp_socket *s, uint32_t sequence, uint32_t ack, uint8_t flags)
{
    if (s->state == TCP_SYN_SENT)
        return (flags & FLAG_ACK) && ack == s->send_next;
    uint32_t window = receive_window(s);
    return sequence - s->receive_next < (window ? window : 1);
}

void tcp_receive(uint32_t source, const uint8_t *segment, size_t length)
{
    if (length < TCP_HEADER)
        return;
    size_t header = (size_t)(segment[12] >> 4) * 4;
    if (header < TCP_HEADER || header > length)
        return;
    struct tcp_socket *s = find_socket(source, get16(segment), get16(segment + 2));
    if (!s)
        return;
    uint32_t sequence = get32(segment + 4);
    uint32_t ack = get32(segment + 8);
    uint8_t flags = segment[13];
    uint16_t window = get16(segment + 14);
    if (flags & FLAG_RST) {
        if (valid_reset(s, sequence, ack, flags))
            s->state = TCP_RESET;
        return;
    }
    if (s->state == TCP_SYN_SENT) {
        if ((flags & (FLAG_SYN | FLAG_ACK)) != (FLAG_SYN | FLAG_ACK) || ack != s->send_next)
            return;
        s->send_unacked = ack;
        s->receive_next = sequence + 1;
        s->peer_window = window;
        s->mss = peer_mss(segment, header);
        s->retries = 0;
        s->state = TCP_ESTABLISHED;
        send_ack(s);
        transmit(s);
        return;
    }
    if (flags & FLAG_ACK)
        accept_ack(s, ack, window);
    accept_data(s, sequence, segment + header, length - header, flags & FLAG_FIN);
    transmit(s);
}

static void probe_window(struct tcp_socket *s)
{
    if (s->peer_window || !s->tx_count || s->send_next != s->send_unacked || s->state == TCP_SYN_SENT ||
        s->state == TCP_RESET)
        return;
    send_segment(s, FLAG_ACK | FLAG_PSH, s->send_next, s->tx, 1);
    s->send_next++;
    s->last_send = timer_ticks();
}

static void retransmit(struct tcp_socket *s)
{
    if (++s->retries > MAX_RETRIES) {
        s->state = TCP_RESET;
        return;
    }
    if (s->state == TCP_SYN_SENT) {
        send_syn(s);
        return;
    }
    s->send_next = s->send_unacked;
    s->fin_sent = false;
    s->last_send = timer_ticks();
    transmit(s);
    probe_window(s);
}

void tcp_timer(void)
{
    uint64_t now = timer_ticks();
    for (int i = 0; i < SOCKET_COUNT; i++) {
        struct tcp_socket *s = &sockets[i];
        if (s->state == TCP_FREE)
            continue;
        bool waiting = s->send_next != s->send_unacked && s->state != TCP_RESET;
        if (waiting && now - s->last_send > RETRANSMIT_TICKS << (s->retries < 4 ? s->retries : 4))
            retransmit(s);
        transmit(s);
        if (now - s->last_send > RETRANSMIT_TICKS)
            probe_window(s);
        bool finished = s->fin_sent && s->send_next == s->send_unacked && s->peer_closed;
        if (s->closing && (finished || s->state == TCP_RESET || now - s->closed_at > LINGER_TICKS))
            free_socket(s);
    }
}
