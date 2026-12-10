#pragma once

#include "flint.h"

#define CSS_NAME_MAX 40
#define CSS_CLASSES 3
#define CSS_PARTS 4

struct css_compound {
    char tag[16];
    char id[CSS_NAME_MAX];
    char classes[CSS_CLASSES][CSS_NAME_MAX];
    int class_count;
};

struct css_selector {
    struct css_compound parts[CSS_PARTS];
    int part_count;
};

struct css_element {
    char tag[16];
    char id[64];
    char classes[256];
};

struct css {
    struct css_selector *hidden;
    int count;
    int capacity;
    int viewport_width;
};

void css_parse(struct css *css, const char *text, size_t length);
bool css_hides(const struct css *css, const struct css_element *chain, int depth);
void css_clear(struct css *css);
