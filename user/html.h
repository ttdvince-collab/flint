#pragma once

#include "css.h"
#include "ui.h"
#include "url.h"

#define FIELD_VALUE_MAX 256
#define STYLESHEETS_MAX 32
#define LINE_RULE (-2)
#define LINE_SPACER (-3)
#define LINE_ROW_START (-4)
#define LINE_COLUMN (-5)
#define LINE_ROW_END (-6)

enum face_index {
    FACE_UI,
    FACE_UI_BOLD,
    FACE_SMALL,
    FACE_TEXT17,
    FACE_H3,
    FACE_TEXT21,
    FACE_H2,
    FACE_LARGE,
    FACE_H1,
    FACE_MONO,
    FACE_MONO_BOLD,
    FACE_DISPLAY,
    FACE_COUNT
};

enum run_style {
    STYLE_LINK = 1,
    STYLE_HEADING = 2,
    STYLE_BOLD = 4,
    STYLE_CODE = 8,
    STYLE_QUIET = 16,
    STYLE_FIELD = 32,
    STYLE_BUTTON = 64,
    STYLE_CHECK = 128,
    STYLE_PLAIN = 256,
    STYLE_IMAGE = 512
};

enum field_type {
    FIELD_TEXT,
    FIELD_PASSWORD,
    FIELD_HIDDEN,
    FIELD_SUBMIT,
    FIELD_CHECKBOX,
    FIELD_RADIO,
    FIELD_SELECT,
    FIELD_BUTTON
};

struct run {
    int text;
    int length;
    int x;
    int width;
    int style;
    int link;
    int field;
    int face;
    int color;
    int background;
    int image;
};

struct line {
    int first_run;
    int run_count;
    int image;
    int y;
    int height;
    int ascent;
    int align;
    int right;
    int space;
};

struct box {
    int first_line;
    int last_line;
    int x;
    int width;
    int color;
    int border;
};

struct form {
    char action[URL_MAX];
    bool post;
    int node;
};

struct field {
    int form;
    int type;
    char name[64];
    char value[FIELD_VALUE_MAX];
    char placeholder[64];
    bool checked;
    int node;
};

struct image_ref {
    char url[URL_MAX];
    int source;
    bool multiply;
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
    struct box *boxes;
    int box_count;
    int box_capacity;
    int background;
    char stylesheets[STYLESHEETS_MAX][URL_MAX];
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
const struct typeface *page_face(const struct page *page, int face);
int line_offset(const struct page *page, const struct line *line);
const char *page_link(const struct page *page, int link);
void page_free(struct page *page);
