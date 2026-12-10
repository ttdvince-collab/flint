#include "flint.h"
#include "shell.h"
#include "terminal.h"

#define TASKBAR_HEIGHT 36
#define TITLE_HEIGHT 24
#define BUTTON_WIDTH 110
#define BUTTON_GAP 6
#define BUILTIN_COUNT 3
#define MAX_WINDOWS 12
#define INPUT_MAX 120
#define FILE_ROW_TOP 28
#define TASKBAR_FIRST_BUTTON 100

enum builtin_id { WINDOW_TERMINAL, WINDOW_FILES, WINDOW_ABOUT };

struct window {
    bool used;
    bool app;
    char title[WINDOW_TITLE_MAX];
    int x, y, w, h;
    bool visible;
    void (*draw)(int x, int y, int w, int h);
    void (*click)(int x, int y);
    int app_id;
    uint32_t version;
};

static struct surface screen;
static uint32_t *wallpaper;
static int mouse_x;
static int mouse_y;
static int mouse_buttons;
static struct window *dragging;
static struct window *captured;
static int drag_dx;
static int drag_dy;
static char input[INPUT_MAX];
static int input_length;
static bool dirty = true;
static struct window windows[MAX_WINDOWS];
static int z_order[MAX_WINDOWS];
static int z_count;
static int cascade;

static const char *const cursor_shape[] = {
    "X           ", "XX          ", "X.X         ", "X..X        ", "X...X       ", "X....X      ",
    "X.....X     ", "X......X    ", "X.......X   ", "X........X  ", "X.........X ", "X......XXXXX",
    "X...X..X    ", "X..XX..X    ", "X.X  X..X   ", "XX   X..X   ", "X     X..X  ", "      X..X  ",
    "       XX   ",
};

static void draw_terminal(int x, int y, int w, int h)
{
    terminal_draw(&screen, x, y, w, h, input);
}

static void draw_files(int x, int y, int w, int h)
{
    gfx_fill(&screen, x, y, w, h, 0xf4f5f7);
    gfx_text(&screen, x + 10, y + 6, "name", 0x6b7280, 1);
    gfx_text(&screen, x + w - 90, y + 6, "size", 0x6b7280, 1);
    gfx_fill(&screen, x + 6, y + FILE_ROW_TOP - 4, w - 12, 1, 0xd1d5db);
    char name[FLINT_NAME_MAX];
    char size_text[24];
    long size;
    for (int i = 0; (size = readdir(i, name, sizeof(name))) >= 0; i++) {
        int row_y = y + FILE_ROW_TOP + i * FONT_HEIGHT;
        if (row_y + FONT_HEIGHT > y + h - 22)
            break;
        bool program = !strncmp(name, "bin/", 4);
        gfx_text(&screen, x + 10, row_y, name, program ? 0x2563eb : 0x111827, 1);
        format(size_text, sizeof(size_text), "%ld", size);
        gfx_text(&screen, x + w - 90, row_y, size_text, 0x374151, 1);
    }
    gfx_text(&screen, x + 10, y + h - 20, "click a file to open it", 0x9ca3af, 1);
}

static void raise_window(struct window *window);

static void click_files(int x, int y)
{
    (void)x;
    if (y < FILE_ROW_TOP)
        return;
    char name[FLINT_NAME_MAX];
    if (readdir((y - FILE_ROW_TOP) / FONT_HEIGHT, name, sizeof(name)) < 0)
        return;
    char command[FLINT_NAME_MAX + 8];
    format(command, sizeof(command), strncmp(name, "bin/", 4) ? "cat %s" : "run %s", name);
    shell_execute(command);
    if (strcmp(name, "bin/browser"))
        raise_window(&windows[WINDOW_TERMINAL]);
}

static void draw_about(int x, int y, int w, int h)
{
    gfx_fill(&screen, x, y, w, h, 0xffffff);
    const struct flint_image *logo = &flint_logo_medium;
    gfx_image(&screen, x + (w - logo->width) / 2, y + 12, logo);
    int text_y = y + 20 + logo->height;
    gfx_text(&screen, x + (w - 5 * FONT_WIDTH * 2) / 2, text_y, "flint", 0x111111, 2);
    const char *lines[] = { ("version " FLINT_VERSION), "x86_64 hobby kernel in c", "booted by limine",
                            "github.com/ttdvince-collab/flint" };
    for (int i = 0; i < 4; i++) {
        int line_y = text_y + 40 + i * (FONT_HEIGHT + 4);
        gfx_text(&screen, x + (w - (int)strlen(lines[i]) * FONT_WIDTH) / 2, line_y, lines[i], 0x4b5563, 1);
    }
}

static void remove_from_z(struct window *window)
{
    int slot = (int)(window - windows);
    int out = 0;
    for (int i = 0; i < z_count; i++)
        if (z_order[i] != slot)
            z_order[out++] = z_order[i];
    z_count = out;
}

static void raise_window(struct window *window)
{
    remove_from_z(window);
    z_order[z_count++] = (int)(window - windows);
    window->visible = true;
}

static struct window *top_window(void)
{
    for (int i = z_count - 1; i >= 0; i--)
        if (windows[z_order[i]].visible)
            return &windows[z_order[i]];
    return 0;
}

static void add_builtin(int slot, const char *title, int x, int y, int w, int h, bool visible,
                        void (*draw)(int, int, int, int), void (*click)(int, int))
{
    struct window *window = &windows[slot];
    *window = (struct window){ .used = true, .x = x, .y = y, .w = w, .h = h, .draw = draw, .click = click };
    str_copy(window->title, title, sizeof(window->title));
    raise_window(window);
    window->visible = visible;
}

static void init_windows(void)
{
    int term_w = TERM_COLS * FONT_WIDTH + 12;
    int term_h = 26 * FONT_HEIGHT + 8;
    int about_y = screen.height - TASKBAR_HEIGHT - 310;
    add_builtin(WINDOW_ABOUT, "about flint", screen.width - 380, about_y, 320, 300, false, draw_about, 0);
    add_builtin(WINDOW_FILES, "files", screen.width - 400, 60, 360, 320, true, draw_files, click_files);
    add_builtin(WINDOW_TERMINAL, "terminal", 40, 40, term_w, term_h, true, draw_terminal, 0);
}

static struct window *find_app(int id)
{
    for (int i = BUILTIN_COUNT; i < MAX_WINDOWS; i++)
        if (windows[i].used && windows[i].app_id == id)
            return &windows[i];
    return 0;
}

static void add_app(const struct flint_window_info *info)
{
    for (int i = BUILTIN_COUNT; i < MAX_WINDOWS; i++) {
        struct window *window = &windows[i];
        if (window->used)
            continue;
        int x = 70 + cascade * 28;
        int y = 30 + cascade * 24;
        cascade = (cascade + 1) % 6;
        if (x + info->width > screen.width)
            x = screen.width - info->width;
        if (y + info->height + TITLE_HEIGHT > screen.height - TASKBAR_HEIGHT)
            y = screen.height - TASKBAR_HEIGHT - info->height - TITLE_HEIGHT;
        *window = (struct window){ .used = true, .app = true, .x = x < 0 ? 0 : x, .y = y < 0 ? 0 : y,
                                   .w = info->width, .h = info->height + TITLE_HEIGHT, .app_id = info->id,
                                   .version = info->version };
        str_copy(window->title, info->title, sizeof(window->title));
        raise_window(window);
        return;
    }
}

static void sync_apps(void)
{
    struct flint_window_info list[MAX_WINDOWS];
    int count = win_list(list, MAX_WINDOWS);
    for (int i = BUILTIN_COUNT; i < MAX_WINDOWS; i++) {
        struct window *window = &windows[i];
        bool alive = false;
        for (int j = 0; j < count && window->used; j++)
            alive |= list[j].id == window->app_id;
        if (window->used && !alive) {
            remove_from_z(window);
            if (captured == window)
                captured = 0;
            if (dragging == window)
                dragging = 0;
            window->used = false;
            dirty = true;
        }
    }
    for (int j = 0; j < count; j++) {
        struct window *window = find_app(list[j].id);
        if (!window) {
            add_app(&list[j]);
            dirty = true;
        } else if (window->version != list[j].version) {
            window->version = list[j].version;
            dirty = window->visible || dirty;
        }
    }
}

static void build_wallpaper(void)
{
    struct surface target = { wallpaper, screen.width, screen.height, screen.width };
    gfx_gradient(&target, 0, 0, screen.width, screen.height, 0x334766, 0x0e1420);
    const struct flint_image *logo = &flint_logo_large;
    gfx_image(&target, (screen.width - logo->width) / 2, (screen.height - TASKBAR_HEIGHT - logo->height) / 2, logo);
}

static void draw_window(struct window *window, bool focused)
{
    int content_y = window->y + TITLE_HEIGHT;
    int content_h = window->h - TITLE_HEIGHT;
    gfx_fill(&screen, window->x + 4, window->y + 4, window->w, window->h, 0x0a0d14);
    gfx_fill(&screen, window->x, window->y, window->w, TITLE_HEIGHT, focused ? 0x2f3b52 : 0x4b5563);
    gfx_text(&screen, window->x + 10, window->y + 4, window->title, 0xffffff, 1);
    gfx_fill(&screen, window->x + window->w - 22, window->y + 4, 16, 16, 0xe06c75);
    gfx_char(&screen, window->x + window->w - 18, window->y + 4, 'x', 0xffffff, 1);
    if (window->app)
        win_blit(window->app_id, screen.pixels, screen.width, screen.height, window->x, content_y);
    else
        window->draw(window->x, content_y, window->w, content_h);
    gfx_frame(&screen, window->x, window->y, window->w, window->h, 0x111827);
}

static int taskbar_slots(struct window **out)
{
    int count = 0;
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].used)
            out[count++] = &windows[i];
    return count;
}

static int button_x(int index)
{
    return TASKBAR_FIRST_BUTTON + index * (BUTTON_WIDTH + BUTTON_GAP);
}

static void draw_button(int index, const char *label, bool active)
{
    int top = screen.height - TASKBAR_HEIGHT;
    char text[14];
    str_copy(text, label, sizeof(text));
    gfx_fill(&screen, button_x(index), top + 5, BUTTON_WIDTH, TASKBAR_HEIGHT - 10, active ? 0x374151 : 0x1f2937);
    gfx_text(&screen, button_x(index) + 8, top + 10, text, 0xe5e7eb, 1);
}

static void draw_taskbar(void)
{
    int top = screen.height - TASKBAR_HEIGHT;
    gfx_fill(&screen, 0, top, screen.width, TASKBAR_HEIGHT, 0x111827);
    gfx_fill(&screen, 0, top, screen.width, 1, 0x374151);
    gfx_image(&screen, 8, top + 6, &flint_logo_small);
    gfx_text(&screen, 38, top + 10, "flint", 0xfacc15, 1);
    struct window *slots[MAX_WINDOWS];
    int count = taskbar_slots(slots);
    draw_button(0, "+ browser", false);
    for (int i = 0; i < count; i++)
        draw_button(i + 1, slots[i]->title, slots[i]->visible);
    char clock[32];
    uint64_t seconds = uptime_ms() / 1000;
    format(clock, sizeof(clock), "up %02lu:%02lu:%02lu", seconds / 3600, seconds / 60 % 60, seconds % 60);
    gfx_text(&screen, screen.width - (int)strlen(clock) * FONT_WIDTH - 12, top + 10, clock, 0xe5e7eb, 1);
}

static void draw_cursor(void)
{
    for (int row = 0; row < 19; row++) {
        for (int column = 0; column < 12; column++) {
            char c = cursor_shape[row][column];
            if (c != ' ')
                gfx_fill(&screen, mouse_x + column, mouse_y + row, 1, 1, c == 'X' ? 0x000000 : 0xffffff);
        }
    }
}

static void render(void)
{
    memcpy(screen.pixels, wallpaper, (size_t)screen.width * screen.height * 4);
    struct window *focused = top_window();
    for (int i = 0; i < z_count; i++) {
        struct window *window = &windows[z_order[i]];
        if (window->visible)
            draw_window(window, window == focused);
    }
    draw_taskbar();
    draw_cursor();
    fb_present(screen.pixels, 0, 0, screen.width, screen.height);
}

static bool inside(int x, int y, int w, int h)
{
    return mouse_x >= x && mouse_x < x + w && mouse_y >= y && mouse_y < y + h;
}

static void launch_browser(void)
{
    if (spawn("bin/browser", "browser") < 0)
        puts("desktop: cannot start bin/browser");
}

static void click_taskbar(void)
{
    int top = screen.height - TASKBAR_HEIGHT;
    if (inside(0, top, TASKBAR_FIRST_BUTTON - 4, TASKBAR_HEIGHT)) {
        raise_window(&windows[WINDOW_ABOUT]);
        return;
    }
    if (inside(button_x(0), top, BUTTON_WIDTH, TASKBAR_HEIGHT)) {
        launch_browser();
        return;
    }
    struct window *slots[MAX_WINDOWS];
    int count = taskbar_slots(slots);
    for (int i = 0; i < count; i++) {
        if (!inside(button_x(i + 1), top, BUTTON_WIDTH, TASKBAR_HEIGHT))
            continue;
        if (slots[i]->visible && top_window() == slots[i])
            slots[i]->visible = false;
        else
            raise_window(slots[i]);
    }
}

static void send_mouse(struct window *window, int buttons, int wheel)
{
    struct flint_event event = { .type = EVENT_MOUSE,
                                 .x = mouse_x - window->x,
                                 .y = mouse_y - window->y - TITLE_HEIGHT,
                                 .buttons = buttons,
                                 .wheel = wheel };
    win_send(window->app_id, &event);
}

static struct window *window_at_cursor(void)
{
    for (int i = z_count - 1; i >= 0; i--) {
        struct window *window = &windows[z_order[i]];
        if (window->visible && inside(window->x, window->y, window->w, window->h))
            return window;
    }
    return 0;
}

static void click_windows(int buttons)
{
    struct window *window = window_at_cursor();
    if (!window)
        return;
    raise_window(window);
    if (inside(window->x + window->w - 22, window->y + 4, 16, 16)) {
        if (window->app)
            win_send(window->app_id, &(struct flint_event){ .type = EVENT_CLOSE });
        else
            window->visible = false;
    } else if (mouse_y < window->y + TITLE_HEIGHT) {
        dragging = window;
        drag_dx = mouse_x - window->x;
        drag_dy = mouse_y - window->y;
    } else if (window->app) {
        captured = window;
        send_mouse(window, buttons, 0);
    } else if (window->click) {
        window->click(mouse_x - window->x, mouse_y - window->y - TITLE_HEIGHT);
    }
}

static void handle_mouse(const struct flint_event *event)
{
    mouse_x += event->dx;
    mouse_y += event->dy;
    mouse_x = mouse_x < 0 ? 0 : mouse_x >= screen.width ? screen.width - 1 : mouse_x;
    mouse_y = mouse_y < 0 ? 0 : mouse_y >= screen.height ? screen.height - 1 : mouse_y;
    bool pressed = (event->buttons & MOUSE_LEFT) && !(mouse_buttons & MOUSE_LEFT);
    bool released = !(event->buttons & MOUSE_LEFT) && (mouse_buttons & MOUSE_LEFT);
    mouse_buttons = event->buttons;
    if (dragging) {
        dragging->x = mouse_x - drag_dx;
        dragging->y = mouse_y - drag_dy < 0 ? 0 : mouse_y - drag_dy;
    }
    if (captured && (released || event->dx || event->dy))
        send_mouse(captured, event->buttons, 0);
    if (released) {
        dragging = 0;
        captured = 0;
    }
    if (event->wheel) {
        struct window *window = window_at_cursor();
        if (window && window->app)
            send_mouse(window, event->buttons, event->wheel);
    }
    if (pressed) {
        if (mouse_y >= screen.height - TASKBAR_HEIGHT)
            click_taskbar();
        else
            click_windows(event->buttons);
    }
}

static void terminal_key(int key)
{
    if (key == '\n') {
        input[input_length] = 0;
        shell_execute(input);
        input_length = 0;
    } else if (key == '\b') {
        if (input_length > 0)
            input_length--;
    } else if (key >= ' ' && key < 127 && input_length < INPUT_MAX - 1) {
        input[input_length++] = (char)key;
    }
    input[input_length] = 0;
    raise_window(&windows[WINDOW_TERMINAL]);
}

static void handle_key(int key)
{
    struct window *focused = top_window();
    if (focused && focused->app)
        win_send(focused->app_id, &(struct flint_event){ .type = EVENT_KEY, .key = key });
    else
        terminal_key(key);
}

static void pump_events(void)
{
    struct flint_event event;
    while (poll_event(&event)) {
        if (event.type == EVENT_MOUSE)
            handle_mouse(&event);
        else if (event.type == EVENT_KEY)
            handle_key(event.key);
        dirty = true;
    }
}

static void pump_console(uint64_t *position)
{
    char buffer[1024];
    size_t count;
    while ((count = console_read(buffer, sizeof(buffer), position)) > 0) {
        terminal_feed(buffer, count);
        dirty = true;
    }
}

int main(void)
{
    struct flint_fb_info info;
    fb_info(&info);
    screen = (struct surface){ 0, (int)info.width, (int)info.height, (int)info.width };
    screen.pixels = malloc((size_t)screen.width * screen.height * 4);
    wallpaper = malloc((size_t)screen.width * screen.height * 4);
    if (!screen.pixels || !wallpaper) {
        puts("desktop: out of memory");
        return 1;
    }
    sleep_ms(1500);
    build_wallpaper();
    init_windows();
    mouse_x = screen.width / 2;
    mouse_y = screen.height / 2;
    uint64_t console_position = 0;
    printf("welcome to flint %s. type help, try fetch, or open the browser from the taskbar\n", FLINT_VERSION);
    uint64_t last_tick = 0;
    for (;;) {
        pump_events();
        pump_console(&console_position);
        sync_apps();
        uint64_t tick = uptime_ms() / 500;
        if (tick != last_tick) {
            last_tick = tick;
            dirty = true;
        }
        if (dirty) {
            render();
            dirty = false;
        }
        sleep_ms(10);
    }
}
