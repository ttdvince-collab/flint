#pragma once

#include "flint.h"

#define URL_MAX 1024

struct url {
    bool https;
    char host[128];
    uint16_t port;
    char path[URL_MAX];
};

bool url_parse(const char *text, struct url *url);
void url_format(const struct url *url, char *out, size_t size);
void url_resolve(const char *base, const char *href, char *out, size_t size);
