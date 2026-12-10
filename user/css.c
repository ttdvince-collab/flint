#include "css.h"

#define COMPACT_MAX 4096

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

static bool declarations_hide(const char *start, const char *end)
{
    static char text[COMPACT_MAX];
    compact(start, end, text);
    return contains(text, "display:none") || contains(text, "visibility:hidden");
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
    while (p < end && !is_space(*p) && *p != '>') {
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
        if (p >= end)
            break;
        if (out->part_count == CSS_PARTS || !parse_compound(&p, end, &out->parts[out->part_count++]))
            return false;
    }
    if (out->part_count != 1)
        return out->part_count > 1;
    const struct css_compound *only = &out->parts[0];
    if (!only->id[0] && !only->class_count)
        return strcmp(only->tag, "html") && strcmp(only->tag, "body") && strcmp(only->tag, "main");
    return true;
}

static void add_rules(struct css *css, const char *start, const char *end)
{
    while (start < end) {
        const char *comma = find_any(start, end, ",");
        struct css_selector selector;
        if (parse_selector(start, comma, &selector)) {
            if (css->count == css->capacity) {
                int capacity = css->capacity ? css->capacity * 2 : 64;
                struct css_selector *grown = realloc(css->hidden, (size_t)capacity * sizeof(*grown));
                if (!grown)
                    return;
                css->hidden = grown;
                css->capacity = capacity;
            }
            css->hidden[css->count++] = selector;
        }
        start = comma + 1;
    }
}

static int read_pixels(const char *text)
{
    int value = 0;
    while (*text >= '0' && *text <= '9')
        value = value * 10 + (*text++ - '0');
    if (*text == '.')
        while (*++text >= '0' && *text <= '9')
            ;
    if (!strncmp(text, "em", 2) || !strncmp(text, "rem", 3))
        value *= 16;
    return value;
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

static bool media_applies(const struct css *css, const char *start, const char *end)
{
    static char text[COMPACT_MAX];
    compact(start, end, text);
    if (contains(text, "print") && !contains(text, "screen") && !contains(text, "all"))
        return false;
    if (contains(text, "speech") || contains(text, "color-scheme:dark") || contains(text, "orientation:portrait"))
        return false;
    return !width_query_fails(text, "max-width:", css->viewport_width, true) &&
           !width_query_fails(text, "min-width:", css->viewport_width, false);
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
        if (declarations_hide(brace + 1, close))
            add_rules(css, p, brace);
        p = close;
    }
}

void css_parse(struct css *css, const char *text, size_t length)
{
    if (!css->viewport_width)
        css->viewport_width = 1024;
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

bool css_hides(const struct css *css, const struct css_element *chain, int depth)
{
    for (int i = 0; css && i < css->count; i++)
        if (matches(&css->hidden[i], chain, depth))
            return true;
    return false;
}

void css_clear(struct css *css)
{
    free(css->hidden);
    memset(css, 0, sizeof(*css));
}
