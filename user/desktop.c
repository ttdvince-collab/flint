#include "flint.h"
#include "shell.h"
#include "terminal.h"

#define TASKBAR_HEIGHT 36
#define TITLE_HEIGHT 24
#define BUTTON_WIDTH 110
#define WINDOW_COUNT 3
#define INPUT_MAX 120
#define FILE_ROW_TOP 28

enum window_id { WINDOW_TERMINAL, WINDOW_FILES, WINDOW_ABOUT };

struct window {
    const char *title;
    int x, y, w, h;
    bool visible;
    void (*draw)(struct window *window, int x, int y, int w, int h);
    void (*click)(struct window *window, int x, int y);
};

static struct surface screen;
static uint32_t *wallpaper;
static int mouse_x;
static int mouse_y;
static int mouse_buttons;
static struct window *dragging;
static int drag_dx;
static int drag_dy;
static char input[INPUT_MAX];
static int input_length;
static bool dirty = true;
static int z_order[WINDOW_COUNT] = { WINDOW_ABOUT, WINDOW_FILES, WINDOW_TERMINAL };
static struct window windows[WINDOW_COUNT];

static const char *const cursor_shape[] = {
    "X           ", "XX          ", "X.X         ", "X..X        ", "X...X       ", "X....X      ",
    "X.....X     ", "X......X    ", "X.......X   ", "X........X  ", "X.........X ", "X......XXXXX",
    "X...X..X    ", "X..XX..X    ", "X.X  X..X   ", "XX   X..X   ", "X     X..X  ", "      X..X  ",
    "       XX   ",
};

static void draw_terminal(struct window *window, int x, int y, int w, int h)
{
    (void)window;
    terminal_draw(&screen, x, y, w, h, input);
}

static void draw_files(struct window *window, int x, int y, int w, int h)
{
    (void)window;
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

static void click_files(struct window *window, int x, int y)
{
    (void)window;
    (void)x;
    if (y < FILE_ROW_TOP)
        return;
    char name[FLINT_NAME_MAX];
    if (readdir((y - FILE_ROW_TOP) / FONT_HEIGHT, name, sizeof(name)) < 0)
        return;
    char command[FLINT_NAME_MAX + 8];
    format(command, sizeof(command), strncmp(name, "bin/", 4) ? "cat %s" : "run %s", name);
    shell_execute(command);
    windows[WINDOW_TERMINAL].visible = true;
}

static void draw_about(struct window *window, int x, int y, int w, int h)
{
    (void)window;
    gfx_fill(&screen, x, y, w, h, 0xffffff);
    const struct flint_image *logo = &flint_logo_medium;
    gfx_image(&screen, x + (w - logo->width) / 2, y + 12, logo);
    int text_y = y + 20 + logo->height;
    gfx_text(&screen, x + (w - 5 * FONT_WIDTH * 2) / 2, text_y, "flint", 0x111111, 2);
    const char *lines[] = { ("version " FLINT_VERSION),"x86_64 hobby kernel in c", "booted by limine",
                            "github.com/ttdvince-collab/flint" };
    for (int i = 0; i < 4; i++) {
        int line_y = text_y + 40 + i * (FONT_HEIGHT + 4);
        gfx_text(&screen, x + (w - (int)strlen(lines[i]) * FONT_WIDTH) / 2, line_y, lines[i], 0x4b5563, 1);
    }
}

static void init_windows(void)
{
    int term_w = TERM_COLS * FONT_WIDTH + 12;
    int term_h = 26 * FONT_HEIGHT + 8;
    windows[WINDOW_TERMINAL] = (struct window){ "terminal", 40, 40, term_w, term_h, true, draw_terminal, 0 };
    windows[WINDOW_FILES] = (struct window){ "files", screen.width - 400, 60, 360, 320, true, draw_files, click_files };
    windows[WINDOW_ABOUT] = (struct window){ "about flint", screen.width - 380, 400, 320, 300, false, draw_about, 0 };
    if (windows[WINDOW_ABOUT].y + windows[WINDOW_ABOUT].h > screen.height - TASKBAR_HEIGHT)
        windows[WINDOW_ABOUT].y = screen.height - TASKBAR_HEIGHT - windows[WINDOW_ABOUT].h - 10;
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
    gfx_fill(&screen, window->x + 4, window->y + 4, window->w, window->h, 0x0a0d14);
    gfx_fill(&screen, window->x, window->y, window->w, TITLE_HEIGHT, focused ? 0x2f3b52 : 0x4b5563);
    gfx_text(&screen, window->x + 10, window->y + 4, window->title, 0xffffff, 1);
    gfx_fill(&screen, window->x + window->w - 22, window->y + 4, 16, 16, 0xe06c75);
    gfx_char(&screen, window->x + window->w - 18, window->y + 4, 'x', 0xffffff, 1);
    window->draw(window, window->x, window->y + TITLE_HEIGHT, window->w, window->h - TITLE_HEIGHT);
    gfx_frame(&screen, window->x, window->y, window->w, window->h, 0x111827);
}

static void draw_taskbar(void)
{
    int top = screen.height - TASKBAR_HEIGHT;
    gfx_fill(&screen, 0, top, screen.width, TASKBAR_HEIGHT, 0x111827);
    gfx_fill(&screen, 0, top, screen.width, 1, 0x374151);
    gfx_image(&screen, 8, top + 6, &flint_logo_small);
    gfx_text(&screen, 38, top + 10, "flint", 0xfacc15, 1);
    for (int i = 0; i < WINDOW_COUNT; i++) {
        int x = 100 + i * (BUTTON_WIDTH + 6);
        gfx_fill(&screen, x, top + 5, BUTTON_WIDTH, TASKBAR_HEIGHT - 10, windows[i].visible ? 0x374151 : 0x1f2937);
        gfx_text(&screen, x + 8, top + 10, windows[i].title, 0xe5e7eb, 1);
    }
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
    for (int i = 0; i < WINDOW_COUNT; i++) {
        struct window *window = &windows[z_order[i]];
        if (window->visible)
            draw_window(window, i == WINDOW_COUNT - 1);
    }
    draw_taskbar();
    draw_cursor();
    fb_present(screen.pixels, 0, 0, screen.width, screen.height);
}

static void raise_window(int id)
{
    int position = 0;
    while (z_order[position] != id)
        position++;
    for (; position < WINDOW_COUNT - 1; position++)
        z_order[position] = z_order[position + 1];
    z_order[WINDOW_COUNT - 1] = id;
    windows[id].visible = true;
}

static bool inside(int x, int y, int w, int h)
{
    return mouse_x >= x && mouse_x < x + w && mouse_y >= y && mouse_y < y + h;
}

static void click_taskbar(void)
{
    int top = screen.height - TASKBAR_HEIGHT;
    if (inside(0, top, 96, TASKBAR_HEIGHT)) {
        raise_window(WINDOW_ABOUT);
        return;
    }
    for (int i = 0; i < WINDOW_COUNT; i++) {
        if (!inside(100 + i * (BUTTON_WIDTH + 6), top, BUTTON_WIDTH, TASKBAR_HEIGHT))
            continue;
        bool on_top = z_order[WINDOW_COUNT - 1] == i;
        if (windows[i].visible && on_top)
            windows[i].visible = false;
        else
            raise_window(i);
    }
}

static void click_windows(void)
{
    for (int i = WINDOW_COUNT - 1; i >= 0; i--) {
        int id = z_order[i];
        struct window *window = &windows[id];
        if (!window->visible || !inside(window->x, window->y, window->w, window->h))
            continue;
        raise_window(id);
        if (inside(window->x + window->w - 22, window->y + 4, 16, 16)) {
            window->visible = false;
        } else if (mouse_y < window->y + TITLE_HEIGHT) {
            dragging = window;
            drag_dx = mouse_x - window->x;
            drag_dy = mouse_y - window->y;
        } else if (window->click) {
            window->click(window, mouse_x - window->x, mouse_y - window->y - TITLE_HEIGHT);
        }
        return;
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
        dragging->y = mouse_y - drag_dy;
        if (dragging->y < 0)
            dragging->y = 0;
    }
    if (released)
        dragging = 0;
    if (pressed) {
        if (mouse_y >= screen.height - TASKBAR_HEIGHT)
            click_taskbar();
        else
            click_windows();
    }
}

static void handle_key(int key)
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
    raise_window(WINDOW_TERMINAL);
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
    printf("welcome to flint %s. type help, or try fetch\n", FLINT_VERSION);
    uint64_t last_tick = 0;
    for (;;) {
        pump_events();
        pump_console(&console_position);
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
