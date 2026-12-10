#include "flint.h"

#define RESPONSE_MAX (1024 * 1024)
#define WRAP_COLUMNS 92
#define IDLE_TIMEOUT_MS 15000

#define COLOR_LINK "\x1b[94m"
#define COLOR_HEADING "\x1b[93m"
#define COLOR_RESET "\x1b[0m"

struct url {
    char host[64];
    uint16_t port;
    char path[160];
};

struct writer {
    char buffer[4096];
    size_t used;
    int column;
    bool space_pending;
    bool line_empty;
    int blank_lines;
};

static struct writer out = { .line_empty = true, .blank_lines = 1 };

static void flush(void)
{
    write(1, out.buffer, out.used);
    out.used = 0;
}

static void emit_raw(const char *text, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        if (out.used == sizeof(out.buffer))
            flush();
        out.buffer[out.used++] = text[i];
    }
}

static void emit_color(const char *code)
{
    emit_raw(code, strlen(code));
}

static void end_line(bool paragraph)
{
    if (!out.line_empty) {
        emit_raw("\n", 1);
        out.column = 0;
        out.space_pending = false;
        out.line_empty = true;
        out.blank_lines = 0;
    }
    if (paragraph && !out.blank_lines) {
        emit_raw("\n", 1);
        out.blank_lines = 1;
    }
}

static void emit_word(const char *word, size_t length)
{
    if (!length)
        return;
    if (out.column && out.column + (int)length + (out.space_pending ? 1 : 0) > WRAP_COLUMNS)
        end_line(false);
    if (out.space_pending && out.column) {
        emit_raw(" ", 1);
        out.column++;
    }
    emit_raw(word, length);
    out.column += (int)length;
    out.space_pending = false;
    out.line_empty = false;
    out.blank_lines = 0;
}

static bool parse_url(const char *text, struct url *url)
{
    if (!strncmp(text, "http://", 7))
        text += 7;
    else if (!strncmp(text, "https://", 8)) {
        printf("web: flint has no tls yet, trying plain http instead\n");
        text += 8;
    }
    size_t i = 0;
    while (*text && *text != '/' && *text != ':' && i + 1 < sizeof(url->host))
        url->host[i++] = *text++;
    url->host[i] = 0;
    url->port = 80;
    if (*text == ':') {
        url->port = 0;
        for (text++; *text >= '0' && *text <= '9'; text++)
            url->port = (uint16_t)(url->port * 10 + (*text - '0'));
    }
    str_copy(url->path, *text == '/' ? text : "/", sizeof(url->path));
    return url->host[0] && url->port;
}

static long download(const struct url *url, char *response)
{
    uint32_t ip;
    char address[16];
    int socket = tcp_open(url->host, url->port, &ip);
    if (socket == -1) {
        printf("web: cannot resolve %s\n", url->host);
        return -1;
    }
    format_ip(address, sizeof(address), ip);
    if (socket < 0) {
        printf("web: cannot connect to %s (%s) port %u\n", url->host, address, url->port);
        return -1;
    }
    printf("web: connected to %s (%s)\n", url->host, address);
    char request[512];
    int length = format(request, sizeof(request),
                        "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: flint/" FLINT_VERSION
                        "\r\nAccept: text/html, text/plain\r\nConnection: close\r\n\r\n",
                        url->path, url->host);
    if (!tcp_send_all(socket, request, (size_t)length)) {
        tcp_close(socket);
        puts("web: connection lost while sending");
        return -1;
    }
    long total = 0;
    uint64_t last_data = uptime_ms();
    while (total < RESPONSE_MAX - 1) {
        long count = tcp_recv(socket, response + total, (size_t)(RESPONSE_MAX - 1 - total));
        if (count == FLINT_AGAIN) {
            if (uptime_ms() - last_data > IDLE_TIMEOUT_MS)
                break;
            sleep_ms(10);
            continue;
        }
        if (count <= 0)
            break;
        total += count;
        last_data = uptime_ms();
    }
    tcp_close(socket);
    response[total] = 0;
    return total;
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool starts_with_nocase(const char *text, const char *prefix)
{
    for (; *prefix; text++, prefix++)
        if (lower(*text) != *prefix)
            return false;
    return true;
}

static const char *find_header(const char *headers, const char *end, const char *name)
{
    for (const char *line = headers; line < end; line++) {
        if ((line == headers || line[-1] == '\n') && starts_with_nocase(line, name)) {
            line += strlen(name);
            while (*line == ' ')
                line++;
            return line;
        }
    }
    return 0;
}

static const char *find_text(const char *text, const char *needle)
{
    for (; *text; text++)
        if (starts_with_nocase(text, needle))
            return text;
    return 0;
}

static char decode_entity(const char **cursor)
{
    static const struct {
        const char *name;
        char value;
    } entities[] = { { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' },
                     { "&#39;", '\'' }, { "&apos;", '\'' }, { "&nbsp;", ' ' } };
    for (size_t i = 0; i < sizeof(entities) / sizeof(entities[0]); i++) {
        if (starts_with_nocase(*cursor, entities[i].name)) {
            *cursor += strlen(entities[i].name);
            return entities[i].value;
        }
    }
    if ((*cursor)[1] == '#') {
        const char *p = *cursor + 2;
        int value = 0;
        while (*p >= '0' && *p <= '9')
            value = value * 10 + (*p++ - '0');
        if (*p == ';') {
            *cursor = p + 1;
            return value >= 32 && value < 127 ? (char)value : '?';
        }
    }
    (*cursor)++;
    return '&';
}

static bool name_in(const char *name, const char *const *names, size_t count)
{
    for (size_t i = 0; i < count; i++)
        if (!strcmp(name, names[i]))
            return true;
    return false;
}

static bool is_paragraph(const char *name)
{
    static const char *const names[] = { "p", "ul", "ol", "table", "title", "pre", "blockquote", "dl", "hr",
                                         "h4", "h5", "h6", "section", "article" };
    return name_in(name, names, sizeof(names) / sizeof(names[0]));
}

static bool is_line(const char *name)
{
    static const char *const names[] = { "div", "br", "li", "tr", "dd", "dt", "header", "footer", "nav", "main",
                                         "form" };
    return name_in(name, names, sizeof(names) / sizeof(names[0]));
}

static const char *handle_tag(const char *cursor)
{
    if (!strncmp(cursor, "<!--", 4)) {
        const char *end = find_text(cursor, "-->");
        return end ? end + 3 : cursor + strlen(cursor);
    }
    bool closing = cursor[1] == '/';
    const char *p = cursor + (closing ? 2 : 1);
    char name[16];
    size_t length = 0;
    while (*p && *p != '>' && *p != ' ' && *p != '/' && *p != '\n' && length + 1 < sizeof(name))
        name[length++] = lower(*p++);
    name[length] = 0;
    const char *end = p;
    while (*end && *end != '>')
        end++;
    if (*end)
        end++;
    if (!closing && (!strcmp(name, "script") || !strcmp(name, "style"))) {
        const char *close = find_text(end, !strcmp(name, "script") ? "</script" : "</style");
        if (!close)
            return end + strlen(end);
        while (*close && *close != '>')
            close++;
        return *close ? close + 1 : close;
    }
    bool heading = length == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '3';
    if (heading) {
        end_line(true);
        emit_color(closing ? COLOR_RESET : COLOR_HEADING);
    } else if (!strcmp(name, "a")) {
        if (out.column)
            out.space_pending = out.space_pending || !closing;
        emit_color(closing ? COLOR_RESET : COLOR_LINK);
    } else if (is_paragraph(name)) {
        end_line(true);
    } else if (is_line(name)) {
        end_line(false);
        if (!closing && !strcmp(name, "li"))
            emit_word("*", 1);
    }
    return end;
}

static void render_html(const char *html)
{
    char word[128];
    size_t length = 0;
    const char *cursor = html;
    while (*cursor) {
        char c = *cursor;
        if (c == '<' || c == ' ' || c == '\n' || c == '\r' || c == '\t') {
            emit_word(word, length);
            length = 0;
            if (c == '<') {
                cursor = handle_tag(cursor);
                continue;
            }
            out.space_pending = true;
            cursor++;
            continue;
        }
        if (c == '&')
            c = decode_entity(&cursor);
        else
            cursor++;
        if (c == ' ') {
            emit_word(word, length);
            length = 0;
            out.space_pending = true;
        } else if (c >= 32 && c < 127 && length + 1 < sizeof(word)) {
            word[length++] = c;
        }
    }
    emit_word(word, length);
    emit_color(COLOR_RESET);
    end_line(false);
}

static void print_plain(const char *text)
{
    for (; *text; text++)
        if (*text != '\r')
            emit_raw(text, 1);
    end_line(false);
}

static void show_response(char *response, long length, bool raw)
{
    if (raw) {
        print_plain(response);
        return;
    }
    char *body = (char *)find_text(response, "\r\n\r\n");
    char *headers_end = body ? body : response + length;
    body = body ? body + 4 : response + length;
    char *status_end = response;
    while (status_end < headers_end && *status_end != '\r')
        status_end++;
    *status_end = 0;
    printf("web: %s, %ld bytes\n", response, length);
    *status_end = '\r';
    const char *location = find_header(response, headers_end, "location:");
    if (location) {
        char target[160];
        size_t i = 0;
        while (location[i] && location[i] != '\r' && i + 1 < sizeof(target)) {
            target[i] = location[i];
            i++;
        }
        target[i] = 0;
        printf("web: redirected to %s\n", target);
    }
    const char *type = find_header(response, headers_end, "content-type:");
    if (type && !starts_with_nocase(type, "text/html"))
        print_plain(body);
    else
        render_html(body);
}

int main(int argc, char **argv)
{
    bool raw = argc > 1 && !strcmp(argv[1], "-r");
    const char *target = argc > (raw ? 2 : 1) ? argv[raw ? 2 : 1] : 0;
    struct url url;
    if (!target || !parse_url(target, &url)) {
        puts("usage: web [-r] <host or http url>, for example: web example.com");
        return 1;
    }
    char *response = malloc(RESPONSE_MAX);
    if (!response) {
        puts("web: out of memory");
        return 1;
    }
    long length = download(&url, response);
    if (length < 0)
        return 1;
    if (length == 0) {
        puts("web: empty response");
        return 1;
    }
    show_response(response, length, raw);
    flush();
    return 0;
}
