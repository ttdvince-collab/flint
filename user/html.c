#include "html.h"
#include "url.h"

#define WORD_MAX 256
#define LIST_DEPTH 8

struct builder {
    struct page *page;
    const char *base;
    int column;
    int indent;
    bool space_pending;
    int link;
    int heading;
    int bold;
    int code;
    int pre;
    int list_depth;
    int list_counter[LIST_DEPTH];
    bool list_ordered[LIST_DEPTH];
    int quote_depth;
    char word[WORD_MAX];
    int word_length;
    char bullet[16];
    bool bullet_pending;
};

static const char *const latin1 = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";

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
    page->lines[page->line_count++] = (struct line){ page->run_count, 0 };
    b->column = b->indent;
    b->space_pending = false;
}

static void break_line(struct builder *b)
{
    if (current_line(b->page)->run_count)
        push_line(b);
    b->column = b->indent;
    b->space_pending = false;
}

static void paragraph_break(struct builder *b)
{
    break_line(b);
    struct page *page = b->page;
    if (page->line_count >= 2 && page->lines[page->line_count - 2].run_count)
        push_line(b);
}

static int current_style(struct builder *b)
{
    int style = 0;
    if (b->link >= 0)
        style |= STYLE_LINK;
    if (b->heading)
        style |= STYLE_HEADING;
    if (b->bold)
        style |= STYLE_BOLD;
    if (b->code || b->pre)
        style |= STYLE_CODE;
    return style;
}

static void append_run(struct builder *b, const char *text, int length, int style, int link)
{
    struct page *page = b->page;
    struct line *line = current_line(page);
    struct run *last = line->run_count ? &page->runs[page->run_count - 1] : 0;
    int offset = add_text(page, text, length);
    if (offset < 0)
        return;
    if (last && last->style == style && last->link == link && last->text + last->length == offset &&
        last->column + last->length == b->column) {
        last->length += length;
    } else {
        if (!grow((void **)&page->runs, &page->run_capacity, page->run_count + 1, sizeof(struct run)))
            return;
        page->runs[page->run_count++] = (struct run){ offset, length, b->column, style, link };
        line->run_count++;
    }
    b->column += length;
}

static void place_bullet(struct builder *b)
{
    b->bullet_pending = false;
    if (current_line(b->page)->run_count)
        push_line(b);
    int length = (int)strlen(b->bullet);
    b->column = b->indent > length ? b->indent - length - 1 : 0;
    append_run(b, b->bullet, length, STYLE_QUIET, -1);
    if (b->column < b->indent)
        b->column = b->indent;
    b->space_pending = b->column > b->indent;
}

static void place_word(struct builder *b, const char *word, int length, int style)
{
    int columns = b->page->columns;
    if (b->bullet_pending)
        place_bullet(b);
    while (length > 0) {
        bool space = b->space_pending && b->column > b->indent;
        if (b->column + length + (space ? 1 : 0) > columns && b->column > b->indent) {
            push_line(b);
            space = false;
        }
        if (space) {
            struct line *line = current_line(b->page);
            struct run *last = line->run_count ? &b->page->runs[b->page->run_count - 1] : 0;
            bool joined = last && last->link == b->link && last->style == style;
            append_run(b, " ", 1, joined ? style : 0, joined ? b->link : -1);
        }
        b->space_pending = false;
        int room = columns - b->column;
        int chunk = length < room ? length : (room > 0 ? room : 1);
        append_run(b, word, chunk, style, b->link);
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
        if (b->word_length == WORD_MAX || b->column + b->word_length >= b->page->columns)
            flush_word(b);
        b->word[b->word_length++] = c;
        return;
    }
    if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
        flush_word(b);
        b->space_pending = true;
        return;
    }
    if (b->word_length == WORD_MAX)
        flush_word(b);
    b->word[b->word_length++] = c;
}

static void add_string(struct builder *b, const char *text)
{
    while (*text)
        add_char(b, *text++);
}

static const char *ascii_for(uint32_t code)
{
    static char single[2];
    if (code < 0x80) {
        single[0] = (char)code;
        single[1] = 0;
        return single;
    }
    if (code >= 0xc0 && code <= 0xff) {
        single[0] = latin1[code - 0xc0];
        single[1] = 0;
        return single;
    }
    switch (code) {
    case 0xa0:
    case 0x2002:
    case 0x2003:
    case 0x2009:
        return " ";
    case 0x2018:
    case 0x2019:
    case 0x2032:
        return "'";
    case 0x201c:
    case 0x201d:
    case 0xab:
    case 0xbb:
        return "\"";
    case 0x2010:
    case 0x2011:
    case 0x2012:
    case 0x2013:
    case 0x2014:
    case 0x2212:
        return "-";
    case 0x2026:
        return "...";
    case 0x2022:
    case 0x25cf:
        return "*";
    case 0xb7:
        return ".";
    case 0xa9:
        return "(c)";
    case 0xae:
        return "(r)";
    case 0x2122:
        return "(tm)";
    case 0xd7:
        return "x";
    case 0x2192:
        return "->";
    case 0x2190:
        return "<-";
    case 0x200b:
    case 0x200c:
    case 0x200d:
    case 0x200e:
    case 0x200f:
    case 0xfeff:
    case 0xad:
        return "";
    default:
        return "?";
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
        if (!strncmp(p, entities[i].name, length) && p[length] == ';') {
            *cursor = p + length + 1;
            return entities[i].code;
        }
    }
    (*cursor)++;
    return '&';
}

static void add_code(struct builder *b, uint32_t code)
{
    if (code == '\n' || code == '\r' || code == '\t' || code == ' ')
        add_char(b, (char)code);
    else
        add_string(b, ascii_for(code));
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
                const char *text = ascii_for(decode_entity(&value));
                while (*text && used + 1 < size)
                    out[used++] = *text++;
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
        str_copy(b->bullet, b->list_depth > 1 ? "-" : "*", sizeof(b->bullet));
    b->bullet_pending = true;
}

static void update_indent(struct builder *b)
{
    int indent = b->list_depth * 3 + b->quote_depth * 4;
    b->indent = indent > b->page->columns / 3 ? b->page->columns / 3 : indent;
    if (!current_line(b->page)->run_count)
        b->column = b->indent;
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
        if (attribute(tag, end, "alt", value, sizeof(value)) && value[0]) {
            flush_word(b);
            char label[URL_MAX + 4];
            format(label, sizeof(label), "[%s]", value);
            b->space_pending = true;
            place_word(b, label, (int)strlen(label), STYLE_QUIET);
            b->space_pending = true;
        }
    } else if (!strcmp(name, "hr")) {
        char rule[81];
        int width = b->page->columns - b->indent < 80 ? b->page->columns - b->indent : 80;
        memset(rule, '-', (size_t)width);
        place_word(b, rule, width, STYLE_QUIET);
        paragraph_break(b);
    } else if (!strcmp(name, "input")) {
        char type[16];
        if (attribute(tag, end, "type", type, sizeof(type)) && (!strcmp(type, "submit") || !strcmp(type, "button")) &&
            attribute(tag, end, "value", value, sizeof(value))) {
            char label[URL_MAX + 4];
            format(label, sizeof(label), "[%s]", value);
            b->space_pending = true;
            place_word(b, label, (int)strlen(label), STYLE_QUIET);
        }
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

static const char *read_title(struct builder *b, const char *cursor)
{
    size_t used = 0;
    char *title = b->page->title;
    bool space = false;
    while (*cursor && strncmp(cursor, "</", 2)) {
        uint32_t code = *cursor == '&' ? decode_entity(&cursor) : (unsigned char)*cursor >= 0x80 ? decode_utf8(&cursor)
                                                                                                    : (uint32_t)*cursor++;
        if (code == ' ' || code == '\n' || code == '\t' || code == '\r' || code == 0xa0) {
            space = used > 0;
            continue;
        }
        const char *text = ascii_for(code);
        if (space && used + 1 < sizeof(b->page->title))
            title[used++] = ' ';
        space = false;
        while (*text && used + 1 < sizeof(b->page->title))
            title[used++] = *text++;
    }
    title[used] = 0;
    return skip_element(cursor, "title");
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
        return read_title(b, next);
    bool void_element = NAME_IS(name, "img", "br", "hr", "input", "meta", "link", "area", "base", "col", "wbr",
                                "source", "embed", "param", "track");
    char language[16];
    bool other_language = !strcmp(name, "a") && attribute(p, end, "hreflang", language, sizeof(language));
    if (NAME_IS(name, "script", "style", "svg", "template", "select", "iframe", "object", "noembed", "math",
                "button", "textarea") ||
        other_language || (!void_element && hidden(p, end)))
        return skip_element(next, name);
    flush_word(b);
    handle_open(b, name, p, end);
    return next;
}

static struct page *new_page(int columns)
{
    struct page *page = malloc(sizeof(struct page));
    if (!page)
        return 0;
    memset(page, 0, sizeof(*page));
    page->columns = columns < 20 ? 20 : columns;
    if (!grow((void **)&page->lines, &page->line_capacity, 1, sizeof(struct line))) {
        free(page);
        return 0;
    }
    page->lines[0] = (struct line){ 0, 0 };
    page->line_count = 1;
    return page;
}

static void finish(struct builder *b)
{
    flush_word(b);
    struct page *page = b->page;
    while (page->line_count > 1 && !page->lines[page->line_count - 1].run_count)
        page->line_count--;
}

struct page *page_from_html(const char *html, int columns, const char *base_url)
{
    struct builder b = { 0 };
    b.page = new_page(columns);
    if (!b.page)
        return 0;
    b.base = base_url;
    b.link = -1;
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
    return b.page;
}

struct page *page_from_text(const char *text, int columns)
{
    struct builder b = { 0 };
    b.page = new_page(columns);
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
    free(page);
}
