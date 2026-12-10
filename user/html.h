#pragma once

#include "flint.h"

enum run_style {
    STYLE_LINK = 1,
    STYLE_HEADING = 2,
    STYLE_BOLD = 4,
    STYLE_CODE = 8,
    STYLE_QUIET = 16
};

struct run {
    int text;
    int length;
    int column;
    int style;
    int link;
};

struct line {
    int first_run;
    int run_count;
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
    char title[128];
    int columns;
};

struct page *page_from_html(const char *html, int columns, const char *base_url);
struct page *page_from_text(const char *text, int columns);
const char *page_link(const struct page *page, int link);
void page_free(struct page *page);
