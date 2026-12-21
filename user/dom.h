#pragma once

#include <stdbool.h>
#include <stddef.h>

enum dom_type {
    DOM_ELEMENT = 1,
    DOM_TEXT = 3,
    DOM_COMMENT = 8,
    DOM_DOCUMENT = 9,
    DOM_FRAGMENT = 11
};

enum dom_listen {
    LISTEN_CLICK = 1,
    LISTEN_INPUT = 2,
    LISTEN_CHANGE = 4,
    LISTEN_SUBMIT = 8,
    LISTEN_KEY = 16
};

struct dom_attr {
    char *name;
    char *value;
};

struct dom_node {
    int id;
    int type;
    char *tag;
    char *text;
    struct dom_attr *attrs;
    int attr_count;
    int attr_capacity;
    struct dom_node *parent;
    struct dom_node *first;
    struct dom_node *last;
    struct dom_node *prev;
    struct dom_node *next;
    char *value;
    bool has_value;
    bool checked;
    bool has_checked;
    int listen;
};

struct dom_document {
    struct dom_node *root;
    struct dom_node **nodes;
    int node_count;
    int node_capacity;
    bool dirty;
};

struct dom_document *dom_parse(const char *html);
void dom_free(struct dom_document *doc);
struct dom_node *dom_create(struct dom_document *doc, int type, const char *tag, const char *text);
struct dom_node *dom_node(struct dom_document *doc, int id);
struct dom_node *dom_parse_fragment(struct dom_document *doc, const char *html);
void dom_append(struct dom_node *parent, struct dom_node *child);
void dom_insert_before(struct dom_node *parent, struct dom_node *child, struct dom_node *before);
void dom_remove(struct dom_node *child);
bool dom_contains(const struct dom_node *ancestor, const struct dom_node *node);
const char *dom_get_attr(const struct dom_node *node, const char *name);
void dom_set_attr(struct dom_node *node, const char *name, const char *value);
void dom_remove_attr(struct dom_node *node, const char *name);
struct dom_node *dom_clone(struct dom_document *doc, const struct dom_node *node, bool deep);
char *dom_text_content(const struct dom_node *node);
void dom_set_text_content(struct dom_document *doc, struct dom_node *node, const char *text);
char *dom_inner_html(const struct dom_node *node);
char *dom_outer_html(const struct dom_node *node);
void dom_set_inner_html(struct dom_document *doc, struct dom_node *node, const char *html);
struct dom_node *dom_find_tag(struct dom_node *from, const char *tag);
char *dom_serialize_page(const struct dom_document *doc);
