#include <bearssl.h>
#include "stb.h"

#include "http.h"
#include "tls13.h"

#define RESPONSE_LIMIT (40 * 1024 * 1024)
#define IO_TIMEOUT_MS 20000
#define MAX_REDIRECTS 6
#define UNIX_EPOCH_DAYS 719528
#define OLD_HOSTS 8

extern const br_x509_trust_anchor *const flint_trust_anchors;
extern const size_t flint_trust_anchor_count;

struct connection {
    int socket;
    bool tls;
    bool modern;
    char host[128];
    uint16_t port;
    struct tls13 tls13;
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

static struct connection *idle;
static http_idle idle_hook;
static void *idle_context;
static bool stopped;
static char old_hosts[OLD_HOSTS][128];
static int old_hosts_next;

void http_set_idle(http_idle hook, void *context)
{
    idle_hook = hook;
    idle_context = context;
}

void http_get_idle(http_idle *hook, void **context)
{
    *hook = idle_hook;
    *context = idle_context;
}

static bool keep_waiting(uint64_t deadline)
{
    if (idle_hook && !idle_hook(idle_context))
        stopped = true;
    if (stopped || uptime_ms() > deadline)
        return false;
    sleep_ms(5);
    return true;
}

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
        if (count != FLINT_AGAIN || !keep_waiting(deadline))
            return -1;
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
        if (count != FLINT_AGAIN || !keep_waiting(deadline))
            return -1;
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

static const char *tls13_error_name(const struct tls13 *tls)
{
    switch (tls->error) {
    case TLS13_ERR_CERTIFICATE:
        return tls_error_name(tls->detail);
    case TLS13_ERR_IO:
        return "connection dropped during tls";
    case TLS13_ERR_SIGNATURE:
        return "server could not prove it owns its certificate";
    case TLS13_ERR_DECRYPT:
    case TLS13_ERR_FINISHED:
        return "connection was damaged or changed on the way";
    case TLS13_ERR_ALERT:
        return "server refused the tls connection";
    default:
        return "tls failure";
    }
}

static void tls_fail(struct connection *connection, struct http_result *result)
{
    if (connection->modern)
        fail(result, "%s (tls 1.3 error %d, %d)", tls13_error_name(&connection->tls13), connection->tls13.error,
             connection->tls13.detail);
    else
        fail(result, "%s (bearssl error %d)", tls_error_name(br_ssl_engine_last_error(&connection->client.eng)),
             br_ssl_engine_last_error(&connection->client.eng));
}

static bool old_host(const char *host)
{
    for (int i = 0; i < OLD_HOSTS; i++)
        if (!strcmp(old_hosts[i], host))
            return true;
    return false;
}

static bool start_tls13(struct connection *connection, const struct url *url)
{
    uint64_t now = unix_time();
    struct tls13_io io = { &connection->socket, socket_read, socket_write };
    struct tls13_trust trust = { flint_trust_anchors, flint_trust_anchor_count,
                                 (uint32_t)(now / 86400 + UNIX_EPOCH_DAYS), (uint32_t)(now % 86400) };
    unsigned char seed[64];
    random_bytes(seed, sizeof(seed));
    connection->tls = true;
    connection->modern = true;
    return tls13_connect(&connection->tls13, url->host, &io, &trust, seed);
}

static bool needs_old_tls(const struct tls13 *tls)
{
    return !stopped && !tls->encrypted_in &&
           (tls->error == TLS13_ERR_VERSION || tls->error == TLS13_ERR_ALERT || tls->error == TLS13_ERR_IO);
}

static void start_tls(struct connection *connection, const struct url *url)
{
    connection->modern = false;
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
    if (connection->modern)
        return tls13_write(&connection->tls13, data, length);
    return br_sslio_write_all(&connection->io, data, length) == 0 && br_sslio_flush(&connection->io) == 0;
}

static long connection_read(struct connection *connection, char *data, size_t length)
{
    if (connection->modern)
        return tls13_read(&connection->tls13, data, length);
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
        if (count != FLINT_AGAIN || !keep_waiting(deadline))
            return -1;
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

static int status_code(const char *data, size_t length)
{
    size_t at = 0;
    while (at < length && data[at] != ' ')
        at++;
    int status = 0;
    for (at++; at < length && data[at] >= '0' && data[at] <= '9'; at++)
        status = status * 10 + (data[at] - '0');
    return status;
}

static bool response_complete(struct response *response, bool *bounded)
{
    *bounded = false;
    if (!response->header_length)
        response->header_length = find_header_end(response->data, response->length);
    if (!response->header_length)
        return false;
    *bounded = true;
    int status = status_code(response->data, response->header_length);
    if (status == 204 || status == 304 || (status >= 100 && status < 200))
        return true;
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
                    http_progress progress, void *context, bool *bounded)
{
    uint64_t last_report = 0;
    *bounded = false;
    for (;;) {
        if (!reserve(response, 16384)) {
            fail(result, "page is larger than %u MiB", RESPONSE_LIMIT >> 20);
            return false;
        }
        long count = connection_read(connection, response->data + response->length, 16384);
        if (count > 0) {
            response->length += (size_t)count;
            if (response_complete(response, bounded))
                return true;
            if (uptime_ms() - last_report > 250) {
                last_report = uptime_ms();
                report(progress, context, "received %u KiB", (unsigned)(response->length / 1024));
            }
            continue;
        }
        if (response->header_length && !*bounded)
            return true;
        if (count == 0 && !response->length)
            fail(result, "server closed the connection without answering");
        else if (count == 0)
            fail(result, "server closed the connection before the page finished");
        else if (connection->tls)
            tls_fail(connection, result);
        else
            fail(result, "connection lost");
        return false;
    }
}

static size_t skip_gzip_string(const unsigned char *data, size_t at, size_t length)
{
    while (at < length && data[at])
        at++;
    return at + 1;
}

static bool gunzip(const char *body, size_t length, struct http_result *result)
{
    const unsigned char *data = (const unsigned char *)body;
    if (length < 18 || data[0] != 0x1f || data[1] != 0x8b || data[2] != 8) {
        fail(result, "server sent a broken gzip body");
        return false;
    }
    int flags = data[3];
    size_t at = 10;
    if (flags & 4)
        at += 2 + (size_t)(data[10] | data[11] << 8);
    if (flags & 8)
        at = skip_gzip_string(data, at, length);
    if (flags & 16)
        at = skip_gzip_string(data, at, length);
    if (flags & 2)
        at += 2;
    int size = 0;
    char *inflated = at + 8 <= length ? stbi_zlib_decode_noheader_malloc(body + at, (int)(length - at - 8), &size) : 0;
    char *terminated = inflated ? realloc(inflated, (size_t)size + 1) : 0;
    if (!terminated) {
        free(inflated);
        fail(result, "could not unpack the gzip body");
        return false;
    }
    terminated[size] = 0;
    result->body = terminated;
    result->body_length = (size_t)size;
    return true;
}

static bool parse_response(struct response *response, struct http_result *result)
{
    if (!response->header_length)
        response->header_length = find_header_end(response->data, response->length);
    if (!response->header_length || strncmp(response->data, "HTTP/", 5)) {
        fail(result, "server sent something that is not http");
        return false;
    }
    result->status = status_code(response->data, response->header_length);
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
    if (header_value(headers, header_length, "content-encoding", value, sizeof(value)) && lower(value[0]) == 'g')
        return gunzip(body, body_length, result);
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

static void close_connection(struct connection *connection)
{
    tcp_close(connection->socket);
    tls13_free(&connection->tls13);
    free(connection);
}

static struct connection *take_idle(const struct url *url)
{
    struct connection *connection = idle;
    idle = 0;
    if (connection && connection->tls == url->https && connection->port == url->port &&
        !strcmp(connection->host, url->host) && tcp_status(connection->socket) == TCP_ESTABLISHED)
        return connection;
    if (connection)
        close_connection(connection);
    return 0;
}

static struct connection *open_connection(const struct url *url, struct http_result *result, http_progress progress,
                                          void *context)
{
    struct connection *connection = malloc(sizeof(struct connection));
    if (!connection) {
        fail(result, "out of memory");
        return 0;
    }
    memset(connection, 0, sizeof(*connection));
    str_copy(connection->host, url->host, sizeof(connection->host));
    connection->port = url->port;
    report(progress, context, "looking up %s", url->host);
    uint32_t ip;
    connection->socket = tcp_open(url->host, url->port, &ip);
    if (connection->socket < 0) {
        fail(result, connection->socket == -1 ? "cannot find %s" : "cannot connect to %s", url->host);
        free(connection);
        return 0;
    }
    char address[16];
    format_ip(address, sizeof(address), ip);
    report(progress, context, "%s %s (%s)", url->https ? "securing" : "connected to", url->host, address);
    if (!url->https)
        return connection;
    if (!old_host(url->host)) {
        if (start_tls13(connection, url))
            return connection;
        if (!needs_old_tls(&connection->tls13)) {
            tls_fail(connection, result);
            close_connection(connection);
            return 0;
        }
        tls13_free(&connection->tls13);
        tcp_close(connection->socket);
        report(progress, context, "trying tls 1.2 with %s", url->host);
        connection->socket = tcp_open(url->host, url->port, &ip);
        if (connection->socket < 0) {
            fail(result, "cannot connect to %s", url->host);
            free(connection);
            return 0;
        }
    }
    start_tls(connection, url);
    if (br_sslio_flush(&connection->io) < 0) {
        tls_fail(connection, result);
        close_connection(connection);
        return 0;
    }
    if (tls13_downgraded(connection->client.eng.server_random)) {
        fail(result, "something between flint and %s is trying to weaken the connection", url->host);
        close_connection(connection);
        return 0;
    }
    if (!old_host(url->host)) {
        str_copy(old_hosts[old_hosts_next], url->host, sizeof(old_hosts[0]));
        old_hosts_next = (old_hosts_next + 1) % OLD_HOSTS;
    }
    return connection;
}

static void tls_failure(struct connection *connection, struct http_result *result, const char *otherwise)
{
    if (connection->tls)
        tls_fail(connection, result);
    else
        fail(result, "%s", otherwise);
}

static const char *body_type = "application/x-www-form-urlencoded";

static bool send_request(struct connection *connection, const struct url *url, const char *form_body)
{
    char request[URL_MAX + 640];
    size_t body_length = form_body ? strlen(form_body) : 0;
    char length_header[128] = "";
    if (form_body)
        format(length_header, sizeof(length_header),
               "Content-Type: %s\r\nContent-Length: %u\r\n", body_type, (unsigned)body_length);
    int length = format(request, sizeof(request),
                        "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Mozilla/5.0 (flint; x86_64) flint/" FLINT_VERSION
                        "\r\nAccept: text/html,text/plain;q=0.9,image/webp,image/png,image/jpeg,image/gif,image/svg+xml,*/*;q=0.5\r\n"
                        "Accept-Encoding: gzip\r\nAccept-Language: en\r\nConnection: keep-alive\r\n%s\r\n",
                        form_body ? "POST" : "GET", url->path, url->host, length_header);
    return connection_write(connection, request, (size_t)length) &&
           (!form_body || connection_write(connection, form_body, body_length));
}

static bool keeps_alive(const struct response *response)
{
    char value[32];
    bool has = header_value(response->data, response->header_length, "connection", value, sizeof(value));
    if (response->length > 8 && !strncmp(response->data, "HTTP/1.0", 8))
        return has && lower(value[0]) == 'k';
    return !has || lower(value[0]) != 'c';
}

static bool exchange(struct connection *connection, const struct url *url, const char *form_body,
                     struct http_result *result, http_progress progress, void *context, bool *reusable,
                     bool *answered)
{
    struct response response = { 0 };
    bool bounded = false;
    bool ok = false;
    *answered = false;
    if (!send_request(connection, url, form_body)) {
        tls_failure(connection, result, "could not send the request");
    } else {
        report(progress, context, "waiting for %s", url->host);
        ok = receive(connection, &response, result, progress, context, &bounded);
        *answered = response.length > 0;
        ok = ok && parse_response(&response, result);
    }
    *reusable = ok && bounded && keeps_alive(&response);
    free(response.data);
    return ok;
}

static bool fetch_once(const struct url *url, const char *form_body, struct http_result *result,
                       http_progress progress, void *context)
{
    struct connection *connection = take_idle(url);
    bool reused = connection != 0;
    if (!connection && !(connection = open_connection(url, result, progress, context)))
        return false;
    bool reusable, answered;
    bool ok = exchange(connection, url, form_body, result, progress, context, &reusable, &answered);
    if (!ok && reused && !answered) {
        close_connection(connection);
        if (!(connection = open_connection(url, result, progress, context)))
            return false;
        ok = exchange(connection, url, form_body, result, progress, context, &reusable, &answered);
    }
    if (reusable)
        idle = connection;
    else
        close_connection(connection);
    return ok;
}

bool http_post_json(const char *address, const char *json, struct http_result *result)
{
    body_type = "application/json";
    bool ok = http_request(address, json, result, 0, 0);
    body_type = "application/x-www-form-urlencoded";
    return ok;
}

bool http_fetch(const char *address, struct http_result *result, http_progress progress, void *context)
{
    return http_request(address, 0, result, progress, context);
}

static bool request(const char *address, const char *form_body, struct http_result *result, http_progress progress,
                    void *context)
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
        if (!fetch_once(&url, form_body, result, progress, context))
            return false;
        bool redirected = result->status >= 300 && result->status < 400 && result->location[0];
        if (!redirected)
            return true;
        char next[URL_MAX];
        url_resolve(result->url, result->location, next, sizeof(next));
        report(progress, context, "redirected to %s", next);
        http_result_free(result);
        str_copy(result->url, next, sizeof(result->url));
        if (result->status != 307 && result->status != 308)
            form_body = 0;
    }
    fail(result, "too many redirects");
    return false;
}

bool http_request(const char *address, const char *form_body, struct http_result *result, http_progress progress,
                  void *context)
{
    stopped = false;
    bool ok = request(address, form_body, result, progress, context);
    if (stopped) {
        str_copy(result->error, "stopped", sizeof(result->error));
        if (idle) {
            close_connection(idle);
            idle = 0;
        }
        return false;
    }
    return ok;
}

void http_result_free(struct http_result *result)
{
    free(result->body);
    result->body = 0;
    result->body_length = 0;
}
