#include <bearssl.h>

#include "http.h"

#define RESPONSE_LIMIT (8 * 1024 * 1024)
#define IO_TIMEOUT_MS 20000
#define MAX_REDIRECTS 6
#define UNIX_EPOCH_DAYS 719528

extern const br_x509_trust_anchor *const flint_trust_anchors;
extern const size_t flint_trust_anchor_count;

struct connection {
    int socket;
    bool tls;
    br_ssl_client_context client;
    br_x509_minimal_context x509;
    br_sslio_context io;
    unsigned char buffer[BR_SSL_BUFSIZE_BIDI];
};

struct response {
    char *data;
    size_t length;
    size_t capacity;
    size_t header_length;
};

static void report(http_progress progress, void *context, const char *fmt, ...)
{
    if (!progress)
        return;
    char message[160];
    va_list args;
    va_start(args, fmt);
    vformat(message, sizeof(message), fmt, args);
    va_end(args);
    progress(context, message);
}

static void fail(struct http_result *result, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vformat(result->error, sizeof(result->error), fmt, args);
    va_end(args);
}

static int socket_read(void *context, unsigned char *data, size_t length)
{
    int socket = *(int *)context;
    uint64_t deadline = uptime_ms() + IO_TIMEOUT_MS;
    for (;;) {
        long count = tcp_recv(socket, data, length);
        if (count > 0)
            return (int)count;
        if (count != FLINT_AGAIN || uptime_ms() > deadline)
            return -1;
        sleep_ms(5);
    }
}

static int socket_write(void *context, const unsigned char *data, size_t length)
{
    int socket = *(int *)context;
    uint64_t deadline = uptime_ms() + IO_TIMEOUT_MS;
    for (;;) {
        long count = tcp_send(socket, data, length);
        if (count > 0)
            return (int)count;
        if (count != FLINT_AGAIN || uptime_ms() > deadline)
            return -1;
        sleep_ms(5);
    }
}

static const char *tls_error_name(int code)
{
    switch (code) {
    case BR_ERR_X509_NOT_TRUSTED:
        return "certificate is not signed by a trusted authority";
    case BR_ERR_X509_EXPIRED:
        return "certificate expired or not valid yet, check the clock";
    case BR_ERR_X509_BAD_SERVER_NAME:
        return "certificate does not match the host name";
    case BR_ERR_BAD_VERSION:
    case BR_ERR_BAD_CIPHER_SUITE:
        return "server needs a tls version or cipher flint lacks";
    case BR_ERR_IO:
        return "connection dropped during tls";
    default:
        return "tls failure";
    }
}

static void start_tls(struct connection *connection, const struct url *url)
{
    br_ssl_client_init_full(&connection->client, &connection->x509, flint_trust_anchors, flint_trust_anchor_count);
    uint64_t now = unix_time();
    br_x509_minimal_set_time(&connection->x509, (uint32_t)(now / 86400 + UNIX_EPOCH_DAYS), (uint32_t)(now % 86400));
    br_ssl_engine_set_buffer(&connection->client.eng, connection->buffer, sizeof(connection->buffer), 1);
    unsigned char seed[48];
    random_bytes(seed, sizeof(seed));
    br_ssl_engine_inject_entropy(&connection->client.eng, seed, sizeof(seed));
    br_ssl_client_reset(&connection->client, url->host, 0);
    br_sslio_init(&connection->io, &connection->client.eng, socket_read, &connection->socket, socket_write,
                  &connection->socket);
    connection->tls = true;
}

static bool connection_write(struct connection *connection, const char *data, size_t length)
{
    if (!connection->tls)
        return tcp_send_all(connection->socket, data, length);
    return br_sslio_write_all(&connection->io, data, length) == 0 && br_sslio_flush(&connection->io) == 0;
}

static long connection_read(struct connection *connection, char *data, size_t length)
{
    if (connection->tls) {
        int count = br_sslio_read(&connection->io, data, length);
        if (count >= 0)
            return count;
        return br_ssl_engine_last_error(&connection->client.eng) == BR_ERR_OK ? 0 : -1;
    }
    uint64_t deadline = uptime_ms() + IO_TIMEOUT_MS;
    for (;;) {
        long count = tcp_recv(connection->socket, data, length);
        if (count >= 0)
            return count;
        if (count != FLINT_AGAIN || uptime_ms() > deadline)
            return -1;
        sleep_ms(5);
    }
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool header_value(const char *headers, size_t length, const char *name, char *out, size_t size)
{
    size_t name_length = strlen(name);
    for (size_t at = 0; at + name_length < length; at++) {
        if (at && headers[at - 1] != '\n')
            continue;
        size_t i = 0;
        while (i < name_length && lower(headers[at + i]) == name[i])
            i++;
        if (i < name_length || headers[at + i] != ':')
            continue;
        at += i + 1;
        while (at < length && headers[at] == ' ')
            at++;
        size_t used = 0;
        while (at < length && headers[at] != '\r' && headers[at] != '\n' && used + 1 < size)
            out[used++] = headers[at++];
        out[used] = 0;
        return true;
    }
    return false;
}

static size_t find_header_end(const char *data, size_t length)
{
    for (size_t i = 0; i + 3 < length; i++)
        if (data[i] == '\r' && data[i + 1] == '\n' && data[i + 2] == '\r' && data[i + 3] == '\n')
            return i + 4;
    return 0;
}

static long parse_hex(const char *text, size_t length, size_t *used)
{
    long value = 0;
    size_t i = 0;
    for (; i < length; i++) {
        char c = lower(text[i]);
        if (c >= '0' && c <= '9')
            value = value * 16 + (c - '0');
        else if (c >= 'a' && c <= 'f')
            value = value * 16 + (c - 'a' + 10);
        else
            break;
    }
    *used = i;
    return i ? value : -1;
}

static long dechunk(char *body, size_t length, bool apply)
{
    size_t in = 0;
    size_t out = 0;
    while (in < length) {
        size_t digits;
        long size = parse_hex(body + in, length - in, &digits);
        if (size < 0)
            return -1;
        size_t line_end = in + digits;
        while (line_end + 1 < length && !(body[line_end] == '\r' && body[line_end + 1] == '\n'))
            line_end++;
        if (line_end + 1 >= length)
            return -1;
        in = line_end + 2;
        if (size == 0)
            return (long)out;
        if (in + (size_t)size + 2 > length)
            return -1;
        if (apply)
            memmove(body + out, body + in, (size_t)size);
        out += (size_t)size;
        in += (size_t)size + 2;
    }
    return -1;
}

static bool response_complete(struct response *response, bool *bounded)
{
    *bounded = false;
    if (!response->header_length)
        response->header_length = find_header_end(response->data, response->length);
    if (!response->header_length)
        return false;
    *bounded = true;
    char value[64];
    char *body = response->data + response->header_length;
    size_t body_length = response->length - response->header_length;
    if (header_value(response->data, response->header_length, "transfer-encoding", value, sizeof(value)) &&
        lower(value[0]) == 'c')
        return dechunk(body, body_length, false) >= 0;
    if (header_value(response->data, response->header_length, "content-length", value, sizeof(value))) {
        size_t expected = 0;
        for (const char *c = value; *c >= '0' && *c <= '9'; c++)
            expected = expected * 10 + (size_t)(*c - '0');
        return body_length >= expected;
    }
    *bounded = false;
    return false;
}

static bool reserve(struct response *response, size_t extra)
{
    if (response->length + extra + 1 <= response->capacity)
        return true;
    size_t capacity = response->capacity ? response->capacity * 2 : 65536;
    while (capacity < response->length + extra + 1)
        capacity *= 2;
    if (capacity > RESPONSE_LIMIT + 1)
        return false;
    char *data = realloc(response->data, capacity);
    if (!data)
        return false;
    response->data = data;
    response->capacity = capacity;
    return true;
}

static bool receive(struct connection *connection, struct response *response, struct http_result *result,
                    http_progress progress, void *context)
{
    uint64_t last_report = 0;
    bool bounded = false;
    for (;;) {
        if (!reserve(response, 16384)) {
            fail(result, "page is larger than %u MiB", RESPONSE_LIMIT >> 20);
            return false;
        }
        long count = connection_read(connection, response->data + response->length, 16384);
        if (count > 0) {
            response->length += (size_t)count;
            if (response_complete(response, &bounded))
                return true;
            if (uptime_ms() - last_report > 250) {
                last_report = uptime_ms();
                report(progress, context, "received %u KiB", (unsigned)(response->length / 1024));
            }
            continue;
        }
        if (response->header_length && !bounded)
            return true;
        if (count == 0 && !response->length)
            fail(result, "server closed the connection without answering");
        else if (count == 0)
            fail(result, "server closed the connection before the page finished");
        else if (connection->tls)
            fail(result, "%s (bearssl error %d)", tls_error_name(br_ssl_engine_last_error(&connection->client.eng)),
                 br_ssl_engine_last_error(&connection->client.eng));
        else
            fail(result, "connection lost");
        return false;
    }
}

static bool parse_response(struct response *response, struct http_result *result)
{
    if (!response->header_length)
        response->header_length = find_header_end(response->data, response->length);
    if (!response->header_length || strncmp(response->data, "HTTP/", 5)) {
        fail(result, "server sent something that is not http");
        return false;
    }
    const char *status = response->data;
    while (*status != ' ' && status < response->data + response->header_length)
        status++;
    result->status = 0;
    for (status++; *status >= '0' && *status <= '9'; status++)
        result->status = result->status * 10 + (*status - '0');
    char value[64];
    char *headers = response->data;
    size_t header_length = response->header_length;
    if (!header_value(headers, header_length, "content-type", result->content_type, sizeof(result->content_type)))
        str_copy(result->content_type, "text/html", sizeof(result->content_type));
    if (!header_value(headers, header_length, "location", result->location, sizeof(result->location)))
        result->location[0] = 0;
    char *body = response->data + header_length;
    size_t body_length = response->length - header_length;
    if (header_value(headers, header_length, "transfer-encoding", value, sizeof(value)) && lower(value[0]) == 'c') {
        long decoded = dechunk(body, body_length, true);
        body_length = decoded >= 0 ? (size_t)decoded : body_length;
    }
    result->body = malloc(body_length + 1);
    if (!result->body) {
        fail(result, "out of memory");
        return false;
    }
    memcpy(result->body, body, body_length);
    result->body[body_length] = 0;
    result->body_length = body_length;
    return true;
}

static bool fetch_once(const struct url *url, struct http_result *result, http_progress progress, void *context)
{
    struct connection *connection = malloc(sizeof(struct connection));
    struct response response = { 0 };
    if (!connection) {
        fail(result, "out of memory");
        return false;
    }
    memset(connection, 0, sizeof(*connection));
    report(progress, context, "looking up %s", url->host);
    uint32_t ip;
    connection->socket = tcp_open(url->host, url->port, &ip);
    bool ok = false;
    if (connection->socket == -1) {
        fail(result, "cannot find %s", url->host);
    } else if (connection->socket < 0) {
        fail(result, "cannot connect to %s", url->host);
    } else {
        char address[16];
        format_ip(address, sizeof(address), ip);
        report(progress, context, "%s %s (%s)", url->https ? "securing" : "connected to", url->host, address);
        if (url->https)
            start_tls(connection, url);
        char request[URL_MAX + 512];
        int length = format(request, sizeof(request),
                            "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Mozilla/5.0 (flint; x86_64) flint/" FLINT_VERSION
                            "\r\nAccept: text/html,text/plain;q=0.9,*/*;q=0.5\r\nAccept-Encoding: identity\r\n"
                            "Accept-Language: en\r\nConnection: close\r\n\r\n",
                            url->path, url->host);
        if (!connection_write(connection, request, (size_t)length)) {
            if (connection->tls)
                fail(result, "%s (bearssl error %d)", tls_error_name(br_ssl_engine_last_error(&connection->client.eng)),
                     br_ssl_engine_last_error(&connection->client.eng));
            else
                fail(result, "could not send the request");
        } else {
            report(progress, context, "waiting for %s", url->host);
            ok = receive(connection, &response, result, progress, context) && parse_response(&response, result);
        }
        tcp_close(connection->socket);
    }
    free(response.data);
    free(connection);
    return ok;
}

bool http_fetch(const char *address, struct http_result *result, http_progress progress, void *context)
{
    memset(result, 0, sizeof(*result));
    str_copy(result->url, address, sizeof(result->url));
    for (int redirect = 0; redirect <= MAX_REDIRECTS; redirect++) {
        struct url url;
        if (!url_parse(result->url, &url)) {
            fail(result, "not a valid address");
            return false;
        }
        url_format(&url, result->url, sizeof(result->url));
        if (!fetch_once(&url, result, progress, context))
            return false;
        bool redirected = result->status >= 300 && result->status < 400 && result->location[0];
        if (!redirected)
            return true;
        char next[URL_MAX];
        url_resolve(result->url, result->location, next, sizeof(next));
        report(progress, context, "redirected to %s", next);
        http_result_free(result);
        str_copy(result->url, next, sizeof(result->url));
    }
    fail(result, "too many redirects");
    return false;
}

void http_result_free(struct http_result *result)
{
    free(result->body);
    result->body = 0;
    result->body_length = 0;
}
