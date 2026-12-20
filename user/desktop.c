#include "flint.h"
#include "shell.h"
#include "terminal.h"
#include "ui.h"

#define MENU_HEIGHT 26
#define TITLE_HEIGHT 32
#define RADIUS 10
#define DOCK_ICON 54
#define DOCK_PAD 6
#define DOCK_HEIGHT 72
#define DOCK_GAP 8
#define DOCK_BOTTOM 8
#define BUILTIN_COUNT 3
#define MAX_WINDOWS 12
#define INPUT_MAX 120
#define FILE_HEADER 30
#define FILE_ROW 28
#define TERMINAL_ROWS 26

enum builtin_id { WINDOW_TERMINAL, WINDOW_FILES, WINDOW_ABOUT };
enum dock_item { DOCK_FILES, DOCK_TERMINAL, DOCK_BROWSER, DOCK_ABOUT, DOCK_COUNT };

struct window {
    bool used;
    bool app;
    bool dark;
    bool zoomed;
    char title[WINDOW_TITLE_MAX];
    int x, y, w, h;
    int saved_x, saved_y, saved_w, saved_h;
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
static uint32_t corner_saved[4][RADIUS * RADIUS];

static const char *const month_names[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
static const char *const day_names[] = { "Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed" };
static const char *const dock_labels[] = { "Files", "Terminal", "Browser", "About flint" };

static void draw_terminal(int x, int y, int w, int h)
{
    ui_tint(&screen, x, y, w, h, 0x1c1d22, 236);
    terminal_draw(&screen, x, y, w, h, input);
}

static void draw_file_row(int x, int row_y, int w, int index, const char *name, long size)
{
    if (index % 2)
        gfx_fill(&screen, x, row_y, w, FILE_ROW, 0xf4f4f6);
    bool program = !strncmp(name, "bin/", 4);
    ui_icon(&screen, x + 14, row_y + 4, program ? &icon_program : &icon_file, 0);
    ui_text(&screen, x + 44, row_y + 6, program ? name + 4 : name, &face_ui, 0x1d1d1f);
    char size_text[24];
    if (size >= 1024)
        format(size_text, sizeof(size_text), "%ld KB", (size + 1023) / 1024);
    else
        format(size_text, sizeof(size_text), "%ld bytes", size);
    ui_text(&screen, x + w - 16 - ui_text_width(&face_ui, size_text), row_y + 6, size_text, &face_ui, 0x86868b);
}

static void draw_files(int x, int y, int w, int h)
{
    gfx_fill(&screen, x, y, w, h, 0xffffff);
    ui_text(&screen, x + 44, y + 9, "Name", &face_small, 0x86868b);
    ui_text(&screen, x + w - 16 - ui_text_width(&face_small, "Size"), y + 9, "Size", &face_small, 0x86868b);
    gfx_fill(&screen, x, y + FILE_HEADER - 1, w, 1, 0xe5e5ea);
    char name[FLINT_NAME_MAX];
    long size;
    for (int i = 0; (size = readdir(i, name, sizeof(name))) >= 0; i++) {
        int row_y = y + FILE_HEADER + i * FILE_ROW;
        if (row_y + FILE_ROW > y + h)
            break;
        draw_file_row(x, row_y, w, i, name, size);
    }
}

static void raise_window(struct window *window);

static void click_files(int x, int y)
{
    (void)x;
    if (y < FILE_HEADER)
        return;
    char name[FLINT_NAME_MAX];
    if (readdir((y - FILE_HEADER) / FILE_ROW, name, sizeof(name)) < 0)
        return;
    char command[FLINT_NAME_MAX + 8];
    format(command, sizeof(command), strncmp(name, "bin/", 4) ? "cat %s" : "run %s", name);
    shell_execute(command);
    if (strcmp(name, "bin/browser"))
        raise_window(&windows[WINDOW_TERMINAL]);
}

static void about_line(int x, int y, int w, const char *label, const char *value)
{
    int middle = x + w / 2;
    ui_text(&screen, middle - 8 - ui_text_width(&face_ui_bold, label), y, label, &face_ui_bold, 0x1d1d1f);
    ui_text(&screen, middle + 8, y, value, &face_ui, 0x6e6e73);
}

static void draw_about(int x, int y, int w, int h)
{
    (void)h;
    gfx_fill(&screen, x, y, w, h, 0xf5f5f7);
    ui_icon(&screen, x + (w - app_about_large.width) / 2, y + 18, &app_about_large, 0);
    int text_y = y + 26 + app_about_large.height;
    ui_text_center(&screen, x, text_y, w, "flint", &face_large, 0x1d1d1f);
    ui_text_center(&screen, x, text_y + 34, w, "Version " FLINT_VERSION, &face_small, 0x86868b);
    struct flint_sysinfo info;
    struct flint_net_info net;
    struct flint_fb_info display;
    sysinfo(&info);
    net_info(&net);
    fb_info(&display);
    char cpu[64], memory[48], resolution[32], address[32];
    cpu_name(cpu, sizeof(cpu));
    cpu[ui_fit(&face_ui, cpu, w / 2 - 16)] = 0;
    format(memory, sizeof(memory), "%lu MB", info.memory_total >> 20);
    format(resolution, sizeof(resolution), "%u x %u", display.width, display.height);
    if (net.configured)
        format_ip(address, sizeof(address), net.ip);
    else
        str_copy(address, net.present ? "waiting for dhcp" : "no network card", sizeof(address));
    int line_y = text_y + 66;
    about_line(x, line_y, w, "Processor", cpu);
    about_line(x, line_y + 24, w, "Memory", memory);
    about_line(x, line_y + 48, w, "Display", resolution);
    about_line(x, line_y + 72, w, "Network", address);
    ui_text_center(&screen, x, line_y + 112, w, "github.com/ttdvince-collab/flint", &face_small, 0x0066cc);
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
    int term_w = terminal_pixel_width();
    int term_h = terminal_pixel_height(TERMINAL_ROWS) + TITLE_HEIGHT;
    add_builtin(WINDOW_ABOUT, "About flint", (screen.width - 380) / 2, MENU_HEIGHT + 60, 380, 470, false,
                draw_about, 0);
    add_builtin(WINDOW_FILES, "Files", screen.width - 430, MENU_HEIGHT + 40, 390, 360, true, draw_files,
                click_files);
    add_builtin(WINDOW_TERMINAL, "Terminal", 40, MENU_HEIGHT + 24, term_w, term_h, true, draw_terminal, 0);
    windows[WINDOW_TERMINAL].dark = true;
}

static struct window *find_app(int id)
{
    for (int i = BUILTIN_COUNT; i < MAX_WINDOWS; i++)
        if (windows[i].used && windows[i].app_id == id)
            return &windows[i];
    return 0;
}

static int usable_bottom(void)
{
    return screen.height - DOCK_HEIGHT - DOCK_BOTTOM;
}

static void add_app(const struct flint_window_info *info)
{
    for (int i = BUILTIN_COUNT; i < MAX_WINDOWS; i++) {
        struct window *window = &windows[i];
        if (window->used)
            continue;
        int x = (screen.width - info->width) / 2 + cascade * 26;
        int y = MENU_HEIGHT + 14 + cascade * 24;
        cascade = (cascade + 1) % 5;
        if (x + info->width > screen.width)
            x = screen.width - info->width;
        if (y + info->height + TITLE_HEIGHT > usable_bottom())
            y = usable_bottom() - info->height - TITLE_HEIGHT;
        *window = (struct window){ .used = true, .app = true, .x = x < 0 ? 0 : x,
                                   .y = y < MENU_HEIGHT ? MENU_HEIGHT : y, .w = info->width,
                                   .h = info->height + TITLE_HEIGHT, .app_id = info->id, .version = info->version };
        str_copy(window->title, info->title, sizeof(window->title));
        if (window->title[0] >= 'a' && window->title[0] <= 'z')
            window->title[0] -= 32;
        raise_window(window);
        return;
    }
}

static void forget_window(struct window *window)
{
    remove_from_z(window);
    if (captured == window)
        captured = 0;
    if (dragging == window)
        dragging = 0;
    window->used = false;
    dirty = true;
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
        if (window->used && !alive)
            forget_window(window);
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

static int glow(int x, int y, int cx, int cy, int radius)
{
    int64_t dx = x - cx;
    int64_t dy = y - cy;
    int64_t limit = (int64_t)radius * radius;
    int64_t d2 = dx * dx + dy * dy;
    if (d2 >= limit)
        return 0;
    int64_t t = 256 - d2 * 256 / limit;
    return (int)(t * t / 256);
}

static uint32_t wallpaper_pixel(int x, int y, int w, int h)
{
    uint32_t color = ui_mix(0x1b2250, 0x3a2a6b, y * 255 / h);
    color = ui_mix(color, 0xf472b6, glow(x, y, w / 5, h * 4 / 5, h * 3 / 4) * 3 / 4);
    color = ui_mix(color, 0x60a5fa, glow(x, y, w * 4 / 5, h / 5, h * 4 / 5) * 3 / 4);
    color = ui_mix(color, 0xfbbf77, glow(x, y, w * 3 / 5, h + h / 6, h * 2 / 3) * 2 / 3);
    return color;
}

static void build_wallpaper(void)
{
    for (int y = 0; y < screen.height; y++)
        for (int x = 0; x < screen.width; x++)
            wallpaper[(size_t)y * screen.width + x] = wallpaper_pixel(x, y, screen.width, screen.height);
}

static void corner_origin(const struct window *window, int corner, int *x, int *y)
{
    *x = corner & 1 ? window->x + window->w - RADIUS : window->x;
    *y = corner & 2 ? window->y + window->h - RADIUS : window->y;
}

static void save_corners(const struct window *window)
{
    for (int corner = 0; corner < 4; corner++) {
        int ox, oy;
        corner_origin(window, corner, &ox, &oy);
        for (int row = 0; row < RADIUS; row++)
            for (int column = 0; column < RADIUS; column++) {
                int px = ox + column;
                int py = oy + row;
                bool inside = px >= 0 && py >= 0 && px < screen.width && py < screen.height;
                corner_saved[corner][row * RADIUS + column] = inside ? screen.pixels[py * screen.width + px] : 0;
            }
    }
}

static int corner_alpha(int column, int row, int corner)
{
    int cx = corner & 1 ? 0 : RADIUS;
    int cy = corner & 2 ? 0 : RADIUS;
    int count = 0;
    for (int sy = 0; sy < 4; sy++)
        for (int sx = 0; sx < 4; sx++) {
            int dx = column * 8 + sx * 2 + 1 - cx * 8;
            int dy = row * 8 + sy * 2 + 1 - cy * 8;
            count += dx * dx + dy * dy <= RADIUS * RADIUS * 64;
        }
    return count * 16;
}

static void restore_corners(const struct window *window)
{
    for (int corner = 0; corner < 4; corner++) {
        int ox, oy;
        corner_origin(window, corner, &ox, &oy);
        for (int row = 0; row < RADIUS; row++)
            for (int column = 0; column < RADIUS; column++) {
                int px = ox + column;
                int py = oy + row;
                if (px < 0 || py < 0 || px >= screen.width || py >= screen.height)
                    continue;
                uint32_t *pixel = &screen.pixels[py * screen.width + px];
                *pixel = ui_mix(corner_saved[corner][row * RADIUS + column], *pixel, corner_alpha(column, row, corner));
            }
    }
}

static int control_x(const struct window *window, int index)
{
    return window->x + 14 + index * 20;
}

static void draw_controls(const struct window *window, bool focused)
{
    static const uint32_t colors[3] = { 0xff5f57, 0xfebc2e, 0x28c840 };
    for (int i = 0; i < 3; i++) {
        bool disabled = i == 2 && window->app;
        uint32_t color = focused && !disabled ? colors[i] : window->dark ? 0x4a4b50 : 0xd0d0d4;
        ui_circle(&screen, control_x(window, i), window->y + 10, 12, color);
    }
}

static void draw_title_bar(const struct window *window, bool focused)
{
    uint32_t top = window->dark ? 0x323338 : 0xf0f0f2;
    uint32_t bottom = window->dark ? 0x2a2b30 : 0xe4e4e7;
    gfx_gradient(&screen, window->x, window->y, window->w, TITLE_HEIGHT, top, bottom);
    gfx_fill(&screen, window->x, window->y + TITLE_HEIGHT - 1, window->w, 1, window->dark ? 0x17181b : 0xd2d2d6);
    draw_controls(window, focused);
    uint32_t color = window->dark ? (focused ? 0xd8d8dc : 0x8a8a90) : (focused ? 0x3a3a3c : 0x9a9aa0);
    int room = window->w - 160;
    char title[WINDOW_TITLE_MAX];
    str_copy(title, window->title, sizeof(title));
    title[ui_fit(&face_title, title, room > 0 ? room : 0)] = 0;
    ui_text_center(&screen, window->x, window->y + 8, window->w, title, &face_title, color);
}

static void draw_window(struct window *window, bool focused)
{
    ui_shadow(&screen, window->x, window->y, window->w, window->h, RADIUS, focused ? 34 : 22, focused ? 120 : 70,
              focused ? 12 : 6);
    save_corners(window);
    draw_title_bar(window, focused);
    int content_y = window->y + TITLE_HEIGHT;
    int content_h = window->h - TITLE_HEIGHT;
    if (window->app)
        win_blit(window->app_id, screen.pixels, screen.width, screen.height, window->x, content_y);
    else
        window->draw(window->x, content_y, window->w, content_h);
    restore_corners(window);
    ui_round_frame(&screen, window->x, window->y, window->w, window->h, RADIUS,
                   window->dark ? 0x0c0c0e : 0xb4b4b8);
}

static void format_clock(char *text, size_t size)
{
    uint64_t now = unix_time();
    int64_t days = (int64_t)(now / 86400);
    int seconds = (int)(now % 86400);
    int64_t z = days + 719468;
    int64_t era = z / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int day = (int)(doy - (153 * mp + 2) / 5 + 1);
    int month = (int)(mp < 10 ? mp + 3 : mp - 9);
    format(text, size, "%s %d %s  %02d:%02d", day_names[days % 7], day, month_names[month - 1], seconds / 3600,
           seconds / 60 % 60);
}

static void draw_menu_bar(void)
{
    ui_tint(&screen, 0, 0, screen.width, MENU_HEIGHT, 0xf6f6f8, 200);
    gfx_fill(&screen, 0, MENU_HEIGHT - 1, screen.width, 1, 0xc8c8cc);
    ui_icon(&screen, 14, 4, &icon_menu_logo, 0);
    struct window *focused = top_window();
    const char *name = focused ? focused->title : "flint";
    int x = ui_text(&screen, 44, 5, name, &face_ui_bold, 0x1d1d1f);
    struct flint_net_info net;
    net_info(&net);
    char status[48];
    if (net.configured)
        format_ip(status, sizeof(status), net.ip);
    else
        str_copy(status, net.present ? "connecting" : "offline", sizeof(status));
    ui_text(&screen, x + 22, 5, status, &face_ui, 0x6e6e73);
    char clock[48];
    format_clock(clock, sizeof(clock));
    ui_text(&screen, screen.width - 16 - ui_text_width(&face_ui, clock), 5, clock, &face_ui, 0x1d1d1f);
}

static int dock_width(void)
{
    return DOCK_COUNT * (DOCK_ICON + DOCK_GAP) + DOCK_GAP * 2;
}

static int dock_left(void)
{
    return (screen.width - dock_width()) / 2;
}

static int dock_top(void)
{
    return screen.height - DOCK_HEIGHT - DOCK_BOTTOM;
}

static int dock_item_x(int index)
{
    return dock_left() + DOCK_GAP * 3 / 2 + index * (DOCK_ICON + DOCK_GAP);
}

static const struct icon *dock_icon(int index)
{
    static const struct icon *const icons[] = { &app_files, &app_terminal, &app_browser, &app_about };
    return icons[index];
}

static bool browser_open(void)
{
    for (int i = BUILTIN_COUNT; i < MAX_WINDOWS; i++)
        if (windows[i].used)
            return true;
    return false;
}

static bool dock_running(int index)
{
    if (index == DOCK_BROWSER)
        return browser_open();
    int slot = index == DOCK_FILES ? WINDOW_FILES : index == DOCK_TERMINAL ? WINDOW_TERMINAL : WINDOW_ABOUT;
    return windows[slot].visible;
}

static int dock_hover(void)
{
    if (mouse_y < dock_top() || mouse_y >= dock_top() + DOCK_HEIGHT)
        return -1;
    for (int i = 0; i < DOCK_COUNT; i++)
        if (mouse_x >= dock_item_x(i) - DOCK_GAP / 2 && mouse_x < dock_item_x(i) + DOCK_ICON + DOCK_GAP / 2)
            return i;
    return -1;
}

static void draw_tooltip(int index)
{
    const char *label = dock_labels[index];
    int w = ui_text_width(&face_ui, label) + 20;
    int x = dock_item_x(index) + DOCK_ICON / 2 - w / 2;
    int y = dock_top() - 34;
    ui_shadow(&screen, x, y, w, 24, 7, 8, 60, 2);
    ui_round_tint(&screen, x, y, w, 24, 7, 0xf6f6f8, 235);
    ui_round_frame(&screen, x, y, w, 24, 7, 0xc8c8cc);
    ui_text(&screen, x + 10, y + 4, label, &face_ui, 0x1d1d1f);
}

static void draw_dock(void)
{
    int x = dock_left();
    int y = dock_top();
    ui_shadow(&screen, x, y, dock_width(), DOCK_HEIGHT, 18, 20, 70, 4);
    ui_round_tint(&screen, x, y, dock_width(), DOCK_HEIGHT, 18, 0xffffff, 90);
    ui_round_frame(&screen, x, y, dock_width(), DOCK_HEIGHT, 18, 0xdadae6);
    int hover = dock_hover();
    for (int i = 0; i < DOCK_COUNT; i++) {
        const struct icon *icon = dock_icon(i);
        int lift = i == hover ? 4 : 0;
        ui_icon(&screen, dock_item_x(i) - DOCK_PAD, y + 3 - lift, icon, 0);
        if (dock_running(i))
            ui_circle(&screen, dock_item_x(i) + DOCK_ICON / 2 - 2, y + DOCK_HEIGHT - 7, 4, 0x1d1d1f);
    }
    if (hover >= 0)
        draw_tooltip(hover);
}

static void draw_cursor(void)
{
    ui_icon(&screen, mouse_x - 2, mouse_y - 2, &cursor_arrow, 0);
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
    draw_menu_bar();
    draw_dock();
    draw_cursor();
    fb_present(screen.pixels, 0, 0, screen.width, screen.height);
}

static bool inside(int x, int y, int w, int h)
{
    return mouse_x >= x && mouse_x < x + w && mouse_y >= y && mouse_y < y + h;
}

static void toggle_builtin(int slot)
{
    struct window *window = &windows[slot];
    if (window->visible && top_window() == window)
        window->visible = false;
    else
        raise_window(window);
}

static void open_browser(void)
{
    struct window *newest = 0;
    for (int i = z_count - 1; i >= 0 && !newest; i--)
        if (windows[z_order[i]].app)
            newest = &windows[z_order[i]];
    for (int i = BUILTIN_COUNT; i < MAX_WINDOWS && !newest; i++)
        if (windows[i].used)
            newest = &windows[i];
    if (newest)
        raise_window(newest);
    else if (spawn("bin/browser", "browser") < 0)
        puts("desktop: cannot start bin/browser");
}

static void click_dock(int index)
{
    if (index == DOCK_FILES)
        toggle_builtin(WINDOW_FILES);
    else if (index == DOCK_TERMINAL)
        toggle_builtin(WINDOW_TERMINAL);
    else if (index == DOCK_ABOUT)
        toggle_builtin(WINDOW_ABOUT);
    else if (index == DOCK_BROWSER)
        open_browser();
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

static void zoom(struct window *window)
{
    if (window->app)
        return;
    if (window->zoomed) {
        window->x = window->saved_x;
        window->y = window->saved_y;
        window->w = window->saved_w;
        window->h = window->saved_h;
    } else {
        window->saved_x = window->x;
        window->saved_y = window->y;
        window->saved_w = window->w;
        window->saved_h = window->h;
        window->x = 8;
        window->y = MENU_HEIGHT + 8;
        window->w = screen.width - 16;
        window->h = usable_bottom() - window->y - 8;
    }
    window->zoomed = !window->zoomed;
}

static int control_at_cursor(const struct window *window)
{
    for (int i = 0; i < 3; i++)
        if (inside(control_x(window, i) - 2, window->y + 8, 16, 16))
            return i;
    return -1;
}

static void click_windows(int buttons)
{
    struct window *window = window_at_cursor();
    if (!window)
        return;
    raise_window(window);
    int control = mouse_y < window->y + TITLE_HEIGHT ? control_at_cursor(window) : -1;
    if (control == 0) {
        if (window->app)
            win_send(window->app_id, &(struct flint_event){ .type = EVENT_CLOSE });
        else
            window->visible = false;
    } else if (control == 1) {
        window->visible = false;
    } else if (control == 2) {
        zoom(window);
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
        dragging->y = mouse_y - drag_dy < MENU_HEIGHT ? MENU_HEIGHT : mouse_y - drag_dy;
        dragging->zoomed = false;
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
    if (!pressed)
        return;
    int item = dock_hover();
    if (item >= 0)
        click_dock(item);
    else if (mouse_y >= MENU_HEIGHT)
        click_windows(event->buttons);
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
    build_wallpaper();
    sleep_ms(800);
    init_windows();
    mouse_x = screen.width / 2;
    mouse_y = screen.height / 2;
    uint64_t console_position = 0;
    printf("welcome to flint %s. type help, try fetch, or open the browser from the dock\n", FLINT_VERSION);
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
