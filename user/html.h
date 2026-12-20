#pragma once

#include "css.h"
#include "ui.h"
#include "url.h"

#define FIELD_VALUE_MAX 256
#define LINE_RULE (-2)

enum run_style {
    STYLE_LINK = 1,
    STYLE_HEADING = 2,
    STYLE_BOLD = 4,
    STYLE_CODE = 8,
    STYLE_QUIET = 16,
    STYLE_FIELD = 32,
    STYLE_BUTTON = 64,
    STYLE_CHECK = 128,
    STYLE_H1 = 256,
    STYLE_H2 = 512
};

enum field_type {
    FIELD_TEXT,
    FIELD_PASSWORD,
    FIELD_HIDDEN,
    FIELD_SUBMIT,
    FIELD_CHECKBOX,
    FIELD_RADIO,
    FIELD_SELECT
};

struct run {
    int text;
    int length;
    int x;
    int width;
    int style;
    int link;
    int field;
};

struct line {
    int first_run;
    int run_count;
    int image;
    int y;
    int height;
    int ascent;
};

struct form {
    char action[URL_MAX];
    bool post;
};

struct field {
    int form;
    int type;
    char name[64];
    char value[FIELD_VALUE_MAX];
    char placeholder[64];
    bool checked;
};

struct image_ref {
    char url[URL_MAX];
    int x;
    int width;
    int height;
    int link;
};

struct page {
    char *text;
    int text_length;
    int text_capacity;
    struct run *runs;
    int run_count;
    int run_capacity;
    struct line *lines;
    int line_count;
    int line_capacity;
    int *links;
    int link_count;
    int link_capacity;
    struct form *forms;
    int form_count;
    int form_capacity;
    struct field *fields;
    int field_count;
    int field_capacity;
    struct image_ref *images;
    int image_count;
    int image_capacity;
    char stylesheets[4][URL_MAX];
    int stylesheet_count;
    char title[128];
    int width;
    int height;
    bool monospace;
};

typedef int (*image_size_lookup)(void *context, const char *url, int *width, int *height);

struct page_context {
    const char *base_url;
    const struct css *css;
    bool ignore_styles;
    bool monospace;
    image_size_lookup image_size;
    void *image_context;
};

struct page *page_from_html(const char *html, int width, const struct page_context *context);
struct page *page_from_text(const char *text, int width, bool monospace);
const struct typeface *page_face(const struct page *page, int style);
const char *page_link(const struct page *page, int link);
void page_free(struct page *page);
