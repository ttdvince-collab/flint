#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dom.h"
#include "flint.h"
#include "http.h"
#include "jsengine.h"
#include "script.h"

#define EXECUTED 0x10000
#define MAX_SCRIPTS 48
#define PAGE_BUDGET_MS 9000
#define MAX_MODULES 150
#define LOG_LINES 60

extern const unsigned char flint_prelude[];
extern const unsigned long flint_prelude_length;

static JSContext *ctx;
static struct dom_document *doc;
static char base_url[URL_MAX];
static JSClassID node_class;
static JSValue node_proto;
static JSValue flint_object;
static JSValue *wrappers;
static int wrapper_capacity;
static double next_timer = INFINITY;
static char pending_navigation[URL_MAX];
static bool navigation_pending;
static char alert_text[256];
static bool alert_pending;
static int errors;
static int log_lines;
static struct dom_node *running_script;
static struct dom_node *write_after;
static bool loading;
static char *pending_html;
static script_progress progress_hook;
static int scripts_run;
static uint64_t page_started;
static bool budget_spent;
static int modules_loaded;

static void touch(struct dom_node *node)
{
    if (node && dom_contains(doc->root, node))
        doc->dirty = true;
}

static void log_line(void *context, const char *text)
{
    (void)context;
    if (log_lines++ < LOG_LINES)
        printf("\x1b[90m[page] %s\x1b[0m\n", text);
}

static void report(const char *message)
{
    errors++;
    if (log_lines++ < LOG_LINES)
        printf("\x1b[91m[page] %s\x1b[0m\n", message);
}

static void report_exception(void)
{
    char *message = js_engine_exception(ctx);
    report(message ? message : "script error");
    free(message);
}

static JSValue wrap(struct dom_node *node)
{
    if (!node)
        return JS_NULL;
    if (node->id >= wrapper_capacity) {
        int capacity = wrapper_capacity ? wrapper_capacity : 256;
        while (capacity <= node->id)
            capacity *= 2;
        JSValue *grown = realloc(wrappers, sizeof(JSValue) * (size_t)capacity);
        if (!grown)
            return JS_NULL;
        for (int i = wrapper_capacity; i < capacity; i++)
            grown[i] = JS_UNDEFINED;
        wrappers = grown;
        wrapper_capacity = capacity;
    }
    if (JS_IsUndefined(wrappers[node->id])) {
        JSValue object = JS_NewObjectProtoClass(ctx, node_proto, node_class);
        if (JS_IsException(object))
            return object;
        JS_SetOpaque(object, (void *)(intptr_t)(node->id + 1));
        wrappers[node->id] = object;
    }
    return JS_DupValue(ctx, wrappers[node->id]);
}

static struct dom_node *unwrap(JSValueConst value)
{
    void *opaque = JS_GetOpaque(value, node_class);
    return opaque ? dom_node(doc, (int)(intptr_t)opaque - 1) : 0;
}

static JSValue this_node_error(JSContext *c)
{
    return JS_ThrowTypeError(c, "not a node");
}

#define THIS_NODE                        \
    struct dom_node *node = unwrap(self); \
    if (!node)                            \
        return this_node_error(c);

static JSValue string_value(JSContext *c, char *text)
{
    JSValue value = JS_NewString(c, text ? text : "");
    free(text);
    return value;
}

static char *to_text(JSContext *c, JSValueConst value)
{
    const char *text = JS_ToCString(c, value);
    if (!text)
        return 0;
    char *copy = strdup(text);
    JS_FreeCString(c, text);
    return copy;
}

static JSValue get_node_type(JSContext *c, JSValueConst self)
{
    THIS_NODE
    return JS_NewInt32(c, node->type);
}

static JSValue get_node_name(JSContext *c, JSValueConst self)
{
    THIS_NODE
    if (node->type == DOM_ELEMENT) {
        char upper[32];
        size_t i = 0;
        for (; node->tag[i] && i < sizeof(upper) - 1; i++)
            upper[i] = node->tag[i] >= 'a' && node->tag[i] <= 'z' ? (char)(node->tag[i] - 32) : node->tag[i];
        upper[i] = 0;
        return JS_NewString(c, upper);
    }
    return JS_NewString(c, node->type == DOM_TEXT       ? "#text"
                           : node->type == DOM_COMMENT  ? "#comment"
                           : node->type == DOM_DOCUMENT ? "#document"
                                                        : "#document-fragment");
}

static JSValue get_tag_name(JSContext *c, JSValueConst self)
{
    THIS_NODE
    return node->type == DOM_ELEMENT ? get_node_name(c, self) : JS_UNDEFINED;
}

static JSValue get_local_name(JSContext *c, JSValueConst self)
{
    THIS_NODE
    return node->type == DOM_ELEMENT ? JS_NewString(c, node->tag) : JS_NULL;
}

static JSValue get_parent(JSContext *c, JSValueConst self)
{
    THIS_NODE
    return wrap(node->parent);
}

static JSValue get_first(JSContext *c, JSValueConst self)
{
    THIS_NODE
    return wrap(node->first);
}

static JSValue get_last(JSContext *c, JSValueConst self)
{
    THIS_NODE
    return wrap(node->last);
}

static JSValue get_next(JSContext *c, JSValueConst self)
{
    THIS_NODE
    return wrap(node->next);
}

static JSValue get_prev(JSContext *c, JSValueConst self)
{
    THIS_NODE
    return wrap(node->prev);
}

static JSValue get_owner(JSContext *c, JSValueConst self)
{
    THIS_NODE
    return node->type == DOM_DOCUMENT ? JS_NULL : wrap(doc->root);
}

static JSValue get_connected(JSContext *c, JSValueConst self)
{
    THIS_NODE
    return JS_NewBool(c, dom_contains(doc->root, node));
}

static JSValue get_child_nodes(JSContext *c, JSValueConst self)
{
    THIS_NODE
    JSValue array = JS_NewArray(c);
    uint32_t index = 0;
    for (struct dom_node *child = node->first; child; child = child->next)
        JS_SetPropertyUint32(c, array, index++, wrap(child));
    return array;
}

static JSValue get_text_content(JSContext *c, JSValueConst self)
{
    THIS_NODE
    if (node->type == DOM_DOCUMENT)
        return JS_NULL;
    return string_value(c, dom_text_content(node));
}

static JSValue set_text_content(JSContext *c, JSValueConst self, JSValueConst value)
{
    THIS_NODE
    char *text = JS_IsNull(value) || JS_IsUndefined(value) ? strdup("") : to_text(c, value);
    if (!text)
        return JS_EXCEPTION;
    dom_set_text_content(doc, node, text);
    free(text);
    touch(node);
    return JS_UNDEFINED;
}

static JSValue get_node_value(JSContext *c, JSValueConst self)
{
    THIS_NODE
    if (node->type != DOM_TEXT && node->type != DOM_COMMENT)
        return JS_NULL;
    return JS_NewString(c, node->text ? node->text : "");
}

static JSValue set_node_value(JSContext *c, JSValueConst self, JSValueConst value)
{
    THIS_NODE
    if (node->type != DOM_TEXT && node->type != DOM_COMMENT)
        return JS_UNDEFINED;
    return set_text_content(c, self, value);
}

static JSValue get_inner_html(JSContext *c, JSValueConst self)
{
    THIS_NODE
    return string_value(c, dom_inner_html(node));
}

static JSValue set_inner_html(JSContext *c, JSValueConst self, JSValueConst value)
{
    THIS_NODE
    char *html = to_text(c, value);
    if (!html)
        return JS_EXCEPTION;
    dom_set_inner_html(doc, node, html);
    free(html);
    touch(node);
    return JS_UNDEFINED;
}

static JSValue get_outer_html(JSContext *c, JSValueConst self)
{
    THIS_NODE
    return string_value(c, dom_outer_html(node));
}

static JSValue set_outer_html(JSContext *c, JSValueConst self, JSValueConst value)
{
    THIS_NODE
    if (!node->parent)
        return JS_UNDEFINED;
    char *html = to_text(c, value);
    if (!html)
        return JS_EXCEPTION;
    struct dom_node *parent = node->parent;
    struct dom_node *fragment = dom_parse_fragment(doc, html);
    free(html);
    if (fragment)
        dom_insert_before(parent, fragment, node);
    dom_remove(node);
    touch(parent);
    return JS_UNDEFINED;
}

static struct dom_node *selected_option(struct dom_node *select)
{
    struct dom_node *first = 0;
    struct dom_node *stack[64];
    int depth = 0;
    struct dom_node *n = select->first;
    while (n) {
        if (n->type == DOM_ELEMENT && !strcmp(n->tag, "option")) {
            if (!first)
                first = n;
            if (dom_get_attr(n, "selected"))
                return n;
        }
        if (n->first && depth < 64) {
            stack[depth++] = n;
            n = n->first;
            continue;
        }
        while (n && !n->next && depth)
            n = stack[--depth];
        n = n ? n->next : 0;
    }
    return first;
}

static char *option_value(struct dom_node *option)
{
    const char *value = dom_get_attr(option, "value");
    return value ? strdup(value) : dom_text_content(option);
}

static JSValue get_value(JSContext *c, JSValueConst self)
{
    THIS_NODE
    if (node->type != DOM_ELEMENT)
        return JS_UNDEFINED;
    if (node->has_value)
        return JS_NewString(c, node->value ? node->value : "");
    if (!strcmp(node->tag, "textarea"))
        return string_value(c, dom_text_content(node));
    if (!strcmp(node->tag, "select")) {
        struct dom_node *option = selected_option(node);
        return option ? string_value(c, option_value(option)) : JS_NewString(c, "");
    }
    if (!strcmp(node->tag, "option"))
        return string_value(c, option_value(node));
    const char *value = dom_get_attr(node, "value");
    if (!value) {
        const char *type = dom_get_attr(node, "type");
        value = type && (!strcmp(type, "checkbox") || !strcmp(type, "radio")) ? "on" : "";
    }
    return JS_NewString(c, value);
}

static JSValue set_value(JSContext *c, JSValueConst self, JSValueConst value)
{
    THIS_NODE
    char *text = to_text(c, value);
    if (!text)
        return JS_EXCEPTION;
    if (!strcmp(node->tag ? node->tag : "", "option")) {
        dom_set_attr(node, "value", text);
        free(text);
        touch(node);
        return JS_UNDEFINED;
    }
    if (!strcmp(node->tag ? node->tag : "", "select")) {
        struct dom_node *stack[64];
        int depth = 0;
        for (struct dom_node *n = node->first; n;) {
            if (n->type == DOM_ELEMENT && !strcmp(n->tag, "option")) {
                char *v = option_value(n);
                if (v && !strcmp(v, text))
                    dom_set_attr(n, "selected", "");
                else
                    dom_remove_attr(n, "selected");
                free(v);
            }
            if (n->first && depth < 64) {
                stack[depth++] = n;
                n = n->first;
                continue;
            }
            while (n && !n->next && depth)
                n = stack[--depth];
            n = n ? n->next : 0;
        }
    }
    free(node->value);
    node->value = text;
    node->has_value = true;
    touch(node);
    return JS_UNDEFINED;
}

static JSValue get_checked(JSContext *c, JSValueConst self)
{
    THIS_NODE
    return JS_NewBool(c, node->has_checked ? node->checked : dom_get_attr(node, "checked") != 0);
}

static JSValue set_checked(JSContext *c, JSValueConst self, JSValueConst value)
{
    THIS_NODE
    node->checked = JS_ToBool(c, value);
    node->has_checked = true;
    touch(node);
    return JS_UNDEFINED;
}

static JSValue insert_child(JSContext *c, struct dom_node *parent, JSValueConst child_value, struct dom_node *before)
{
    struct dom_node *child = unwrap(child_value);
    if (!child)
        return JS_ThrowTypeError(c, "argument is not a node");
    if (dom_contains(child, parent))
        return JS_ThrowTypeError(c, "cannot insert a node into itself");
    bool was_connected = dom_contains(doc->root, child);
    dom_insert_before(parent, child, before);
    if (was_connected)
        doc->dirty = true;
    touch(parent);
    return JS_DupValue(c, child_value);
}

static JSValue append_child(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    THIS_NODE
    if (argc < 1)
        return JS_ThrowTypeError(c, "appendChild needs a node");
    return insert_child(c, node, argv[0], 0);
}

static JSValue insert_before(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    THIS_NODE
    if (argc < 1)
        return JS_ThrowTypeError(c, "insertBefore needs a node");
    struct dom_node *before = argc > 1 ? unwrap(argv[1]) : 0;
    return insert_child(c, node, argv[0], before);
}

static JSValue remove_child(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    THIS_NODE
    struct dom_node *child = argc ? unwrap(argv[0]) : 0;
    if (!child || child->parent != node)
        return JS_ThrowTypeError(c, "the node is not a child of this node");
    touch(node);
    dom_remove(child);
    return JS_DupValue(c, argv[0]);
}

static JSValue replace_child(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    THIS_NODE
    struct dom_node *old = argc > 1 ? unwrap(argv[1]) : 0;
    if (!old || old->parent != node)
        return JS_ThrowTypeError(c, "the node to replace is not a child of this node");
    JSValue result = insert_child(c, node, argv[0], old);
    if (JS_IsException(result))
        return result;
    JS_FreeValue(c, result);
    dom_remove(old);
    return JS_DupValue(c, argv[1]);
}

static JSValue clone_node(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    THIS_NODE
    return wrap(dom_clone(doc, node, argc && JS_ToBool(c, argv[0])));
}

static JSValue contains_node(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    THIS_NODE
    struct dom_node *other = argc ? unwrap(argv[0]) : 0;
    return JS_NewBool(c, other && dom_contains(node, other));
}

static char *attribute_name(JSContext *c, JSValueConst value)
{
    char *name = to_text(c, value);
    for (char *p = name; p && *p; p++)
        if (*p >= 'A' && *p <= 'Z')
            *p = (char)(*p + 32);
    return name;
}

static JSValue get_attribute(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    THIS_NODE
    if (!argc)
        return JS_NULL;
    char *name = attribute_name(c, argv[0]);
    if (!name)
        return JS_EXCEPTION;
    const char *value = dom_get_attr(node, name);
    free(name);
    return value ? JS_NewString(c, value) : JS_NULL;
}

static JSValue set_attribute(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    THIS_NODE
    if (argc < 2 || node->type != DOM_ELEMENT)
        return JS_UNDEFINED;
    char *name = attribute_name(c, argv[0]);
    char *value = to_text(c, argv[1]);
    if (name && value) {
        dom_set_attr(node, name, value);
        if (!strcmp(name, "value") && strcmp(node->tag, "option"))
            node->has_value = false;
        if (!strcmp(name, "checked"))
            node->has_checked = false;
        touch(node);
    }
    free(name);
    free(value);
    return JS_UNDEFINED;
}

static JSValue remove_attribute(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    THIS_NODE
    if (!argc)
        return JS_UNDEFINED;
    char *name = attribute_name(c, argv[0]);
    if (name && dom_get_attr(node, name)) {
        dom_remove_attr(node, name);
        touch(node);
    }
    free(name);
    return JS_UNDEFINED;
}

static JSValue has_attribute(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    THIS_NODE
    if (!argc)
        return JS_FALSE;
    char *name = attribute_name(c, argv[0]);
    bool found = name && dom_get_attr(node, name);
    free(name);
    return JS_NewBool(c, found);
}

static JSValue attribute_names(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)argc;
    (void)argv;
    THIS_NODE
    JSValue array = JS_NewArray(c);
    for (int i = 0; i < node->attr_count; i++)
        JS_SetPropertyUint32(c, array, (uint32_t)i, JS_NewString(c, node->attrs[i].name));
    return array;
}

static const JSCFunctionListEntry node_functions[] = {
    JS_CGETSET_DEF("nodeType", get_node_type, 0),
    JS_CGETSET_DEF("nodeName", get_node_name, 0),
    JS_CGETSET_DEF("tagName", get_tag_name, 0),
    JS_CGETSET_DEF("localName", get_local_name, 0),
    JS_CGETSET_DEF("parentNode", get_parent, 0),
    JS_CGETSET_DEF("firstChild", get_first, 0),
    JS_CGETSET_DEF("lastChild", get_last, 0),
    JS_CGETSET_DEF("nextSibling", get_next, 0),
    JS_CGETSET_DEF("previousSibling", get_prev, 0),
    JS_CGETSET_DEF("ownerDocument", get_owner, 0),
    JS_CGETSET_DEF("isConnected", get_connected, 0),
    JS_CGETSET_DEF("childNodes", get_child_nodes, 0),
    JS_CGETSET_DEF("textContent", get_text_content, set_text_content),
    JS_CGETSET_DEF("nodeValue", get_node_value, set_node_value),
    JS_CGETSET_DEF("data", get_node_value, set_node_value),
    JS_CGETSET_DEF("innerHTML", get_inner_html, set_inner_html),
    JS_CGETSET_DEF("outerHTML", get_outer_html, set_outer_html),
    JS_CGETSET_DEF("value", get_value, set_value),
    JS_CGETSET_DEF("checked", get_checked, set_checked),
    JS_CFUNC_DEF("appendChild", 1, append_child),
    JS_CFUNC_DEF("insertBefore", 2, insert_before),
    JS_CFUNC_DEF("removeChild", 1, remove_child),
    JS_CFUNC_DEF("replaceChild", 2, replace_child),
    JS_CFUNC_DEF("cloneNode", 1, clone_node),
    JS_CFUNC_DEF("contains", 1, contains_node),
    JS_CFUNC_DEF("getAttribute", 1, get_attribute),
    JS_CFUNC_DEF("setAttribute", 2, set_attribute),
    JS_CFUNC_DEF("removeAttribute", 1, remove_attribute),
    JS_CFUNC_DEF("hasAttribute", 1, has_attribute),
    JS_CFUNC_DEF("getAttributeNames", 0, attribute_names),
};

static JSValue flint_create(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    int type = 1;
    if (argc > 0)
        JS_ToInt32(c, &type, argv[0]);
    char *text = argc > 1 ? to_text(c, argv[1]) : strdup("");
    if (!text)
        return JS_EXCEPTION;
    struct dom_node *node;
    if (type == DOM_ELEMENT)
        node = dom_create(doc, DOM_ELEMENT, text[0] ? text : "div", 0);
    else if (type == DOM_TEXT || type == DOM_COMMENT)
        node = dom_create(doc, type, 0, text);
    else
        node = dom_create(doc, DOM_FRAGMENT, 0, 0);
    free(text);
    return wrap(node);
}

static JSValue flint_listen(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    struct dom_node *node = argc > 1 ? unwrap(argv[0]) : 0;
    if (!node)
        return JS_UNDEFINED;
    const char *type = JS_ToCString(c, argv[1]);
    if (!type)
        return JS_EXCEPTION;
    int mask = !strcmp(type, "click") || !strcmp(type, "mousedown") || !strcmp(type, "mouseup") ||
                       !strcmp(type, "pointerdown") || !strcmp(type, "pointerup") || !strcmp(type, "touchstart")
                   ? LISTEN_CLICK
               : !strcmp(type, "input")  ? LISTEN_INPUT
               : !strcmp(type, "change") ? LISTEN_CHANGE
               : !strcmp(type, "submit") ? LISTEN_SUBMIT
               : !strncmp(type, "key", 3) ? LISTEN_KEY
                                          : 0;
    JS_FreeCString(c, type);
    if (mask & ~node->listen) {
        node->listen |= mask;
        if (mask == LISTEN_CLICK)
            touch(node);
    }
    return JS_UNDEFINED;
}

static JSValue flint_now(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    (void)argc;
    (void)argv;
    return JS_NewFloat64(c, (double)uptime_ms());
}

static JSValue flint_get_url(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    (void)argc;
    (void)argv;
    return JS_NewString(c, base_url);
}

static JSValue flint_set_url(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    if (argc) {
        const char *url = JS_ToCString(c, argv[0]);
        if (url) {
            str_copy(base_url, url, sizeof(base_url));
            JS_FreeCString(c, url);
        }
    }
    return JS_UNDEFINED;
}

static JSValue flint_navigate(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    if (argc) {
        const char *url = JS_ToCString(c, argv[0]);
        if (url) {
            str_copy(pending_navigation, url, sizeof(pending_navigation));
            navigation_pending = true;
            JS_FreeCString(c, url);
        }
    }
    return JS_UNDEFINED;
}

static JSValue flint_back(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)c;
    (void)self;
    (void)argc;
    (void)argv;
    str_copy(pending_navigation, "flint:back", sizeof(pending_navigation));
    navigation_pending = true;
    return JS_UNDEFINED;
}

static JSValue flint_alert(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    if (argc) {
        const char *text = JS_ToCString(c, argv[0]);
        if (text) {
            str_copy(alert_text, text, sizeof(alert_text));
            alert_pending = true;
            JS_FreeCString(c, text);
        }
    }
    return JS_UNDEFINED;
}

static JSValue flint_error(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    char *text = argc ? js_engine_describe(c, argv[0]) : 0;
    if (argc && JS_IsError(c, argv[0])) {
        JSValue stack = JS_GetPropertyStr(c, argv[0], "stack");
        char *trace = JS_IsString(stack) ? js_engine_describe(c, stack) : 0;
        JS_FreeValue(c, stack);
        if (trace && text) {
            size_t length = strlen(text) + strlen(trace) + 2;
            char *joined = malloc(length);
            if (joined) {
                snprintf(joined, length, "%s\n%s", text, trace);
                free(text);
                text = joined;
            }
        }
        free(trace);
    }
    report(text ? text : "script error");
    free(text);
    return JS_UNDEFINED;
}

static void resolve_into(const char *base, const char *href, char *out, size_t size)
{
    while (*href == ' ' || *href == '\n' || *href == '\t')
        href++;
    url_resolve(base, href, out, size);
}

static JSValue flint_resolve(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    if (!argc)
        return JS_NewString(c, base_url);
    const char *href = JS_ToCString(c, argv[0]);
    if (!href)
        return JS_EXCEPTION;
    char out[URL_MAX];
    if (!strncmp(href, "javascript:", 11) || !strncmp(href, "data:", 5) || !strncmp(href, "blob:", 5) ||
        !strncmp(href, "mailto:", 7))
        str_copy(out, href, sizeof(out));
    else
        resolve_into(base_url, href, out, sizeof(out));
    JS_FreeCString(c, href);
    return JS_NewString(c, out);
}

static JSValue flint_resolve_from(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    if (argc < 2)
        return JS_UNDEFINED;
    const char *base = JS_ToCString(c, argv[0]);
    const char *href = JS_ToCString(c, argv[1]);
    char out[URL_MAX] = "";
    if (base && href)
        resolve_into(base, href, out, sizeof(out));
    JS_FreeCString(c, base);
    JS_FreeCString(c, href);
    return JS_NewString(c, out);
}

static bool quiet_fetch(const char *url, const char *body, struct http_result *response);

static JSValue flint_http(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    if (argc < 2)
        return JS_NULL;
    const char *method = JS_ToCString(c, argv[0]);
    const char *url = JS_ToCString(c, argv[1]);
    const char *body = argc > 2 && !JS_IsNull(argv[2]) && !JS_IsUndefined(argv[2]) ? JS_ToCString(c, argv[2]) : 0;
    JSValue result = JS_NULL;
    if (method && url && (!strncmp(url, "http://", 7) || !strncmp(url, "https://", 8))) {
        struct http_result response;
        bool ok = quiet_fetch(url, strcmp(method, "GET") && body ? body : 0, &response);
        if (ok) {
            result = JS_NewObject(c);
            JS_SetPropertyStr(c, result, "status", JS_NewInt32(c, response.status));
            JS_SetPropertyStr(c, result, "body",
                              JS_NewStringLen(c, response.body ? response.body : "", response.body_length));
            JS_SetPropertyStr(c, result, "type", JS_NewString(c, response.content_type));
            JS_SetPropertyStr(c, result, "url", JS_NewString(c, response.url));
        } else {
            result = JS_NewObject(c);
            JS_SetPropertyStr(c, result, "error", JS_NewString(c, response.error[0] ? response.error : "failed"));
        }
        http_result_free(&response);
    }
    JS_FreeCString(c, method);
    JS_FreeCString(c, url);
    if (body)
        JS_FreeCString(c, body);
    return result;
}

static bool quiet_fetch(const char *url, const char *body, struct http_result *response)
{
    http_idle hook;
    void *context;
    http_get_idle(&hook, &context);
    http_set_idle(0, 0);
    bool ok = body ? http_request(url, body, response, 0, 0) : http_fetch(url, response, 0, 0);
    http_set_idle(hook, context);
    return ok;
}

static struct dom_node *body_of(void)
{
    struct dom_node *body = dom_find_tag(doc->root, "body");
    return body ? body : doc->root;
}

static JSValue flint_write(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    if (!argc)
        return JS_UNDEFINED;
    char *html = to_text(c, argv[0]);
    if (!html)
        return JS_EXCEPTION;
    struct dom_node *fragment = dom_parse_fragment(doc, html);
    free(html);
    if (!fragment)
        return JS_UNDEFINED;
    struct dom_node *last = fragment->last;
    if (loading && write_after && write_after->parent) {
        dom_insert_before(write_after->parent, fragment, write_after->next);
        if (last)
            write_after = last;
    } else {
        dom_append(body_of(), fragment);
    }
    doc->dirty = true;
    return JS_UNDEFINED;
}

static JSValue flint_current_script(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)c;
    (void)self;
    (void)argc;
    (void)argv;
    return wrap(running_script);
}

static void add_query(char *query, size_t size, const char *name, const char *value)
{
    size_t used = strlen(query);
    if (used && used + 1 < size)
        query[used++] = '&';
    const char *parts[2] = { name, value };
    for (int part = 0; part < 2; part++) {
        for (const unsigned char *p = (const unsigned char *)parts[part]; *p && used + 4 < size; p++) {
            if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' ||
                *p == '_' || *p == '.' || *p == '~') {
                query[used++] = (char)*p;
            } else if (*p == ' ') {
                query[used++] = '+';
            } else {
                static const char hex[] = "0123456789ABCDEF";
                query[used++] = '%';
                query[used++] = hex[*p >> 4];
                query[used++] = hex[*p & 15];
            }
        }
        if (part == 0 && used + 1 < size)
            query[used++] = '=';
    }
    query[used] = 0;
}

static void collect_fields(struct dom_node *node, char *query, size_t size)
{
    for (struct dom_node *child = node->first; child; child = child->next) {
        if (child->type != DOM_ELEMENT)
            continue;
        const char *name = dom_get_attr(child, "name");
        if (name && name[0] &&
            (!strcmp(child->tag, "input") || !strcmp(child->tag, "textarea") || !strcmp(child->tag, "select"))) {
            const char *type = dom_get_attr(child, "type");
            bool box = type && (!strcmp(type, "checkbox") || !strcmp(type, "radio"));
            bool on = child->has_checked ? child->checked : dom_get_attr(child, "checked") != 0;
            bool skip = (box && !on) || (type && (!strcmp(type, "submit") || !strcmp(type, "button")));
            if (!skip) {
                char *value;
                if (child->has_value)
                    value = strdup(child->value ? child->value : "");
                else if (!strcmp(child->tag, "textarea"))
                    value = dom_text_content(child);
                else if (!strcmp(child->tag, "select")) {
                    struct dom_node *option = selected_option(child);
                    value = option ? option_value(option) : strdup("");
                } else {
                    const char *v = dom_get_attr(child, "value");
                    value = strdup(v ? v : box ? "on" : "");
                }
                add_query(query, size, name, value ? value : "");
                free(value);
            }
        }
        collect_fields(child, query, size);
    }
}

static void submit_form_node(struct dom_node *form)
{
    char query[URL_MAX] = "";
    collect_fields(form, query, sizeof(query));
    const char *action = dom_get_attr(form, "action");
    char target[URL_MAX];
    resolve_into(base_url, action && action[0] ? action : base_url, target, sizeof(target));
    char *mark = strchr(target, '?');
    if (!mark)
        mark = target + strlen(target);
    snprintf(mark, sizeof(target) - (size_t)(mark - target), "?%s", query);
    str_copy(pending_navigation, target, sizeof(pending_navigation));
    navigation_pending = true;
}

static JSValue flint_submit(JSContext *c, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)c;
    (void)self;
    struct dom_node *form = argc ? unwrap(argv[0]) : 0;
    if (form)
        submit_form_node(form);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry flint_functions[] = {
    JS_CFUNC_DEF("create", 2, flint_create),
    JS_CFUNC_DEF("listen", 2, flint_listen),
    JS_CFUNC_DEF("now", 0, flint_now),
    JS_CFUNC_DEF("getUrl", 0, flint_get_url),
    JS_CFUNC_DEF("setUrl", 1, flint_set_url),
    JS_CFUNC_DEF("navigate", 1, flint_navigate),
    JS_CFUNC_DEF("back", 0, flint_back),
    JS_CFUNC_DEF("alert", 1, flint_alert),
    JS_CFUNC_DEF("error", 1, flint_error),
    JS_CFUNC_DEF("resolve", 1, flint_resolve),
    JS_CFUNC_DEF("resolveFrom", 2, flint_resolve_from),
    JS_CFUNC_DEF("http", 3, flint_http),
    JS_CFUNC_DEF("write", 1, flint_write),
    JS_CFUNC_DEF("currentScript", 0, flint_current_script),
    JS_CFUNC_DEF("submit", 1, flint_submit),
};

static bool module_type(const struct dom_node *script)
{
    const char *type = dom_get_attr(script, "type");
    return type && (!strcmp(type, "module") || !strcmp(type, "MODULE"));
}

static bool javascript_type(const struct dom_node *script)
{
    const char *type = dom_get_attr(script, "type");
    if (dom_get_attr(script, "nomodule"))
        return false;
    if (!type || !type[0])
        return true;
    if (module_type(script))
        return true;
    char lowered[48];
    size_t i = 0;
    for (; type[i] && i < sizeof(lowered) - 1; i++)
        lowered[i] = type[i] >= 'A' && type[i] <= 'Z' ? (char)(type[i] + 32) : type[i];
    lowered[i] = 0;
    return !strcmp(lowered, "text/javascript") || !strcmp(lowered, "application/javascript") ||
           !strcmp(lowered, "application/x-javascript") || !strcmp(lowered, "text/ecmascript") ||
           !strcmp(lowered, "application/ecmascript") || !strcmp(lowered, "text/jscript");
}

static bool modules_allowed;

static struct dom_node *next_script(struct dom_node *node)
{
    for (struct dom_node *child = node->first; child; child = child->next) {
        if (child->type == DOM_ELEMENT && !strcmp(child->tag, "script") && !(child->listen & EXECUTED) &&
            (modules_allowed || !module_type(child) || !loading))
            return child;
        if (child->type == DOM_ELEMENT && !strcmp(child->tag, "template"))
            continue;
        struct dom_node *found = next_script(child);
        if (found)
            return found;
    }
    return 0;
}

static void call_flint(const char *name, int argc, JSValue *argv)
{
    JSValue fn = JS_GetPropertyStr(ctx, flint_object, name);
    if (JS_IsFunction(ctx, fn)) {
        JSValue result = JS_Call(ctx, fn, JS_UNDEFINED, argc, argv);
        if (JS_IsException(result))
            report_exception();
        JS_FreeValue(ctx, result);
    }
    JS_FreeValue(ctx, fn);
}

static bool dispatch(struct dom_node *node, const char *type)
{
    JSValue fn = JS_GetPropertyStr(ctx, flint_object, "dispatch");
    bool allowed = true;
    if (JS_IsFunction(ctx, fn)) {
        JSValue args[2] = { wrap(node), JS_NewString(ctx, type) };
        JSValue result = JS_Call(ctx, fn, JS_UNDEFINED, 2, args);
        if (JS_IsException(result))
            report_exception();
        else
            allowed = JS_ToBool(ctx, result);
        JS_FreeValue(ctx, result);
        JS_FreeValue(ctx, args[0]);
        JS_FreeValue(ctx, args[1]);
    }
    JS_FreeValue(ctx, fn);
    return allowed;
}

static void run_code(const char *code, size_t length, const char *name)
{
    bool failed = false;
    char *result = js_engine_eval(ctx, code, length, name, &failed);
    if (failed)
        report(result ? result : "script error");
    free(result);
}

static void run_module(const char *code, size_t length, const char *name, const char *url)
{
    bool failed = false;
    char *result = js_engine_eval_module(ctx, code, length, name, url, &failed);
    if (failed)
        report(result ? result : "module error");
    free(result);
}

static char *import_map_lookup(JSContext *c, const char *name)
{
    JSValue fn = JS_GetPropertyStr(c, flint_object, "importMap");
    char *found = 0;
    if (JS_IsFunction(c, fn)) {
        JSValue argument = JS_NewString(c, name);
        JSValue result = JS_Call(c, fn, JS_UNDEFINED, 1, &argument);
        if (JS_IsString(result)) {
            const char *text = JS_ToCString(c, result);
            if (text) {
                found = strdup(text);
                JS_FreeCString(c, text);
            }
        } else if (JS_IsException(result)) {
            JSValue error = JS_GetException(c);
            JS_FreeValue(c, error);
        }
        JS_FreeValue(c, result);
        JS_FreeValue(c, argument);
    }
    JS_FreeValue(c, fn);
    return found;
}

static char *normalize_module(JSContext *c, const char *base, const char *name, void *opaque)
{
    (void)opaque;
    char out[URL_MAX];
    char *mapped = import_map_lookup(c, name);
    if (mapped) {
        resolve_into(base_url, mapped, out, sizeof(out));
        free(mapped);
    } else if (name[0] == '.' || name[0] == '/' || strstr(name, "://")) {
        resolve_into(base && strstr(base, "://") ? base : base_url, name, out, sizeof(out));
    } else {
        JS_ThrowTypeError(c, "cannot resolve the module \"%s\" (bare names need an import map)", name);
        return 0;
    }
    size_t length = strlen(out);
    char *copy = js_malloc(c, length + 1);
    if (copy)
        memcpy(copy, out, length + 1);
    return copy;
}

static JSModuleDef *load_module(JSContext *c, const char *name, void *opaque)
{
    (void)opaque;
    if (modules_loaded >= MAX_MODULES || (loading && uptime_ms() - page_started > PAGE_BUDGET_MS)) {
        JS_ThrowRangeError(c, "stopped loading modules, the page took too long");
        return 0;
    }
    modules_loaded++;
    struct http_result response;
    memset(&response, 0, sizeof(response));
    if (progress_hook) {
        char message[URL_MAX + 32];
        snprintf(message, sizeof(message), "Loading module %s", name);
        progress_hook(message);
    }
    if ((strncmp(name, "http://", 7) && strncmp(name, "https://", 8)) || !quiet_fetch(name, 0, &response) ||
        response.status < 200 || response.status >= 300) {
        if (response.body)
            http_result_free(&response);
        JS_ThrowReferenceError(c, "could not load the module %s", name);
        return 0;
    }
    js_engine_refresh_budget();
    JSValue compiled = JS_Eval(c, response.body ? response.body : "", response.body_length, name,
                               JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    http_result_free(&response);
    if (JS_IsException(compiled))
        return 0;
    JSModuleDef *module = JS_VALUE_GET_PTR(compiled);
    JSValue meta = JS_GetImportMeta(c, module);
    if (!JS_IsException(meta)) {
        JS_SetPropertyStr(c, meta, "url", JS_NewString(c, name));
        JS_SetPropertyStr(c, meta, "main", JS_FALSE);
    }
    JS_FreeValue(c, meta);
    JS_FreeValue(c, compiled);
    return module;
}

static void run_script(struct dom_node *script)
{
    script->listen |= EXECUTED;
    if (!javascript_type(script) || scripts_run >= MAX_SCRIPTS)
        return;
    const char *src = dom_get_attr(script, "src");
    running_script = script;
    write_after = script;
    scripts_run++;
    if (src && src[0]) {
        char url[URL_MAX];
        resolve_into(base_url, src, url, sizeof(url));
        if (progress_hook) {
            char message[URL_MAX + 32];
            snprintf(message, sizeof(message), "Running script %d: %s", scripts_run, url);
            progress_hook(message);
        }
        struct http_result response;
        memset(&response, 0, sizeof(response));
        bool ok = (!strncmp(url, "http://", 7) || !strncmp(url, "https://", 8)) && quiet_fetch(url, 0, &response) &&
                  response.status >= 200 && response.status < 300;
        if (ok) {
            if (module_type(script))
                run_module(response.body ? response.body : "", response.body_length, url, url);
            else
                run_code(response.body ? response.body : "", response.body_length, url);
            http_result_free(&response);
            running_script = 0;
            dispatch(script, "load");
        } else {
            if (response.body || response.status)
                http_result_free(&response);
            running_script = 0;
            report(url);
            dispatch(script, "error");
        }
    } else {
        char *code = dom_text_content(script);
        if (code) {
            char name[64];
            snprintf(name, sizeof(name), "inline script %d", scripts_run);
            if (module_type(script)) {
                char module_name[URL_MAX + 32];
                snprintf(module_name, sizeof(module_name), "%s#inline-module-%d", base_url, scripts_run);
                run_module(code, strlen(code), module_name, base_url);
            } else {
                run_code(code, strlen(code), name);
            }
            free(code);
        }
    }
    running_script = 0;
}

static void run_pending_scripts(void)
{
    struct dom_node *script;
    while ((script = next_script(doc->root))) {
        if (loading && uptime_ms() - page_started > PAGE_BUDGET_MS) {
            script->listen |= EXECUTED;
            if (!budget_spent) {
                budget_spent = true;
                report("stopped loading more scripts, the page took too long");
            }
            continue;
        }
        run_script(script);
    }
}

static void find_import_map(struct dom_node *node, char **out)
{
    for (struct dom_node *child = node->first; child && !*out; child = child->next) {
        if (child->type != DOM_ELEMENT)
            continue;
        const char *type = dom_get_attr(child, "type");
        if (!strcmp(child->tag, "script") && type && !strcmp(type, "importmap")) {
            *out = dom_text_content(child);
            return;
        }
        find_import_map(child, out);
    }
}

static void load_import_map(void)
{
    char *map = 0;
    find_import_map(doc->root, &map);
    if (!map)
        return;
    JSValue fn = JS_GetPropertyStr(ctx, flint_object, "setImportMap");
    if (JS_IsFunction(ctx, fn)) {
        JSValue argument = JS_NewString(ctx, map);
        JSValue result = JS_Call(ctx, fn, JS_UNDEFINED, 1, &argument);
        if (JS_IsException(result))
            report_exception();
        JS_FreeValue(ctx, result);
        JS_FreeValue(ctx, argument);
    }
    JS_FreeValue(ctx, fn);
    free(map);
}

static bool needs_scripting(const struct dom_node *node)
{
    for (const struct dom_node *child = node->first; child; child = child->next) {
        if (child->type != DOM_ELEMENT)
            continue;
        if (!strcmp(child->tag, "script") && javascript_type(child))
            return true;
        for (int i = 0; i < child->attr_count; i++)
            if (!strncmp(child->attrs[i].name, "on", 2) && child->attrs[i].name[2])
                return true;
        const char *href = dom_get_attr(child, "href");
        if (href && !strncmp(href, "javascript:", 11))
            return true;
        if (needs_scripting(child))
            return true;
    }
    return false;
}

static void set_number(JSValue object, const char *name, double value)
{
    JS_SetPropertyStr(ctx, object, name, JS_NewFloat64(ctx, value));
}

static void after_script_work(void)
{
    js_engine_run_jobs(ctx);
    run_pending_scripts();
    js_engine_run_jobs(ctx);
    if (doc->dirty) {
        doc->dirty = false;
        free(pending_html);
        pending_html = dom_serialize_page(doc);
    }
}

void script_stop(void)
{
    if (!ctx)
        return;
    for (int i = 0; i < wrapper_capacity; i++)
        JS_FreeValue(ctx, wrappers[i]);
    free(wrappers);
    wrappers = 0;
    wrapper_capacity = 0;
    JS_FreeValue(ctx, node_proto);
    JS_FreeValue(ctx, flint_object);
    js_engine_free(ctx);
    ctx = 0;
    dom_free(doc);
    doc = 0;
    free(pending_html);
    pending_html = 0;
    navigation_pending = false;
    alert_pending = false;
    next_timer = INFINITY;
}

bool script_active(void)
{
    return ctx != 0;
}

int script_error_count(void)
{
    return errors;
}

char *script_start(const char *html, const char *url, script_progress progress)
{
    script_stop();
    errors = 0;
    log_lines = 0;
    scripts_run = 0;
    budget_spent = false;
    modules_loaded = 0;
    page_started = uptime_ms();
    progress_hook = progress;
    doc = dom_parse(html);
    if (!doc)
        return 0;
    if (!needs_scripting(doc->root)) {
        dom_free(doc);
        doc = 0;
        return 0;
    }
    str_copy(base_url, url, sizeof(base_url));
    struct dom_node *original_body = dom_find_tag(doc->root, "body");
    char *original_text = original_body ? dom_text_content(original_body) : 0;
    size_t original_length = original_text ? strlen(original_text) : 0;
    free(original_text);
    ctx = js_engine_new(log_line, 0);
    if (!ctx) {
        dom_free(doc);
        doc = 0;
        return 0;
    }
    JSRuntime *rt = JS_GetRuntime(ctx);
    if (!node_class)
        JS_NewClassID(&node_class);
    JSClassDef def = { "Node", 0, 0, 0, 0 };
    JS_NewClass(rt, node_class, &def);
    node_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, node_proto, node_functions,
                               (int)(sizeof(node_functions) / sizeof(node_functions[0])));
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue node_constructor = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, node_constructor, "prototype", JS_DupValue(ctx, node_proto));
    JSValue node_function = JS_Eval(ctx, "(function Node() { throw new TypeError('Illegal constructor'); })", 64,
                                    "<flint>", JS_EVAL_TYPE_GLOBAL);
    JS_FreeValue(ctx, node_constructor);
    if (JS_IsFunction(ctx, node_function)) {
        JS_SetPropertyStr(ctx, node_function, "prototype", JS_DupValue(ctx, node_proto));
        JS_SetPropertyStr(ctx, global, "Node", node_function);
    } else {
        JS_FreeValue(ctx, node_function);
    }
    flint_object = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, flint_object, flint_functions,
                               (int)(sizeof(flint_functions) / sizeof(flint_functions[0])));
    JS_SetPropertyStr(ctx, flint_object, "document", wrap(doc->root));
    struct flint_fb_info screen;
    fb_info(&screen);
    struct flint_sysinfo info;
    sysinfo(&info);
    set_number(flint_object, "screenWidth", screen.width);
    set_number(flint_object, "screenHeight", screen.height);
    set_number(flint_object, "viewWidth", screen.width - 40 < 1400 ? screen.width - 40 : 1400);
    set_number(flint_object, "viewHeight", screen.height - 230 < 700 ? screen.height - 230 : 700);
    set_number(flint_object, "cores", info.cpu_count ? info.cpu_count : 1);
    JS_SetPropertyStr(ctx, global, "__flint", JS_DupValue(ctx, flint_object));
    JS_FreeValue(ctx, global);
    js_engine_set_budget(3000);
    run_code((const char *)flint_prelude, flint_prelude_length, "<flint prelude>");
    JSValue global_again = JS_GetGlobalObject(ctx);
    JSAtom hidden = JS_NewAtom(ctx, "__flint");
    JS_DeleteProperty(ctx, global_again, hidden, 0);
    JS_FreeAtom(ctx, hidden);
    JS_FreeValue(ctx, global_again);
    js_engine_set_budget(4000);
    JS_SetModuleLoaderFunc(rt, normalize_module, load_module, 0);
    load_import_map();
    next_timer = 0;
    loading = true;
    modules_allowed = false;
    run_pending_scripts();
    modules_allowed = true;
    run_pending_scripts();
    loading = false;
    write_after = 0;
    call_flint("finishLoad", 0, 0);
    js_engine_run_jobs(ctx);
    script_tick();
    run_pending_scripts();
    doc->dirty = false;
    free(pending_html);
    pending_html = 0;
    struct dom_node *body = dom_find_tag(doc->root, "body");
    char *text = body ? dom_text_content(body) : 0;
    size_t length = text ? strlen(text) : 0;
    free(text);
    if (original_length > 2000 && length * 4 < original_length) {
        report("scripts removed most of the page, showing it without them");
        script_stop();
        return 0;
    }
    return dom_serialize_page(doc);
}

char *script_take_html(void)
{
    char *html = pending_html;
    pending_html = 0;
    return html;
}

void script_tick(void)
{
    if (!ctx)
        return;
    double now = (double)uptime_ms();
    if (now >= next_timer) {
        JSValue fn = JS_GetPropertyStr(ctx, flint_object, "runTimers");
        if (JS_IsFunction(ctx, fn)) {
            JSValue argument = JS_NewFloat64(ctx, now);
            JSValue result = JS_Call(ctx, fn, JS_UNDEFINED, 1, &argument);
            double next = INFINITY;
            if (JS_IsException(result))
                report_exception();
            else
                JS_ToFloat64(ctx, &next, result);
            next_timer = next;
            JS_FreeValue(ctx, result);
        }
        JS_FreeValue(ctx, fn);
    }
    after_script_work();
}

bool script_event(int id, const char *type)
{
    struct dom_node *node = ctx ? dom_node(doc, id) : 0;
    if (!node)
        return true;
    bool allowed = dispatch(node, type);
    after_script_work();
    next_timer = 0;
    return allowed;
}

void script_set_field(int id, const char *value, bool checked)
{
    struct dom_node *node = ctx ? dom_node(doc, id) : 0;
    if (!node || node->type != DOM_ELEMENT)
        return;
    const char *type = dom_get_attr(node, "type");
    if (type && (!strcmp(type, "checkbox") || !strcmp(type, "radio"))) {
        node->checked = checked;
        node->has_checked = true;
        return;
    }
    if (!strcmp(node->tag, "button") || (type && (!strcmp(type, "submit") || !strcmp(type, "button"))))
        return;
    if (node->has_value && node->value && !strcmp(node->value, value))
        return;
    if (!node->has_value) {
        const char *initial = dom_get_attr(node, "value");
        if (!strcmp(node->tag, "input") && initial && !strcmp(initial, value))
            return;
    }
    free(node->value);
    node->value = strdup(value);
    node->has_value = true;
}

bool script_link_href(int id, char *out, size_t size)
{
    for (struct dom_node *node = ctx ? dom_node(doc, id) : 0; node; node = node->parent) {
        if (node->type != DOM_ELEMENT || strcmp(node->tag, "a"))
            continue;
        const char *href = dom_get_attr(node, "href");
        if (!href || !href[0] || href[0] == '#')
            return false;
        if (!strncmp(href, "javascript:", 11))
            str_copy(out, href, size);
        else
            resolve_into(base_url, href, out, size);
        return true;
    }
    return false;
}

bool script_run_url(const char *code)
{
    if (!ctx)
        return false;
    char *decoded = strdup(code);
    if (!decoded)
        return false;
    char *out = decoded;
    for (const char *p = code; *p; p++) {
        if (*p == '%' && p[1] && p[2]) {
            char hex[3] = { p[1], p[2], 0 };
            *out++ = (char)strtol(hex, 0, 16);
            p += 2;
        } else {
            *out++ = *p;
        }
    }
    *out = 0;
    run_code(decoded, strlen(decoded), "javascript: link");
    free(decoded);
    after_script_work();
    next_timer = 0;
    return true;
}

bool script_take_navigation(char *out, size_t size)
{
    if (!navigation_pending)
        return false;
    navigation_pending = false;
    str_copy(out, pending_navigation, size);
    return true;
}

bool script_take_alert(char *out, size_t size)
{
    if (!alert_pending)
        return false;
    alert_pending = false;
    str_copy(out, alert_text, size);
    return true;
}

bool script_is_form(int id)
{
    struct dom_node *node = ctx ? dom_node(doc, id) : 0;
    return node && node->type == DOM_ELEMENT && !strcmp(node->tag, "form");
}
