#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef void (*script_progress)(const char *message);

char *script_start(const char *html, const char *url, script_progress progress);
void script_stop(void);
bool script_active(void);
char *script_take_html(void);
void script_tick(void);
bool script_event(int node, const char *type);
void script_set_field(int node, const char *value, bool checked);
bool script_link_href(int node, char *out, size_t size);
bool script_run_url(const char *code);
bool script_take_navigation(char *out, size_t size);
bool script_take_alert(char *out, size_t size);
int script_error_count(void);
bool script_is_form(int node);
