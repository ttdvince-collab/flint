#include "url.h"

static bool has_prefix(const char *text, const char *prefix)
{
    return !strncmp(text, prefix, strlen(prefix));
}

bool url_parse(const char *text, struct url *url)
{
    url->https = true;
    if (has_prefix(text, "http://")) {
        url->https = false;
        text += 7;
    } else if (has_prefix(text, "https://")) {
        text += 8;
    }
    size_t i = 0;
    while (*text && *text != '/' && *text != ':' && *text != '?' && *text != '#' && i + 1 < sizeof(url->host)) {
        char c = *text++;
        url->host[i++] = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
    }
    url->host[i] = 0;
    url->port = url->https ? 443 : 80;
    if (*text == ':') {
        unsigned port = 0;
        for (text++; *text >= '0' && *text <= '9'; text++)
            port = port * 10 + (unsigned)(*text - '0');
        if (!port || port > 65535)
            return false;
        url->port = (uint16_t)port;
    }
    size_t length = 0;
    if (*text != '/')
        url->path[length++] = '/';
    while (*text && *text != '#' && length + 1 < sizeof(url->path)) {
        char c = *text++;
        if (c != ' ')
            url->path[length++] = c;
    }
    url->path[length] = 0;
    return url->host[0] != 0;
}

void url_format(const struct url *url, char *out, size_t size)
{
    bool default_port = url->port == (url->https ? 443 : 80);
    if (default_port)
        format(out, size, "%s://%s%s", url->https ? "https" : "http", url->host, url->path);
    else
        format(out, size, "%s://%s:%u%s", url->https ? "https" : "http", url->host, url->port, url->path);
}

static void normalize_path(char *path)
{
    char *query = path;
    while (*query && *query != '?')
        query++;
    char rest[URL_MAX];
    str_copy(rest, query, sizeof(rest));
    *query = 0;
    char *segments[128];
    int count = 0;
    char *cursor = path + 1;
    bool trailing = query > path + 1 && query[-1] == '/';
    bool last_was_dot = false;
    while (*cursor && count < 128) {
        char *start = cursor;
        while (*cursor && *cursor != '/')
            cursor++;
        if (*cursor)
            *cursor++ = 0;
        last_was_dot = !strcmp(start, "..") || !strcmp(start, ".");
        if (!strcmp(start, "..") && count)
            count--;
        else if (!last_was_dot && *start)
            segments[count++] = start;
    }
    trailing = trailing || last_was_dot;
    char result[URL_MAX];
    size_t used = 0;
    result[used++] = '/';
    for (int i = 0; i < count && used < sizeof(result) - 1; i++)
        used += (size_t)format(result + used, sizeof(result) - used, "%s%s", segments[i],
                               i + 1 < count || trailing ? "/" : "");
    if (used >= sizeof(result))
        used = sizeof(result) - 1;
    result[used] = 0;
    format(path, URL_MAX, "%s%s", result, rest);
}

void url_resolve(const char *base, const char *href, char *out, size_t size)
{
    while (*href == ' ' || *href == '\n' || *href == '\t')
        href++;
    if (has_prefix(href, "http://") || has_prefix(href, "https://")) {
        str_copy(out, href, size);
        return;
    }
    struct url url;
    if (!url_parse(base, &url)) {
        str_copy(out, href, size);
        return;
    }
    if (has_prefix(href, "//")) {
        format(out, size, "%s:%s", url.https ? "https" : "http", href);
        return;
    }
    char path[URL_MAX];
    if (href[0] == '/') {
        str_copy(path, href, sizeof(path));
    } else if (href[0] == '?') {
        str_copy(path, url.path, sizeof(path));
        char *query = path;
        while (*query && *query != '?')
            query++;
        str_copy(query, href, sizeof(path) - (size_t)(query - path));
    } else if (href[0] == '#' || !href[0]) {
        str_copy(path, url.path, sizeof(path));
    } else {
        str_copy(path, url.path, sizeof(path));
        char *slash = path;
        for (char *c = path; *c && *c != '?'; c++)
            if (*c == '/')
                slash = c;
        str_copy(slash + 1, href, sizeof(path) - (size_t)(slash + 1 - path));
    }
    char *fragment = path;
    while (*fragment && *fragment != '#')
        fragment++;
    *fragment = 0;
    normalize_path(path);
    str_copy(url.path, path, sizeof(url.path));
    url_format(&url, out, size);
}
