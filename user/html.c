#include "html.h"

#define WORD_MAX 256
#define LIST_DEPTH 8
#define MAX_IMAGES 80
#define MIN_IMAGE 16
#define MAX_IMAGE_HEIGHT 1600
#define ELEMENT_DEPTH 64
#define ROW_DEPTH 8
#define SCAN_LIMIT 400000
#define LIST_INDENT 24
#define BLANK_HEIGHT 10
#define FIELD_HEIGHT 26
#define RULE_HEIGHT 17
#define IMAGE_GAP 8
#define BASE_SIZE 14

struct computed {
    int color;
    int background;
    int size;
    int weight;
    bool mono;
    bool underline;
    int align;
    int line_align;
    bool in_cell;
    bool in_flex;
    bool flex_row;
    bool in_item;
    bool item_inline;
    bool closed_details;
    int row;
    int gap;
    int image_limit;
    bool list_none;
    bool block;
    bool pre;
    int indent_before;
    int limit_before;
    int box;
    int margin_bottom;
    int padding_bottom;
    int link_before;
};

struct ink {
    int style;
    int face;
    int color;
    int background;
};

struct row {
    int columns;
    int count;
    int index;
    int track;
    int left;
    int right;
    int cursor;
    int gap;
    int first;
    int last;
    bool grid;
    int areas;
};

struct builder {
    struct page *page;
    const char *base;
    const struct page_context *context;
    struct css local_css;
    struct css_element elements[ELEMENT_DEPTH];
    struct computed computed[ELEMENT_DEPTH];
    struct computed root;
    int depth;
    int form;
    int x;
    int indent;
    int limit;
    bool space_pending;
    int link;
    int pre;
    int list_depth;
    int list_counter[LIST_DEPTH];
    bool list_ordered[LIST_DEPTH];
    char word[WORD_MAX + 4];
    int word_length;
    char bullet[16];
    bool bullet_pending;
    struct css_style element_css;
    struct row rows[ROW_DEPTH];
    int row_depth;
};

static bool grow(void **array, int *capacity, int needed, size_t item)
{
    if (needed <= *capacity)
        return true;
    int bigger = *capacity ? *capacity * 2 : 256;
    while (bigger < needed)
        bigger *= 2;
    void *resized = realloc(*array, (size_t)bigger * item);
    if (!resized)
        return false;
    *array = resized;
    *capacity = bigger;
    return true;
}

static int add_text(struct page *page, const char *text, int length)
{
    if (!grow((void **)&page->text, &page->text_capacity, page->text_length + length + 1, 1))
        return -1;
    int offset = page->text_length;
    memcpy(page->text + offset, text, (size_t)length);
    page->text_length += length;
    page->text[page->text_length] = 0;
    return offset;
}

static struct line *current_line(struct page *page)
{
    return &page->lines[page->line_count - 1];
}

static const struct computed *style_now(const struct builder *b)
{
    return b->depth ? &b->computed[b->depth - 1] : &b->root;
}

static void push_line(struct builder *b)
{
    struct page *page = b->page;
    if (!grow((void **)&page->lines, &page->line_capacity, page->line_count + 1, sizeof(struct line)))
        return;
    page->lines[page->line_count++] = (struct line){ page->run_count, 0, -1, 0, 0, 0, ALIGN_LEFT, b->limit, 0 };
    b->x = b->indent;
    b->space_pending = false;
}

static void break_line(struct builder *b)
{
    if (current_line(b->page)->run_count)
        push_line(b);
    b->x = b->indent;
    b->space_pending = false;
}

static void push_spacer(struct builder *b, int height)
{
    if (height <= 0)
        return;
    break_line(b);
    struct page *page = b->page;
    if (page->monospace) {
        if (height >= BLANK_HEIGHT && page->line_count >= 2 && page->lines[page->line_count - 2].run_count)
            push_line(b);
        return;
    }
    struct line *previous = page->line_count >= 2 ? &page->lines[page->line_count - 2] : 0;
    if (previous && previous->image == LINE_SPACER) {
        previous->space = previous->space > height ? previous->space : height;
        return;
    }
    if (page->line_count == 1 && !current_line(page)->run_count)
        return;
    current_line(page)->image = LINE_SPACER;
    current_line(page)->space = height;
    push_line(b);
}

const struct typeface *page_face(const struct page *page, int face)
{
    static const struct typeface *const faces[FACE_COUNT] = {
        &face_ui, &face_ui_bold, &face_small, &face_text17, &face_h3,        &face_text21,
        &face_h2, &face_large,   &face_h1,    &face_mono,   &face_mono_bold, &face_display,
    };
    if (page->monospace)
        return face == FACE_MONO_BOLD || face == FACE_UI_BOLD ? &face_mono_bold : &face_mono;
    return faces[face >= 0 && face < FACE_COUNT ? face : FACE_UI];
}

static int choose_face(const struct computed *style)
{
    bool bold = style->weight >= 600;
    if (style->mono)
        return bold ? FACE_MONO_BOLD : FACE_MONO;
    if (style->size <= 12)
        return FACE_SMALL;
    if (style->size <= 15)
        return bold ? FACE_UI_BOLD : FACE_UI;
    if (style->size <= 18)
        return bold ? FACE_H3 : FACE_TEXT17;
    if (style->size <= 22)
        return bold ? FACE_H2 : FACE_TEXT21;
    return style->size <= 25 ? FACE_LARGE : style->size < 36 ? FACE_H1 : FACE_DISPLAY;
}

static struct ink current_ink(struct builder *b)
{
    const struct computed *style = style_now(b);
    int flags = 0;
    const char *target = b->link >= 0 ? page_link(b->page, b->link) : 0;
    if (target && strncmp(target, "flint-js:wrap:", 14))
        flags |= STYLE_LINK | (style->underline ? 0 : STYLE_PLAIN);
    if (style->weight >= 600)
        flags |= STYLE_BOLD;
    if (style->mono)
        flags |= STYLE_CODE;
    if (style->size >= 17 && style->weight >= 600)
        flags |= STYLE_HEADING;
    return (struct ink){ flags, choose_face(style), style->color, style->background };
}

static struct ink plain_ink(int style)
{
    return (struct ink){ style, style & STYLE_BUTTON ? FACE_UI_BOLD : FACE_UI, CSS_UNSET, CSS_TRANSPARENT };
}

static bool same_ink(const struct run *run, struct ink ink)
{
    return run->style == ink.style && run->face == ink.face && run->color == ink.color &&
           run->background == ink.background;
}

static void append_run(struct builder *b, const char *text, int length, struct ink ink, int link, int field,
                       int width)
{
    struct page *page = b->page;
    struct line *line = current_line(page);
    struct run *last = line->run_count ? &page->runs[page->run_count - 1] : 0;
    int offset = add_text(page, text, length);
    if (offset < 0)
        return;
    if (!line->run_count) {
        line->align = style_now(b)->line_align;
        line->right = b->limit;
    }
    if (last && field < 0 && last->field < 0 && same_ink(last, ink) && last->link == link &&
        last->text + last->length == offset && last->x + last->width == b->x) {
        last->length += length;
        last->width += width;
    } else {
        if (!grow((void **)&page->runs, &page->run_capacity, page->run_count + 1, sizeof(struct run)))
            return;
        page->runs[page->run_count++] = (struct run){ offset,     length,     b->x,      width,           ink.style, link,
                                                      field,      ink.face,   ink.color, ink.background, -1 };
        line->run_count++;
    }
    b->x += width;
}

static void append_text(struct builder *b, const char *text, int length, struct ink ink, int link)
{
    int width = ui_text_width_n(page_face(b->page, ink.face), text, (size_t)length);
    append_run(b, text, length, ink, link, -1, width);
}

static void place_bullet(struct builder *b)
{
    b->bullet_pending = false;
    if (current_line(b->page)->run_count)
        push_line(b);
    int length = (int)strlen(b->bullet);
    struct ink ink = plain_ink(STYLE_QUIET);
    int width = ui_text_width_n(page_face(b->page, ink.face), b->bullet, (size_t)length);
    int gap = b->page->monospace ? ui_advance(&face_mono, ' ') >> 6 : 8;
    b->x = b->indent > width + gap ? b->indent - width - gap : 0;
    append_text(b, b->bullet, length, ink, -1);
    if (b->x < b->indent)
        b->x = b->indent;
    b->space_pending = b->x > b->indent;
}

static int fitting_bytes(const struct typeface *face, const char *word, int length, int room)
{
    char copy[WORD_MAX + 4];
    memcpy(copy, word, (size_t)length);
    copy[length] = 0;
    int fit = (int)ui_fit(face, copy, room);
    if (fit)
        return fit;
    const char *next = copy;
    ui_decode(&next);
    return (int)(next - copy);
}

static void place_word(struct builder *b, const char *word, int length, struct ink ink)
{
    const struct typeface *face = page_face(b->page, ink.face);
    int limit = b->limit;
    if (b->bullet_pending)
        place_bullet(b);
    while (length > 0) {
        int width = ui_text_width_n(face, word, (size_t)length);
        bool space = b->space_pending && b->x > b->indent;
        int space_width = space ? (ui_advance(face, ' ') + 32) >> 6 : 0;
        if (b->x + space_width + width > limit && b->x > b->indent) {
            push_line(b);
            space = false;
        }
        if (space) {
            struct line *line = current_line(b->page);
            struct run *last = line->run_count ? &b->page->runs[b->page->run_count - 1] : 0;
            bool joined = last && last->link == b->link && same_ink(last, ink) && last->field < 0;
            struct ink gap = ink;
            gap.style = joined ? ink.style : ink.style & ~STYLE_LINK;
            append_text(b, " ", 1, gap, joined ? b->link : -1);
        }
        b->space_pending = false;
        int chunk = b->x + ui_text_width_n(face, word, (size_t)length) <= limit
                        ? length
                        : fitting_bytes(face, word, length, limit - b->x);
        append_text(b, word, chunk, ink, b->link);
        word += chunk;
        length -= chunk;
        if (length)
            push_line(b);
    }
}

static void flush_word(struct builder *b)
{
    if (!b->word_length)
        return;
    place_word(b, b->word, b->word_length, current_ink(b));
    b->word_length = 0;
}

static void push_marker(struct builder *b, int marker)
{
    flush_word(b);
    break_line(b);
    current_line(b->page)->image = marker;
    push_line(b);
}

static void add_char(struct builder *b, char c)
{
    if (b->pre) {
        if (c == '\n') {
            flush_word(b);
            push_line(b);
            return;
        }
        if (c == '\t')
            c = ' ';
        if (b->word_length >= WORD_MAX)
            flush_word(b);
        b->word[b->word_length++] = c;
        return;
    }
    if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
        flush_word(b);
        b->space_pending = true;
        return;
    }
    if (b->word_length >= WORD_MAX)
        flush_word(b);
    b->word[b->word_length++] = c;
}

static void add_bytes(struct builder *b, const char *bytes, int length)
{
    if (b->word_length + length > WORD_MAX)
        flush_word(b);
    memcpy(b->word + b->word_length, bytes, (size_t)length);
    b->word_length += length;
}

static int code_text(uint32_t code, char *out)
{
    switch (code) {
    case 0xa0:
    case 0x2002:
    case 0x2003:
    case 0x2009:
        out[0] = ' ';
        return 1;
    case 0x200b:
    case 0x200c:
    case 0x200d:
    case 0x200e:
    case 0x200f:
    case 0xfeff:
    case 0xad:
        return 0;
    default:
        return ui_encode(code, out);
    }
}

static uint32_t decode_utf8(const char **cursor)
{
    const unsigned char *p = (const unsigned char *)*cursor;
    uint32_t code = p[0];
    int extra = code >= 0xf0 ? 3 : code >= 0xe0 ? 2 : code >= 0xc0 ? 1 : 0;
    code &= extra == 3 ? 0x07 : extra == 2 ? 0x0f : extra == 1 ? 0x1f : 0x7f;
    int used = 1;
    for (int i = 1; i <= extra && (p[i] & 0xc0) == 0x80; i++, used++)
        code = code << 6 | (p[i] & 0x3f);
    *cursor += used;
    return code;
}

static const struct {
    const char *name;
    uint32_t code;
} entities[] = {
    { "amp", '&' },       { "lt", '<' },         { "gt", '>' },         { "quot", '"' },     { "apos", '\'' },
    { "nbsp", 0xa0 },     { "mdash", 0x2014 },   { "ndash", 0x2013 },   { "hellip", 0x2026 }, { "rsquo", 0x2019 },
    { "lsquo", 0x2018 },  { "rdquo", 0x201d },   { "ldquo", 0x201c },   { "copy", 0xa9 },    { "reg", 0xae },
    { "trade", 0x2122 },  { "middot", 0xb7 },    { "bull", 0x2022 },    { "laquo", 0xab },   { "raquo", 0xbb },
    { "times", 0xd7 },    { "rarr", 0x2192 },    { "larr", 0x2190 },    { "minus", 0x2212 }, { "eacute", 0xe9 },
};

static uint32_t decode_entity(const char **cursor)
{
    const char *p = *cursor + 1;
    if (*p == '#') {
        p++;
        int base = 10;
        if (*p == 'x' || *p == 'X') {
            base = 16;
            p++;
        }
        uint32_t code = 0;
        const char *start = p;
        for (;; p++) {
            char c = *p >= 'A' && *p <= 'F' ? (char)(*p + 32) : *p;
            if (c >= '0' && c <= '9')
                code = code * (uint32_t)base + (uint32_t)(c - '0');
            else if (base == 16 && c >= 'a' && c <= 'f')
                code = code * 16 + (uint32_t)(c - 'a' + 10);
            else
                break;
        }
        if (p > start) {
            *cursor = *p == ';' ? p + 1 : p;
            return code;
        }
    }
    for (size_t i = 0; i < sizeof(entities) / sizeof(entities[0]); i++) {
        size_t length = strlen(entities[i].name);
        if (strncmp(p, entities[i].name, length))
            continue;
        char after = p[length];
        if (after == ';') {
            *cursor = p + length + 1;
            return entities[i].code;
        }
        if (!(after >= 'a' && after <= 'z') && !(after >= 'A' && after <= 'Z') && !(after >= '0' && after <= '9')) {
            *cursor = p + length;
            return entities[i].code;
        }
    }
    (*cursor)++;
    return '&';
}

static void add_code(struct builder *b, uint32_t code)
{
    if (code < 0x80) {
        add_char(b, (char)code);
        return;
    }
    char text[4];
    int length = code_text(code, text);
    if (length == 1 && text[0] == ' ')
        add_char(b, ' ');
    else if (length)
        add_bytes(b, text, length);
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool attribute(const char *tag, const char *end, const char *name, char *out, size_t size)
{
    size_t length = strlen(name);
    for (const char *p = tag; p + length < end; p++) {
        if (p[-1] != ' ' && p[-1] != '\n' && p[-1] != '\t')
            continue;
        size_t i = 0;
        while (i < length && lower(p[i]) == name[i])
            i++;
        if (i < length)
            continue;
        const char *value = p + length;
        if (*value != '=') {
            if (*value == ' ' || *value == '>' || *value == '/') {
                if (size)
                    out[0] = 0;
                return true;
            }
            continue;
        }
        value++;
        char quote = *value == '"' || *value == '\'' ? *value++ : 0;
        size_t used = 0;
        while (value < end && (quote ? *value != quote : *value != ' ' && *value != '>') && used + 1 < size) {
            if (*value == '&') {
                char text[4];
                int length = code_text(decode_entity(&value), text);
                for (int i = 0; i < length && used + 1 < size; i++)
                    out[used++] = text[i];
                continue;
            }
            out[used++] = *value++;
        }
        out[used] = 0;
        return true;
    }
    return false;
}

static bool name_is(const char *name, const char *const *names, size_t count)
{
    for (size_t i = 0; i < count; i++)
        if (!strcmp(name, names[i]))
            return true;
    return false;
}

#define NAME_IS(name, ...) name_is(name, (const char *const[]){ __VA_ARGS__ }, sizeof((const char *const[]){ __VA_ARGS__ }) / sizeof(char *))

static const char *skip_element(const char *cursor, const char *name)
{
    size_t length = strlen(name);
    int depth = 1;
    bool raw = !strcmp(name, "script") || !strcmp(name, "style");
    while (*cursor) {
        if (*cursor == '<' && !raw && !strncmp(cursor, "<!--", 4)) {
            cursor += 4;
            while (*cursor && strncmp(cursor, "-->", 3))
                cursor++;
            continue;
        }
        if (*cursor == '<' && !raw && (!strncmp(cursor, "<script", 7) || !strncmp(cursor, "<style", 6))) {
            const char *inner = cursor[2] == 'c' ? "script" : "style";
            while (*cursor && *cursor != '>')
                cursor++;
            if (*cursor)
                cursor = skip_element(cursor + 1, inner);
            continue;
        }
        if (*cursor == '<') {
            bool closing = cursor[1] == '/';
            const char *p = cursor + (closing ? 2 : 1);
            size_t i = 0;
            while (i < length && lower(p[i]) == name[i])
                i++;
            char after = p[i];
            if (i == length && (after == '>' || after == ' ' || after == '\n' || after == '/' || after == '\t' || after == '\r'))
                depth += closing ? -1 : 1;
            if (!depth) {
                while (*cursor && *cursor != '>')
                    cursor++;
                return *cursor ? cursor + 1 : cursor;
            }
        }
        cursor++;
    }
    return cursor;
}

static void open_link(struct builder *b, const char *href)
{
    struct page *page = b->page;
    if (!href[0] || !strncmp(href, "javascript:", 11) || !strncmp(href, "mailto:", 7))
        return;
    char absolute[URL_MAX];
    if (!strncmp(href, "flint-js:", 9))
        str_copy(absolute, href, sizeof(absolute));
    else
        url_resolve(b->base, href, absolute, sizeof(absolute));
    int offset = add_text(page, absolute, (int)strlen(absolute) + 1);
    if (offset < 0 || !grow((void **)&page->links, &page->link_capacity, page->link_count + 1, sizeof(int)))
        return;
    page->links[page->link_count] = offset;
    b->link = page->link_count++;
}

static void start_list_item(struct builder *b)
{
    flush_word(b);
    break_line(b);
    int level = b->list_depth > 0 ? b->list_depth - 1 : 0;
    if (b->list_depth && b->list_ordered[level])
        format(b->bullet, sizeof(b->bullet), "%d.", ++b->list_counter[level]);
    else
        str_copy(b->bullet, b->list_depth > 1 ? "\xe2\x97\xa6" : "\xe2\x80\xa2", sizeof(b->bullet));
    b->bullet_pending = true;
}

static bool contains(const char *text, const char *needle)
{
    size_t length = strlen(needle);
    for (; *text; text++)
        if (!strncmp(text, needle, length))
            return true;
    return false;
}

static void lowercase(char *text)
{
    for (; *text; text++)
        *text = lower(*text);
}

static void *grow_item(void **array, int *count, int *capacity, size_t item)
{
    if (!grow(array, capacity, *count + 1, item))
        return 0;
    void *slot = (char *)*array + (size_t)(*count)++ * item;
    memset(slot, 0, item);
    return slot;
}

static int number_attribute(const char *tag, const char *end, const char *name)
{
    char value[16];
    if (!attribute(tag, end, name, value, sizeof(value)))
        return 0;
    int number = 0;
    const char *c = value;
    while (*c >= '0' && *c <= '9')
        number = number * 10 + (*c++ - '0');
    return !*c || !strcmp(c, "px") ? number : 0;
}

static const char *closing_tag(const char *cursor, const char *name)
{
    size_t length = strlen(name);
    for (; *cursor; cursor++) {
        if (cursor[0] != '<' || cursor[1] != '/')
            continue;
        size_t i = 0;
        while (i < length && lower(cursor[2 + i]) == name[i])
            i++;
        if (i == length)
            return cursor;
    }
    return cursor;
}

static const char *element_text(const char *cursor, const char *name, char *out, size_t size)
{
    const char *close = closing_tag(cursor, name);
    size_t used = 0;
    bool space = false;
    while (cursor < close) {
        if (*cursor == '<') {
            while (cursor < close && *cursor != '>')
                cursor++;
            cursor += cursor < close;
            space = used > 0;
            continue;
        }
        uint32_t code = *cursor == '&' ? decode_entity(&cursor) : (unsigned char)*cursor >= 0x80 ? decode_utf8(&cursor)
                                                                                                    : (uint32_t)*cursor++;
        if (code == ' ' || code == '\n' || code == '\t' || code == '\r' || code == 0xa0) {
            space = used > 0;
            continue;
        }
        char text[4];
        int length = code_text(code, text);
        if (space && used + 1 < size)
            out[used++] = ' ';
        space = false;
        for (int i = 0; i < length && used + 1 < size; i++)
            out[used++] = text[i];
    }
    out[used] = 0;
    return skip_element(close, name);
}

static void text_before_tag(const char *cursor, char *out, size_t size)
{
    size_t used = 0;
    while (*cursor && *cursor != '<' && used + 1 < size) {
        uint32_t code = *cursor == '&' ? decode_entity(&cursor) : (unsigned char)*cursor >= 0x80 ? decode_utf8(&cursor)
                                                                                                    : (uint32_t)*cursor++;
        if ((code == ' ' || code == '\n' || code == '\t' || code == '\r') && (!used || out[used - 1] == ' '))
            continue;
        char text[4];
        int length = code == '\n' || code == '\t' || code == '\r' ? (text[0] = ' ', 1) : code_text(code, text);
        for (int i = 0; i < length && used + 1 < size; i++)
            out[used++] = text[i];
    }
    while (used && out[used - 1] == ' ')
        used--;
    out[used] = 0;
}

static void place_field(struct builder *b, const char *text, int width, int style, int field)
{
    int limit = b->limit;
    if (b->bullet_pending)
        place_bullet(b);
    if (width > limit - b->indent)
        width = limit - b->indent;
    bool space = b->space_pending && b->x > b->indent;
    int gap = space ? 6 : 0;
    if (b->x + width + gap > limit && b->x > b->indent) {
        push_line(b);
        gap = 0;
    }
    b->x += gap;
    append_run(b, text, (int)strlen(text), plain_ink(style), -1, field, width);
    b->space_pending = true;
}

static void place_label(struct builder *b, const char *label, int style, int field)
{
    int width = ui_text_width(page_face(b->page, plain_ink(style | STYLE_BUTTON).face), label) + 24;
    place_field(b, label, width, style, field);
}

static struct field *add_field(struct builder *b, int type, const char *tag, const char *end)
{
    struct page *page = b->page;
    struct field *field = grow_item((void **)&page->fields, &page->field_count, &page->field_capacity,
                                    sizeof(struct field));
    if (!field)
        return 0;
    field->form = b->form;
    field->type = type;
    int node = number_attribute(tag, end, "data-flint-node");
    field->node = node > 0 ? node : -1;
    attribute(tag, end, "name", field->name, sizeof(field->name));
    attribute(tag, end, "value", field->value, sizeof(field->value));
    return field;
}

static void add_text_field(struct builder *b, int type, const char *tag, const char *end, const char *initial)
{
    struct field *field = add_field(b, type, tag, end);
    if (!field)
        return;
    if (initial)
        str_copy(field->value, initial, sizeof(field->value));
    if (!attribute(tag, end, "placeholder", field->placeholder, sizeof(field->placeholder)))
        attribute(tag, end, "aria-label", field->placeholder, sizeof(field->placeholder));
    int size = number_attribute(tag, end, "size");
    int width = size ? size * 7 + 16 : 240;
    width = width < 80 ? 80 : width > 420 ? 420 : width;
    place_field(b, "", width, STYLE_FIELD, b->page->field_count - 1);
}

static void add_input(struct builder *b, const char *tag, const char *end)
{
    char type[16] = "text";
    attribute(tag, end, "type", type, sizeof(type));
    lowercase(type);
    if (!strcmp(type, "hidden")) {
        add_field(b, FIELD_HIDDEN, tag, end);
    } else if (!strcmp(type, "submit") || !strcmp(type, "image")) {
        struct field *field = add_field(b, FIELD_SUBMIT, tag, end);
        if (field)
            place_label(b, field->value[0] ? field->value : "Submit", STYLE_BUTTON, b->page->field_count - 1);
    } else if (!strcmp(type, "checkbox") || !strcmp(type, "radio")) {
        char role[16] = "";
        attribute(tag, end, "role", role, sizeof(role));
        if (!strcmp(role, "button"))
            return;
        struct field *field = add_field(b, type[0] == 'c' ? FIELD_CHECKBOX : FIELD_RADIO, tag, end);
        if (!field)
            return;
        char unused[4];
        field->checked = attribute(tag, end, "checked", unused, sizeof(unused));
        if (!field->value[0])
            str_copy(field->value, "on", sizeof(field->value));
        place_field(b, "", 18, STYLE_CHECK, b->page->field_count - 1);
    } else if ((!strcmp(type, "button") || !strcmp(type, "reset")) && number_attribute(tag, end, "data-flint-node") > 0) {
        struct field *field = add_field(b, FIELD_BUTTON, tag, end);
        if (field)
            place_label(b, field->value[0] ? field->value : "Button", STYLE_BUTTON, b->page->field_count - 1);
    } else if (strcmp(type, "button") && strcmp(type, "reset") && strcmp(type, "file") && strcmp(type, "color") &&
               strcmp(type, "range")) {
        add_text_field(b, !strcmp(type, "password") ? FIELD_PASSWORD : FIELD_TEXT, tag, end, 0);
    }
}

static const char *add_textarea(struct builder *b, const char *tag, const char *end, const char *content)
{
    char text[FIELD_VALUE_MAX];
    const char *next = element_text(content, "textarea", text, sizeof(text));
    add_text_field(b, FIELD_TEXT, tag, end, text);
    return next;
}

static const char *add_button(struct builder *b, const char *tag, const char *end, const char *content)
{
    char label[64];
    const char *next = element_text(content, "button", label, sizeof(label));
    char type[16] = "submit";
    attribute(tag, end, "type", type, sizeof(type));
    lowercase(type);
    bool scripted = number_attribute(tag, end, "data-flint-node") > 0;
    bool submits = !strcmp(type, "submit") && b->form >= 0;
    if (!submits && !scripted)
        return next;
    if (!label[0] && !attribute(tag, end, "aria-label", label, sizeof(label)))
        str_copy(label, submits ? "Submit" : "Button", sizeof(label));
    if (add_field(b, submits ? FIELD_SUBMIT : FIELD_BUTTON, tag, end))
        place_label(b, label, STYLE_BUTTON, b->page->field_count - 1);
    return next;
}

static const char *add_select(struct builder *b, const char *tag, const char *end, const char *content)
{
    const char *close = closing_tag(content, "select");
    char label[64] = "";
    char value[FIELD_VALUE_MAX] = "";
    bool chosen = false;
    for (const char *p = content; p < close; p++) {
        if (*p != '<' || strncmp(p + 1, "option", 6))
            continue;
        const char *option_end = p + 7;
        while (option_end < close && *option_end != '>')
            option_end++;
        char unused[4];
        bool selected = attribute(p + 7, option_end, "selected", unused, sizeof(unused));
        if (chosen && !selected)
            continue;
        char text[64];
        text_before_tag(option_end + 1, text, sizeof(text));
        str_copy(label, text, sizeof(label));
        if (!attribute(p + 7, option_end, "value", value, sizeof(value)))
            str_copy(value, text, sizeof(value));
        if (selected)
            break;
        chosen = true;
    }
    struct field *field = add_field(b, FIELD_SELECT, tag, end);
    if (field) {
        str_copy(field->value, value, sizeof(field->value));
        char shown[64];
        format(shown, sizeof(shown), "%s \xe2\x96\xbe", label);
        place_label(b, shown, STYLE_QUIET, b->page->field_count - 1);
    }
    return skip_element(content, "select");
}

static void open_form(struct builder *b, const char *tag, const char *end)
{
    struct page *page = b->page;
    struct form *form = grow_item((void **)&page->forms, &page->form_count, &page->form_capacity, sizeof(struct form));
    if (!form)
        return;
    char action[URL_MAX] = "";
    char method[8] = "";
    attribute(tag, end, "action", action, sizeof(action));
    url_resolve(b->base, action, form->action, sizeof(form->action));
    attribute(tag, end, "method", method, sizeof(method));
    lowercase(method);
    form->post = !strcmp(method, "post");
    int node = number_attribute(tag, end, "data-flint-node");
    form->node = node > 0 ? node : -1;
    b->form = page->form_count - 1;
}

static void place_inline_image(struct builder *b, int index, int width)
{
    flush_word(b);
    if (b->bullet_pending)
        place_bullet(b);
    bool space = b->space_pending && b->x > b->indent;
    int gap = space ? 4 : 0;
    if (b->x + gap + width > b->limit && b->x > b->indent) {
        push_line(b);
        gap = 0;
    }
    b->x += gap;
    struct ink ink = plain_ink(STYLE_IMAGE);
    append_run(b, "", 0, ink, b->link, -1, width);
    b->page->runs[b->page->run_count - 1].image = index;
    b->space_pending = true;
}

static void place_image(struct builder *b, int index)
{
    flush_word(b);
    break_line(b);
    struct line *line = current_line(b->page);
    line->image = index;
    line->align = style_now(b)->line_align;
    line->right = b->limit;
    push_line(b);
}

static bool image_size(struct builder *b, const char *url, int *width, int *height)
{
    int natural_width, natural_height;
    int state = b->context && b->context->image_size
                    ? b->context->image_size(b->context->image_context, url, &natural_width, &natural_height)
                    : 0;
    if (state < 0) {
        *width = 0;
        *height = 0;
        return false;
    }
    if (state == 0)
        return *width && *height;
    if (*width && !*height)
        *height = natural_height * *width / (natural_width ? natural_width : 1);
    else if (*height && !*width)
        *width = natural_width * *height / (natural_height ? natural_height : 1);
    else if (!*width && !*height) {
        *width = natural_width;
        *height = natural_height;
    }
    return true;
}

static bool css_size(struct builder *b, int *width, int *height)
{
    int css_width = b->element_css.values[PROP_WIDTH];
    int css_height = b->element_css.values[PROP_HEIGHT];
    css_width = css_width > 0 ? css_width : 0;
    css_height = css_height > 0 ? css_height : 0;
    if (css_width && css_height) {
        *width = css_width;
        *height = css_height;
    } else if (css_width && *width) {
        *height = *height * css_width / *width;
        *width = css_width;
    } else if (css_height && *height) {
        *width = *width * css_height / *height;
        *height = css_height;
    } else {
        return false;
    }
    return *width > 0 && *height > 0;
}

static void svg_box(const char *tag, const char *end, int *width, int *height)
{
    char view[64];
    if (!attribute(tag, end, "viewbox", view, sizeof(view)))
        return;
    int numbers[4] = { 0, 0, 0, 0 };
    const char *p = view;
    for (int i = 0; i < 4 && *p; i++) {
        while (*p == ' ' || *p == ',')
            p++;
        while (*p >= '0' && *p <= '9')
            numbers[i] = numbers[i] * 10 + (*p++ - '0');
        while (*p && *p != ' ' && *p != ',')
            p++;
    }
    if (numbers[2] <= 0 || numbers[3] <= 0)
        return;
    if (!*width && !*height) {
        *width = numbers[2];
        *height = numbers[3];
    } else if (!*height) {
        *height = *width * numbers[3] / numbers[2];
    } else if (!*width) {
        *width = *height * numbers[2] / numbers[3];
    }
}

static const char *add_svg(struct builder *b, const char *tag, const char *end, const char *start, const char *content)
{
    struct page *page = b->page;
    const char *close = closing_tag(content, "svg");
    const char *after = skip_element(content, "svg");
    if (page->image_count >= MAX_IMAGES || !*close)
        return after;
    int offset = add_text(page, start, (int)(after - start));
    if (offset < 0)
        return after;
    int width = number_attribute(tag, end, "width");
    int height = number_attribute(tag, end, "height");
    char percent[16];
    if (!width && attribute(tag, end, "width", percent, sizeof(percent)) && contains(percent, "%"))
        width = b->limit - b->indent;
    svg_box(tag, end, &width, &height);
    css_size(b, &width, &height);
    if (width <= 0 || height <= 0)
        return after;
    struct image_ref *ref = grow_item((void **)&page->images, &page->image_count, &page->image_capacity,
                                      sizeof(struct image_ref));
    if (!ref)
        return after;
    uint32_t hash = 2166136261u;
    for (const char *c = start; c < after; c++)
        hash = (hash ^ (uint8_t)*c) * 16777619u;
    format(ref->url, sizeof(ref->url), "inline-svg:%x:%d", hash, (int)(after - start));
    ref->source = offset;
    ref->link = b->link;
    int max = b->limit - b->indent;
    if (width > max) {
        height = height * max / width;
        width = max;
    }
    ref->width = width;
    ref->height = height;
    if (height <= 64 && width <= 320) {
        place_inline_image(b, page->image_count - 1, width);
    } else {
        ref->x = b->indent;
        place_image(b, page->image_count - 1);
    }
    return after;
}

static void add_image(struct builder *b, const char *tag, const char *end)
{
    struct page *page = b->page;
    char src[URL_MAX] = "";
    char alt[128] = "";
    attribute(tag, end, "alt", alt, sizeof(alt));
    if (!attribute(tag, end, "src", src, sizeof(src)) || !src[0] || !strncmp(src, "data:", 5))
        attribute(tag, end, "data-src", src, sizeof(src));
    int width = number_attribute(tag, end, "width");
    int height = number_attribute(tag, end, "height");
    bool tiny = (width && width < MIN_IMAGE) || (height && height < MIN_IMAGE);
    if (src[0] && strncmp(src, "data:", 5) && !tiny && page->image_count < MAX_IMAGES) {
        struct image_ref *ref = grow_item((void **)&page->images, &page->image_count, &page->image_capacity,
                                          sizeof(struct image_ref));
        if (!ref)
            return;
        url_resolve(b->base, src, ref->url, sizeof(ref->url));
        ref->link = b->link;
        ref->source = -1;
        ref->multiply = b->element_css.values[PROP_BLEND] == 1;
        bool known = image_size(b, ref->url, &width, &height);
        known = css_size(b, &width, &height) || known;
        int max = b->limit - b->indent;
        if (style_now(b)->image_limit && max > style_now(b)->image_limit)
            max = style_now(b)->image_limit;
        if (known && width > max) {
            height = height * max / width;
            width = max;
        }
        if (known && height > MAX_IMAGE_HEIGHT) {
            width = width * MAX_IMAGE_HEIGHT / height;
            height = MAX_IMAGE_HEIGHT;
        }
        if (known && width >= 8 && height >= 8 && height <= 64 && width <= 320) {
            ref->width = width;
            ref->height = height;
            place_inline_image(b, page->image_count - 1, width);
            return;
        }
        if (known && width >= MIN_IMAGE && height >= MIN_IMAGE) {
            ref->x = b->indent;
            ref->width = width;
            ref->height = height;
            place_image(b, page->image_count - 1);
            return;
        }
        if (known)
            return;
    }
    if (alt[0]) {
        flush_word(b);
        char label[sizeof(alt) + 8];
        format(label, sizeof(label), "[%s]", alt);
        b->space_pending = true;
        place_word(b, label, (int)strlen(label), plain_ink(STYLE_QUIET));
        b->space_pending = true;
    }
}

static void add_stylesheet(struct builder *b, const char *tag, const char *end)
{
    struct page *page = b->page;
    char rel[64] = "";
    char media[64] = "";
    char href[URL_MAX];
    if (page->stylesheet_count == STYLESHEETS_MAX || !attribute(tag, end, "rel", rel, sizeof(rel)) ||
        !attribute(tag, end, "href", href, sizeof(href)) || !href[0])
        return;
    lowercase(rel);
    attribute(tag, end, "media", media, sizeof(media));
    lowercase(media);
    if (!contains(rel, "stylesheet") || contains(rel, "alternate"))
        return;
    if (contains(media, "print") && !contains(media, "screen") && !contains(media, "all"))
        return;
    url_resolve(b->base, href, page->stylesheets[page->stylesheet_count++], URL_MAX);
}

static struct css_element *describe_element(struct builder *b, const char *name, const char *tag, const char *end)
{
    int slot = b->depth < ELEMENT_DEPTH ? b->depth : ELEMENT_DEPTH - 1;
    struct css_element *element = &b->elements[slot];
    str_copy(element->tag, name, sizeof(element->tag));
    element->id[0] = 0;
    element->classes[0] = 0;
    attribute(tag, end, "id", element->id, sizeof(element->id));
    attribute(tag, end, "class", element->classes, sizeof(element->classes));
    return element;
}

static bool tag_is_block(const char *name)
{
    return (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2]) ||
           NAME_IS(name, "p", "div", "ul", "ol", "menu", "li", "dl", "dt", "dd", "table", "tr", "blockquote", "pre",
                   "figure", "figcaption", "section", "article", "header", "footer", "nav", "main", "aside", "form",
                   "fieldset", "address", "center", "details", "summary", "caption", "tbody", "thead", "tfoot",
                   "body", "html", "hgroup", "legend");
}

static int heading_size(const char *name)
{
    static const int sizes[] = { 28, 21, 17, 14, 13, 12 };
    return sizes[name[1] - '1'];
}

static bool is_heading(const char *name)
{
    return name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2];
}

static int default_margin(struct builder *b, const char *name)
{
    if (is_heading(name))
        return name[1] == '1' ? 16 : name[1] == '2' ? 14 : 10;
    if (NAME_IS(name, "ul", "ol", "menu", "dl"))
        return b->list_depth ? 0 : 10;
    return NAME_IS(name, "p", "blockquote", "pre", "figure", "table") ? BLANK_HEIGHT : 0;
}

static int default_indent(struct builder *b, const char *name)
{
    if (!NAME_IS(name, "ul", "ol", "menu", "blockquote", "dd"))
        return 0;
    return b->page->monospace ? (ui_advance(&face_mono, ' ') >> 6) * 3 : LIST_INDENT;
}

static void element_style(struct builder *b, const char *tag, const char *end, int depth, struct css_style *style)
{
    css_style_clear(style);
    if (!b->context->ignore_styles) {
        css_match(b->context->css, b->elements, depth, style);
        css_match(&b->local_css, b->elements, depth, style);
        char inline_style[512];
        if (attribute(tag, end, "style", inline_style, sizeof(inline_style)))
            css_inline(inline_style, style);
    }
    char value[64];
    if (style->values[PROP_BACKGROUND] == CSS_UNSET && attribute(tag, end, "bgcolor", value, sizeof(value)))
        style->values[PROP_BACKGROUND] = css_color(value);
    if (style->values[PROP_COLOR] == CSS_UNSET && attribute(tag, end, "color", value, sizeof(value)))
        style->values[PROP_COLOR] = css_color(value);
    if (style->values[PROP_TEXT_ALIGN] == CSS_UNSET && attribute(tag, end, "align", value, sizeof(value)))
        style->values[PROP_TEXT_ALIGN] = !strcmp(value, "center") ? ALIGN_CENTER
                                         : !strcmp(value, "right") ? ALIGN_RIGHT
                                                                   : CSS_UNSET;
}

static bool is_color(int value)
{
    return value != CSS_UNSET && value != CSS_TRANSPARENT;
}

static void inherit(struct builder *b, const char *name, const struct css_style *css, struct computed *c)
{
    const struct computed *parent = style_now(b);
    *c = *parent;
    c->background = parent->block ? CSS_TRANSPARENT : parent->background;
    c->block = false;
    c->pre = false;
    c->box = -1;
    c->margin_bottom = 0;
    c->padding_bottom = 0;
    if (is_heading(name)) {
        c->size = heading_size(name);
        c->weight = 700;
    } else if (NAME_IS(name, "b", "strong", "th", "dt")) {
        c->weight = 700;
    } else if (!strcmp(name, "small")) {
        c->size = 12;
    } else if (!strcmp(name, "big")) {
        c->size = 17;
    } else if (NAME_IS(name, "code", "kbd", "samp", "tt", "pre")) {
        c->mono = true;
    } else if (!strcmp(name, "center")) {
        c->align = ALIGN_CENTER;
    } else if (!strcmp(name, "table")) {
        c->align = ALIGN_LEFT;
    } else if (!strcmp(name, "a")) {
        c->color = CSS_UNSET;
        c->underline = true;
    }
    const int *v = css->values;
    if (is_color(v[PROP_COLOR]))
        c->color = v[PROP_COLOR];
    if (v[PROP_FONT_SIZE] != CSS_UNSET)
        c->size = v[PROP_FONT_SIZE] < 0 ? parent->size * -v[PROP_FONT_SIZE] / 100 : v[PROP_FONT_SIZE];
    c->size = c->size < 9 ? 9 : c->size > 48 ? 48 : c->size;
    if (v[PROP_FONT_WEIGHT] != CSS_UNSET)
        c->weight = v[PROP_FONT_WEIGHT];
    if (v[PROP_TEXT_ALIGN] != CSS_UNSET)
        c->align = v[PROP_TEXT_ALIGN];
    if (v[PROP_TEXT_DECORATION] != CSS_UNSET)
        c->underline = v[PROP_TEXT_DECORATION];
    if (v[PROP_LIST_STYLE] != CSS_UNSET)
        c->list_none = v[PROP_LIST_STYLE];
    if (NAME_IS(name, "td", "th"))
        c->in_cell = true;
    c->closed_details = false;
    c->in_flex = parent->flex_row;
    c->in_item = parent->in_item || (parent->flex_row && parent->item_inline);
    c->item_inline = false;
    c->flex_row = false;
    c->row = -1;
    c->gap = 0;
}

static int open_box(struct builder *b, int color, int border)
{
    struct page *page = b->page;
    struct box *box = grow_item((void **)&page->boxes, &page->box_count, &page->box_capacity, sizeof(struct box));
    if (!box)
        return -1;
    *box = (struct box){ page->line_count - 1, -1, b->indent, b->limit - b->indent, color, border };
    return page->box_count - 1;
}

static void close_box(struct builder *b, int index)
{
    if (index < 0)
        return;
    struct page *page = b->page;
    page->boxes[index].last_line = current_line(page)->run_count ? page->line_count - 1 : page->line_count - 2;
}

static void enter_block(struct builder *b, const char *name, const struct css_style *css, struct computed *c)
{
    const int *v = css->values;
    flush_word(b);
    break_line(b);
    c->block = true;
    push_spacer(b, v[PROP_MARGIN_TOP] != CSS_UNSET ? v[PROP_MARGIN_TOP] : default_margin(b, name));
    int background = v[PROP_BACKGROUND];
    int border = v[PROP_BORDER_BOTTOM];
    if (NAME_IS(name, "body", "html") && is_color(background))
        b->page->background = background;
    else if (is_color(background) || is_color(border))
        c->box = open_box(b, background, border);
    push_spacer(b, v[PROP_PADDING_TOP] != CSS_UNSET ? v[PROP_PADDING_TOP] : 0);
    bool explicit_left = v[PROP_MARGIN_LEFT] != CSS_UNSET || v[PROP_PADDING_LEFT] != CSS_UNSET;
    int left = explicit_left ? (v[PROP_MARGIN_LEFT] != CSS_UNSET ? v[PROP_MARGIN_LEFT] : 0) +
                                   (v[PROP_PADDING_LEFT] != CSS_UNSET ? v[PROP_PADDING_LEFT] : 0)
                             : default_indent(b, name);
    if (b->indent + left < b->limit - 120)
        b->indent += left;
    int width = v[PROP_WIDTH];
    if (width > 40 && width < b->limit - b->indent) {
        if (v[PROP_CENTERED] == 1)
            b->indent += (b->limit - b->indent - width) / 2;
        b->limit = b->indent + width;
    }
    b->x = b->indent;
    c->margin_bottom = v[PROP_MARGIN_BOTTOM] != CSS_UNSET ? v[PROP_MARGIN_BOTTOM] : default_margin(b, name);
    c->padding_bottom = v[PROP_PADDING_BOTTOM] != CSS_UNSET ? v[PROP_PADDING_BOTTOM] : 0;
}

static void leave_element(struct builder *b)
{
    flush_word(b);
    struct computed *c = &b->computed[--b->depth];
    b->link = c->link_before;
    if (c->pre && b->pre)
        b->pre--;
    if (!strcmp(b->elements[b->depth].tag, "li"))
        b->bullet_pending = false;
    if (NAME_IS(b->elements[b->depth].tag, "ul", "ol", "menu") && b->list_depth)
        b->list_depth--;
    if (!c->block) {
        close_box(b, c->box);
        return;
    }
    if (c->row >= 0) {
        push_marker(b, LINE_ROW_END);
        b->row_depth = c->row;
    }
    break_line(b);
    push_spacer(b, c->padding_bottom);
    close_box(b, c->box);
    b->indent = c->indent_before;
    b->limit = c->limit_before;
    push_spacer(b, c->margin_bottom);
    b->x = b->indent;
}

static const char *tag_name(const char *cursor, char *name, size_t size, bool *closing)
{
    *closing = cursor[1] == '/';
    const char *p = cursor + (*closing ? 2 : 1);
    size_t length = 0;
    while (*p && *p != '>' && *p != ' ' && *p != '/' && *p != '\n' && *p != '\t' && *p != '\r') {
        if (length + 1 < size)
            name[length++] = lower(*p);
        p++;
    }
    name[length] = 0;
    char quote = 0;
    while (*p && (quote || *p != '>')) {
        if ((*p == '"' || *p == '\'') && (!quote || quote == *p))
            quote = quote ? 0 : *p;
        p++;
    }
    return p;
}

static void finish_child(int *count, bool *content)
{
    *count += *content;
    *content = false;
}

static void scan_children(const char *cursor, int *count, int *chars)
{
    *count = 0;
    *chars = 0;
    int depth = 0;
    bool content = false;
    const char *limit = cursor + SCAN_LIMIT;
    while (*cursor && cursor < limit) {
        if (*cursor != '<') {
            bool visible = *cursor != ' ' && *cursor != '\n' && *cursor != '\t' && *cursor != '\r';
            *chars += visible;
            content = content || (visible && depth);
            cursor++;
            continue;
        }
        if (!strncmp(cursor, "<!--", 4)) {
            cursor += 4;
            while (*cursor && strncmp(cursor, "-->", 3))
                cursor++;
            cursor += *cursor ? 3 : 0;
            continue;
        }
        char name[16];
        bool closing;
        const char *end = tag_name(cursor, name, sizeof(name), &closing);
        const char *next = *end ? end + 1 : end;
        if (!name[0]) {
            cursor = next;
            continue;
        }
        if (closing) {
            if (!depth)
                return;
            if (!--depth)
                finish_child(count, &content);
            cursor = next;
            continue;
        }
        if (NAME_IS(name, "script", "style", "template", "noscript", "svg", "iframe")) {
            if (!strcmp(name, "svg")) {
                content = true;
                if (!depth)
                    finish_child(count, &content);
            }
            cursor = skip_element(next, name);
            continue;
        }
        bool void_element = NAME_IS(name, "img", "br", "hr", "input", "meta", "link", "area", "base", "col", "wbr",
                                    "source", "embed", "param", "track") ||
                            (end > cursor && end[-1] == '/');
        if (NAME_IS(name, "img", "input", "video", "button", "select", "textarea", "canvas", "picture"))
            content = true;
        if (void_element && !depth)
            finish_child(count, &content);
        if (!void_element)
            depth++;
        cursor = next;
    }
    finish_child(count, &content);
}

static int grid_columns(const struct builder *b, const struct css_style *css)
{
    int columns = css->values[PROP_GRID_COLUMNS];
    int width = b->limit - b->indent;
    if (columns < 0) {
        int minimum = -columns;
        columns = width / minimum;
    }
    return columns < 1 ? 1 : columns > 24 ? 24 : columns;
}

static bool start_row(struct builder *b, const char *name, const struct css_style *css, const char *content,
                      struct computed *c, int *children)
{
    *children = -1;
    int display = css->values[PROP_DISPLAY];
    bool grid = display == DISPLAY_GRID && css->values[PROP_GRID_COLUMNS] != CSS_UNSET;
    bool flex = display == DISPLAY_FLEX && css->values[PROP_FLEX_COLUMN] != 1;
    if (!grid && !flex)
        return false;
    int count, chars;
    scan_children(content, &count, &chars);
    *children = count;
    if (b->row_depth >= ROW_DEPTH || b->page->monospace || NAME_IS(name, "ul", "ol", "table"))
        return false;
    if (count < 2)
        return false;
    int width = b->limit - b->indent;
    int columns = grid ? grid_columns(b, css) : count;
    if (columns < 2)
        return false;
    if (!grid && (count > 6 || chars * style_now(b)->size * 11 / 20 < width * 9 / 10))
        return false;
    if (!grid && width / columns < 110)
        return false;
    struct row *row = &b->rows[b->row_depth];
    int gap = css->values[PROP_GAP] != CSS_UNSET ? css->values[PROP_GAP] : grid ? 16 : 20;
    *row = (struct row){ columns, count, 0, 0, b->indent, b->limit, b->indent, gap < 8 ? 12 : gap,
                         grid ? css->values[PROP_GRID_FIRST] : 0, grid ? css->values[PROP_GRID_LAST] : 0, grid, -1 };
    row->areas = grid && css->values[PROP_GRID_AREAS] != CSS_UNSET ? css->values[PROP_GRID_AREAS] : -1;
    if (row->first == CSS_UNSET)
        row->first = 0;
    if (row->last == CSS_UNSET || columns < 2)
        row->last = 0;
    c->row = b->row_depth++;
    c->flex_row = false;
    return true;
}

static int column_width(const struct row *row, int column, const struct css_style *css)
{
    int remaining = row->columns - column;
    int room = row->right - row->cursor - row->gap * (remaining - 1);
    int full = row->right - row->left - row->gap * (row->columns - 1);
    if (column == 0 && row->first > 0 && row->first < full / 2)
        return row->first;
    if (column == row->columns - 1 || remaining <= 1)
        return room;
    if (row->last > 0 && row->last < full / 2) {
        int middle = room - row->last - row->gap;
        return middle / (remaining - 1);
    }
    if (!row->grid) {
        int percent = css->values[PROP_PERCENT];
        if (percent != CSS_UNSET && percent >= 800 && percent <= 9000)
            return full * percent / 10000 < room ? full * percent / 10000 : room;
        int width = css->values[PROP_WIDTH];
        if (width > 60 && width < room)
            return width;
    }
    return room / remaining;
}

static int track_x(const struct row *row, int track)
{
    int full = row->right - row->left - row->gap * (row->columns - 1);
    int first = row->first > 0 && row->first < full - 80 ? row->first : 0;
    int last = row->last > 0 && row->last < full - first - 80 && row->columns > 1 ? row->last : 0;
    int flexible = row->columns - (first ? 1 : 0) - (last ? 1 : 0);
    int unit = flexible > 0 ? (full - first - last) / flexible : 0;
    int x = row->left;
    for (int i = 0; i < track; i++) {
        int width = i == 0 && first ? first : i == row->columns - 1 && last ? last : unit;
        x += width + row->gap;
    }
    return x;
}

static void new_grid_row(struct builder *b, struct row *row)
{
    push_marker(b, LINE_ROW_END);
    push_marker(b, LINE_ROW_START);
    row->track = 0;
}

static void enter_grid_cell(struct builder *b, struct row *row, const struct css_style *css)
{
    int start = css->values[PROP_GRID_START] > 0 ? css->values[PROP_GRID_START] - 1 : -1;
    int span = css->values[PROP_GRID_SPAN] > 0 ? css->values[PROP_GRID_SPAN] : 1;
    int area_start, area_span;
    if (css->values[PROP_GRID_AREA] != CSS_UNSET &&
        css_grid_area(row->areas, css->values[PROP_GRID_AREA], &area_start, &area_span)) {
        start = area_start;
        span = area_span;
    }
    span = span > row->columns ? row->columns : span;
    if (start >= row->columns)
        start = -1;
    if (row->index) {
        if ((start >= 0 && start < row->track) || row->track + span > row->columns ||
            (start >= 0 && start + span > row->columns))
            new_grid_row(b, row);
        else
            push_marker(b, LINE_COLUMN);
    }
    int track = start >= 0 ? start : row->track;
    track = track + span > row->columns ? row->columns - span : track;
    int left = track_x(row, track);
    int right = track + span >= row->columns ? row->right : track_x(row, track + span) - row->gap;
    b->indent = left;
    b->limit = right > left + 40 ? right : left + 40;
    row->track = track + span;
    row->index++;
    b->x = b->indent;
}

static void enter_column(struct builder *b, struct row *row, const struct css_style *css)
{
    if (row->grid) {
        enter_grid_cell(b, row, css);
        return;
    }
    int column = row->index % row->columns;
    if (row->index && !column) {
        push_marker(b, LINE_ROW_END);
        push_marker(b, LINE_ROW_START);
        row->cursor = row->left;
    } else if (row->index) {
        push_marker(b, LINE_COLUMN);
    }
    int width = column_width(row, column, css);
    width = width < 60 ? 60 : width;
    b->indent = row->cursor;
    b->limit = row->cursor + width;
    row->cursor += width + row->gap;
    row->index++;
    b->x = b->indent;
}

static bool hidden_style(const struct css_style *css)
{
    const int *v = css->values;
    if (v[PROP_CLIPPED] == 1 && v[PROP_POSITION] == 1)
        return true;
    if (v[PROP_OFFSCREEN] == 1 && v[PROP_POSITION] == 1)
        return true;
    if (v[PROP_POSITION] == 1 && (v[PROP_WIDTH] == 1 || v[PROP_HEIGHT] == 1 || v[PROP_HEIGHT] == 0))
        return true;
    return v[PROP_OFFSCREEN] == 1 && v[PROP_POSITION] == CSS_UNSET && v[PROP_CLIPPED] == CSS_UNSET &&
           v[PROP_WIDTH] == CSS_UNSET;
}

static bool implicitly_closes(const char *open, const char *name)
{
    if (!strcmp(open, name))
        return NAME_IS(name, "p", "li", "tr", "td", "th", "option", "dt", "dd");
    return NAME_IS(name, "td", "th") && NAME_IS(open, "td", "th");
}

static void close_element(struct builder *b, const char *name)
{
    for (int i = b->depth - 1; i >= 0; i--) {
        if (!strcmp(b->elements[i].tag, name)) {
            while (b->depth > i)
                leave_element(b);
            return;
        }
    }
}

static bool enter_element(struct builder *b, const char *name, const char *tag, const char *end, bool pushed)
{
    while (b->depth && implicitly_closes(b->elements[b->depth - 1].tag, name))
        leave_element(b);
    describe_element(b, name, tag, end);
    int depth = b->depth < ELEMENT_DEPTH ? b->depth + 1 : ELEMENT_DEPTH;
    struct css_style css;
    element_style(b, tag, end, depth, &css);
    b->element_css = css;
    bool protected = NAME_IS(name, "html", "body", "main");
    if (!protected && (css.values[PROP_DISPLAY] == DISPLAY_NONE || css.values[PROP_VISIBILITY] == 1 ||
                       hidden_style(&css)))
        return true;
    if (!pushed || b->depth >= ELEMENT_DEPTH)
        return false;
    struct computed c;
    inherit(b, name, &css, &c);
    c.indent_before = b->indent;
    c.limit_before = b->limit;
    c.link_before = b->link;
    int display = css.values[PROP_DISPLAY];
    bool block = display != CSS_UNSET ? display == DISPLAY_BLOCK || display == DISPLAY_FLEX || display == DISPLAY_GRID
                                      : tag_is_block(name);
    if (display == DISPLAY_GRID)
        c.image_limit = 320;
    const struct computed *parent = style_now(b);
    struct row *row = parent->row >= 0 ? &b->rows[parent->row] : 0;
    if (row)
        block = true;
    if ((parent->in_cell || parent->flex_row) &&
        !NAME_IS(name, "table", "tr", "td", "th", "ul", "ol", "li"))
        block = false;
    if (parent->in_item && !parent->in_cell && !NAME_IS(name, "table", "tr", "td", "th"))
        block = false;
    if (parent->flex_row && (NAME_IS(name, "ul", "ol", "li")))
        block = false;
    if (parent->flex_row && b->x > b->indent) {
        flush_word(b);
        b->x += parent->gap ? parent->gap : 8;
        b->space_pending = false;
    }
    if (display == DISPLAY_FLEX && css.values[PROP_FLEX_COLUMN] != 1) {
        c.flex_row = true;
        c.gap = css.values[PROP_GAP] != CSS_UNSET ? css.values[PROP_GAP] : 0;
    }
    char unused[32];
    if (!strcmp(name, "details") && !attribute(tag, end, "open", unused, sizeof(unused)))
        c.closed_details = true;
    bool cell_color = NAME_IS(name, "td", "th") && attribute(tag, end, "bgcolor", unused, sizeof(unused));
    if (NAME_IS(name, "table", "tr"))
        c.in_cell = false;
    if (block) {
        if (row)
            enter_column(b, row, &css);
        int children;
        bool rows = start_row(b, name, &css, end + 1, &c, &children);
        c.item_inline = c.flex_row && children >= 2;
        c.line_align = c.flex_row && css.values[PROP_JUSTIFY] == ALIGN_CENTER ? ALIGN_CENTER : c.align;
        enter_block(b, name, &css, &c);
        if (rows) {
            b->rows[c.row].left = b->indent;
            b->rows[c.row].right = b->limit;
            b->rows[c.row].cursor = b->indent;
            push_marker(b, LINE_ROW_START);
        }
    } else {
        flush_word(b);
        if (cell_color && is_color(css.values[PROP_BACKGROUND]))
            c.box = open_box(b, css.values[PROP_BACKGROUND], CSS_TRANSPARENT);
        else if (is_color(css.values[PROP_BACKGROUND]))
            c.background = css.values[PROP_BACKGROUND];
    }
    if (!strcmp(name, "pre")) {
        c.pre = true;
        b->pre++;
    }
    b->computed[b->depth] = c;
    b->depth++;
    return false;
}

static void handle_open(struct builder *b, const char *name, const char *tag, const char *end)
{
    char value[URL_MAX];
    if (!strcmp(name, "br")) {
        push_line(b);
    } else if (!strcmp(name, "a")) {
        if (attribute(tag, end, "href", value, sizeof(value)))
            open_link(b, value);
    } else if (NAME_IS(name, "ul", "ol", "menu")) {
        if (b->list_depth < LIST_DEPTH) {
            b->list_ordered[b->list_depth] = !strcmp(name, "ol");
            b->list_counter[b->list_depth] = 0;
        }
        b->list_depth++;
    } else if (!strcmp(name, "li")) {
        if (style_now(b)->block && !style_now(b)->list_none)
            start_list_item(b);
        else
            b->space_pending = true;
    } else if (NAME_IS(name, "td", "th")) {
        b->space_pending = true;
    } else if (!strcmp(name, "img")) {
        add_image(b, tag, end);
    } else if (!strcmp(name, "form")) {
        open_form(b, tag, end);
    } else if (!strcmp(name, "link")) {
        add_stylesheet(b, tag, end);
    } else if (!strcmp(name, "hr")) {
        push_spacer(b, 8);
        break_line(b);
        current_line(b->page)->image = LINE_RULE;
        push_line(b);
        push_spacer(b, 8);
    } else if (!strcmp(name, "input")) {
        add_input(b, tag, end);
    }
}

static void handle_close(struct builder *b, const char *name)
{
    flush_word(b);
    close_element(b, name);
    if (!strcmp(name, "form"))
        b->form = -1;
}

static bool hidden(const char *tag, const char *end)
{
    char value[128];
    if (attribute(tag, end, "hidden", value, sizeof(value)))
        return true;
    if (attribute(tag, end, "aria-hidden", value, sizeof(value)) && !strcmp(value, "true"))
        return true;
    if (attribute(tag, end, "style", value, sizeof(value))) {
        for (char *c = value; *c; c++)
            if (!strncmp(c, "display:none", 12) || !strncmp(c, "display: none", 13))
                return true;
    }
    return false;
}

static const char *handle_tag(struct builder *b, const char *cursor)
{
    if (!strncmp(cursor, "<!--", 4)) {
        const char *end = cursor + 4;
        while (*end && strncmp(end, "-->", 3))
            end++;
        return *end ? end + 3 : end;
    }
    if (cursor[1] == '!' || cursor[1] == '?') {
        while (*cursor && *cursor != '>')
            cursor++;
        return *cursor ? cursor + 1 : cursor;
    }
    bool closing = cursor[1] == '/';
    const char *p = cursor + (closing ? 2 : 1);
    char name[16];
    size_t length = 0;
    while (*p && *p != '>' && *p != ' ' && *p != '/' && *p != '\n' && *p != '\t' && *p != '\r') {
        if (length + 1 < sizeof(name))
            name[length++] = lower(*p);
        p++;
    }
    name[length] = 0;
    char quote = 0;
    const char *end = p;
    while (*end && (quote || *end != '>')) {
        if ((*end == '"' || *end == '\'') && (!quote || quote == *end))
            quote = quote ? 0 : *end;
        end++;
    }
    const char *next = *end ? end + 1 : end;
    if (!length)
        return next;
    if (closing) {
        handle_close(b, name);
        return next;
    }
    if (!strcmp(name, "title"))
        return element_text(next, "title", b->page->title, sizeof(b->page->title));
    if (!strcmp(name, "style")) {
        const char *close = closing_tag(next, "style");
        css_parse(&b->local_css, next, (size_t)(close - next));
        return skip_element(next, "style");
    }
    bool void_element = NAME_IS(name, "img", "br", "hr", "input", "meta", "link", "area", "base", "col", "wbr",
                                "source", "embed", "param", "track");
    char language[16];
    bool other_language = !strcmp(name, "a") && attribute(p, end, "hreflang", language, sizeof(language));
    if (NAME_IS(name, "script", "template", "iframe", "object", "noembed", "math") || other_language ||
        (!void_element && hidden(p, end)))
        return skip_element(next, name);
    if (style_now(b)->closed_details && strcmp(name, "summary"))
        return void_element ? next : skip_element(next, name);
    bool consumed = NAME_IS(name, "textarea", "button", "select", "svg");
    bool self_closing = end > p && end[-1] == '/';
    if (enter_element(b, name, p, end, !(void_element || consumed || self_closing)))
        return void_element ? next : skip_element(next, name);
    flush_word(b);
    if (!strcmp(name, "textarea"))
        return add_textarea(b, p, end, next);
    if (!strcmp(name, "button"))
        return add_button(b, p, end, next);
    if (!strcmp(name, "select"))
        return add_select(b, p, end, next);
    if (!strcmp(name, "svg"))
        return add_svg(b, p, end, cursor, next);
    handle_open(b, name, p, end);
    return next;
}

static struct page *new_page(int width, bool monospace)
{
    struct page *page = malloc(sizeof(struct page));
    if (!page)
        return 0;
    memset(page, 0, sizeof(*page));
    page->width = width < 160 ? 160 : width;
    page->monospace = monospace;
    page->background = 0xffffff;
    if (!grow((void **)&page->lines, &page->line_capacity, 1, sizeof(struct line))) {
        free(page);
        return 0;
    }
    page->lines[0] = (struct line){ 0, 0, -1, 0, 0, 0, ALIGN_LEFT, page->width, 0 };
    page->line_count = 1;
    return page;
}

static int run_height(const struct page *page, const struct run *run, int *ascent)
{
    if (run->image >= 0) {
        int height = page->images[run->image].height;
        *ascent = height;
        return height + 6;
    }
    if (run->style & (STYLE_FIELD | STYLE_BUTTON | STYLE_CHECK) && run->field >= 0) {
        *ascent = FIELD_HEIGHT - 8;
        return FIELD_HEIGHT + 4;
    }
    const struct typeface *face = page_face(page, run->face);
    int height = ui_line_height(face);
    *ascent = face->ascent + (height - face->ascent - face->descent) / 2;
    return height;
}

static void measure_line(struct page *page, struct line *line)
{
    if (line->image >= 0) {
        line->height = page->images[line->image].height + IMAGE_GAP;
        return;
    }
    if (line->image == LINE_RULE) {
        line->height = RULE_HEIGHT;
        return;
    }
    if (line->image == LINE_SPACER) {
        line->height = line->space;
        return;
    }
    if (line->image <= LINE_ROW_START) {
        line->height = 0;
        return;
    }
    int ascent = 0;
    int descent = 0;
    for (int r = 0; r < line->run_count; r++) {
        int run_ascent;
        int height = run_height(page, &page->runs[line->first_run + r], &run_ascent);
        ascent = run_ascent > ascent ? run_ascent : ascent;
        descent = height - run_ascent > descent ? height - run_ascent : descent;
    }
    line->ascent = ascent;
    line->height = line->run_count ? ascent + descent : page->monospace ? 1 : BLANK_HEIGHT;
}

static void finish(struct builder *b)
{
    flush_word(b);
    struct page *page = b->page;
    while (b->depth)
        leave_element(b);
    while (page->line_count > 1 && !page->lines[page->line_count - 1].run_count &&
           (page->lines[page->line_count - 1].image == -1 || page->lines[page->line_count - 1].image == LINE_SPACER))
        page->line_count--;
    for (int i = 0; i < page->box_count; i++)
        if (page->boxes[i].last_line >= page->line_count)
            page->boxes[i].last_line = page->line_count - 1;
    int y = 0;
    int bottom = 0;
    int tops[ROW_DEPTH * 2];
    int bottoms[ROW_DEPTH * 2];
    int depth = 0;
    for (int i = 0; i < page->line_count; i++) {
        struct line *line = &page->lines[i];
        measure_line(page, line);
        if (line->image == LINE_ROW_START && depth < ROW_DEPTH * 2) {
            tops[depth] = y;
            bottoms[depth++] = y;
        } else if (line->image == LINE_COLUMN && depth) {
            bottoms[depth - 1] = y > bottoms[depth - 1] ? y : bottoms[depth - 1];
            y = tops[depth - 1];
        } else if (line->image == LINE_ROW_END && depth) {
            depth--;
            y = y > bottoms[depth] ? y : bottoms[depth];
        }
        line->y = y;
        y += line->height;
        bottom = y > bottom ? y : bottom;
    }
    page->height = bottom;
}

static void start_builder(struct builder *b, struct page *page, bool mono)
{
    b->page = page;
    b->link = -1;
    b->form = -1;
    b->limit = page->width;
    b->row_depth = 0;
    b->root = (struct computed){ .row = -1, .color = CSS_UNSET, .background = CSS_TRANSPARENT, .size = BASE_SIZE, .weight = 400,
                                 .mono = mono, .underline = true, .align = ALIGN_LEFT, .line_align = ALIGN_LEFT,
                                 .block = true, .box = -1,
                                 .link_before = -1 };
}

struct page *page_from_html(const char *html, int width, const struct page_context *context)
{
    static struct builder b;
    memset(&b, 0, sizeof(b));
    struct page *page = new_page(width, context->monospace);
    if (!page)
        return 0;
    start_builder(&b, page, false);
    b.base = context->base_url;
    b.context = context;
    const char *cursor = html;
    while (*cursor) {
        if (*cursor == '<' && (cursor[1] == '/' || cursor[1] == '!' || cursor[1] == '?' ||
                               (lower(cursor[1]) >= 'a' && lower(cursor[1]) <= 'z'))) {
            cursor = handle_tag(&b, cursor);
        } else if (*cursor == '&') {
            add_code(&b, decode_entity(&cursor));
        } else if ((unsigned char)*cursor >= 0x80) {
            add_code(&b, decode_utf8(&cursor));
        } else {
            add_char(&b, *cursor++);
        }
    }
    finish(&b);
    css_clear(&b.local_css);
    return b.page;
}

struct page *page_from_text(const char *text, int width, bool monospace)
{
    static struct builder b;
    memset(&b, 0, sizeof(b));
    struct page *page = new_page(width, monospace);
    if (!page)
        return 0;
    start_builder(&b, page, true);
    b.pre = 1;
    while (*text) {
        if ((unsigned char)*text >= 0x80)
            add_code(&b, decode_utf8(&text));
        else if (*text != '\r')
            add_char(&b, *text++);
        else
            text++;
    }
    finish(&b);
    return b.page;
}

int line_offset(const struct page *page, const struct line *line)
{
    if (line->align == ALIGN_LEFT || (!line->run_count && line->image < 0))
        return 0;
    int end;
    if (line->image >= 0) {
        end = page->images[line->image].x + page->images[line->image].width;
    } else {
        const struct run *last = &page->runs[line->first_run + line->run_count - 1];
        end = last->x + last->width;
    }
    int room = line->right - end;
    if (room <= 0)
        return 0;
    return line->align == ALIGN_CENTER ? room / 2 : room;
}

const char *page_link(const struct page *page, int link)
{
    return link >= 0 && link < page->link_count ? page->text + page->links[link] : 0;
}

void page_free(struct page *page)
{
    if (!page)
        return;
    free(page->text);
    free(page->runs);
    free(page->lines);
    free(page->links);
    free(page->forms);
    free(page->fields);
    free(page->images);
    free(page->boxes);
    free(page);
}
