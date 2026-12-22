#pragma once

#include "url.h"

struct http_result {
    int status;
    char *body;
    size_t body_length;
    char content_type[64];
    char location[URL_MAX];
    char url[URL_MAX];
    char error[160];
};

typedef void (*http_progress)(void *context, const char *message);
typedef bool (*http_idle)(void *context);

void http_set_idle(http_idle hook, void *context);
void http_get_idle(http_idle *hook, void **context);

bool http_fetch(const char *address, struct http_result *result, http_progress progress, void *context);
bool http_request(const char *address, const char *form_body, struct http_result *result, http_progress progress,
                  void *context);
bool http_post_json(const char *address, const char *json, struct http_result *result);
void http_result_free(struct http_result *result);
