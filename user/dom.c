#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "dom.h"

struct buffer {
    char *data;
    size_t length;
    size_t capacity;
};

static const char *const void_tags[] = { "area", "base", "br",    "col",   "embed",  "hr",    "img", "input",
                                         "link", "meta", "param", "source", "track", "wbr", "keygen", 0 };
static const char *const raw_tags[] = { "script", "style", "textarea", "title", "xmp", "noscript", "iframe", 0 };
static const char *const closes_p[] = { "address", "article", "aside", "blockquote", "details", "div",   "dl",
                                        "fieldset", "figure", "footer", "form",      "h1",       "h2",    "h3",
                                        "h4",      "h5",     "h6",     "header",    "hr",       "main",  "nav",
                                        "ol",      "p",      "pre",    "section",   "table",    "ul",    "menu", 0 };

static bool in_list(const char *name, const char *const *list)
{
    for (int i = 0; list[i]; i++)
        if (!strcmp(name, list[i]))
            return true;
    return false;
}

static bool is_void(const char *tag)
{
    return in_list(tag, void_tags);
}

static void buffer_add(struct buffer *b, const char *text, size_t length)
{
    if (b->length + length + 1 > b->capacity) {
        size_t capacity = b->capacity ? b->capacity : 1024;
        while (capacity < b->length + length + 1)
            capacity *= 2;
        char *grown = realloc(b->data, capacity);
        if (!grown)
            return;
        b->data = grown;
        b->capacity = capacity;
    }
    memcpy(b->data + b->length, text, length);
    b->length += length;
    b->data[b->length] = 0;
}

static void buffer_text(struct buffer *b, const char *text)
{
    buffer_add(b, text, strlen(text));
}

static void buffer_char(struct buffer *b, char c)
{
    buffer_add(b, &c, 1);
}

static char *copy_range(const char *start, size_t length)
{
    char *copy = malloc(length + 1);
    if (!copy)
        return 0;
    memcpy(copy, start, length);
    copy[length] = 0;
    return copy;
}

static char *copy_text(const char *text)
{
    return copy_range(text, strlen(text));
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool name_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
           c == ':' || c == '.';
}

static bool space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static void put_utf8(struct buffer *b, uint32_t code)
{
    char out[4];
    int length;
    if (code < 0x80) {
        out[0] = (char)code;
        length = 1;
    } else if (code < 0x800) {
        out[0] = (char)(0xc0 | (code >> 6));
        out[1] = (char)(0x80 | (code & 0x3f));
        length = 2;
    } else if (code < 0x10000) {
        out[0] = (char)(0xe0 | (code >> 12));
        out[1] = (char)(0x80 | ((code >> 6) & 0x3f));
        out[2] = (char)(0x80 | (code & 0x3f));
        length = 3;
    } else {
        out[0] = (char)(0xf0 | (code >> 18));
        out[1] = (char)(0x80 | ((code >> 12) & 0x3f));
        out[2] = (char)(0x80 | ((code >> 6) & 0x3f));
        out[3] = (char)(0x80 | (code & 0x3f));
        length = 4;
    }
    buffer_add(b, out, (size_t)length);
}

static const struct {
    const char *name;
    uint32_t code;
} entities[] = {
    { "amp", '&' },     { "lt", '<' },       { "gt", '>' },       { "quot", '"' },    { "apos", '\'' },
    { "nbsp", 0xa0 },   { "copy", 0xa9 },    { "reg", 0xae },     { "trade", 0x2122 }, { "hellip", 0x2026 },
    { "mdash", 0x2014 }, { "ndash", 0x2013 }, { "laquo", 0xab },   { "raquo", 0xbb },  { "middot", 0xb7 },
    { "bull", 0x2022 }, { "rsquo", 0x2019 }, { "lsquo", 0x2018 }, { "rdquo", 0x201d }, { "ldquo", 0x201c },
    { "times", 0xd7 },  { "deg", 0xb0 },     { "euro", 0x20ac },  { "pound", 0xa3 },  { "yen", 0xa5 },
    { "cent", 0xa2 },   { "sect", 0xa7 },    { "para", 0xb6 },    { "larr", 0x2190 }, { "rarr", 0x2192 },
    { "uarr", 0x2191 }, { "darr", 0x2193 },  { "hearts", 0x2665 }, { "check", 0x2713 }, { "divide", 0xf7 },
};

static char *decode(const char *start, size_t length)
{
    struct buffer b = { 0 };
    buffer_add(&b, "", 0);
    const char *end = start + length;
    for (const char *p = start; p < end;) {
        if (*p == '&') {
            const char *q = p + 1;
            if (q < end && *q == '#') {
                q++;
                uint32_t code = 0;
                bool hex = q < end && (*q == 'x' || *q == 'X');
                if (hex)
                    q++;
                const char *digits = q;
                while (q < end && ((*q >= '0' && *q <= '9') || (hex && ((*q | 32) >= 'a' && (*q | 32) <= 'f')))) {
                    code = code * (hex ? 16 : 10) + (uint32_t)(*q <= '9' ? *q - '0' : (*q | 32) - 'a' + 10);
                    q++;
                }
                if (q > digits && code && code < 0x110000) {
                    put_utf8(&b, code);
                    p = q < end && *q == ';' ? q + 1 : q;
                    continue;
                }
            } else {
                const char *name = q;
                while (q < end && q - name < 10 && ((*q | 32) >= 'a' && (*q | 32) <= 'z'))
                    q++;
                size_t name_length = (size_t)(q - name);
                bool found = false;
                for (size_t i = 0; i < sizeof(entities) / sizeof(entities[0]); i++) {
                    if (strlen(entities[i].name) == name_length && !strncmp(entities[i].name, name, name_length)) {
                        put_utf8(&b, entities[i].code);
                        p = q < end && *q == ';' ? q + 1 : q;
                        found = true;
                        break;
                    }
                }
                if (found)
                    continue;
            }
        }
        buffer_char(&b, *p++);
    }
    return b.data;
}

static void escape(struct buffer *b, const char *text, bool attribute)
{
    for (const char *p = text; *p; p++) {
        if (*p == '&') {
            const char *q = p + 1;
            if (*q == '#')
                q++;
            const char *name = q;
            while (name_char(*q) && q - name < 12)
                q++;
            if (q > name && *q == ';')
                buffer_char(b, '&');
            else
                buffer_text(b, "&amp;");
        } else if (*p == '<' && !attribute) {
            buffer_text(b, "&lt;");
        } else if (*p == '>' && !attribute) {
            buffer_text(b, "&gt;");
        } else if (*p == '"' && attribute) {
            buffer_text(b, "&quot;");
        } else {
            buffer_char(b, *p);
        }
    }
}

struct dom_node *dom_create(struct dom_document *doc, int type, const char *tag, const char *text)
{
    struct dom_node *node = calloc(1, sizeof(*node));
    if (!node)
        return 0;
    if (doc->node_count == doc->node_capacity) {
        int capacity = doc->node_capacity ? doc->node_capacity * 2 : 256;
        struct dom_node **grown = realloc(doc->nodes, sizeof(*grown) * (size_t)capacity);
        if (!grown) {
            free(node);
            return 0;
        }
        doc->nodes = grown;
        doc->node_capacity = capacity;
    }
    node->id = doc->node_count;
    doc->nodes[doc->node_count++] = node;
    node->type = type;
    if (tag) {
        node->tag = copy_text(tag);
        for (char *c = node->tag; c && *c; c++)
            *c = lower(*c);
    }
    if (text)
        node->text = copy_text(text);
    return node;
}

struct dom_node *dom_node(struct dom_document *doc, int id)
{
    return doc && id >= 0 && id < doc->node_count ? doc->nodes[id] : 0;
}

void dom_remove(struct dom_node *child)
{
    struct dom_node *parent = child->parent;
    if (!parent)
        return;
    if (child->prev)
        child->prev->next = child->next;
    else
        parent->first = child->next;
    if (child->next)
        child->next->prev = child->prev;
    else
        parent->last = child->prev;
    child->parent = child->prev = child->next = 0;
}

void dom_insert_before(struct dom_node *parent, struct dom_node *child, struct dom_node *before)
{
    if (!parent || !child || child == parent || dom_contains(child, parent))
        return;
    if (child->type == DOM_FRAGMENT) {
        while (child->first) {
            struct dom_node *moved = child->first;
            dom_remove(moved);
            dom_insert_before(parent, moved, before);
        }
        return;
    }
    if (before && before->parent != parent)
        before = 0;
    if (before == child)
        return;
    dom_remove(child);
    child->parent = parent;
    if (!before) {
        child->prev = parent->last;
        if (parent->last)
            parent->last->next = child;
        else
            parent->first = child;
        parent->last = child;
        return;
    }
    child->next = before;
    child->prev = before->prev;
    if (before->prev)
        before->prev->next = child;
    else
        parent->first = child;
    before->prev = child;
}

void dom_append(struct dom_node *parent, struct dom_node *child)
{
    dom_insert_before(parent, child, 0);
}

bool dom_contains(const struct dom_node *ancestor, const struct dom_node *node)
{
    for (; node; node = node->parent)
        if (node == ancestor)
            return true;
    return false;
}

const char *dom_get_attr(const struct dom_node *node, const char *name)
{
    if (!node || node->type != DOM_ELEMENT)
        return 0;
    for (int i = 0; i < node->attr_count; i++)
        if (!strcmp(node->attrs[i].name, name))
            return node->attrs[i].value;
    return 0;
}

void dom_set_attr(struct dom_node *node, const char *name, const char *value)
{
    if (!node || node->type != DOM_ELEMENT)
        return;
    for (int i = 0; i < node->attr_count; i++) {
        if (!strcmp(node->attrs[i].name, name)) {
            char *copy = copy_text(value);
            if (copy) {
                free(node->attrs[i].value);
                node->attrs[i].value = copy;
            }
            return;
        }
    }
    if (node->attr_count == node->attr_capacity) {
        int capacity = node->attr_capacity ? node->attr_capacity * 2 : 4;
        struct dom_attr *grown = realloc(node->attrs, sizeof(*grown) * (size_t)capacity);
        if (!grown)
            return;
        node->attrs = grown;
        node->attr_capacity = capacity;
    }
    char *key = copy_text(name);
    for (char *c = key; c && *c; c++)
        *c = lower(*c);
    node->attrs[node->attr_count].name = key;
    node->attrs[node->attr_count].value = copy_text(value);
    node->attr_count++;
}

void dom_remove_attr(struct dom_node *node, const char *name)
{
    if (!node)
        return;
    for (int i = 0; i < node->attr_count; i++) {
        if (!strcmp(node->attrs[i].name, name)) {
            free(node->attrs[i].name);
            free(node->attrs[i].value);
            node->attrs[i] = node->attrs[--node->attr_count];
            return;
        }
    }
}

struct parser {
    struct dom_document *doc;
    struct dom_node *stack[256];
    int depth;
};

static struct dom_node *current(struct parser *p)
{
    return p->stack[p->depth - 1];
}

static void pop_to(struct parser *p, int level)
{
    if (level >= 1)
        p->depth = level;
}

static int find_open(struct parser *p, const char *tag, const char *const *stops)
{
    for (int i = p->depth - 1; i >= 1; i--) {
        if (p->stack[i]->tag && !strcmp(p->stack[i]->tag, tag))
            return i;
        if (stops && p->stack[i]->tag && in_list(p->stack[i]->tag, stops))
            return -1;
    }
    return -1;
}

static void close_implied(struct parser *p, const char *tag)
{
    static const char *const list_stops[] = { "ul", "ol", "menu", "table", 0 };
    static const char *const def_stops[] = { "dl", 0 };
    static const char *const cell_stops[] = { "tr", "table", 0 };
    static const char *const row_stops[] = { "table", "tbody", "thead", "tfoot", 0 };
    static const char *const section_stops[] = { "table", 0 };
    static const char *const option_stops[] = { "select", "datalist", 0 };
    const char *open = current(p)->tag;
    if (open && !strcmp(open, "p") && in_list(tag, closes_p)) {
        pop_to(p, p->depth - 1);
    }
    int level = -1;
    if (!strcmp(tag, "li"))
        level = find_open(p, "li", list_stops);
    else if (!strcmp(tag, "dt") || !strcmp(tag, "dd")) {
        level = find_open(p, "dt", def_stops);
        if (level < 0)
            level = find_open(p, "dd", def_stops);
    } else if (!strcmp(tag, "td") || !strcmp(tag, "th")) {
        level = find_open(p, "td", cell_stops);
        if (level < 0)
            level = find_open(p, "th", cell_stops);
    } else if (!strcmp(tag, "tr")) {
        level = find_open(p, "tr", row_stops);
    } else if (!strcmp(tag, "tbody") || !strcmp(tag, "thead") || !strcmp(tag, "tfoot")) {
        level = find_open(p, "tbody", section_stops);
        if (level < 0)
            level = find_open(p, "thead", section_stops);
        if (level < 0)
            level = find_open(p, "tfoot", section_stops);
    } else if (!strcmp(tag, "option") || !strcmp(tag, "optgroup")) {
        level = find_open(p, "option", option_stops);
    }
    if (level > 0)
        pop_to(p, level);
}

static const char *parse_attributes(struct dom_node *node, const char *cursor, bool *self_closing)
{
    *self_closing = false;
    while (*cursor && *cursor != '>') {
        if (space(*cursor)) {
            cursor++;
            continue;
        }
        if (*cursor == '/') {
            if (cursor[1] == '>')
                *self_closing = true;
            cursor++;
            continue;
        }
        const char *name = cursor;
        while (*cursor && !space(*cursor) && *cursor != '=' && *cursor != '>' && !(*cursor == '/' && cursor[1] == '>'))
            cursor++;
        size_t name_length = (size_t)(cursor - name);
        while (space(*cursor))
            cursor++;
        char *value = 0;
        if (*cursor == '=') {
            cursor++;
            while (space(*cursor))
                cursor++;
            if (*cursor == '"' || *cursor == '\'') {
                char quote = *cursor++;
                const char *start = cursor;
                while (*cursor && *cursor != quote)
                    cursor++;
                value = decode(start, (size_t)(cursor - start));
                if (*cursor)
                    cursor++;
            } else {
                const char *start = cursor;
                while (*cursor && !space(*cursor) && *cursor != '>')
                    cursor++;
                value = decode(start, (size_t)(cursor - start));
            }
        }
        if (name_length) {
            char *key = copy_range(name, name_length);
            if (key && !dom_get_attr(node, key))
                dom_set_attr(node, key, value ? value : "");
            free(key);
        }
        free(value);
    }
    return *cursor ? cursor + 1 : cursor;
}

static void add_text(struct parser *p, const char *start, size_t length, bool raw)
{
    if (!length)
        return;
    char *text = raw ? copy_range(start, length) : decode(start, length);
    if (!text)
        return;
    struct dom_node *parent = current(p);
    if (parent->last && parent->last->type == DOM_TEXT) {
        size_t old = strlen(parent->last->text);
        size_t extra = strlen(text);
        char *joined = realloc(parent->last->text, old + extra + 1);
        if (joined) {
            memcpy(joined + old, text, extra + 1);
            parent->last->text = joined;
        }
        free(text);
        return;
    }
    struct dom_node *node = dom_create(p->doc, DOM_TEXT, 0, 0);
    if (!node) {
        free(text);
        return;
    }
    node->text = text;
    dom_append(parent, node);
}

static const char *find_raw_end(const char *cursor, const char *tag)
{
    size_t length = strlen(tag);
    for (; *cursor; cursor++) {
        if (cursor[0] == '<' && cursor[1] == '/') {
            size_t i = 0;
            while (i < length && lower(cursor[2 + i]) == tag[i])
                i++;
            if (i == length && !name_char(cursor[2 + length]))
                return cursor;
        }
    }
    return cursor;
}

static void parse_into(struct parser *p, const char *html)
{
    const char *cursor = html;
    while (*cursor) {
        if (*cursor != '<') {
            const char *start = cursor;
            while (*cursor && *cursor != '<')
                cursor++;
            add_text(p, start, (size_t)(cursor - start), false);
            continue;
        }
        if (!strncmp(cursor, "<!--", 4)) {
            const char *end = strstr(cursor + 4, "-->");
            const char *stop = end ? end : cursor + strlen(cursor);
            struct dom_node *comment = dom_create(p->doc, DOM_COMMENT, 0, 0);
            if (comment) {
                comment->text = copy_range(cursor + 4, (size_t)(stop - cursor - 4));
                dom_append(current(p), comment);
            }
            cursor = end ? end + 3 : stop;
            continue;
        }
        if (cursor[1] == '!' || cursor[1] == '?') {
            while (*cursor && *cursor != '>')
                cursor++;
            if (*cursor)
                cursor++;
            continue;
        }
        if (cursor[1] == '/') {
            const char *name = cursor + 2;
            const char *end = name;
            while (name_char(*end))
                end++;
            char tag[32];
            size_t length = (size_t)(end - name) < sizeof(tag) - 1 ? (size_t)(end - name) : sizeof(tag) - 1;
            for (size_t i = 0; i < length; i++)
                tag[i] = lower(name[i]);
            tag[length] = 0;
            while (*end && *end != '>')
                end++;
            cursor = *end ? end + 1 : end;
            int level = find_open(p, tag, 0);
            if (level > 0)
                pop_to(p, level);
            else if (!strcmp(tag, "p")) {
                struct dom_node *empty = dom_create(p->doc, DOM_ELEMENT, "p", 0);
                if (empty)
                    dom_append(current(p), empty);
            }
            continue;
        }
        if (!((cursor[1] | 32) >= 'a' && (cursor[1] | 32) <= 'z')) {
            add_text(p, cursor, 1, true);
            cursor++;
            continue;
        }
        const char *name = cursor + 1;
        const char *end = name;
        while (name_char(*end))
            end++;
        char tag[32];
        size_t length = (size_t)(end - name) < sizeof(tag) - 1 ? (size_t)(end - name) : sizeof(tag) - 1;
        for (size_t i = 0; i < length; i++)
            tag[i] = lower(name[i]);
        tag[length] = 0;
        if (!strcmp(tag, "html") || !strcmp(tag, "head") || !strcmp(tag, "body")) {
            int level = find_open(p, tag, 0);
            if (level > 0) {
                bool unused;
                cursor = parse_attributes(p->stack[level], end, &unused);
                continue;
            }
        }
        close_implied(p, tag);
        struct dom_node *element = dom_create(p->doc, DOM_ELEMENT, tag, 0);
        if (!element)
            return;
        bool self_closing;
        cursor = parse_attributes(element, end, &self_closing);
        dom_append(current(p), element);
        if (is_void(tag) || self_closing)
            continue;
        if (in_list(tag, raw_tags)) {
            const char *close = find_raw_end(cursor, tag);
            struct dom_node *saved = current(p);
            if (p->depth < 256)
                p->stack[p->depth++] = element;
            add_text(p, cursor, (size_t)(close - cursor), strcmp(tag, "textarea") && strcmp(tag, "title"));
            p->depth--;
            (void)saved;
            cursor = close;
            if (*cursor) {
                while (*cursor && *cursor != '>')
                    cursor++;
                if (*cursor)
                    cursor++;
            }
            continue;
        }
        if (p->depth < 256)
            p->stack[p->depth++] = element;
    }
}

struct dom_node *dom_find_tag(struct dom_node *from, const char *tag)
{
    for (struct dom_node *child = from ? from->first : 0; child; child = child->next) {
        if (child->type == DOM_ELEMENT && !strcmp(child->tag, tag))
            return child;
        struct dom_node *found = dom_find_tag(child, tag);
        if (found)
            return found;
    }
    return 0;
}

static void ensure_structure(struct dom_document *doc)
{
    struct dom_node *html = 0;
    for (struct dom_node *child = doc->root->first; child; child = child->next)
        if (child->type == DOM_ELEMENT && !strcmp(child->tag, "html"))
            html = child;
    if (!html) {
        html = dom_create(doc, DOM_ELEMENT, "html", 0);
        while (doc->root->first)
            dom_append(html, doc->root->first);
        dom_append(doc->root, html);
    }
    struct dom_node *head = dom_find_tag(html, "head");
    struct dom_node *body = dom_find_tag(html, "body");
    if (!head) {
        head = dom_create(doc, DOM_ELEMENT, "head", 0);
        dom_insert_before(html, head, html->first);
    }
    if (!body) {
        body = dom_create(doc, DOM_ELEMENT, "body", 0);
        struct dom_node *child = html->first;
        while (child) {
            struct dom_node *next = child->next;
            if (child != head) {
                bool head_only = child->type == DOM_ELEMENT &&
                                 (!strcmp(child->tag, "title") || !strcmp(child->tag, "meta") ||
                                  !strcmp(child->tag, "link") || !strcmp(child->tag, "base"));
                dom_append(head_only ? head : body, child);
            }
            child = next;
        }
        dom_append(html, body);
    }
}

struct dom_document *dom_parse(const char *html)
{
    struct dom_document *doc = calloc(1, sizeof(*doc));
    if (!doc)
        return 0;
    doc->root = dom_create(doc, DOM_DOCUMENT, 0, 0);
    struct parser *p = calloc(1, sizeof(*p));
    if (!p || !doc->root) {
        free(p);
        dom_free(doc);
        return 0;
    }
    p->doc = doc;
    p->stack[0] = doc->root;
    p->depth = 1;
    parse_into(p, html);
    free(p);
    ensure_structure(doc);
    return doc;
}

struct dom_node *dom_parse_fragment(struct dom_document *doc, const char *html)
{
    struct dom_node *fragment = dom_create(doc, DOM_FRAGMENT, 0, 0);
    struct parser *p = calloc(1, sizeof(*p));
    if (!fragment || !p) {
        free(p);
        return fragment;
    }
    p->doc = doc;
    p->stack[0] = fragment;
    p->depth = 1;
    parse_into(p, html);
    free(p);
    return fragment;
}

static void free_node(struct dom_node *node)
{
    free(node->tag);
    free(node->text);
    free(node->value);
    for (int i = 0; i < node->attr_count; i++) {
        free(node->attrs[i].name);
        free(node->attrs[i].value);
    }
    free(node->attrs);
    free(node);
}

void dom_free(struct dom_document *doc)
{
    if (!doc)
        return;
    for (int i = 0; i < doc->node_count; i++)
        free_node(doc->nodes[i]);
    free(doc->nodes);
    free(doc);
}

struct dom_node *dom_clone(struct dom_document *doc, const struct dom_node *node, bool deep)
{
    struct dom_node *copy = dom_create(doc, node->type, node->tag, node->text);
    if (!copy)
        return 0;
    for (int i = 0; i < node->attr_count; i++)
        dom_set_attr(copy, node->attrs[i].name, node->attrs[i].value);
    if (node->has_value) {
        copy->value = copy_text(node->value ? node->value : "");
        copy->has_value = true;
    }
    copy->checked = node->checked;
    copy->has_checked = node->has_checked;
    if (deep)
        for (const struct dom_node *child = node->first; child; child = child->next)
            dom_append(copy, dom_clone(doc, child, true));
    return copy;
}

static void gather_text(const struct dom_node *node, struct buffer *b)
{
    if (node->type == DOM_TEXT) {
        buffer_text(b, node->text ? node->text : "");
        return;
    }
    if (node->type == DOM_COMMENT)
        return;
    for (const struct dom_node *child = node->first; child; child = child->next)
        gather_text(child, b);
}

char *dom_text_content(const struct dom_node *node)
{
    struct buffer b = { 0 };
    buffer_add(&b, "", 0);
    if (node->type == DOM_TEXT || node->type == DOM_COMMENT)
        buffer_text(&b, node->text ? node->text : "");
    else
        gather_text(node, &b);
    return b.data;
}

void dom_set_text_content(struct dom_document *doc, struct dom_node *node, const char *text)
{
    if (node->type == DOM_TEXT || node->type == DOM_COMMENT) {
        char *copy = copy_text(text);
        if (copy) {
            free(node->text);
            node->text = copy;
        }
        return;
    }
    while (node->first)
        dom_remove(node->first);
    if (*text) {
        struct dom_node *child = dom_create(doc, DOM_TEXT, 0, text);
        if (child)
            dom_append(node, child);
    }
}

static bool raw_parent(const struct dom_node *node)
{
    return node && node->tag && (!strcmp(node->tag, "script") || !strcmp(node->tag, "style"));
}

static void write_node(struct buffer *b, const struct dom_node *node);

static void write_children(struct buffer *b, const struct dom_node *node)
{
    for (const struct dom_node *child = node->first; child; child = child->next)
        write_node(b, child);
}

static void write_start(struct buffer *b, const struct dom_node *node)
{
    buffer_char(b, '<');
    buffer_text(b, node->tag);
    for (int i = 0; i < node->attr_count; i++) {
        buffer_char(b, ' ');
        buffer_text(b, node->attrs[i].name);
        buffer_text(b, "=\"");
        escape(b, node->attrs[i].value ? node->attrs[i].value : "", true);
        buffer_char(b, '"');
    }
    buffer_char(b, '>');
}

static void write_node(struct buffer *b, const struct dom_node *node)
{
    if (node->type == DOM_TEXT) {
        if (raw_parent(node->parent))
            buffer_text(b, node->text ? node->text : "");
        else
            escape(b, node->text ? node->text : "", false);
        return;
    }
    if (node->type == DOM_COMMENT) {
        buffer_text(b, "<!--");
        buffer_text(b, node->text ? node->text : "");
        buffer_text(b, "-->");
        return;
    }
    if (node->type != DOM_ELEMENT) {
        write_children(b, node);
        return;
    }
    write_start(b, node);
    if (is_void(node->tag))
        return;
    write_children(b, node);
    buffer_text(b, "</");
    buffer_text(b, node->tag);
    buffer_char(b, '>');
}

char *dom_inner_html(const struct dom_node *node)
{
    struct buffer b = { 0 };
    buffer_add(&b, "", 0);
    write_children(&b, node);
    return b.data;
}

char *dom_outer_html(const struct dom_node *node)
{
    struct buffer b = { 0 };
    buffer_add(&b, "", 0);
    write_node(&b, node);
    return b.data;
}

void dom_set_inner_html(struct dom_document *doc, struct dom_node *node, const char *html)
{
    while (node->first)
        dom_remove(node->first);
    if (node->tag && in_list(node->tag, raw_tags)) {
        dom_set_text_content(doc, node, html);
        return;
    }
    struct dom_node *fragment = dom_parse_fragment(doc, html);
    if (fragment)
        dom_append(node, fragment);
}

static bool listens(const struct dom_node *node)
{
    if (!node || node->type != DOM_ELEMENT)
        return false;
    if (!strcmp(node->tag, "html") || !strcmp(node->tag, "body"))
        return false;
    return (node->listen & LISTEN_CLICK) || dom_get_attr(node, "onclick");
}

static int strcasecmp_ascii(const char *a, const char *b)
{
    while (*a && lower(*a) == lower(*b)) {
        a++;
        b++;
    }
    return lower(*a) - lower(*b);
}

static bool inside_form(const struct dom_node *node)
{
    for (node = node->parent; node; node = node->parent)
        if (node->type == DOM_ELEMENT && !strcmp(node->tag, "form"))
            return true;
    return false;
}

static bool form_control(const char *tag)
{
    return !strcmp(tag, "input") || !strcmp(tag, "button") || !strcmp(tag, "textarea") || !strcmp(tag, "select") ||
           !strcmp(tag, "form");
}

struct page_writer {
    struct buffer b;
    int wrap_depth;
};

static void page_node(struct page_writer *w, const struct dom_node *node, int clickable);

static void page_children(struct page_writer *w, const struct dom_node *node, int clickable)
{
    for (const struct dom_node *child = node->first; child; child = child->next)
        page_node(w, child, clickable);
}

static void page_node(struct page_writer *w, const struct dom_node *node, int clickable)
{
    struct buffer *b = &w->b;
    if (node->type == DOM_TEXT) {
        bool blank = true;
        for (const char *c = node->text; c && *c; c++)
            if (!space(*c))
                blank = false;
        if (clickable && !blank && !raw_parent(node->parent)) {
            char open[64];
            int id = node->parent ? node->parent->id : 0;
            buffer_text(b, "<a href=\"flint-js:wrap:");
            int length = 0;
            char digits[16];
            do {
                digits[length++] = (char)('0' + id % 10);
                id /= 10;
            } while (id);
            for (int i = length - 1; i >= 0; i--)
                buffer_char(b, digits[i]);
            buffer_text(b, "\">");
            escape(b, node->text, false);
            buffer_text(b, "</a>");
            (void)open;
            return;
        }
        write_node(b, node);
        return;
    }
    if (node->type == DOM_COMMENT)
        return;
    if (node->type != DOM_ELEMENT) {
        page_children(w, node, clickable);
        return;
    }
    const char *tag = node->tag;
    if (!strcmp(tag, "script") || !strcmp(tag, "noscript") || !strcmp(tag, "template"))
        return;
    bool is_link = !strcmp(tag, "a");
    bool scripted_link = false;
    if (is_link) {
        const char *href = dom_get_attr(node, "href");
        bool js_href = href && !strncmp(href, "javascript:", 11);
        bool self_listens = listens(node);
        bool inside = clickable && (!href || !href[0] || href[0] == '#');
        scripted_link = js_href || self_listens || inside;
    }
    buffer_char(b, '<');
    buffer_text(b, tag);
    for (int i = 0; i < node->attr_count; i++) {
        const char *name = node->attrs[i].name;
        if (scripted_link && !strcmp(name, "href"))
            continue;
        if (node->has_value && !strcmp(name, "value"))
            continue;
        if (node->has_checked && !strcmp(name, "checked"))
            continue;
        if (!strncmp(name, "on", 2))
            continue;
        buffer_char(b, ' ');
        buffer_text(b, name);
        buffer_text(b, "=\"");
        escape(b, node->attrs[i].value ? node->attrs[i].value : "", true);
        buffer_char(b, '"');
    }
    char number[24];
    int id = node->id;
    int length = 0;
    char digits[16];
    do {
        digits[length++] = (char)('0' + id % 10);
        id /= 10;
    } while (id);
    for (int i = 0; i < length; i++)
        number[i] = digits[length - 1 - i];
    number[length] = 0;
    if (scripted_link) {
        buffer_text(b, " href=\"flint-js:click:");
        buffer_text(b, number);
        buffer_char(b, '"');
    }
    bool show_control = form_control(tag);
    if (show_control && (!strcmp(tag, "button") || !strcmp(tag, "input"))) {
        const char *type = dom_get_attr(node, "type");
        bool button = !strcmp(tag, "button") || (type && (!strcasecmp_ascii(type, "button") || !strcasecmp_ascii(type, "reset") ||
                                                           !strcasecmp_ascii(type, "submit")));
        bool submit = !strcmp(tag, "button") ? !type || !strcasecmp_ascii(type, "submit") : type && !strcasecmp_ascii(type, "submit");
        if (button && !clickable && !listens(node) && !(submit && inside_form(node)))
            show_control = false;
    }
    if (show_control) {
        buffer_text(b, " data-flint-node=\"");
        buffer_text(b, number);
        buffer_char(b, '"');
    }
    if (node->has_value && strcmp(tag, "textarea") && strcmp(tag, "select")) {
        buffer_text(b, " value=\"");
        escape(b, node->value ? node->value : "", true);
        buffer_char(b, '"');
    }
    if (node->has_checked && node->checked)
        buffer_text(b, " checked=\"checked\"");
    buffer_char(b, '>');
    if (is_void(tag))
        return;
    if (!strcmp(tag, "textarea") && node->has_value) {
        escape(b, node->value ? node->value : "", false);
    } else {
        bool stop = is_link || !strcmp(tag, "button") || !strcmp(tag, "select") || !strcmp(tag, "option") ||
                    !strcmp(tag, "textarea") || !strcmp(tag, "title") || !strcmp(tag, "style") || !strcmp(tag, "svg");
        int inner = stop ? 0 : (clickable || listens(node));
        page_children(w, node, inner);
    }
    buffer_text(b, "</");
    buffer_text(b, tag);
    buffer_char(b, '>');
}

char *dom_serialize_page(const struct dom_document *doc)
{
    struct page_writer w = { { 0 }, 0 };
    buffer_text(&w.b, "<!DOCTYPE html>");
    page_node(&w, doc->root, 0);
    return w.b.data;
}
