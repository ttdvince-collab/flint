#include <math.h>
#include <stdlib.h>

#include "fli.h"
#include "jsengine.h"
#include "ui.h"

/* Runs apps written in JavaScript. They can reach what is registered here and nothing else. */

#define BUTTONS_MAX 64
#define SAVE_MAX (256 * 1024)
#define TICK_MS 33
#define MIN_SIZE 120

struct app_button {
    int x, y, w, h;
    JSValue action;
};

enum handler { ON_DRAW, ON_TICK, ON_KEY, ON_CLICK, ON_DRAG, HANDLER_COUNT };
static const char *const handler_names[] = { "draw", "tick", "key", "click", "drag" };

static JSContext *ctx;
static JSValue handlers[HANDLER_COUNT];
static struct app_button app_buttons[BUTTONS_MAX];
static int button_count;
static struct surface canvas;
static int window_id = -1;
static char *failure;
static char save_path[FLINT_NAME_MAX];

static int number(JSValueConst value, int low, int high, int fallback)
{
    double result;
    if (JS_IsUndefined(value))
        return fallback;
    if (JS_ToFloat64(ctx, &result, value)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return fallback;
    }
    if (isnan(result))
        return fallback;
    return result < low ? low : result > high ? high : (int)result;
}

static int place(JSValueConst value)
{
    return number(value, -8192, 8192, 0);
}

static int hex_digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
}

static uint32_t parse_color(const char *text, uint32_t fallback)
{
    static const struct { const char *name; uint32_t color; } names[] = {
        { "black", 0x1d1d1f }, { "white", 0xffffff }, { "red", 0xdc2626 },    { "orange", 0xf97316 },
        { "yellow", 0xfacc15 }, { "green", 0x16a34a }, { "blue", 0x2f7cf6 },   { "purple", 0x9333ea },
        { "pink", 0xf472b6 },  { "brown", 0x92400e }, { "gray", 0x8e8e93 },   { "grey", 0x8e8e93 },
        { "lightgray", 0xe5e5ea }, { "lightgrey", 0xe5e5ea }, { "skyblue", 0x7dd3fc },
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (!strcmp(text, names[i].name))
            return names[i].color;
    size_t length = strlen(text);
    if (text[0] != '#' || (length != 4 && length != 7))
        return fallback;
    uint32_t color = 0;
    for (size_t i = 1; i < length; i++) {
        int digit = hex_digit(text[i]);
        if (digit < 0)
            return fallback;
        color = color << 4 | (uint32_t)digit;
        if (length == 4)
            color = color << 4 | (uint32_t)digit;
    }
    return color;
}

static uint32_t color_of(JSValueConst value, uint32_t fallback)
{
    if (!JS_IsString(value))
        return fallback;
    const char *text = JS_ToCString(ctx, value);
    uint32_t color = text ? parse_color(text, fallback) : fallback;
    JS_FreeCString(ctx, text);
    return color;
}

#define ARG(i) ((i) < argc ? argv[i] : JS_UNDEFINED)
#define NATIVE(name) static JSValue name(JSContext *context, JSValueConst self, int argc, JSValueConst *argv)
#define NATIVE_START (void)context, (void)self, (void)argc, (void)argv

static bool set_canvas(int width, int height)
{
    uint32_t *pixels = malloc((size_t)width * height * 4);
    if (!pixels)
        return false;
    free(canvas.pixels);
    canvas = (struct surface){ pixels, width, height, width };
    gfx_fill(&canvas, 0, 0, width, height, 0xffffff);
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "width", JS_NewInt32(ctx, width));
    JS_SetPropertyStr(ctx, global, "height", JS_NewInt32(ctx, height));
    JS_FreeValue(ctx, global);
    return true;
}

NATIVE(app_size)
{
    NATIVE_START;
    if (window_id >= 0)
        return JS_ThrowTypeError(ctx, "size() has to be at the start, outside of any function");
    struct flint_fb_info display;
    fb_info(&display);
    int width = number(ARG(0), MIN_SIZE, (int)display.width - 20, 480);
    int height = number(ARG(1), MIN_SIZE, (int)display.height - 100, 360);
    return set_canvas(width, height) ? JS_UNDEFINED : JS_ThrowOutOfMemory(ctx);
}

NATIVE(app_clear)
{
    NATIVE_START;
    gfx_fill(&canvas, 0, 0, canvas.width, canvas.height, color_of(ARG(0), 0xffffff));
    return JS_UNDEFINED;
}

NATIVE(app_rect)
{
    NATIVE_START;
    int x = place(ARG(0)), y = place(ARG(1));
    int right = x + number(ARG(2), 0, 16384, 0), bottom = y + number(ARG(3), 0, 16384, 0);
    x = x < 0 ? 0 : x;
    y = y < 0 ? 0 : y;
    right = right > canvas.width ? canvas.width : right;
    bottom = bottom > canvas.height ? canvas.height : bottom;
    if (right > x && bottom > y)
        gfx_fill(&canvas, x, y, right - x, bottom - y, color_of(ARG(4), 0x1d1d1f));
    return JS_UNDEFINED;
}

NATIVE(app_circle)
{
    NATIVE_START;
    int radius = number(ARG(2), 0, 2000, 10);
    int x = place(ARG(0)), y = place(ARG(1));
    if (radius && x + radius > 0 && y + radius > 0 && x - radius < canvas.width && y - radius < canvas.height)
        ui_circle(&canvas, x - radius, y - radius, radius * 2, color_of(ARG(3), 0x1d1d1f));
    return JS_UNDEFINED;
}

static const struct typeface *face_near(int size)
{
    static const struct typeface *const faces[] = { &face_small, &face_ui, &face_text17, &face_text21,
                                                    &face_h1,    &face_large, &face_display };
    const struct typeface *best = faces[0];
    for (size_t i = 1; i < sizeof(faces) / sizeof(faces[0]); i++)
        if (abs(faces[i]->size - size) < abs(best->size - size))
            best = faces[i];
    return best;
}

NATIVE(app_text)
{
    NATIVE_START;
    const char *text = JS_ToCString(ctx, ARG(0));
    if (!text)
        return JS_EXCEPTION;
    const struct typeface *face = face_near(number(ARG(3), 1, 200, face_ui.size));
    int x = place(ARG(1)), y = place(ARG(2));
    uint32_t color = color_of(ARG(4), 0x1d1d1f);
    for (const char *line = text; y < canvas.height; y += ui_line_height(face)) {
        const char *end = line;
        while (*end && *end != '\n')
            end++;
        ui_text_n(&canvas, x, y, line, (size_t)(end - line), face, color);
        if (!*end)
            break;
        line = end + 1;
    }
    JS_FreeCString(ctx, text);
    return JS_UNDEFINED;
}

NATIVE(app_text_width)
{
    NATIVE_START;
    const char *text = JS_ToCString(ctx, ARG(0));
    if (!text)
        return JS_EXCEPTION;
    int width = ui_text_width(face_near(number(ARG(1), 1, 200, face_ui.size)), text);
    JS_FreeCString(ctx, text);
    return JS_NewInt32(ctx, width);
}

NATIVE(app_button)
{
    NATIVE_START;
    if (!JS_IsFunction(ctx, ARG(4)))
        return JS_ThrowTypeError(ctx, "button() needs: label, x, y, width, and a function to run");
    if (button_count == BUTTONS_MAX)
        return JS_ThrowRangeError(ctx, "too many buttons, the limit is %d", BUTTONS_MAX);
    const char *label = JS_ToCString(ctx, ARG(0));
    if (!label)
        return JS_EXCEPTION;
    int x = place(ARG(1)), y = place(ARG(2)), w = number(ARG(3), 20, 2000, 100);
    ui_button(&canvas, x, y, w, label, true);
    JS_FreeCString(ctx, label);
    app_buttons[button_count++] = (struct app_button){ x, y, w, UI_FIELD_HEIGHT, JS_DupValue(ctx, ARG(4)) };
    return JS_UNDEFINED;
}

static char *read_file(const char *path, size_t limit, size_t *length)
{
    struct flint_stat info;
    *length = 0;
    if (file_stat(path, &info) < 0 || info.size > limit)
        return 0;
    int fd = open(path, 0);
    if (fd < 0)
        return 0;
    char *data = malloc(info.size + 1);
    long count;
    while (data && *length < info.size && (count = read(fd, data + *length, info.size - *length)) > 0)
        *length += (size_t)count;
    close(fd);
    if (data)
        data[*length] = 0;
    return data;
}

NATIVE(app_read_save)
{
    NATIVE_START;
    size_t length;
    char *data = read_file(save_path, SAVE_MAX, &length);
    JSValue value = data ? JS_NewStringLen(ctx, data, length) : JS_NewString(ctx, "{}");
    free(data);
    return value;
}

NATIVE(app_write_save)
{
    NATIVE_START;
    size_t length;
    const char *text = JS_ToCStringLen(ctx, &length, ARG(0));
    if (!text)
        return JS_EXCEPTION;
    bool ok = length <= SAVE_MAX;
    int fd = ok ? open(save_path, FLINT_O_CREATE) : -1;
    ok = fd >= 0 && write(fd, text, length) == (long)length;
    if (fd >= 0)
        ok = close(fd) == 0 && ok;
    JS_FreeCString(ctx, text);
    return ok ? JS_UNDEFINED : JS_ThrowInternalError(ctx, "save() could not write, the limit is 256 KB");
}

static const char prelude[] =
    "(() => { const read = __read, write = __write; delete globalThis.__read; delete globalThis.__write;"
    "let data; const all = () => { if (!data) { data = new Map(); try {"
    "for (const [k, v] of Object.entries(JSON.parse(read()))) data.set(k, v) } catch {} } return data };"
    "globalThis.save = (key, value) => { const d = all(), text = JSON.stringify(value);"
    "if (text === undefined) d.delete(String(key)); else d.set(String(key), JSON.parse(text));"
    "write(JSON.stringify(Object.fromEntries(d))) };"
    "globalThis.load = (key, other) => all().has(String(key)) ? structured(all().get(String(key))) : other;"
    "const structured = v => JSON.parse(JSON.stringify(v));"
    "globalThis.random = (low, high) => Math.floor(Math.random() * (high - low + 1)) + low })()";

static void fail(char *message)
{
    if (failure)
        free(message);
    else
        failure = message ? message : strdup("Something went wrong.");
}

static void print_line(void *context, const char *text)
{
    (void)context;
    printf("%s\n", text);
}

static void call(JSValueConst function, int argc, JSValueConst *argv)
{
    if (failure || !JS_IsFunction(ctx, function))
        return;
    JSValue result = js_engine_call(ctx, function, argc, argv);
    if (JS_IsException(result))
        fail(js_engine_exception(ctx));
    JS_FreeValue(ctx, result);
    js_engine_run_jobs(ctx);
}

static void call_at(enum handler handler, int x, int y)
{
    JSValue position[2] = { JS_NewInt32(ctx, x), JS_NewInt32(ctx, y) };
    call(handlers[handler], 2, position);
}

static void clear_buttons(void)
{
    while (button_count)
        JS_FreeValue(ctx, app_buttons[--button_count].action);
}

static void draw_failure(void)
{
    gfx_fill(&canvas, 0, 0, canvas.width, canvas.height, 0xffffff);
    gfx_fill(&canvas, 0, 0, canvas.width, 4, 0xdc2626);
    ui_text(&canvas, 16, 16, "This app has a mistake in it", &face_ui_bold, 0xdc2626);
    int y = 46;
    for (const char *line = failure; *line && y < canvas.height - 10;) {
        const char *end = line;
        while (*end && *end != '\n')
            end++;
        while (line < end && y < canvas.height - 10) {
            size_t length = (size_t)(end - line);
            while (length > 1 && ui_text_width_n(&face_ui, line, length) > canvas.width - 32)
                length--;
            ui_text_n(&canvas, 16, y, line, length, &face_ui, 0x1d1d1f);
            line += length;
            y += 20;
        }
        line = *end ? end + 1 : end;
    }
}

static void redraw(void)
{
    if (!failure && JS_IsFunction(ctx, handlers[ON_DRAW])) {
        clear_buttons();
        gfx_fill(&canvas, 0, 0, canvas.width, canvas.height, 0xffffff);
        call(handlers[ON_DRAW], 0, 0);
    }
    if (failure)
        draw_failure();
    win_present(window_id, canvas.pixels);
}

static void press(int x, int y)
{
    for (int i = button_count - 1; i >= 0; i--) {
        struct app_button *button = &app_buttons[i];
        if (x < button->x || y < button->y || x >= button->x + button->w || y >= button->y + button->h)
            continue;
        JSValue action = JS_DupValue(ctx, button->action);
        call(action, 0, 0);
        JS_FreeValue(ctx, action);
        return;
    }
    call_at(ON_CLICK, x, y);
}

static void press_key(int key)
{
    static const struct { int key; const char *name; } names[] = {
        { KEY_UP, "ArrowUp" },     { KEY_DOWN, "ArrowDown" },     { KEY_LEFT, "ArrowLeft" }, { KEY_RIGHT, "ArrowRight" },
        { KEY_HOME, "Home" },      { KEY_END, "End" },            { KEY_DELETE, "Delete" },  { KEY_PAGE_UP, "PageUp" },
        { KEY_PAGE_DOWN, "PageDown" }, { '\n', "Enter" },         { '\b', "Backspace" },     { '\t', "Tab" },
        { 27, "Escape" },
    };
    char letter[2] = { (char)key, 0 };
    const char *name = key >= ' ' && key < 127 ? letter : 0;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (names[i].key == key)
            name = names[i].name;
    if (!name)
        return;
    JSValue value = JS_NewString(ctx, name);
    call(handlers[ON_KEY], 1, &value);
    JS_FreeValue(ctx, value);
}

static void add_native(const char *name, JSCFunction *function, int count)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, name, JS_NewCFunction(ctx, function, name, count));
    JS_FreeValue(ctx, global);
}

static bool start_script(const char *code, size_t length)
{
    ctx = js_engine_new(print_line, 0);
    if (!ctx)
        return false;
    js_engine_set_budget(2000);
    if (!set_canvas(480, 360))
        return false;
    add_native("size", app_size, 2);
    add_native("clear", app_clear, 1);
    add_native("rect", app_rect, 5);
    add_native("circle", app_circle, 4);
    add_native("text", app_text, 5);
    add_native("textWidth", app_text_width, 2);
    add_native("button", app_button, 5);
    add_native("__read", app_read_save, 0);
    add_native("__write", app_write_save, 1);
    bool failed;
    free(js_engine_eval(ctx, prelude, sizeof(prelude) - 1, "flint", &failed));
    if (failed)
        return false;
    char *result = js_engine_eval(ctx, code, length, "line", &failed);
    if (failed)
        fail(result);
    else
        free(result);
    for (int i = 0; i < HANDLER_COUNT; i++) {
        char find[64];
        int size = format(find, sizeof(find), "typeof %s === 'function' ? %s : undefined", handler_names[i],
                          handler_names[i]);
        handlers[i] = JS_Eval(ctx, find, (size_t)size, "flint", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(handlers[i])) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            handlers[i] = JS_UNDEFINED;
        }
    }
    return true;
}

static void handle(const struct flint_event *event, int *buttons)
{
    static int drag_x, drag_y;
    if (event->type == EVENT_CLOSE) {
        win_destroy(window_id);
        exit(0);
    }
    if (event->type == EVENT_KEY)
        press_key(event->key);
    if (event->type != EVENT_MOUSE)
        return;
    bool down = event->buttons & MOUSE_LEFT;
    bool was_down = *buttons & MOUSE_LEFT;
    *buttons = event->buttons;
    if (down && !was_down)
        press(event->x, event->y);
    else if (down && (event->x != drag_x || event->y != drag_y))
        call_at(ON_DRAG, event->x, event->y);
    drag_x = event->x;
    drag_y = event->y;
}

int main(int argc, char **argv)
{
    char path[FLINT_NAME_MAX] = "";
    size_t used = 0;
    for (int i = 1; i < argc && used < sizeof(path); i++)
        used += (size_t)format(path + used, sizeof(path) - used, i > 1 ? " %s" : "%s", argv[i]);
    size_t length;
    char *code = read_file(path, FLI_SCRIPT_MAX + FLI_INFO_MAX, &length);
    if (!code) {
        printf("runapp: cannot open %s\n", path);
        return 1;
    }
    struct fli_info info = { .title = "App" };
    if (fli_footer_read(code, length, &info))
        length -= fli_footer_size(code, length);
    size_t stem = strlen(path);
    for (size_t i = stem; i > 0 && path[i - 1] != '/'; i--)
        if (path[i - 1] == '.') {
            stem = i - 1;
            break;
        }
    stem = stem < sizeof(save_path) - 6 ? stem : sizeof(save_path) - 6;
    memcpy(save_path, path, stem);
    str_copy(save_path + stem, ".save", sizeof(save_path) - stem);
    if (!start_script(code, length)) {
        puts("runapp: cannot start the app");
        return 1;
    }
    free(code);
    window_id = win_create(info.title, canvas.width, canvas.height);
    if (window_id < 0) {
        puts("runapp: cannot open a window");
        return 1;
    }
    redraw();
    int buttons = MOUSE_LEFT;
    uint64_t last_tick = uptime_ms();
    for (;;) {
        struct flint_event event;
        bool changed = false;
        while (win_poll(window_id, &event) > 0) {
            handle(&event, &buttons);
            changed = true;
        }
        if (JS_IsFunction(ctx, handlers[ON_TICK]) && !failure && uptime_ms() - last_tick >= TICK_MS) {
            last_tick = uptime_ms();
            call(handlers[ON_TICK], 0, 0);
            changed = true;
        }
        if (changed)
            redraw();
        sleep_ms(10);
    }
}
