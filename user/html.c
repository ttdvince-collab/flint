#include "html.h"

#define WORD_MAX 256
#define LIST_DEPTH 8
#define MAX_IMAGES 80
#define MIN_IMAGE 16
#define MAX_IMAGE_HEIGHT 1600
#define ELEMENT_DEPTH 64
#define LIST_INDENT 24
#define QUOTE_INDENT 24
#define BLANK_HEIGHT 10
#define FIELD_HEIGHT 26
#define RULE_HEIGHT 17
#define IMAGE_GAP 8

struct builder {
    struct page *page;
    const char *base;
    const struct page_context *context;
    struct css local_css;
    struct css_element elements[ELEMENT_DEPTH];
    int depth;
    int form;
    int x;
    int indent;
    bool space_pending;
    int link;
    int heading;
    int heading_level;
    int bold;
    int code;
    int pre;
    int list_depth;
    int list_counter[LIST_DEPTH];
    bool list_ordered[LIST_DEPTH];
    int quote_depth;
    char word[WORD_MAX + 4];
    int word_length;
    char bullet[16];
    bool bullet_pending;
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

static void push_line(struct builder *b)
{
    struct page *page = b->page;
    if (!grow((void **)&page->lines, &page->line_capacity, page->line_count + 1, sizeof(struct line)))
        return;
    page->lines[page->line_count++] = (struct line){ page->run_count, 0, -1, 0, 0, 0 };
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

static void paragraph_break(struct builder *b)
{
    break_line(b);
    struct page *page = b->page;
    const struct line *previous = page->line_count >= 2 ? &page->lines[page->line_count - 2] : 0;
    if (previous && (previous->run_count || previous->image != -1))
        push_line(b);
}

const struct typeface *page_face(const struct page *page, int style)
{
    if (page->monospace || (style & STYLE_CODE))
        return (style & (STYLE_BOLD | STYLE_HEADING | STYLE_H1 | STYLE_H2)) ? &face_mono_bold : &face_mono;
    if (style & STYLE_H1)
        return &face_h1;
    if (style & STYLE_H2)
        return &face_h2;
    if (style & STYLE_HEADING)
        return &face_h3;
    if (style & (STYLE_BOLD | STYLE_BUTTON))
        return &face_ui_bold;
    return &face_ui;
}

static int current_style(struct builder *b)
{
    int style = 0;
    if (b->link >= 0)
        style |= STYLE_LINK;
    if (b->heading)
        style |= b->heading_level == 1 ? STYLE_H1 : b->heading_level == 2 ? STYLE_H2 : STYLE_HEADING;
    if (b->bold)
        style |= STYLE_BOLD;
    if (b->code || b->pre)
        style |= STYLE_CODE;
    return style;
}

static void append_run(struct builder *b, const char *text, int length, int style, int link, int field, int width)
{
    struct page *page = b->page;
    struct line *line = current_line(page);
    struct run *last = line->run_count ? &page->runs[page->run_count - 1] : 0;
    int offset = add_text(page, text, length);
    if (offset < 0)
        return;
    if (last && field < 0 && last->field < 0 && last->style == style && last->link == link &&
        last->text + last->length == offset && last->x + last->width == b->x) {
        last->length += length;
        last->width += width;
    } else {
        if (!grow((void **)&page->runs, &page->run_capacity, page->run_count + 1, sizeof(struct run)))
            return;
        page->runs[page->run_count++] = (struct run){ offset, length, b->x, width, style, link, field };
        line->run_count++;
    }
    b->x += width;
}

static void append_text(struct builder *b, const char *text, int length, int style, int link)
{
    append_run(b, text, length, style, link, -1, ui_text_width_n(page_face(b->page, style), text, (size_t)length));
}

static void place_bullet(struct builder *b)
{
    b->bullet_pending = false;
    if (current_line(b->page)->run_count)
        push_line(b);
    int length = (int)strlen(b->bullet);
    int width = ui_text_width_n(page_face(b->page, STYLE_QUIET), b->bullet, (size_t)length);
    int gap = b->page->monospace ? ui_advance(&face_mono, ' ') >> 6 : 8;
    b->x = b->indent > width + gap ? b->indent - width - gap : 0;
    append_text(b, b->bullet, length, STYLE_QUIET, -1);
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

static void place_word(struct builder *b, const char *word, int length, int style)
{
    const struct typeface *face = page_face(b->page, style);
    int limit = b->page->width;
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
            bool joined = last && last->link == b->link && last->style == style && last->field < 0;
            append_text(b, " ", 1, joined ? style : style & ~STYLE_LINK, joined ? b->link : -1);
        }
        b->space_pending = false;
        int chunk = b->x + ui_text_width_n(face, word, (size_t)length) <= limit
                        ? length
                        : fitting_bytes(face, word, length, limit - b->x);
        append_text(b, word, chunk, style, b->link);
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
    place_word(b, b->word, b->word_length, current_style(b));
    b->word_length = 0;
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
    while (*cursor) {
        if (*cursor == '<') {
            bool closing = cursor[1] == '/';
            const char *p = cursor + (closing ? 2 : 1);
            size_t i = 0;
            while (i < length && lower(p[i]) == name[i])
                i++;
            char after = p[i];
            if (i == length && (after == '>' || after == ' ' || after == '\n' || after == '/' || after == '\t'))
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
    url_resolve(b->base, href, absolute, sizeof(absolute));
    int offset = add_text(page, absolute, (int)strlen(absolute) + 1);
    if (offset < 0 || !grow((void **)&page->links, &page->link_capacity, page->link_count + 1, sizeof(int)))
        return;
    page->links[page->link_count] = offset;
    b->link = page->link_count++;
}

static void start_list_item(struct builder *b)
{
    break_line(b);
    int level = b->list_depth > 0 ? b->list_depth - 1 : 0;
    if (b->list_depth && b->list_ordered[level])
        format(b->bullet, sizeof(b->bullet), "%d.", ++b->list_counter[level]);
    else
        str_copy(b->bullet, b->list_depth > 1 ? "\xe2\x97\xa6" : "\xe2\x80\xa2", sizeof(b->bullet));
    b->bullet_pending = true;
}

static void update_indent(struct builder *b)
{
    int unit = b->page->monospace ? (ui_advance(&face_mono, ' ') >> 6) * 3 : LIST_INDENT;
    int indent = b->list_depth * unit + b->quote_depth * (b->page->monospace ? unit : QUOTE_INDENT);
    b->indent = indent > b->page->width / 3 ? b->page->width / 3 : indent;
    if (!current_line(b->page)->run_count)
        b->x = b->indent;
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
    int limit = b->page->width;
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
    append_run(b, text, (int)strlen(text), style, -1, field, width);
    b->space_pending = true;
}

static void place_label(struct builder *b, const char *label, int style, int field)
{
    int width = ui_text_width(page_face(b->page, style | STYLE_BUTTON), label) + 24;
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
    if (strcmp(type, "submit") || b->form < 0)
        return next;
    if (!label[0] && !attribute(tag, end, "aria-label", label, sizeof(label)))
        str_copy(label, "Submit", sizeof(label));
    if (add_field(b, FIELD_SUBMIT, tag, end))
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
    b->form = page->form_count - 1;
}

static void place_image(struct builder *b, int index)
{
    flush_word(b);
    break_line(b);
    current_line(b->page)->image = index;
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
        bool known = image_size(b, ref->url, &width, &height);
        int max = page->width - b->indent;
        if (known && width > max) {
            height = height * max / width;
            width = max;
        }
        if (known && height > MAX_IMAGE_HEIGHT) {
            width = width * MAX_IMAGE_HEIGHT / height;
            height = MAX_IMAGE_HEIGHT;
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
        place_word(b, label, (int)strlen(label), STYLE_QUIET);
        b->space_pending = true;
    }
}

static void add_stylesheet(struct builder *b, const char *tag, const char *end)
{
    struct page *page = b->page;
    char rel[64] = "";
    char media[64] = "";
    char href[URL_MAX];
    if (page->stylesheet_count == 4 || !attribute(tag, end, "rel", rel, sizeof(rel)) ||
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

static bool implicitly_closes(const char *open, const char *name)
{
    if (!strcmp(open, name))
        return NAME_IS(name, "p", "li", "tr", "td", "th", "option", "dt", "dd");
    return NAME_IS(name, "td", "th") && NAME_IS(open, "td", "th");
}

static struct css_element *describe_element(struct builder *b, const char *name, const char *tag, const char *end)
{
    while (b->depth && implicitly_closes(b->elements[b->depth - 1].tag, name))
        b->depth--;
    int slot = b->depth < ELEMENT_DEPTH ? b->depth : ELEMENT_DEPTH - 1;
    struct css_element *element = &b->elements[slot];
    str_copy(element->tag, name, sizeof(element->tag));
    element->id[0] = 0;
    element->classes[0] = 0;
    attribute(tag, end, "id", element->id, sizeof(element->id));
    attribute(tag, end, "class", element->classes, sizeof(element->classes));
    return element;
}

static void close_element(struct builder *b, const char *name)
{
    for (int i = b->depth - 1; i >= 0; i--) {
        if (!strcmp(b->elements[i].tag, name)) {
            b->depth = i;
            return;
        }
    }
}

static bool css_hidden(struct builder *b, const char *name, const char *tag, const char *end, bool void_element)
{
    describe_element(b, name, tag, end);
    int depth = b->depth < ELEMENT_DEPTH ? b->depth + 1 : ELEMENT_DEPTH;
    const struct css *external = b->context->css;
    bool hidden = !b->context->ignore_styles &&
                  (css_hides(external, b->elements, depth) || css_hides(&b->local_css, b->elements, depth));
    if (!hidden && !void_element && b->depth < ELEMENT_DEPTH)
        b->depth++;
    return hidden;
}

static void handle_open(struct builder *b, const char *name, const char *tag, const char *end)
{
    char value[URL_MAX];
    if (NAME_IS(name, "p", "table", "blockquote", "figure", "dl", "pre", "hr", "section", "article", "address"))
        paragraph_break(b);
    else if (NAME_IS(name, "div", "br", "tr", "dt", "dd", "header", "footer", "nav", "main", "aside", "form",
                     "figcaption", "caption", "details", "summary", "center", "ul", "ol", "fieldset", "tbody"))
        break_line(b);
    if (!strcmp(name, "br"))
        push_line(b);
    if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2]) {
        paragraph_break(b);
        b->heading++;
        b->heading_level = name[1] - '0';
    } else if (!strcmp(name, "a")) {
        b->link = -1;
        if (attribute(tag, end, "href", value, sizeof(value)))
            open_link(b, value);
    } else if (NAME_IS(name, "b", "strong", "th", "dt")) {
        b->bold++;
    } else if (NAME_IS(name, "code", "kbd", "samp", "tt")) {
        b->code++;
    } else if (!strcmp(name, "pre")) {
        b->pre++;
    } else if (NAME_IS(name, "ul", "ol", "menu")) {
        if (b->list_depth < LIST_DEPTH) {
            b->list_ordered[b->list_depth] = !strcmp(name, "ol");
            b->list_counter[b->list_depth] = 0;
        }
        b->list_depth++;
        update_indent(b);
    } else if (!strcmp(name, "li")) {
        start_list_item(b);
    } else if (!strcmp(name, "blockquote")) {
        b->quote_depth++;
        update_indent(b);
    } else if (NAME_IS(name, "td", "th")) {
        b->space_pending = true;
    } else if (!strcmp(name, "img")) {
        add_image(b, tag, end);
    } else if (!strcmp(name, "form")) {
        open_form(b, tag, end);
    } else if (!strcmp(name, "link")) {
        add_stylesheet(b, tag, end);
    } else if (!strcmp(name, "hr")) {
        break_line(b);
        current_line(b->page)->image = LINE_RULE;
        push_line(b);
    } else if (!strcmp(name, "input")) {
        add_input(b, tag, end);
    }
}

static void handle_close(struct builder *b, const char *name)
{
    if (!strcmp(name, "li"))
        b->bullet_pending = false;
    if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2]) {
        flush_word(b);
        if (b->heading)
            b->heading--;
        paragraph_break(b);
        return;
    }
    flush_word(b);
    if (!strcmp(name, "a"))
        b->link = -1;
    else if (!strcmp(name, "form"))
        b->form = -1;
    else if (NAME_IS(name, "b", "strong", "th", "dt") && b->bold)
        b->bold--;
    else if (NAME_IS(name, "code", "kbd", "samp", "tt") && b->code)
        b->code--;
    else if (!strcmp(name, "pre") && b->pre)
        b->pre--;
    else if (NAME_IS(name, "ul", "ol", "menu") && b->list_depth) {
        b->list_depth--;
        update_indent(b);
    } else if (!strcmp(name, "blockquote") && b->quote_depth) {
        b->quote_depth--;
        update_indent(b);
    }
    if (NAME_IS(name, "p", "table", "blockquote", "figure", "dl", "pre", "section", "article", "ul", "ol"))
        paragraph_break(b);
    else if (NAME_IS(name, "div", "tr", "li", "dd", "header", "footer", "nav", "main", "aside", "form",
                     "figcaption", "caption", "details", "summary", "center", "title"))
        break_line(b);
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
        close_element(b, name);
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
    if (NAME_IS(name, "script", "svg", "template", "iframe", "object", "noembed", "math") || other_language ||
        (!void_element && hidden(p, end)))
        return skip_element(next, name);
    bool consumed = NAME_IS(name, "textarea", "button", "select");
    bool self_closing = end > p && end[-1] == '/';
    if (css_hidden(b, name, p, end, void_element || consumed || self_closing))
        return void_element ? next : skip_element(next, name);
    flush_word(b);
    if (!strcmp(name, "textarea"))
        return add_textarea(b, p, end, next);
    if (!strcmp(name, "button"))
        return add_button(b, p, end, next);
    if (!strcmp(name, "select"))
        return add_select(b, p, end, next);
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
    if (!grow((void **)&page->lines, &page->line_capacity, 1, sizeof(struct line))) {
        free(page);
        return 0;
    }
    page->lines[0] = (struct line){ 0, 0, -1, 0, 0, 0 };
    page->line_count = 1;
    return page;
}

static int run_height(const struct page *page, const struct run *run, int *ascent)
{
    if (run->style & (STYLE_FIELD | STYLE_BUTTON | STYLE_CHECK) && run->field >= 0) {
        *ascent = FIELD_HEIGHT - 8;
        return FIELD_HEIGHT + 4;
    }
    const struct typeface *face = page_face(page, run->style);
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
    while (page->line_count > 1 && !page->lines[page->line_count - 1].run_count &&
           page->lines[page->line_count - 1].image == -1)
        page->line_count--;
    int y = 0;
    for (int i = 0; i < page->line_count; i++) {
        struct line *line = &page->lines[i];
        measure_line(page, line);
        line->y = y;
        y += line->height;
    }
    page->height = y;
}

struct page *page_from_html(const char *html, int width, const struct page_context *context)
{
    struct builder b = { 0 };
    b.page = new_page(width, context->monospace);
    if (!b.page)
        return 0;
    b.base = context->base_url;
    b.context = context;
    b.link = -1;
    b.form = -1;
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
    struct builder b = { 0 };
    b.page = new_page(width, monospace);
    if (!b.page)
        return 0;
    b.link = -1;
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
    free(page);
}
