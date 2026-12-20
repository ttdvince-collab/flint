#include "css.h"

#define COMPACT_MAX 4096
#define VARIABLES_MAX 256
#define VALUE_MAX 400
#define AREA_TABLES 256
#define AREAS_MAX 16

struct variable {
    char name[48];
    char value[VALUE_MAX];
};

static struct variable variables[VARIABLES_MAX];
static int variable_count;
static int viewport = 1024;

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool is_space(char c)
{
    return c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == '\f';
}

static bool is_name(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}

static const char *skip_comment(const char *p, const char *end)
{
    p += 2;
    while (p + 1 < end && !(p[0] == '*' && p[1] == '/'))
        p++;
    return p + 1 < end ? p + 2 : end;
}

static const char *skip_string(const char *p, const char *end)
{
    char quote = *p++;
    while (p < end && *p != quote) {
        if (*p == '\\')
            p++;
        p++;
    }
    return p < end ? p + 1 : end;
}

static const char *skip_space(const char *p, const char *end)
{
    for (;;) {
        while (p < end && is_space(*p))
            p++;
        if (p + 1 < end && p[0] == '/' && p[1] == '*')
            p = skip_comment(p, end);
        else
            return p;
    }
}

static const char *find_any(const char *p, const char *end, const char *wanted)
{
    while (p < end) {
        if (*p == '"' || *p == '\'') {
            p = skip_string(p, end);
        } else if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            p = skip_comment(p, end);
        } else {
            for (const char *w = wanted; *w; w++)
                if (*p == *w)
                    return p;
            p++;
        }
    }
    return end;
}

static const char *skip_block(const char *p, const char *end)
{
    int depth = 1;
    while (p < end && depth) {
        p = find_any(p, end, "{}");
        if (p == end)
            break;
        depth += *p == '{' ? 1 : -1;
        p++;
    }
    return p;
}

static size_t compact(const char *start, const char *end, char *out)
{
    size_t used = 0;
    for (const char *p = start; p < end && used + 1 < COMPACT_MAX; p++)
        if (!is_space(*p))
            out[used++] = lower(*p);
    out[used] = 0;
    return used;
}

static bool contains(const char *text, const char *needle)
{
    size_t length = strlen(needle);
    for (; *text; text++)
        if (!strncmp(text, needle, length))
            return true;
    return false;
}

static bool read_name(const char **p, const char *end, char *out, size_t size)
{
    size_t used = 0;
    while (*p < end && is_name(**p)) {
        if (used + 1 >= size)
            return false;
        out[used++] = lower(*(*p)++);
    }
    out[used] = 0;
    return used > 0;
}

static bool parse_compound(const char **cursor, const char *end, struct css_compound *out)
{
    const char *p = *cursor;
    memset(out, 0, sizeof(*out));
    if (p < end && is_name(*p) && !read_name(&p, end, out->tag, sizeof(out->tag)))
        return false;
    while (p < end && !is_space(*p) && *p != '>' && *p != '~' && *p != '+') {
        if (!strncmp(p, ":root", 5) && !out->tag[0]) {
            str_copy(out->tag, "html", sizeof(out->tag));
            p += 5;
            continue;
        }
        if (*p == ':' && (!strncmp(p, ":link", 5) || !strncmp(p, ":visited", 8) || !strncmp(p, ":any-link", 9))) {
            p++;
            while (p < end && is_name(*p))
                p++;
            continue;
        }
        if (!strncmp(p, ":not(", 5)) {
            int depth = 0;
            while (p < end) {
                depth += *p == '(' ? 1 : *p == ')' ? -1 : 0;
                p++;
                if (!depth && p[-1] == ')')
                    break;
            }
            continue;
        }
        char kind = *p++;
        if (kind == '#') {
            if (out->id[0] || !read_name(&p, end, out->id, sizeof(out->id)))
                return false;
        } else if (kind == '.') {
            if (out->class_count == CSS_CLASSES ||
                !read_name(&p, end, out->classes[out->class_count++], CSS_NAME_MAX))
                return false;
        } else {
            return false;
        }
    }
    *cursor = p;
    return out->tag[0] || out->id[0] || out->class_count;
}

static bool parse_selector(const char *start, const char *end, struct css_selector *out)
{
    memset(out, 0, sizeof(*out));
    const char *p = start;
    for (;;) {
        while (p < end && (is_space(*p) || *p == '>'))
            p++;
        if (p < end && (*p == '~' || *p == '+')) {
            if (out->part_count)
                out->part_count--;
            p++;
            continue;
        }
        if (p >= end)
            break;
        if (out->part_count == CSS_PARTS || !parse_compound(&p, end, &out->parts[out->part_count++]))
            return false;
    }
    return out->part_count > 0;
}


static const struct {
    const char *name;
    int color;
} named_colors[] = {
    { "black", 0x000000 },   { "white", 0xffffff },   { "red", 0xff0000 },       { "green", 0x008000 },
    { "blue", 0x0000ff },    { "gray", 0x808080 },    { "grey", 0x808080 },      { "silver", 0xc0c0c0 },
    { "navy", 0x000080 },    { "orange", 0xffa500 },  { "purple", 0x800080 },    { "yellow", 0xffff00 },
    { "maroon", 0x800000 },  { "teal", 0x008080 },    { "olive", 0x808000 },     { "lime", 0x00ff00 },
    { "aqua", 0x00ffff },    { "fuchsia", 0xff00ff }, { "darkgray", 0xa9a9a9 },  { "lightgray", 0xd3d3d3 },
    { "whitesmoke", 0xf5f5f5 }, { "gainsboro", 0xdcdcdc }, { "dimgray", 0x696969 }, { "darkblue", 0x00008b },
    { "darkred", 0x8b0000 }, { "darkgreen", 0x006400 }, { "steelblue", 0x4682b4 }, { "royalblue", 0x4169e1 },
    { "crimson", 0xdc143c }, { "tomato", 0xff6347 }, { "gold", 0xffd700 },       { "beige", 0xf5f5dc },
    { "ivory", 0xfffff0 },   { "linen", 0xfaf0e6 },   { "snow", 0xfffafa },      { "aliceblue", 0xf0f8ff },
};

struct value {
    char text[VALUE_MAX];
};

struct area {
    int name;
    int start;
    int span;
};

static struct area area_tables[AREA_TABLES][AREAS_MAX];
static int area_counts[AREA_TABLES];
static int area_table_count;

static int name_hash(const char *start, const char *end)
{
    uint32_t hash = 2166136261u;
    for (; start < end; start++)
        hash = (hash ^ (uint8_t)*start) * 16777619u;
    return (int)(hash & 0x3fffffff) + 1;
}

static void add_area(int table, int name, int column)
{
    for (int i = 0; i < area_counts[table]; i++) {
        struct area *area = &area_tables[table][i];
        if (area->name != name)
            continue;
        if (column >= area->start + area->span)
            area->span = column - area->start + 1;
        return;
    }
    if (area_counts[table] < AREAS_MAX)
        area_tables[table][area_counts[table]++] = (struct area){ name, column, 1 };
}

static int parse_areas(const char *value)
{
    if (area_table_count >= AREA_TABLES)
        return CSS_UNSET;
    int table = area_table_count++;
    area_counts[table] = 0;
    for (const char *p = value; *p;) {
        while (*p && *p != '"' && *p != '\'')
            p++;
        if (!*p)
            break;
        char quote = *p++;
        int column = 0;
        while (*p && *p != quote) {
            while (*p == ' ')
                p++;
            const char *start = p;
            while (*p && *p != ' ' && *p != quote)
                p++;
            if (p > start) {
                if (!(p - start == 1 && *start == '.'))
                    add_area(table, name_hash(start, p), column);
                column++;
            }
        }
        if (*p)
            p++;
    }
    return table;
}

bool css_grid_area(int table, int name, int *start, int *span)
{
    if (table < 0 || table >= area_table_count)
        return false;
    for (int i = 0; i < area_counts[table]; i++) {
        if (area_tables[table][i].name == name) {
            *start = area_tables[table][i].start;
            *span = area_tables[table][i].span;
            return true;
        }
    }
    return false;
}

void css_variables_reset(void)
{
    variable_count = 0;
    area_table_count = 0;
}

void css_set_viewport(int width)
{
    viewport = width > 0 ? width : 1024;
}

static void set_variable(const char *name, const char *value, int scope)
{
    if (!scope)
        return;
    for (int i = 0; i < variable_count; i++) {
        if (!strcmp(variables[i].name, name)) {
            if (scope < 2)
                return;
            str_copy(variables[i].value, value, VALUE_MAX);
            return;
        }
    }
    if (variable_count == VARIABLES_MAX)
        return;
    str_copy(variables[variable_count].name, name, sizeof(variables[0].name));
    str_copy(variables[variable_count].value, value, VALUE_MAX);
    variable_count++;
}

static const char *variable(const char *name, size_t length)
{
    for (int i = 0; i < variable_count; i++)
        if (strlen(variables[i].name) == length && !strncmp(variables[i].name, name, length))
            return variables[i].value;
    return 0;
}

static const char *matching_paren(const char *p)
{
    int depth = 0;
    for (; *p; p++) {
        depth += *p == '(' ? 1 : *p == ')' ? -1 : 0;
        if (depth < 0)
            return p;
    }
    return p;
}

static void expand_variables(const char *text, char *out, size_t size, int depth)
{
    size_t used = 0;
    while (*text && used + 1 < size) {
        if (strncmp(text, "var(", 4) || depth > 4) {
            out[used++] = *text++;
            continue;
        }
        const char *name = text + 4;
        while (*name == ' ')
            name++;
        const char *close = matching_paren(name);
        const char *comma = name;
        while (comma < close && *comma != ',')
            comma++;
        const char *name_end = comma;
        while (name_end > name && name_end[-1] == ' ')
            name_end--;
        const char *found = variable(name, (size_t)(name_end - name));
        char replacement[VALUE_MAX] = "";
        if (found) {
            str_copy(replacement, found, sizeof(replacement));
        } else if (comma < close) {
            size_t length = (size_t)(close - comma - 1);
            length = length < sizeof(replacement) - 1 ? length : sizeof(replacement) - 1;
            memcpy(replacement, comma + 1, length);
            replacement[length] = 0;
        }
        char expanded[VALUE_MAX];
        expand_variables(replacement, expanded, sizeof(expanded), depth + 1);
        for (const char *c = expanded; *c && used + 1 < size; c++)
            out[used++] = *c;
        text = *close ? close + 1 : close;
    }
    out[used] = 0;
}

static int digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static bool parse_number(const char **p, int *hundredths)
{
    const char *c = *p;
    bool negative = *c == '-';
    c += *c == '-' || *c == '+';
    int whole = 0;
    int fraction = 0;
    int places = 0;
    bool any = false;
    while (*c >= '0' && *c <= '9') {
        whole = whole * 10 + (*c++ - '0');
        any = true;
    }
    if (*c == '.') {
        c++;
        while (*c >= '0' && *c <= '9') {
            if (places < 2) {
                fraction = fraction * 10 + (*c - '0');
                places++;
            }
            c++;
            any = true;
        }
    }
    while (places < 2) {
        fraction *= 10;
        places++;
    }
    if (!any)
        return false;
    *hundredths = (whole * 100 + fraction) * (negative ? -1 : 1);
    *p = c;
    return true;
}

static int parse_length(const char *text, bool font);

static int function_length(const char *text, bool font)
{
    bool clamp = !strncmp(text, "clamp(", 6);
    bool minimum = !strncmp(text, "min(", 4);
    const char *p = text;
    while (*p && *p != '(')
        p++;
    int values[3];
    int count = 0;
    while (*p && *p != ')' && count < 3) {
        p++;
        while (*p == ' ')
            p++;
        int value = parse_length(p, font);
        if (value == CSS_UNSET || value < 0)
            return CSS_UNSET;
        values[count++] = value;
        int depth = 0;
        while (*p && (depth || (*p != ',' && *p != ')'))) {
            depth += *p == '(' ? 1 : *p == ')' ? -1 : 0;
            p++;
        }
    }
    if (!count)
        return CSS_UNSET;
    if (clamp && count == 3)
        return values[1] < values[0] ? values[0] : values[1] > values[2] ? values[2] : values[1];
    int result = values[0];
    for (int i = 1; i < count; i++)
        result = minimum ? (values[i] < result ? values[i] : result) : (values[i] > result ? values[i] : result);
    return result;
}

static int parse_length(const char *text, bool font)
{
    int hundredths;
    const char *p = text;
    if (!strncmp(text, "clamp(", 6) || !strncmp(text, "min(", 4) || !strncmp(text, "max(", 4))
        return function_length(text, font);
    if (!parse_number(&p, &hundredths))
        return CSS_UNSET;
    if (!strncmp(p, "vw", 2))
        return hundredths * viewport / 10000;
    if (!strncmp(p, "vh", 2))
        return hundredths * 7 / 1000;
    if (!strncmp(p, "px", 2) || !*p || *p == ' ')
        return hundredths / 100;
    if (!strncmp(p, "pt", 2))
        return hundredths * 4 / 300;
    if (!strncmp(p, "rem", 3))
        return hundredths * 16 / 100;
    if (!strncmp(p, "em", 2))
        return font ? -hundredths : hundredths * 16 / 100;
    if (*p == '%')
        return font ? -hundredths / 100 : CSS_UNSET;
    return CSS_UNSET;
}

static int parse_hex_color(const char *text)
{
    int length = 0;
    while (digit(text[length]) >= 0)
        length++;
    if (length == 3 || length == 4) {
        int r = digit(text[0]), g = digit(text[1]), b = digit(text[2]);
        if (length == 4 && digit(text[3]) < 8)
            return CSS_TRANSPARENT;
        return (r * 17) << 16 | (g * 17) << 8 | b * 17;
    }
    if (length == 6 || length == 8) {
        int value = 0;
        for (int i = 0; i < 6; i++)
            value = value << 4 | digit(text[i]);
        if (length == 8 && digit(text[6]) < 8)
            return CSS_TRANSPARENT;
        return value;
    }
    return CSS_UNSET;
}

static int parse_rgb(const char *text)
{
    const char *p = text;
    int channels[4] = { 0, 0, 0, 100 };
    for (int i = 0; i < 4; i++) {
        while (*p == ' ' || *p == ',' || *p == '/')
            p++;
        int hundredths;
        if (!parse_number(&p, &hundredths))
            break;
        if (*p == '%') {
            hundredths = i < 3 ? hundredths * 255 / 100 : hundredths;
            p++;
        } else if (i == 3) {
            hundredths *= 100;
        }
        channels[i] = hundredths / 100;
    }
    if (channels[3] < 50)
        return CSS_TRANSPARENT;
    for (int i = 0; i < 3; i++)
        channels[i] = channels[i] < 0 ? 0 : channels[i] > 255 ? 255 : channels[i];
    return channels[0] << 16 | channels[1] << 8 | channels[2];
}

static int parse_color(const char *text)
{
    if (*text == '#')
        return parse_hex_color(text + 1);
    if (!strncmp(text, "rgb", 3)) {
        const char *open = text;
        while (*open && *open != '(')
            open++;
        return *open ? parse_rgb(open + 1) : CSS_UNSET;
    }
    if (!strncmp(text, "transparent", 11))
        return CSS_TRANSPARENT;
    for (size_t i = 0; i < sizeof(named_colors) / sizeof(named_colors[0]); i++) {
        size_t length = strlen(named_colors[i].name);
        if (!strncmp(text, named_colors[i].name, length) && !is_name(text[length]))
            return named_colors[i].color;
    }
    return CSS_UNSET;
}

int css_color(const char *text)
{
    char lowered[64];
    size_t i = 0;
    for (; text[i] && i + 1 < sizeof(lowered); i++)
        lowered[i] = lower(text[i]);
    lowered[i] = 0;
    int color = parse_color(lowered);
    return color == CSS_TRANSPARENT ? CSS_UNSET : color;
}

static bool color_start(const char *text, const char *p)
{
    if (*p == '#' || !strncmp(p, "rgb", 3))
        return true;
    return (p == text || !is_name(p[-1])) && *p >= 'a' && *p <= 'z';
}

static int first_color(const char *text)
{
    int sum[3] = { 0, 0, 0 };
    int count = 0;
    bool transparent = false;
    for (const char *p = text; *p; p++) {
        if (!strncmp(p, "url(", 4))
            p = matching_paren(p + 4);
        if (!*p || !color_start(text, p))
            continue;
        int color = parse_color(p);
        if (color == CSS_TRANSPARENT) {
            transparent = true;
        } else if (color != CSS_UNSET) {
            sum[0] += color >> 16;
            sum[1] += (color >> 8) & 0xff;
            sum[2] += color & 0xff;
            count++;
        }
        if (color != CSS_UNSET && !strncmp(p, "rgb", 3))
            p = matching_paren(p + 4);
        else
            while (p[1] && is_name(p[1]))
                p++;
    }
    if (!count)
        return transparent ? CSS_TRANSPARENT : CSS_UNSET;
    return (sum[0] / count) << 16 | (sum[1] / count) << 8 | sum[2] / count;
}

static int split_values(const char *text, char parts[4][32])
{
    int count = 0;
    for (const char *p = text; *p && count < 4;) {
        while (*p == ' ')
            p++;
        if (!*p)
            break;
        int used = 0;
        while (*p && *p != ' ') {
            if (used < 31)
                parts[count][used++] = *p;
            p++;
        }
        parts[count++][used] = 0;
    }
    return count;
}

static int clamp_spacing(int value)
{
    return value == CSS_UNSET ? CSS_UNSET : value < 0 ? 0 : value > 120 ? 120 : value;
}

static void set(struct css_style *style, enum css_property property, int value)
{
    if (value != CSS_UNSET)
        style->values[property] = value;
}

static void apply_box(struct css_style *style, const char *value, enum css_property top, enum css_property bottom,
                      enum css_property left, bool margin)
{
    char parts[4][32];
    int count = split_values(value, parts);
    if (!count)
        return;
    const char *sides[4];
    sides[0] = parts[0];
    sides[1] = count > 1 ? parts[1] : parts[0];
    sides[2] = count > 2 ? parts[2] : parts[0];
    sides[3] = count > 3 ? parts[3] : sides[1];
    set(style, top, clamp_spacing(parse_length(sides[0], false)));
    set(style, bottom, clamp_spacing(parse_length(sides[2], false)));
    set(style, left, clamp_spacing(parse_length(sides[3], false)));
    if (margin)
        style->values[PROP_CENTERED] = !strcmp(sides[1], "auto") && !strcmp(sides[3], "auto");
}

static int font_size(const char *value)
{
    static const struct {
        const char *name;
        int size;
    } keywords[] = { { "xx-small", 9 }, { "x-small", 10 }, { "small", 13 },    { "medium", 16 },
                     { "large", 18 },   { "x-large", 24 }, { "xx-large", 32 }, { "smaller", -83 },
                     { "larger", -120 } };
    for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++)
        if (!strcmp(value, keywords[i].name))
            return keywords[i].size;
    return parse_length(value, true);
}

static int font_weight(const char *value)
{
    if (!strncmp(value, "bold", 4))
        return 700;
    if (!strcmp(value, "normal") || !strcmp(value, "lighter"))
        return 400;
    int hundredths;
    const char *p = value;
    return parse_number(&p, &hundredths) ? hundredths / 100 : CSS_UNSET;
}

static void apply_font(struct css_style *style, const char *value)
{
    char parts[4][32];
    int count = split_values(value, parts);
    for (int i = 0; i < count; i++) {
        if (font_weight(parts[i]) != CSS_UNSET && parts[i][0] != '0')
            set(style, PROP_FONT_WEIGHT, font_weight(parts[i]));
        char *slash = parts[i];
        while (*slash && *slash != '/')
            slash++;
        *slash = 0;
        if (parts[i][0] >= '0' && parts[i][0] <= '9' && font_size(parts[i]) != CSS_UNSET &&
            font_weight(parts[i]) == CSS_UNSET)
            set(style, PROP_FONT_SIZE, font_size(parts[i]));
    }
}

static int display_value(const char *value)
{
    if (!strcmp(value, "none"))
        return DISPLAY_NONE;
    if (!strncmp(value, "inline", 6) || !strcmp(value, "table-cell") || !strcmp(value, "contents"))
        return DISPLAY_INLINE;
    if (!strcmp(value, "flex"))
        return DISPLAY_FLEX;
    if (!strcmp(value, "grid"))
        return DISPLAY_GRID;
    return DISPLAY_BLOCK;
}

static int border_value(const char *value)
{
    if (!strncmp(value, "none", 4) || !strncmp(value, "0", 1) || !strncmp(value, "hidden", 6))
        return CSS_TRANSPARENT;
    int color = first_color(value);
    return color == CSS_UNSET ? 0xd0d0d0 : color;
}

static int percent_value(const char *value)
{
    const char *p = value;
    int hundredths;
    if (!parse_number(&p, &hundredths) || *p != '%')
        return CSS_UNSET;
    return hundredths;
}

static const char *next_track(const char *p, char *out, size_t size)
{
    while (*p == ' ')
        p++;
    size_t length = 0;
    int depth = 0;
    while (*p && (depth || *p != ' ')) {
        depth += *p == '(' ? 1 : *p == ')' ? -1 : 0;
        if (length + 1 < size)
            out[length++] = *p;
        p++;
    }
    out[length] = 0;
    return p;
}

static int track_pixels(const char *track)
{
    if (!strncmp(track, "minmax(", 7)) {
        const char *comma = track;
        while (*comma && *comma != ',')
            comma++;
        if (!*comma)
            return 0;
        comma++;
        while (*comma == ' ')
            comma++;
        if (contains(comma, "fr") || !strncmp(comma, "auto", 4))
            return 0;
        int value = parse_length(comma, false);
        return value > 0 ? value : 0;
    }
    if (contains(track, "fr") || !strcmp(track, "auto") || contains(track, "%"))
        return 0;
    int value = parse_length(track, false);
    return value > 0 && value != CSS_UNSET ? value : 0;
}

static void apply_grid(struct css_style *style, const char *value)
{
    if (!strcmp(value, "none") || !*value)
        return;
    int count = 0;
    int first = -1;
    int last = 0;
    for (const char *p = value; *p;) {
        char track[96];
        p = next_track(p, track, sizeof(track));
        if (!track[0])
            break;
        if (track[0] == '[')
            continue;
        if (!strncmp(track, "repeat(", 7)) {
            const char *inner = track + 7;
            int times = 0;
            bool automatic = !strncmp(inner, "auto-fill", 9) || !strncmp(inner, "auto-fit", 8);
            while (*inner >= '0' && *inner <= '9')
                times = times * 10 + *inner++ - '0';
            while (*inner && *inner != ',')
                inner++;
            if (*inner)
                inner++;
            while (*inner == ' ')
                inner++;
            if (automatic) {
                int minimum = 0;
                if (!strncmp(inner, "minmax(", 7))
                    minimum = parse_length(inner + 7, false);
                else
                    minimum = parse_length(inner, false);
                set(style, PROP_GRID_COLUMNS, -(minimum > 40 && minimum != CSS_UNSET ? minimum : 240));
                return;
            }
            int width = track_pixels(inner);
            count += times;
            first = first < 0 ? width : first;
            last = width;
            continue;
        }
        int width = track_pixels(track);
        count++;
        first = first < 0 ? width : first;
        last = width;
    }
    set(style, PROP_GRID_COLUMNS, count);
    set(style, PROP_GRID_FIRST, first < 0 ? 0 : first);
    set(style, PROP_GRID_LAST, last);
}

static int read_int(const char **p)
{
    while (**p == ' ')
        (*p)++;
    bool negative = **p == '-';
    if (negative)
        (*p)++;
    int value = 0;
    bool any = false;
    while (**p >= '0' && **p <= '9') {
        value = value * 10 + *(*p)++ - '0';
        any = true;
    }
    return !any ? 0 : negative ? -value : value;
}

static void apply_grid_column(struct css_style *style, const char *value)
{
    const char *p = value;
    int start = 0;
    int span = 1;
    if (!strncmp(p, "span", 4)) {
        p += 4;
        span = read_int(&p);
    } else {
        start = read_int(&p);
        while (*p == ' ')
            p++;
        if (!strncmp(p, "auto", 4))
            p += 4;
        while (*p == ' ')
            p++;
        if (*p == '/') {
            p++;
            while (*p == ' ')
                p++;
            if (!strncmp(p, "span", 4)) {
                p += 4;
                span = read_int(&p);
            } else {
                int end = read_int(&p);
                span = end < 0 ? 99 : start > 0 && end > start ? end - start : 1;
            }
        }
    }
    set(style, PROP_GRID_START, start > 0 ? start : 0);
    set(style, PROP_GRID_SPAN, span > 0 ? span : 1);
}

static bool clipped_value(const char *value)
{
    return !strncmp(value, "rect(", 5) || !strncmp(value, "inset(50%", 9) || !strncmp(value, "inset(100%", 10) ||
           !strncmp(value, "polygon(0 0,0 0", 15);
}

static bool offscreen_length(const char *value)
{
    int length = parse_length(value, false);
    return length != CSS_UNSET && length <= -30;
}

static void apply_flex(struct css_style *style, const char *value)
{
    const char *last = value;
    for (const char *p = value; *p; p++)
        if (*p == ' ')
            last = p + 1;
    int percent = percent_value(last);
    if (percent != CSS_UNSET)
        set(style, PROP_PERCENT, percent);
    else if (last != value) {
        int length = parse_length(last, false);
        if (length > 40 && length != CSS_UNSET)
            set(style, PROP_WIDTH, length);
    }
}

static void apply_declaration(struct css_style *style, const char *name, const char *value)
{
    if (!strcmp(name, "position")) {
        set(style, PROP_POSITION, !strcmp(value, "absolute") || !strcmp(value, "fixed"));
        return;
    }
    if (!strcmp(name, "clip") || !strcmp(name, "clip-path")) {
        if (clipped_value(value))
            set(style, PROP_CLIPPED, 1);
        return;
    }
    if (!strcmp(name, "left") || !strcmp(name, "top") || !strcmp(name, "right") || !strcmp(name, "inset-inline-start")) {
        if (offscreen_length(value))
            set(style, PROP_OFFSCREEN, 1);
        return;
    }
    if (!strcmp(name, "text-indent")) {
        int length = parse_length(value, false);
        if (length != CSS_UNSET && length <= -900)
            set(style, PROP_OFFSCREEN, 1);
        return;
    }
    if (!strcmp(name, "grid-template-columns")) {
        apply_grid(style, value);
        return;
    }
    if (!strcmp(name, "grid-template-areas")) {
        set(style, PROP_GRID_AREAS, parse_areas(value));
        return;
    }
    if (!strcmp(name, "grid-area")) {
        const char *end = value;
        while (*end && *end != ' ' && *end != '/')
            end++;
        if (end > value && (*value < '0' || *value > '9'))
            set(style, PROP_GRID_AREA, name_hash(value, end));
        return;
    }
    if (!strcmp(name, "grid-column")) {
        apply_grid_column(style, value);
        return;
    }
    if (!strcmp(name, "grid-template") || !strcmp(name, "grid")) {
        const char *slash = value;
        while (*slash && *slash != '/')
            slash++;
        if (*slash) {
            slash++;
            while (*slash == ' ')
                slash++;
            if (strncmp(slash, "auto-flow", 9))
                apply_grid(style, slash);
        }
        return;
    }
    if (!strcmp(name, "flex") || !strcmp(name, "flex-basis")) {
        apply_flex(style, value);
        return;
    }
    if (!strcmp(name, "width") && percent_value(value) != CSS_UNSET) {
        set(style, PROP_PERCENT, percent_value(value));
        return;
    }
    if (!strcmp(name, "display"))
        set(style, PROP_DISPLAY, display_value(value));
    else if (!strcmp(name, "visibility"))
        set(style, PROP_VISIBILITY, !strcmp(value, "hidden") || !strcmp(value, "collapse"));
    else if (!strcmp(name, "color"))
        set(style, PROP_COLOR, parse_color(value));
    else if (!strcmp(name, "background-color") || !strcmp(name, "background"))
        set(style, PROP_BACKGROUND, first_color(value));
    else if (!strcmp(name, "font-size"))
        set(style, PROP_FONT_SIZE, font_size(value));
    else if (!strcmp(name, "font-weight"))
        set(style, PROP_FONT_WEIGHT, font_weight(value));
    else if (!strcmp(name, "font"))
        apply_font(style, value);
    else if (!strcmp(name, "text-align"))
        set(style, PROP_TEXT_ALIGN, !strcmp(value, "center") ? ALIGN_CENTER
                                    : !strcmp(value, "right") || !strcmp(value, "end") ? ALIGN_RIGHT
                                                                                       : ALIGN_LEFT);
    else if (!strcmp(name, "text-decoration") || !strcmp(name, "text-decoration-line"))
        set(style, PROP_TEXT_DECORATION, strncmp(value, "none", 4) != 0);
    else if (!strcmp(name, "margin"))
        apply_box(style, value, PROP_MARGIN_TOP, PROP_MARGIN_BOTTOM, PROP_MARGIN_LEFT, true);
    else if (!strcmp(name, "padding"))
        apply_box(style, value, PROP_PADDING_TOP, PROP_PADDING_BOTTOM, PROP_PADDING_LEFT, false);
    else if (!strcmp(name, "margin-top"))
        set(style, PROP_MARGIN_TOP, clamp_spacing(parse_length(value, false)));
    else if (!strcmp(name, "margin-bottom"))
        set(style, PROP_MARGIN_BOTTOM, clamp_spacing(parse_length(value, false)));
    else if (!strcmp(name, "margin-left"))
        set(style, PROP_MARGIN_LEFT, clamp_spacing(parse_length(value, false)));
    else if (!strcmp(name, "padding-top"))
        set(style, PROP_PADDING_TOP, clamp_spacing(parse_length(value, false)));
    else if (!strcmp(name, "padding-bottom"))
        set(style, PROP_PADDING_BOTTOM, clamp_spacing(parse_length(value, false)));
    else if (!strcmp(name, "padding-left"))
        set(style, PROP_PADDING_LEFT, clamp_spacing(parse_length(value, false)));
    else if (!strcmp(name, "max-width") || !strcmp(name, "width"))
        set(style, PROP_WIDTH, !strcmp(value, "none") || !strcmp(value, "auto") ? 0 : parse_length(value, false));
    else if (!strcmp(name, "mix-blend-mode"))
        set(style, PROP_BLEND, !strcmp(value, "multiply") || !strcmp(value, "darken"));
    else if (!strcmp(name, "height"))
        set(style, PROP_HEIGHT, parse_length(value, false));
    else if (!strcmp(name, "flex-direction"))
        set(style, PROP_FLEX_COLUMN, !strncmp(value, "column", 6));
    else if (!strcmp(name, "justify-content"))
        set(style, PROP_JUSTIFY, !strcmp(value, "center") ? ALIGN_CENTER
                                 : !strcmp(value, "flex-end") || !strcmp(value, "end") ? ALIGN_RIGHT
                                                                                         : ALIGN_LEFT);
    else if (!strcmp(name, "gap") || !strcmp(name, "column-gap"))
        set(style, PROP_GAP, clamp_spacing(parse_length(value[0] >= '0' && value[0] <= '9' ? value : "0", false)));
    else if (!strcmp(name, "border") || !strcmp(name, "border-bottom"))
        set(style, PROP_BORDER_BOTTOM, border_value(value));
    else if (!strcmp(name, "list-style") || !strcmp(name, "list-style-type"))
        set(style, PROP_LIST_STYLE, !strncmp(value, "none", 4));
}

static void trim(char *text)
{
    size_t length = strlen(text);
    while (length && is_space(text[length - 1]))
        text[--length] = 0;
    char *start = text;
    while (is_space(*start))
        start++;
    memmove(text, start, strlen(start) + 1);
}

static void parse_declarations(const char *start, const char *end, struct css_style *style, int scope)
{
    while (start < end) {
        const char *stop = find_any(start, end, ";");
        const char *colon = find_any(start, stop, ":");
        if (colon < stop) {
            char name[48] = "";
            struct value value = { "" };
            size_t name_length = (size_t)(colon - start) < sizeof(name) - 1 ? (size_t)(colon - start) : sizeof(name) - 1;
            for (size_t i = 0; i < name_length; i++)
                name[i] = lower(start[i]);
            name[name_length] = 0;
            size_t value_length = (size_t)(stop - colon - 1);
            value_length = value_length < sizeof(value.text) - 1 ? value_length : sizeof(value.text) - 1;
            for (size_t i = 0; i < value_length; i++)
                value.text[i] = lower(colon[1 + i]);
            value.text[value_length] = 0;
            char *important = value.text;
            while (*important && *important != '!')
                important++;
            *important = 0;
            trim(name);
            trim(value.text);
            if (name[0] == '-' && name[1] == '-') {
                set_variable(name, value.text, scope);
            } else {
                struct value expanded;
                expand_variables(value.text, expanded.text, sizeof(expanded.text), 0);
                apply_declaration(style, name, expanded.text);
            }
        }
        start = stop + 1;
    }
}

void css_style_clear(struct css_style *style)
{
    for (int i = 0; i < PROP_COUNT; i++)
        style->values[i] = CSS_UNSET;
}

void css_inline(const char *text, struct css_style *style)
{
    parse_declarations(text, text + strlen(text), style, 1);
}

static uint32_t hash_name(const char *name)
{
    uint32_t hash = 2166136261u;
    for (; *name; name++)
        hash = (hash ^ (uint8_t)lower(*name)) * 16777619u;
    return hash % CSS_BUCKETS;
}

static struct css_bucket *bucket_for(struct css *css, const struct css_compound *last)
{
    if (last->id[0])
        return &css->buckets[hash_name(last->id)];
    if (last->class_count)
        return &css->buckets[CSS_BUCKETS + hash_name(last->classes[0])];
    return &css->buckets[CSS_BUCKETS * 2 + hash_name(last->tag)];
}

static bool ensure_buckets(struct css *css)
{
    if (!css->buckets) {
        css->buckets = malloc(sizeof(struct css_bucket) * CSS_BUCKETS * 3);
        if (css->buckets)
            memset(css->buckets, 0, sizeof(struct css_bucket) * CSS_BUCKETS * 3);
    }
    return css->buckets != 0;
}

static bool grow(void **array, int *capacity, int needed, size_t item)
{
    if (needed <= *capacity)
        return true;
    int bigger = *capacity ? *capacity * 2 : 64;
    while (bigger < needed)
        bigger *= 2;
    void *resized = realloc(*array, (size_t)bigger * item);
    if (!resized)
        return false;
    *array = resized;
    *capacity = bigger;
    return true;
}

static int specificity(const struct css_selector *selector)
{
    int score = 0;
    for (int i = 0; i < selector->part_count; i++) {
        const struct css_compound *part = &selector->parts[i];
        score += (part->id[0] ? 10000 : 0) + part->class_count * 100 + (part->tag[0] ? 1 : 0);
    }
    return score;
}

static int store_declarations(struct css *css, const struct css_style *style, int *count)
{
    int first = css->declaration_count;
    *count = 0;
    for (int i = 0; i < PROP_COUNT; i++) {
        if (style->values[i] == CSS_UNSET)
            continue;
        if (!grow((void **)&css->declarations, &css->declaration_capacity, css->declaration_count + 1,
                  sizeof(struct css_declaration)))
            break;
        css->declarations[css->declaration_count++] = (struct css_declaration){ (uint8_t)i, style->values[i] };
        (*count)++;
    }
    return first;
}

static void add_rules(struct css *css, const char *start, const char *end, const struct css_style *style)
{
    int count;
    int first = store_declarations(css, style, &count);
    if (!count || !ensure_buckets(css))
        return;
    while (start < end) {
        const char *comma = find_any(start, end, ",");
        struct css_selector selector;
        if (parse_selector(start, comma, &selector) &&
            grow((void **)&css->rules, &css->rule_capacity, css->rule_count + 1, sizeof(struct css_rule))) {
            struct css_bucket *bucket = bucket_for(css, &selector.parts[selector.part_count - 1]);
            if (grow((void **)&bucket->rules, &bucket->capacity, bucket->count + 1, sizeof(int))) {
                bucket->rules[bucket->count++] = css->rule_count;
                css->rules[css->rule_count++] = (struct css_rule){ selector, specificity(&selector), first, count };
            }
        }
        start = comma + 1;
    }
}
static int read_pixels(const char *text)
{
    int value = 0;
    int fraction = 0;
    int scale = 1;
    while (*text >= '0' && *text <= '9')
        value = value * 10 + (*text++ - '0');
    if (*text == '.') {
        while (*++text >= '0' && *text <= '9') {
            if (scale < 1000) {
                fraction = fraction * 10 + (*text - '0');
                scale *= 10;
            }
        }
    }
    if (!strncmp(text, "em", 2) || !strncmp(text, "rem", 3))
        return value * 16 + fraction * 16 / scale;
    return value + (fraction * 2 >= scale ? 1 : 0);
}

static bool width_query_fails(const char *text, const char *name, int width, bool maximum)
{
    size_t length = strlen(name);
    for (const char *p = text; *p; p++) {
        if (strncmp(p, name, length))
            continue;
        int limit = read_pixels(p + length);
        if (maximum ? width > limit : width < limit)
            return true;
    }
    return false;
}

static bool range_query_fails(const char *text, int width)
{
    for (const char *p = text; *p; p++) {
        if (strncmp(p, "width", 5) || (p > text && (p[-1] == '-' || (p[-1] >= 'a' && p[-1] <= 'z'))))
            continue;
        const char *q = p + 5;
        bool less = *q == '<';
        bool greater = *q == '>';
        if (!less && !greater)
            continue;
        q++;
        bool equal = *q == '=';
        q += equal;
        int limit = read_pixels(q);
        if (less && (equal ? width > limit : width >= limit))
            return true;
        if (greater && (equal ? width < limit : width <= limit))
            return true;
    }
    return false;
}

static bool media_applies(const struct css *css, const char *start, const char *end)
{
    static char text[COMPACT_MAX];
    compact(start, end, text);
    if (contains(text, "print") && !contains(text, "screen") && !contains(text, "all"))
        return false;
    static const char *const never[] = { "speech", "color-scheme:dark", "orientation:portrait", "forced-colors:active",
                                         "prefers-contrast:more", "inverted-colors:inverted", "hover:none",
                                         "pointer:coarse", "monochrome", "prefers-reduced-motion:reduce",
                                         "-ms-high-contrast" };
    for (size_t i = 0; i < sizeof(never) / sizeof(never[0]); i++)
        if (contains(text, never[i]))
            return !strncmp(text, "not", 3);
    return !width_query_fails(text, "max-width:", css->viewport_width, true) &&
           !width_query_fails(text, "min-width:", css->viewport_width, false) &&
           !range_query_fails(text, css->viewport_width);
}

static bool root_selector(const char *start, const char *end)
{
    while (start < end && is_space(*start))
        start++;
    while (end > start && is_space(end[-1]))
        end--;
    size_t length = (size_t)(end - start);
    static const char *const names[] = { ":root", "html", "body", "*", ":host", "html:root", ":root:root" };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (length == strlen(names[i]) && !strncmp(start, names[i], length))
            return true;
    return false;
}

static int variable_scope(const char *start, const char *end)
{
    for (const char *p = start; p + 4 < end; p++)
        if (!strncmp(p, "dark", 4) || !strncmp(p, "night", 5))
            return 0;
    while (start < end) {
        const char *comma = find_any(start, end, ",");
        if (root_selector(start, comma))
            return 2;
        start = comma + 1;
    }
    return 1;
}

static const char *parse_rules(struct css *css, const char *p, const char *end, bool nested)
{
    for (;;) {
        p = skip_space(p, end);
        if (p >= end)
            return end;
        if (*p == '}') {
            if (nested)
                return p + 1;
            p++;
            continue;
        }
        if (*p == '@') {
            const char *stop = find_any(p, end, "{;");
            if (stop == end || *stop == ';') {
                p = stop + (stop < end);
                continue;
            }
            bool media = !strncmp(p, "@media", 6);
            bool grouping = !strncmp(p, "@supports", 9) || !strncmp(p, "@layer", 6);
            if ((media && media_applies(css, p + 6, stop)) || grouping)
                p = parse_rules(css, stop + 1, end, true);
            else
                p = skip_block(stop + 1, end);
            continue;
        }
        const char *brace = find_any(p, end, "{}");
        if (brace == end)
            return end;
        if (*brace == '}') {
            p = brace;
            continue;
        }
        const char *close = skip_block(brace + 1, end);
        struct css_style style;
        css_style_clear(&style);
        parse_declarations(brace + 1, close - 1, &style, variable_scope(p, brace));
        add_rules(css, p, brace, &style);
        p = close;
    }
}

void css_parse(struct css *css, const char *text, size_t length)
{
    if (!css->viewport_width)
        css->viewport_width = viewport;
    parse_rules(css, text, text + length, false);
}
static bool has_class(const char *classes, const char *name)
{
    size_t length = strlen(name);
    for (const char *p = classes; *p;) {
        while (*p && is_space(*p))
            p++;
        const char *start = p;
        while (*p && !is_space(*p))
            p++;
        if ((size_t)(p - start) != length)
            continue;
        size_t i = 0;
        while (i < length && lower(start[i]) == name[i])
            i++;
        if (i == length)
            return true;
    }
    return false;
}

static bool same_name(const char *a, const char *b)
{
    while (*a && lower(*a) == *b) {
        a++;
        b++;
    }
    return !*a && !*b;
}

static bool matches_compound(const struct css_compound *compound, const struct css_element *element)
{
    if (compound->tag[0] && strcmp(compound->tag, element->tag))
        return false;
    if (compound->id[0] && !same_name(element->id, compound->id))
        return false;
    for (int i = 0; i < compound->class_count; i++)
        if (!has_class(element->classes, compound->classes[i]))
            return false;
    return true;
}

static bool matches(const struct css_selector *selector, const struct css_element *chain, int depth)
{
    if (!matches_compound(&selector->parts[selector->part_count - 1], &chain[depth - 1]))
        return false;
    int part = selector->part_count - 2;
    for (int i = depth - 2; i >= 0 && part >= 0; i--)
        if (matches_compound(&selector->parts[part], &chain[i]))
            part--;
    return part < 0;
}


#define CANDIDATES 512

static int collect(const struct css *css, const struct css_element *element, int *out)
{
    int count = 0;
    const struct css_bucket *lists[1 + 8 + 1];
    int list_count = 0;
    if (element->id[0])
        lists[list_count++] = &css->buckets[hash_name(element->id)];
    for (const char *p = element->classes; *p && list_count < 9;) {
        while (*p && is_space(*p))
            p++;
        char name[CSS_NAME_MAX];
        size_t used = 0;
        while (*p && !is_space(*p)) {
            if (used + 1 < sizeof(name))
                name[used++] = *p;
            p++;
        }
        name[used] = 0;
        if (used)
            lists[list_count++] = &css->buckets[CSS_BUCKETS + hash_name(name)];
    }
    lists[list_count++] = &css->buckets[CSS_BUCKETS * 2 + hash_name(element->tag)];
    for (int l = 0; l < list_count; l++)
        for (int i = 0; i < lists[l]->count && count < CANDIDATES; i++)
            out[count++] = lists[l]->rules[i];
    return count;
}

static bool earlier(const struct css *css, int a, int b)
{
    int left = css->rules[a].specificity;
    int right = css->rules[b].specificity;
    return left != right ? left < right : a < b;
}

void css_match(const struct css *css, const struct css_element *chain, int depth, struct css_style *style)
{
    if (!css || !css->rule_count || !css->buckets)
        return;
    int candidates[CANDIDATES];
    int count = collect(css, &chain[depth - 1], candidates);
    for (int i = 1; i < count; i++) {
        int value = candidates[i];
        int j = i - 1;
        while (j >= 0 && earlier(css, value, candidates[j])) {
            candidates[j + 1] = candidates[j];
            j--;
        }
        candidates[j + 1] = value;
    }
    for (int i = 0; i < count; i++) {
        if (i && candidates[i] == candidates[i - 1])
            continue;
        const struct css_rule *rule = &css->rules[candidates[i]];
        if (!matches(&rule->selector, chain, depth))
            continue;
        for (int d = 0; d < rule->count; d++) {
            const struct css_declaration *declaration = &css->declarations[rule->first + d];
            style->values[declaration->property] = declaration->value;
        }
    }
}

void css_clear(struct css *css)
{
    if (css->buckets)
        for (int i = 0; i < CSS_BUCKETS * 3; i++)
            free(css->buckets[i].rules);
    free(css->buckets);
    free(css->rules);
    free(css->declarations);
    memset(css, 0, sizeof(*css));
}
