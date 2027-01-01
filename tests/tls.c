#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "../user/tls13.h"

extern const br_x509_trust_anchor *const flint_trust_anchors;
extern const size_t flint_trust_anchor_count;

static long corrupt_at = -1;
static long received;

static int net_read(void *context, unsigned char *data, size_t length)
{
    ssize_t count = read(*(int *)context, data, length);
    if (count > 0 && corrupt_at >= received && corrupt_at < received + count)
        data[corrupt_at - received] ^= 0x40;
    received += count > 0 ? count : 0;
    return count > 0 ? (int)count : -1;
}

static int net_write(void *context, const unsigned char *data, size_t length)
{
    return (int)send(*(int *)context, data, length, 0);
}

int main(int argc, char **argv)
{
    const char *address = argv[1], *port = argv[2], *host = argv[3];
    if (argc > 4)
        corrupt_at = atol(argv[4]);
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *found;
    if (getaddrinfo(address, port, &hints, &found))
        return puts("no address"), 2;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct timeval timeout = { 5, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
#ifdef SO_NOSIGPIPE
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
    if (connect(fd, found->ai_addr, found->ai_addrlen))
        return puts("no connection"), 2;
    uint64_t now = (uint64_t)time(0);
    struct tls13_io io = { &fd, net_read, net_write };
    struct tls13_trust trust = { flint_trust_anchors, flint_trust_anchor_count, (uint32_t)(now / 86400 + 719528),
                                 (uint32_t)(now % 86400) };
    unsigned char seed[64];
    FILE *random = fopen("/dev/urandom", "rb");
    if (!random || fread(seed, 1, sizeof(seed), random) != sizeof(seed))
        return 2;
    fclose(random);
    struct tls13 *tls = malloc(sizeof(*tls));
    char request[512], page[4096];
    long total = 0, count = 0;
    bool secure = tls13_connect(tls, host, &io, &trust, seed);
    if (secure) {
        int length = snprintf(request, sizeof(request),
                              "GET / HTTP/1.1\r\nHost: %s\r\nUser-Agent: flint\r\nConnection: close\r\n\r\n", host);
        if (tls13_write(tls, request, (size_t)length))
            while ((count = tls13_read(tls, page, sizeof(page))) > 0) {
                if (!total)
                    printf("%.15s ", page);
                total += count;
            }
    }
    printf("%s %s suite %x, %ld bytes, error %d detail %d\n", host, secure ? "secure" : "refused", tls->suite, total,
           tls->error, tls->detail);
    int code = !secure || tls->error || !total;
    tls13_free(tls);
    free(tls);
    close(fd);
    return code;
}
