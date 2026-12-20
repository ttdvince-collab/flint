#pragma once

#include "flint.h"

#define CSS_NAME_MAX 40
#define CSS_CLASSES 3
#define CSS_PARTS 4
#define CSS_BUCKETS 1024
#define CSS_UNSET (-1000000)
#define CSS_TRANSPARENT (-1)
#define CSS_EM_BASE (-100000)

enum css_property {
    PROP_DISPLAY,
    PROP_VISIBILITY,
    PROP_COLOR,
    PROP_BACKGROUND,
    PROP_FONT_SIZE,
    PROP_FONT_WEIGHT,
    PROP_TEXT_ALIGN,
    PROP_TEXT_DECORATION,
    PROP_MARGIN_TOP,
    PROP_MARGIN_BOTTOM,
    PROP_MARGIN_LEFT,
    PROP_PADDING_TOP,
    PROP_PADDING_BOTTOM,
    PROP_PADDING_LEFT,
    PROP_WIDTH,
    PROP_CENTERED,
    PROP_BORDER_BOTTOM,
    PROP_LIST_STYLE,
    PROP_HEIGHT,
    PROP_FLEX_COLUMN,
    PROP_JUSTIFY,
    PROP_GAP,
    PROP_BLEND,
    PROP_POSITION,
    PROP_CLIPPED,
    PROP_OFFSCREEN,
    PROP_GRID_COLUMNS,
    PROP_GRID_FIRST,
    PROP_GRID_LAST,
    PROP_PERCENT,
    PROP_GRID_START,
    PROP_GRID_SPAN,
    PROP_GRID_AREAS,
    PROP_GRID_AREA,
    PROP_COUNT
};

enum css_display { DISPLAY_NONE, DISPLAY_BLOCK, DISPLAY_INLINE, DISPLAY_FLEX, DISPLAY_GRID };
enum css_align { ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT };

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

struct css_declaration {
    uint8_t property;
    int value;
};

struct css_rule {
    struct css_selector selector;
    int specificity;
    int first;
    int count;
};

struct css_bucket {
    int *rules;
    int count;
    int capacity;
};

struct css_style {
    int values[PROP_COUNT];
};

struct css {
    struct css_rule *rules;
    int rule_count;
    int rule_capacity;
    struct css_declaration *declarations;
    int declaration_count;
    int declaration_capacity;
    struct css_bucket *buckets;
    int viewport_width;
};

void css_parse(struct css *css, const char *text, size_t length);
void css_style_clear(struct css_style *style);
void css_match(const struct css *css, const struct css_element *chain, int depth, struct css_style *style);
void css_inline(const char *text, struct css_style *style);
int css_color(const char *text);
void css_variables_reset(void);
bool css_grid_area(int table, int name, int *start, int *span);
void css_set_viewport(int width);
void css_clear(struct css *css);
