#include <math.h>
#include <stdlib.h>

#include "desktop.h"
#include "shell.h"
#include "terminal.h"

#define MENU_HEIGHT 0
#define TASKBAR_HEIGHT 48
#define TASK_SLOT 46
#define TASK_ICON 30
#define START_W 372
#define START_H 414
#define START_CELL_W 112
#define START_CELL_H 84
#define POWER_W 64
#define TITLE_HEIGHT 32
#define RADIUS 10
#define BOUNCE_MS 1000
#define MESH 4
#define BUILTIN_COUNT 4
#define MAX_WINDOWS 12
#define INPUT_MAX 120
#define FILE_HEADER 30
#define FILE_ROW 28
#define FILES_SIDEBAR 140
#define TERMINAL_ROWS 26

enum builtin_id { WINDOW_TERMINAL, WINDOW_FILES, WINDOW_ABOUT, WINDOW_SETTINGS };
enum dock_item { DOCK_FILES, DOCK_TERMINAL, DOCK_BROWSER, DOCK_NOTES, DOCK_SETTINGS, DOCK_ABOUT, DOCK_PINNED,
                 DOCK_MAKER = DOCK_PINNED, DOCK_COUNT };
enum menu_item { MENU_SETTINGS, MENU_LOCK, MENU_LOG_OUT, MENU_SLEEP, MENU_RESTART, MENU_SHUT_DOWN, MENU_COUNT };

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

struct surface screen;
int mouse_x;
int mouse_y;
static int mouse_buttons;
static struct window *dragging;
static struct window *captured;
static int drag_dx;
static int drag_dy;
static char input[INPUT_MAX];
static int input_length;
static char pressed_file[FLINT_NAME_MAX];
static int press_x;
static int press_y;
static bool file_dragging;
static bool dirty = true;
static struct window windows[MAX_WINDOWS];
static int z_order[MAX_WINDOWS];
static int z_count;
static int cascade;
static uint32_t corner_saved[4][RADIUS * RADIUS];
static bool menu_open;
static int last_hover = -1;
static bool cursor_moved;

#ifndef IDLE_MS
#define IDLE_MS (15 * 60 * 1000)
#endif
#define FADE_MS 2000

enum blank_state { AWAKE, FADING, BLACK };

static enum blank_state blank;
static uint64_t last_input;
static uint64_t fade_start;
static uint32_t *fade_pixels;
static bool lid_closed;
static bool sleeping;
static uint64_t sleep_started;

static void fade_frame(int level);

static void go_to_sleep(void)
{
    if (!fade_pixels || sleeping)
        return;
    blank = BLACK;
    fade_frame(0);
    sleeping = true;
    sleep_started = uptime_ms();
    power(POWER_SLEEP);
}

static void wake_up(void)
{
    if (sleeping) {
        sleeping = false;
        power(POWER_WAKE);
    }
}
static int last_minute = -1;
static uint64_t bounce_start[DOCK_COUNT];
static bool near_dock;

struct wobble {
    struct window *window;
    bool grabbed;
    float x[MESH][MESH];
    float y[MESH][MESH];
    float vx[MESH][MESH];
    float vy[MESH][MESH];
    float grab_dx;
    float grab_dy;
    int grab_row;
    int grab_column;
    uint64_t last;
};

static struct wobble wobble;
static uint32_t *offscreen;
static size_t offscreen_size;

static const char *const month_names[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
static const char *const day_names[] = { "Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed" };
static const char *const dock_labels[] = { "Files", "Terminal", "Browser", "Notes", "Settings", "About flint",
                                          "App Maker" };

static void draw_terminal(int x, int y, int w, int h)
{
    ui_tint(&screen, x, y, w, h, 0x1c1d22, 236);
    terminal_draw(&screen, x, y, w, h, input);
}

enum place { PLACE_HOME, PLACE_APPS, PLACE_SYSTEM, PLACE_DISK, PLACE_COUNT };

static const char *const place_names[] = { "Home", "Applications", "System", "Disk" };
static const char *const place_prefixes[] = { "", "bin/", "system/", "disk/" };
static int files_place;
static int files_scroll;

static bool disk_present(void)
{
    struct flint_sysinfo info;
    sysinfo(&info);
    return info.disk_mounted;
}

static bool in_place(const char *name, int place)
{
    if (place == PLACE_APPS && app_file(name))
        return true;
    if (place == PLACE_HOME && app_file(name))
        return false;
    if (place != PLACE_HOME)
        return !strncmp(name, place_prefixes[place], strlen(place_prefixes[place]));
    for (int i = PLACE_APPS; i < PLACE_COUNT; i++)
        if (!strncmp(name, place_prefixes[i], strlen(place_prefixes[i])))
            return false;
    return true;
}

static long place_entry(int wanted, char *name, size_t size)
{
    long length;
    int found = 0;
    for (int i = 0; (length = readdir(i, name, size)) >= 0; i++)
        if (in_place(name, files_place) && found++ == wanted)
            return length;
    return -1;
}

static const char *shown_name(const char *name)
{
    const char *prefix = place_prefixes[files_place];
    if (files_place != PLACE_HOME && !strncmp(name, prefix, strlen(prefix)))
        return name + strlen(prefix);
    if (!strncmp(name, "disk/", 5))
        return name + 5;
    return name;
}

static void draw_file_row(int x, int row_y, int w, int index, const char *name, long size)
{
    if (index % 2)
        gfx_fill(&screen, x, row_y, w, FILE_ROW, 0xf4f4f6);
    bool program = !strncmp(name, "bin/", 4) || app_file(name) || package_file(name);
    const struct icon *icon = program ? &icon_program : image_file(name) ? &icon_image : &icon_file;
    ui_icon(&screen, x + 14, row_y + 4, icon, 0);
    struct surface clip = ui_clip(&screen, x + 44, row_y, w - 140, FILE_ROW);
    ui_text(&clip, 0, 6, shown_name(name), &face_ui, 0x1d1d1f);
    char size_text[24];
    if (size >= 1024 * 1024)
        format(size_text, sizeof(size_text), "%ld.%ld MB", size / 1048576, size % 1048576 * 10 / 1048576);
    else if (size >= 1024)
        format(size_text, sizeof(size_text), "%ld KB", (size + 1023) / 1024);
    else
        format(size_text, sizeof(size_text), "%ld bytes", size);
    ui_text(&screen, x + w - 16 - ui_text_width(&face_ui, size_text), row_y + 6, size_text, &face_ui, 0x86868b);
}

static void draw_sidebar(int x, int y, int h)
{
    gfx_fill(&screen, x, y, FILES_SIDEBAR, h, 0xeeeef1);
    gfx_fill(&screen, x + FILES_SIDEBAR - 1, y, 1, h, 0xdcdce0);
    ui_text(&screen, x + 14, y + 10, "Places", &face_small, 0x86868b);
    for (int i = 0; i < PLACE_COUNT; i++) {
        int row_y = y + 32 + i * 30;
        bool missing = i == PLACE_DISK && !disk_present();
        if (i == files_place)
            ui_round_rect(&screen, x + 8, row_y, FILES_SIDEBAR - 16, 26, 7, 0xd6d6dc);
        ui_text(&screen, x + 18, row_y + 4, place_names[i], &face_ui, missing ? 0xa8a8ad : 0x1d1d1f);
    }
}

static int files_rows(int h)
{
    return (h - FILE_HEADER) / FILE_ROW;
}

static void draw_files(int x, int y, int w, int h)
{
    gfx_fill(&screen, x, y, w, h, 0xffffff);
    draw_sidebar(x, y, h);
    x += FILES_SIDEBAR;
    w -= FILES_SIDEBAR;
    ui_text(&screen, x + 44, y + 9, "Name", &face_small, 0x86868b);
    ui_text(&screen, x + w - 16 - ui_text_width(&face_small, "Size"), y + 9, "Size", &face_small, 0x86868b);
    gfx_fill(&screen, x, y + FILE_HEADER - 1, w, 1, 0xe5e5ea);
    char name[FLINT_NAME_MAX];
    long size;
    int rows = files_rows(h);
    int row = 0;
    for (; row < rows && (size = place_entry(files_scroll + row, name, sizeof(name))) >= 0; row++)
        draw_file_row(x, y + FILE_HEADER + row * FILE_ROW, w, files_scroll + row, name, size);
    if (!row && !files_scroll) {
        const char *empty = files_place == PLACE_DISK && !disk_present() ? "No FLINT disk attached" : "Empty";
        ui_text_center(&screen, x, y + h / 2 - 10, w, empty, &face_ui, 0x86868b);
    }
}

static void scroll_files(int wheel, int h)
{
    char name[FLINT_NAME_MAX];
    int count = 0;
    while (place_entry(count, name, sizeof(name)) >= 0)
        count++;
    int last = count - files_rows(h);
    files_scroll += wheel * 3;
    files_scroll = files_scroll > last ? last : files_scroll;
    files_scroll = files_scroll < 0 ? 0 : files_scroll;
}

static void raise_window(struct window *window);

static void click_files(int x, int y)
{
    if (x < FILES_SIDEBAR) {
        int place = (y - 32) / 30;
        if (y >= 32 && place < PLACE_COUNT) {
            files_place = place;
            files_scroll = 0;
        }
        return;
    }
    if (y < FILE_HEADER)
        return;
    if (place_entry(files_scroll + (y - FILE_HEADER) / FILE_ROW, pressed_file, sizeof(pressed_file)) < 0) {
        pressed_file[0] = 0;
        return;
    }
    press_x = mouse_x;
    press_y = mouse_y;
    file_dragging = false;
}

static void draw_file_drag(void)
{
    const char *name = pressed_file;
    for (const char *c = pressed_file; *c; c++)
        if (*c == '/')
            name = c + 1;
    int w = ui_text_width(&face_ui, name) + 46;
    int x = mouse_x + 14;
    int y = mouse_y + 10;
    ui_shadow(&screen, x, y, w, 30, 8, 12, 80, 3);
    ui_round_tint(&screen, x, y, w, 30, 8, 0xffffff, 235);
    bool program = !strncmp(pressed_file, "bin/", 4) || app_file(pressed_file) || package_file(pressed_file);
    ui_icon(&screen, x + 8, y + 5, program ? &icon_program : image_file(pressed_file) ? &icon_image : &icon_file, 0);
    ui_text(&screen, x + 36, y + 7, name, &face_ui, 0x1d1d1f);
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
    int mark_width = vinbid_small.width + 8 + ui_text_width(&face_small, "\xc2\xa9 2026 vinbid, MIT License");
    int mark_x = x + (w - mark_width) / 2;
    ui_icon(&screen, mark_x, line_y + 108, &vinbid_small, 0);
    ui_text(&screen, mark_x + vinbid_small.width + 8, line_y + 112, "\xc2\xa9 2026 vinbid, MIT License", &face_small,
            0x6e6e73);
    ui_text_center(&screen, x, line_y + 132, w, "flint created by 2 people", &face_small, 0x6e6e73);
    ui_text_center(&screen, x, line_y + 154, w, "github.com/ttdvince-collab/flint", &face_small, 0x0066cc);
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
    add_builtin(WINDOW_ABOUT, "About flint", (screen.width - 380) / 2, MENU_HEIGHT + 50, 380, 500, false,
                draw_about, 0);
    add_builtin(WINDOW_FILES, "Files", screen.width - 600, MENU_HEIGHT + 40, 560, 400, false, draw_files,
                click_files);
    add_builtin(WINDOW_TERMINAL, "Terminal", 40, MENU_HEIGHT + 24, term_w, term_h, false, draw_terminal, 0);
    add_builtin(WINDOW_SETTINGS, "Settings", (screen.width - SETTINGS_WIDTH) / 2, MENU_HEIGHT + 30, SETTINGS_WIDTH,
                SETTINGS_HEIGHT + TITLE_HEIGHT, false, settings_draw, settings_click);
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
    return screen.height - TASKBAR_HEIGHT;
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
    if (wobble.window == window)
        wobble.window = 0;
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

static void paint_window(struct window *window, bool focused)
{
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

static void rest_point(int row, int column, float *x, float *y)
{
    const struct window *window = wobble.window;
    *x = (float)window->x + (float)window->w * column / (MESH - 1);
    *y = (float)window->y + (float)window->h * row / (MESH - 1);
}

static int effects = -1;

bool effects_enabled(void)
{
    if (effects < 0) {
        char value[8];
        setting_load("effects", value, sizeof(value));
        effects = value[0] != '0';
    }
    return effects;
}

void effects_set(bool on)
{
    effects = on;
    setting_save("effects", on ? "1" : "0");
}

static void start_wobble(struct window *window)
{
    if (!effects_enabled())
        return;
    wobble.window = window;
    wobble.grabbed = true;
    wobble.last = uptime_ms();
    float best = 1e9f;
    for (int row = 0; row < MESH; row++) {
        for (int column = 0; column < MESH; column++) {
            rest_point(row, column, &wobble.x[row][column], &wobble.y[row][column]);
            wobble.vx[row][column] = 0;
            wobble.vy[row][column] = 0;
            float dx = wobble.x[row][column] - (float)mouse_x;
            float dy = wobble.y[row][column] - (float)mouse_y;
            if (dx * dx + dy * dy < best) {
                best = dx * dx + dy * dy;
                wobble.grab_row = row;
                wobble.grab_column = column;
            }
        }
    }
    wobble.grab_dx = wobble.x[wobble.grab_row][wobble.grab_column] - (float)mouse_x;
    wobble.grab_dy = wobble.y[wobble.grab_row][wobble.grab_column] - (float)mouse_y;
}

static void spring(int row, int column, int other_row, int other_column, float *fx, float *fy)
{
    if (other_row < 0 || other_column < 0 || other_row >= MESH || other_column >= MESH)
        return;
    float rx, ry, ox, oy;
    rest_point(row, column, &rx, &ry);
    rest_point(other_row, other_column, &ox, &oy);
    *fx += 180 * ((wobble.x[other_row][other_column] - wobble.x[row][column]) - (ox - rx));
    *fy += 180 * ((wobble.y[other_row][other_column] - wobble.y[row][column]) - (oy - ry));
}

static bool wobble_step(float dt)
{
    float motion = 0;
    for (int row = 0; row < MESH; row++) {
        for (int column = 0; column < MESH; column++) {
            if (wobble.grabbed && row == wobble.grab_row && column == wobble.grab_column) {
                wobble.x[row][column] = (float)mouse_x + wobble.grab_dx;
                wobble.y[row][column] = (float)mouse_y + wobble.grab_dy;
                continue;
            }
            float rx, ry;
            rest_point(row, column, &rx, &ry);
            float fx = 40 * (rx - wobble.x[row][column]);
            float fy = 40 * (ry - wobble.y[row][column]);
            spring(row, column, row - 1, column, &fx, &fy);
            spring(row, column, row + 1, column, &fx, &fy);
            spring(row, column, row, column - 1, &fx, &fy);
            spring(row, column, row, column + 1, &fx, &fy);
            wobble.vx[row][column] = (wobble.vx[row][column] + fx * dt) * 0.93f;
            wobble.vy[row][column] = (wobble.vy[row][column] + fy * dt) * 0.93f;
            wobble.x[row][column] += wobble.vx[row][column] * dt;
            wobble.y[row][column] += wobble.vy[row][column] * dt;
            motion += fabsf(wobble.vx[row][column]) + fabsf(wobble.vy[row][column]) +
                      fabsf(rx - wobble.x[row][column]) + fabsf(ry - wobble.y[row][column]);
        }
    }
    return wobble.grabbed || motion > 2;
}

static void wobble_tick(void)
{
    if (!wobble.window)
        return;
    uint64_t now = uptime_ms();
    int steps = (int)(now - wobble.last) / 4;
    steps = steps > 20 ? 20 : steps;
    for (int i = 0; i < steps; i++)
        if (!wobble_step(0.004f)) {
            wobble.window = 0;
            break;
        }
    wobble.last += (uint64_t)steps * 4;
    dirty = true;
}

static void plot(uint32_t color, float x, float y)
{
    int px = (int)x;
    int py = (int)y;
    for (int dy = 0; dy < 2; dy++) {
        int row = py + dy;
        if (row < 0 || row >= screen.height)
            continue;
        uint32_t *line = screen.pixels + (size_t)row * screen.width;
        if (px >= 0 && px < screen.width)
            line[px] = color;
        if (px + 1 >= 0 && px + 1 < screen.width)
            line[px + 1] = color;
    }
}

static void warp_window(const uint32_t *pixels, int w, int h)
{
    for (int sy = 0; sy < h; sy++) {
        float v = (float)sy * (MESH - 1) / (float)(h - 1);
        int row = v >= MESH - 1 ? MESH - 2 : (int)v;
        float fv = v - (float)row;
        for (int patch = 0; patch < MESH - 1; patch++) {
            float ax = wobble.x[row][patch] + (wobble.x[row + 1][patch] - wobble.x[row][patch]) * fv;
            float ay = wobble.y[row][patch] + (wobble.y[row + 1][patch] - wobble.y[row][patch]) * fv;
            float bx = wobble.x[row][patch + 1] + (wobble.x[row + 1][patch + 1] - wobble.x[row][patch + 1]) * fv;
            float by = wobble.y[row][patch + 1] + (wobble.y[row + 1][patch + 1] - wobble.y[row][patch + 1]) * fv;
            int first = patch * (w - 1) / (MESH - 1);
            int last = (patch + 1) * (w - 1) / (MESH - 1);
            float span = (float)(last - first ? last - first : 1);
            for (int sx = first; sx <= last; sx++) {
                if (!ui_coverage(sx, sy, 0, 0, w, h, RADIUS))
                    continue;
                float fu = (float)(sx - first) / span;
                plot(pixels[(size_t)sy * w + sx], ax + (bx - ax) * fu, ay + (by - ay) * fu);
            }
        }
    }
}

static void draw_wobbly(struct window *window, bool focused)
{
    size_t needed = (size_t)window->w * window->h;
    if (needed > offscreen_size) {
        uint32_t *bigger = realloc(offscreen, needed * 4);
        if (!bigger) {
            paint_window(window, focused);
            return;
        }
        offscreen = bigger;
        offscreen_size = needed;
    }
    struct surface real = screen;
    int x = window->x;
    int y = window->y;
    screen = (struct surface){ offscreen, window->w, window->h, window->w };
    window->x = 0;
    window->y = 0;
    paint_window(window, focused);
    window->x = x;
    window->y = y;
    screen = real;
    warp_window(offscreen, window->w, window->h);
}

static void draw_window(struct window *window, bool focused)
{
    if (wobble.window == window) {
        draw_wobbly(window, focused);
        return;
    }
    ui_shadow(&screen, window->x, window->y, window->w, window->h, RADIUS, focused ? 34 : 22, focused ? 120 : 70,
              focused ? 12 : 6);
    paint_window(window, focused);
}

static char logo_choice[FLINT_NAME_MAX];
static bool logo_loaded;
static struct picture logo_picture;
static char logo_picture_path[FLINT_NAME_MAX];
static bool logo_picture_ok;

const char *logo_current(void)
{
    if (!logo_loaded) {
        setting_load("logo", logo_choice, sizeof(logo_choice));
        logo_loaded = true;
    }
    return logo_choice;
}

void logo_set(const char *choice)
{
    str_copy(logo_choice, choice, sizeof(logo_choice));
    logo_loaded = true;
    setting_save("logo", choice);
    dirty = true;
}

void draw_logo(struct surface *s, int x, int y, int size, const char *choice)
{
    if (!strcmp(choice, "vinbid")) {
        ui_icon_scaled(s, x, y, size, &vinbid_large);
        return;
    }
    if (choice[0] && strcmp(choice, "cat")) {
        if (strcmp(logo_picture_path, choice)) {
            free(logo_picture.pixels);
            memset(&logo_picture, 0, sizeof(logo_picture));
            str_copy(logo_picture_path, choice, sizeof(logo_picture_path));
            logo_picture_ok = picture_load(choice, &logo_picture, 128);
        }
        if (logo_picture_ok) {
            picture_draw(s, x, y, size, size, &logo_picture, 0, false);
            return;
        }
    }
    ui_icon_scaled(s, x, y, size, &icon_start_logo);
}

enum task_kind { TASK_START, TASK_PINNED, TASK_WINDOW };

struct task_slot {
    enum task_kind kind;
    int index;
    struct window *window;
};

static bool pinned_window(const struct window *window)
{
    return !strcmp(window->title, "Browser") || !strcmp(window->title, "Notes");
}

static int task_slots(struct task_slot slots[], int *left)
{
    int count = 0;
    slots[count++] = (struct task_slot){ TASK_START, 0, 0 };
    for (int i = 0; i < DOCK_PINNED; i++)
        slots[count++] = (struct task_slot){ TASK_PINNED, i, 0 };
    for (int i = BUILTIN_COUNT; i < MAX_WINDOWS; i++)
        if (windows[i].used && !pinned_window(&windows[i]))
            slots[count++] = (struct task_slot){ TASK_WINDOW, i, &windows[i] };
    *left = (screen.width - count * TASK_SLOT) / 2;
    return count;
}

static int taskbar_top(void)
{
    return screen.height - TASKBAR_HEIGHT;
}

static bool mouse_on_taskbar(void)
{
    return mouse_y >= taskbar_top();
}

static int task_hover(int count, int left)
{
    if (!mouse_on_taskbar() || mouse_x < left)
        return -1;
    int index = (mouse_x - left) / TASK_SLOT;
    return index < count ? index : -1;
}

static const struct icon *dock_icon(int index)
{
    static const struct icon *const icons[] = { &dock_files, &dock_terminal, &dock_browser,
                                                &dock_notes, &dock_settings, &dock_about };
    return icons[index];
}

static struct window *app_window(const char *title)
{
    for (int i = BUILTIN_COUNT; i < MAX_WINDOWS; i++)
        if (windows[i].used && !strcmp(windows[i].title, title))
            return &windows[i];
    return 0;
}

static struct window *pinned_target(int index)
{
    if (index == DOCK_BROWSER)
        return app_window("Browser");
    if (index == DOCK_NOTES)
        return app_window("Notes");
    static const int slots[] = { WINDOW_FILES, WINDOW_TERMINAL, 0, 0, WINDOW_SETTINGS, WINDOW_ABOUT };
    return windows[slots[index]].visible ? &windows[slots[index]] : 0;
}

static int bounce_offset(int index)
{
    uint64_t elapsed = uptime_ms() - bounce_start[index];
    if (!bounce_start[index] || elapsed >= BOUNCE_MS)
        return 0;
    float t = (float)elapsed / BOUNCE_MS;
    return (int)(8 * fabsf(sinf(t * 3.14159265f * 3)) * (1 - t));
}

static bool dock_bouncing(void)
{
    for (int i = 0; i < DOCK_COUNT; i++)
        if (bounce_start[i] && uptime_ms() - bounce_start[i] < BOUNCE_MS)
            return true;
    return false;
}

static void draw_tooltip(const char *label, int center, int top)
{
    int w = ui_text_width(&face_ui, label) + 22;
    int x = center - w / 2;
    x = x < 4 ? 4 : x + w > screen.width - 4 ? screen.width - 4 - w : x;
    int y = top - 36;
    ui_shadow(&screen, x, y, w, 26, 8, 10, 70, 2);
    ui_round_tint(&screen, x, y, w, 26, 8, 0x1f1f23, 230);
    ui_text(&screen, x + 11, y + 5, label, &face_ui, 0xf5f5f7);
}

static void draw_letter_tile(int x, int y, int size, const char *title)
{
    uint32_t hash = 0;
    for (const char *c = title; *c; c++)
        hash = hash * 31 + (unsigned char)*c;
    static const uint32_t colors[] = { 0x2f7cf6, 0x16a34a, 0xdc2626, 0x9333ea, 0xea580c, 0x0891b2 };
    ui_round_rect(&screen, x, y, size, size, 8, colors[hash % 6]);
    char letter[2] = { title[0] ? title[0] : '?', 0 };
    ui_text_center(&screen, x, y + (size - face_ui_bold.ascent - face_ui_bold.descent) / 2, size, letter,
                   &face_ui_bold, 0xffffff);
}

static void draw_maker_tile(int x, int y, int size)
{
    ui_round_rect(&screen, x, y, size, size, 10, 0x2f7cf6);
    ui_text_center(&screen, x, y + (size - face_ui_bold.ascent - face_ui_bold.descent) / 2, size, "{ }", &face_ui_bold,
                   0xffffff);
}

static void draw_tray(void)
{
    char time[16], date[24];
    uint64_t now = local_time();
    int64_t days = (int64_t)(now / 86400);
    int64_t z = days + 719468;
    int64_t era = z / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int day = (int)(doy - (153 * mp + 2) / 5 + 1);
    int month = (int)(mp < 10 ? mp + 3 : mp - 9);
    format_time_of_day(time, sizeof(time), (int)(now % 86400));
    format(date, sizeof(date), "%s %d %s", day_names[days % 7], day, month_names[month - 1]);
    int top = taskbar_top();
    int right = screen.width - 14;
    int time_w = ui_text_width(&face_ui, time);
    int date_w = ui_text_width(&face_small, date);
    int clock_w = time_w > date_w ? time_w : date_w;
    ui_text(&screen, right - time_w, top + 6, time, &face_ui, 0xf5f5f7);
    ui_text(&screen, right - date_w, top + 26, date, &face_small, 0xc8c8d0);
    int x = right - clock_w - 22;
    struct flint_power_status power_now;
    if (power_status(&power_now) == 0 && power_now.battery_present) {
        char battery[32];
        format(battery, sizeof(battery), "%u%%%s", power_now.battery_percent, power_now.charging ? " charging" : "");
        x -= ui_text_width(&face_ui, battery);
        ui_text(&screen, x, top + 15, battery, &face_ui,
                power_now.battery_percent <= 15 && !power_now.charging ? 0xf87171 : 0xf5f5f7);
        x -= 20;
    }
    struct flint_net_info net;
    net_info(&net);
    char status[48];
    if (net.configured)
        format_ip(status, sizeof(status), net.ip);
    else
        str_copy(status, net.present ? "connecting" : "offline", sizeof(status));
    x -= ui_text_width(&face_ui, status);
    ui_text(&screen, x, top + 15, status, &face_ui, 0xc8c8d0);
}

static void draw_taskbar(void)
{
    int top = taskbar_top();
    ui_tint(&screen, 0, top, screen.width, TASKBAR_HEIGHT, 0x1c1c22, 215);
    gfx_fill(&screen, 0, top, screen.width, 1, 0x3a3a46);
    struct task_slot slots[1 + DOCK_COUNT + MAX_WINDOWS];
    int left;
    int count = task_slots(slots, &left);
    int hover = task_hover(count, left);
    struct window *focused = top_window();
    for (int i = 0; i < count; i++) {
        int x = left + i * TASK_SLOT;
        int icon_x = x + (TASK_SLOT - TASK_ICON) / 2;
        int icon_y = top + (TASKBAR_HEIGHT - TASK_ICON) / 2 - 1;
        if (i == hover || (slots[i].kind == TASK_START && menu_open))
            ui_round_tint(&screen, x + 2, top + 4, TASK_SLOT - 4, TASKBAR_HEIGHT - 8, 7, 0xffffff, 36);
        struct window *target = 0;
        if (slots[i].kind == TASK_START) {
            draw_logo(&screen, icon_x, icon_y, TASK_ICON, logo_current());
            continue;
        }
        if (slots[i].kind == TASK_PINNED) {
            ui_icon_scaled(&screen, icon_x, icon_y - bounce_offset(slots[i].index), TASK_ICON,
                           dock_icon(slots[i].index));
            target = pinned_target(slots[i].index);
        } else {
            target = slots[i].window;
            draw_letter_tile(icon_x, icon_y, TASK_ICON, target->title);
        }
        if (target) {
            bool front = target == focused && target->visible;
            int bar = front ? 16 : 6;
            ui_round_rect(&screen, x + (TASK_SLOT - bar) / 2, top + TASKBAR_HEIGHT - 6, bar, 3, 1,
                          front ? 0x60a5fa : 0x9a9aa6);
        }
    }
    draw_tray();
    if (hover >= 0 && !menu_open) {
        const char *label = slots[hover].kind == TASK_START  ? "Start"
                            : slots[hover].kind == TASK_PINNED ? dock_labels[slots[hover].index]
                                                               : slots[hover].window->title;
        draw_tooltip(label, left + hover * TASK_SLOT + TASK_SLOT / 2, top);
    }
}

static int start_left(void)
{
    int x = (screen.width - START_W) / 2;
    return x < 8 ? 8 : x;
}

static int start_top(void)
{
    return taskbar_top() - START_H - 10;
}

static void start_cell(int index, int *x, int *y)
{
    *x = start_left() + 18 + (index % 3) * START_CELL_W;
    *y = start_top() + 46 + (index / 3) * START_CELL_H;
}

static void power_button(int index, int *x, int *y)
{
    *x = start_left() + 18 + index * (POWER_W + 4);
    *y = start_top() + START_H - 44;
}

static bool inside(int x, int y, int w, int h);

static const char *const power_labels[] = { "Lock", "Log Out", "Sleep", "Restart", "Shut Down" };

static void draw_menu(void)
{
    int x0 = start_left(), y0 = start_top();
    ui_shadow(&screen, x0, y0, START_W, START_H, 12, 20, 110, 6);
    ui_round_tint(&screen, x0, y0, START_W, START_H, 12, 0x24242c, 240);
    ui_round_frame(&screen, x0, y0, START_W, START_H, 12, 0x40404c);
    ui_text(&screen, x0 + 20, y0 + 16, "Apps", &face_ui_bold, 0xf5f5f7);
    for (int i = 0; i < DOCK_COUNT; i++) {
        int x, y;
        start_cell(i, &x, &y);
        if (inside(x, y, START_CELL_W, START_CELL_H))
            ui_round_tint(&screen, x + 2, y, START_CELL_W - 4, START_CELL_H - 4, 8, 0xffffff, 30);
        if (i == DOCK_MAKER)
            draw_maker_tile(x + (START_CELL_W - 40) / 2, y + 10, 40);
        else
            ui_icon_scaled(&screen, x + (START_CELL_W - 40) / 2, y + 10, 40, dock_icon(i));
        ui_text_center(&screen, x, y + 56, START_CELL_W, dock_labels[i], &face_small, 0xe8e8ee);
    }
    int line_y = y0 + START_H - 92;
    gfx_fill(&screen, x0 + 16, line_y, START_W - 32, 1, 0x40404c);
    struct account *user = session_user();
    draw_avatar(&screen, x0 + 20, line_y + 10, 28, user);
    int name_end = ui_text(&screen, x0 + 58, line_y + 15, user->name, &face_ui_bold, 0xf5f5f7);
    if (user->email[0]) {
        const char *badge = account_admin(user) ? "vinbid admin" : "vinbid";
        int badge_w = ui_text_width(&face_small, badge) + 16;
        ui_round_rect(&screen, name_end + 10, line_y + 15, badge_w, 20, 10,
                      account_admin(user) ? 0x2f7cf6 : 0x3a3a46);
        ui_text(&screen, name_end + 18, line_y + 17, badge, &face_small, 0xffffff);
    }
    for (int i = 0; i < 5; i++) {
        int x, y;
        power_button(i, &x, &y);
        bool hover = inside(x, y, POWER_W, 28);
        ui_round_tint(&screen, x, y, POWER_W, 28, 7, 0xffffff, hover ? 46 : 18);
        ui_text_center(&screen, x, y + 7, POWER_W, power_labels[i], &face_small, 0xf5f5f7);
    }
}

#define TRAIL_POINTS 8
#define TRAIL_MS 90
#define TRAIL_SPEED 18
#define TRAIL_LIMIT 640

struct trail_point {
    int x;
    int y;
    uint64_t time;
};

static struct trail_point trail[TRAIL_POINTS];
static int trail_count;
static int last_x = -1;
static int last_y = -1;
static uint32_t *saved_pixels;
static int saved_x, saved_y, saved_w, saved_h;

static void ghost(int x, int y, int alpha)
{
    for (int row = 0; row < cursor_arrow.height; row++) {
        int py = y + row;
        if (py < 0 || py >= screen.height)
            continue;
        for (int column = 0; column < cursor_arrow.width; column++) {
            int px = x + column;
            if (px < 0 || px >= screen.width)
                continue;
            const unsigned char *pixel =
                cursor_arrow.pixels + (size_t)(row * cursor_arrow.width + column) * cursor_arrow.channels;
            int a = cursor_arrow.channels == 4 ? pixel[3] * alpha / 255 : pixel[0] * alpha / 255;
            if (!a)
                continue;
            uint32_t color = cursor_arrow.channels == 4
                                 ? (uint32_t)pixel[0] << 16 | (uint32_t)pixel[1] << 8 | pixel[2]
                                 : 0;
            uint32_t *dest = &screen.pixels[(size_t)py * screen.width + px];
            uint32_t d = *dest;
            uint32_t r = (((color >> 16) & 255) * a + ((d >> 16) & 255) * (255 - a)) / 255;
            uint32_t g = (((color >> 8) & 255) * a + ((d >> 8) & 255) * (255 - a)) / 255;
            uint32_t bl = ((color & 255) * a + (d & 255) * (255 - a)) / 255;
            *dest = r << 16 | g << 8 | bl;
        }
    }
}

static void record_trail(void)
{
    uint64_t now = uptime_ms();
    int keep = 0;
    for (int i = 0; i < trail_count; i++)
        if (now - trail[i].time < TRAIL_MS)
            trail[keep++] = trail[i];
    trail_count = keep;
    if (!effects_enabled())
        trail_count = 0;
    else if (last_x >= 0 && (mouse_x != last_x || mouse_y != last_y)) {
        int dx = mouse_x - last_x;
        int dy = mouse_y - last_y;
        if (dx * dx + dy * dy >= TRAIL_SPEED * TRAIL_SPEED) {
            if (trail_count == TRAIL_POINTS) {
                for (int i = 1; i < TRAIL_POINTS; i++)
                    trail[i - 1] = trail[i];
                trail_count--;
            }
            trail[trail_count++] = (struct trail_point){ last_x, last_y, now };
        }
    }
    last_x = mouse_x;
    last_y = mouse_y;
}

static void pointer_bounds(int *x0, int *y0, int *x1, int *y1)
{
    *x0 = mouse_x - 2;
    *y0 = mouse_y - 2;
    *x1 = *x0 + cursor_arrow.width;
    *y1 = *y0 + cursor_arrow.height;
    for (int i = trail_count - 1; i >= 0; i--) {
        int gx = trail[i].x - 2;
        int gy = trail[i].y - 2;
        if (abs(gx - (mouse_x - 2)) > TRAIL_LIMIT / 2 || abs(gy - (mouse_y - 2)) > TRAIL_LIMIT / 2)
            break;
        *x0 = gx < *x0 ? gx : *x0;
        *y0 = gy < *y0 ? gy : *y0;
        *x1 = gx + cursor_arrow.width > *x1 ? gx + cursor_arrow.width : *x1;
        *y1 = gy + cursor_arrow.height > *y1 ? gy + cursor_arrow.height : *y1;
    }
    *x0 = *x0 < 0 ? 0 : *x0;
    *y0 = *y0 < 0 ? 0 : *y0;
    *x1 = *x1 > screen.width ? screen.width : *x1;
    *y1 = *y1 > screen.height ? screen.height : *y1;
}

static void restore_under(void)
{
    if (!saved_pixels || saved_w <= 0 || saved_h <= 0)
        return;
    for (int row = 0; row < saved_h; row++)
        memcpy(&screen.pixels[(size_t)(saved_y + row) * screen.width + saved_x], &saved_pixels[(size_t)row * saved_w],
               (size_t)saved_w * 4);
}

static void draw_cursor(void)
{
    if (!saved_pixels)
        saved_pixels = malloc((size_t)(TRAIL_LIMIT + 64) * (TRAIL_LIMIT + 64) * 4);
    record_trail();
    int x0, y0, x1, y1;
    pointer_bounds(&x0, &y0, &x1, &y1);
    saved_x = x0;
    saved_y = y0;
    saved_w = x1 - x0;
    saved_h = y1 - y0;
    if (saved_pixels && saved_w > 0 && saved_h > 0)
        for (int row = 0; row < saved_h; row++)
            memcpy(&saved_pixels[(size_t)row * saved_w], &screen.pixels[(size_t)(y0 + row) * screen.width + x0],
                   (size_t)saved_w * 4);
    uint64_t now = uptime_ms();
    int previous_x = mouse_x;
    int previous_y = mouse_y;
    for (int i = trail_count - 1; i >= 0; i--) {
        int gx = trail[i].x;
        int gy = trail[i].y;
        if (abs(gx - mouse_x) > TRAIL_LIMIT / 2 || abs(gy - mouse_y) > TRAIL_LIMIT / 2)
            break;
        int fade = (int)(TRAIL_MS - (now - trail[i].time)) * 110 / TRAIL_MS;
        int distance = abs(gx - previous_x) + abs(gy - previous_y);
        int steps = distance / 8;
        steps = steps < 2 ? 2 : steps > 12 ? 12 : steps;
        for (int k = 1; k <= steps; k++) {
            int sx = previous_x + (gx - previous_x) * k / steps;
            int sy = previous_y + (gy - previous_y) * k / steps;
            int alpha = fade * (steps + 1 - k) / (steps + 1) / 2 + fade / 4;
            if (alpha > 0)
                ghost(sx - 2, sy - 2, alpha > 255 ? 255 : alpha);
        }
        previous_x = gx;
        previous_y = gy;
    }
    ui_icon(&screen, mouse_x - 2, mouse_y - 2, &cursor_arrow, 0);
}

static bool trail_active(void)
{
    return trail_count > 0;
}

static void move_cursor(void)
{
    int old_x = saved_x, old_y = saved_y, old_w = saved_w, old_h = saved_h;
    restore_under();
    draw_cursor();
    int x0 = old_x < saved_x ? old_x : saved_x;
    int y0 = old_y < saved_y ? old_y : saved_y;
    int x1 = old_x + old_w > saved_x + saved_w ? old_x + old_w : saved_x + saved_w;
    int y1 = old_y + old_h > saved_y + saved_h ? old_y + old_h : saved_y + saved_h;
    if (x1 - x0 > TRAIL_LIMIT + 64 || y1 - y0 > TRAIL_LIMIT + 64) {
        if (old_w > 0 && old_h > 0)
            fb_present(screen.pixels, old_x, old_y, old_w, old_h);
        fb_present(screen.pixels, saved_x, saved_y, saved_w, saved_h);
        return;
    }
    if (x1 > x0 && y1 > y0)
        fb_present(screen.pixels, x0, y0, x1 - x0, y1 - y0);
}

static int development = -1;

bool development_build(void)
{
    if (development < 0) {
        char kind[16] = { 0 };
        int fd = open("system/build.txt", 0);
        if (fd >= 0) {
            read(fd, kind, sizeof(kind) - 1);
            close(fd);
        }
        development = !strncmp(kind, "development", 11);
    }
    return development;
}

#define WATERMARK_W 360
#define WATERMARK_H 48

static void draw_watermark(void)
{
    if (!development_build())
        return;
    static uint32_t *under;
    if (!under)
        under = malloc(WATERMARK_W * WATERMARK_H * 4);
    if (!under)
        return;
    const char *title = "Development Build";
    const char *note = "Do not share this build of flint.";
    int text_w = ui_text_width(&face_ui_bold, title);
    int note_w = ui_text_width(&face_small, note);
    text_w = note_w > text_w ? note_w : text_w;
    int w = text_w + vinbid_small.width + 10;
    w = w > WATERMARK_W ? WATERMARK_W : w;
    int x = screen.width - w - 28;
    int y = screen.height - 112;
    if (x < 0 || y < 0)
        return;
    for (int row = 0; row < WATERMARK_H; row++)
        memcpy(&under[row * WATERMARK_W], &screen.pixels[(size_t)(y + row) * screen.width + x], (size_t)w * 4);
    ui_icon(&screen, x, y + 6, &vinbid_small, 0);
    int tx = x + vinbid_small.width + 10;
    ui_text(&screen, tx, y, title, &face_ui_bold, 0xffffff);
    ui_text(&screen, tx, y + 22, note, &face_small, 0xffffff);
    for (int row = 0; row < WATERMARK_H; row++)
        for (int column = 0; column < w; column++) {
            uint32_t *pixel = &screen.pixels[(size_t)(y + row) * screen.width + x + column];
            uint32_t below = under[row * WATERMARK_W + column];
            if (*pixel == below)
                continue;
            uint32_t c = *pixel;
            uint32_t level = ((c >> 16 & 0xff) * 77 + (c >> 8 & 0xff) * 150 + (c & 0xff) * 29) >> 8;
            level = 128 + level / 2;
            *pixel = ui_mix(below, level << 16 | level << 8 | level, 120);
        }
}

static void render(void)
{
    if (!session_active()) {
        session_draw();
        draw_watermark();
        draw_cursor();
        fb_present(screen.pixels, 0, 0, screen.width, screen.height);
        return;
    }
    wallpaper_draw(&screen);
    struct window *focused = top_window();
    for (int i = 0; i < z_count; i++) {
        struct window *window = &windows[z_order[i]];
        if (window->visible)
            draw_window(window, window == focused);
    }
    draw_taskbar();
    if (menu_open)
        draw_menu();
    if (file_dragging)
        draw_file_drag();
    draw_watermark();
    draw_cursor();
    fb_present(screen.pixels, 0, 0, screen.width, screen.height);
}

void desktop_present_now(void)
{
    render();
}

static bool inside(int x, int y, int w, int h)
{
    return mouse_x >= x && mouse_x < x + w && mouse_y >= y && mouse_y < y + h;
}

static void toggle_builtin(int slot)
{
    struct window *window = &windows[slot];
    if (window->visible && top_window() == window) {
        window->visible = false;
        return;
    }
    if (slot == WINDOW_SETTINGS && !window->visible)
        settings_open();
    raise_window(window);
}

void desktop_close_apps(void)
{
    for (int i = BUILTIN_COUNT; i < MAX_WINDOWS; i++)
        if (windows[i].used)
            win_send(windows[i].app_id, &(struct flint_event){ .type = EVENT_CLOSE });
    for (int i = 0; i < BUILTIN_COUNT; i++)
        windows[i].visible = false;
}

void desktop_after_login(void)
{
    dirty = true;
}

void desktop_redraw(void)
{
    dirty = true;
}

static void choose_menu(int item)
{
    menu_open = false;
    if (item == MENU_SETTINGS) {
        toggle_builtin(WINDOW_SETTINGS);
    } else if (item == MENU_LOCK) {
        session_lock();
    } else if (item == MENU_LOG_OUT) {
        desktop_close_apps();
        session_lock();
    } else if (item == MENU_SLEEP) {
        go_to_sleep();
    } else if (item == MENU_RESTART) {
        power(POWER_REBOOT);
    } else if (item == MENU_SHUT_DOWN) {
        power(POWER_OFF);
    }
}

static void click_dock(int index);

static bool click_menu(void)
{
    if (!menu_open)
        return false;
    menu_open = false;
    for (int i = 0; i < DOCK_COUNT; i++) {
        int x, y;
        start_cell(i, &x, &y);
        if (inside(x, y, START_CELL_W, START_CELL_H)) {
            click_dock(i);
            return true;
        }
    }
    for (int i = 0; i < 5; i++) {
        int x, y;
        power_button(i, &x, &y);
        if (inside(x, y, POWER_W, 28)) {
            choose_menu(MENU_LOCK + i);
            return true;
        }
    }
    if (inside(start_left(), start_top(), START_W, START_H))
        menu_open = true;
    return true;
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
    bounce_start[index] = uptime_ms();
    if (index == DOCK_NOTES) {
        spawn("bin/edit", "edit");
        return;
    }
    if (index == DOCK_MAKER) {
        spawn("bin/appmaker", "appmaker");
        return;
    }
    if (index == DOCK_FILES)
        toggle_builtin(WINDOW_FILES);
    else if (index == DOCK_TERMINAL)
        toggle_builtin(WINDOW_TERMINAL);
    else if (index == DOCK_ABOUT)
        toggle_builtin(WINDOW_ABOUT);
    else if (index == DOCK_SETTINGS)
        toggle_builtin(WINDOW_SETTINGS);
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
        start_wobble(window);
    } else if (window->app) {
        captured = window;
        send_mouse(window, buttons, 0);
    } else if (window->click) {
        window->click(mouse_x - window->x, mouse_y - window->y - TITLE_HEIGHT);
    }
}

static void click_task(struct task_slot *slot)
{
    if (slot->kind == TASK_START) {
        menu_open = true;
        return;
    }
    if (slot->kind == TASK_PINNED) {
        click_dock(slot->index);
        return;
    }
    struct window *window = slot->window;
    if (window->visible && top_window() == window)
        window->visible = false;
    else
        raise_window(window);
}

static bool mouse_needs_render(bool pressed, bool released, const struct flint_event *event)
{
    struct task_slot slots[1 + DOCK_COUNT + MAX_WINDOWS];
    int left;
    int count = session_active() ? task_slots(slots, &left) : 0;
    int hover = session_active() ? task_hover(count, left) : -1;
    bool hover_changed = hover != last_hover;
    last_hover = hover;
    bool was_near = near_dock;
    near_dock = session_active() && mouse_on_taskbar();
    return pressed || released || event->wheel || dragging || captured || hover_changed || menu_open ||
           near_dock || was_near || (event->buttons & MOUSE_LEFT);
}

static void click_desktop(int buttons)
{
    if (!session_active()) {
        session_click();
        return;
    }
    if (click_menu())
        return;
    if (mouse_on_taskbar()) {
        struct task_slot slots[1 + DOCK_COUNT + MAX_WINDOWS];
        int left;
        int count = task_slots(slots, &left);
        int item = task_hover(count, left);
        if (item >= 0)
            click_task(&slots[item]);
        return;
    }
    click_windows(buttons);
}

static void drop_into_terminal(const char *path)
{
    bool quote = false;
    for (const char *c = path; *c; c++)
        if (*c == ' ' || *c == '\'' || *c == '"')
            quote = true;
    char text[FLINT_NAME_MAX + 4];
    format(text, sizeof(text), quote ? "'%s' " : "%s ", path);
    if (input_length && input[input_length - 1] != ' ' && input_length < INPUT_MAX - 1)
        input[input_length++] = ' ';
    for (const char *c = text; *c && input_length < INPUT_MAX - 1; c++)
        input[input_length++] = *c;
    input[input_length] = 0;
    windows[WINDOW_TERMINAL].visible = true;
    raise_window(&windows[WINDOW_TERMINAL]);
}

static void finish_file_press(void)
{
    if (file_dragging) {
        struct window *target = window_at_cursor();
        if (target == &windows[WINDOW_TERMINAL])
            drop_into_terminal(pressed_file);
    } else if (open_file(pressed_file) < 0) {
        printf("files: cannot open %s\n", pressed_file);
    }
    pressed_file[0] = 0;
    file_dragging = false;
    dirty = true;
}

static void handle_mouse(const struct flint_event *event)
{
    mouse_x += event->dx;
    mouse_y += event->dy;
    mouse_x = mouse_x < 0 ? 0 : mouse_x >= screen.width ? screen.width - 1 : mouse_x;
    mouse_y = mouse_y < 0 ? 0 : mouse_y >= screen.height ? screen.height - 1 : mouse_y;
    bool pressed = (event->buttons & MOUSE_LEFT) && !(mouse_buttons & MOUSE_LEFT);
    bool released = !(event->buttons & MOUSE_LEFT) && (mouse_buttons & MOUSE_LEFT);
    bool right_changed = (event->buttons ^ mouse_buttons) & MOUSE_RIGHT;
    mouse_buttons = event->buttons;
    if (right_changed && session_active()) {
        struct window *window = window_at_cursor();
        if (window && window->app && mouse_y >= window->y + TITLE_HEIGHT)
            send_mouse(window, event->buttons, 0);
    }
    if (mouse_needs_render(pressed, released, event))
        dirty = true;
    else
        cursor_moved = true;
    if (dragging) {
        dragging->x = mouse_x - drag_dx;
        dragging->y = mouse_y - drag_dy < MENU_HEIGHT ? MENU_HEIGHT : mouse_y - drag_dy;
        dragging->zoomed = false;
    }
    if (captured && (released || event->dx || event->dy))
        send_mouse(captured, event->buttons, 0);
    if (pressed_file[0] && (event->buttons & MOUSE_LEFT) && !file_dragging) {
        int dx = mouse_x - press_x;
        int dy = mouse_y - press_y;
        file_dragging = dx * dx + dy * dy > 36;
    }
    if (file_dragging)
        dirty = true;
    if (released && pressed_file[0])
        finish_file_press();
    if (released) {
        dragging = 0;
        captured = 0;
        wobble.grabbed = false;
    }
    if (event->wheel && !session_active()) {
        session_scroll(event->wheel);
        dirty = true;
    }
    if (event->wheel && session_active()) {
        struct window *window = window_at_cursor();
        if (window && window->app)
            send_mouse(window, event->buttons, event->wheel);
        else if (window == &windows[WINDOW_FILES])
            scroll_files(event->wheel, window->h - TITLE_HEIGHT);
        else if (window == &windows[WINDOW_SETTINGS])
            settings_scroll(event->wheel);
        dirty = true;
    }
    if (pressed)
        click_desktop(event->buttons);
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
    dirty = true;
    if (!session_active()) {
        session_key(key);
        return;
    }
    struct window *focused = top_window();
    if (focused && focused->app)
        win_send(focused->app_id, &(struct flint_event){ .type = EVENT_KEY, .key = key });
    else if (focused == &windows[WINDOW_SETTINGS] && settings_key(key))
        return;
    else
        terminal_key(key);
}

static void pump_events(void)
{
    struct flint_event event;
    while (poll_event(&event)) {
        bool idle_report = event.type == EVENT_MOUSE && !event.dx && !event.dy && !event.wheel &&
                           event.buttons == mouse_buttons;
        if (idle_report)
            continue;
        if (sleeping && uptime_ms() - sleep_started < 800)
            continue;
        last_input = uptime_ms();
        if (blank != AWAKE) {
            wake_up();
            blank = AWAKE;
            dirty = true;
            continue;
        }
        if (event.type == EVENT_MOUSE)
            handle_mouse(&event);
        else if (event.type == EVENT_KEY)
            handle_key(event.key);
    }
}

static void pump_console(uint64_t *position)
{
    char buffer[1024];
    size_t count;
    while ((count = console_read(buffer, sizeof(buffer), position)) > 0) {
        terminal_feed(buffer, count);
        if (windows[WINDOW_TERMINAL].visible)
            dirty = true;
    }
}

static void fade_frame(int level)
{
    size_t count = (size_t)screen.width * screen.height;
    uint32_t scale = (uint32_t)level;
    for (size_t i = 0; i < count; i++) {
        uint32_t pixel = screen.pixels[i];
        uint32_t red_blue = ((pixel & 0xff00ff) * scale >> 8) & 0xff00ff;
        uint32_t green = ((pixel & 0x00ff00) * scale >> 8) & 0x00ff00;
        fade_pixels[i] = red_blue | green;
    }
    fb_present(fade_pixels, 0, 0, screen.width, screen.height);
}

static void watch_lid(void)
{
    static uint64_t last_check;
    static bool was_open = true;
    uint64_t now = uptime_ms();
    if (now - last_check < 300)
        return;
    last_check = now;
    struct flint_power_status power_now;
    if (power_status(&power_now) < 0 || !power_now.lid_present)
        return;
    bool open = power_now.lid_open != 0;
    lid_closed = !open;
    if (!open && was_open && fade_pixels) {
        go_to_sleep();
    } else if (open && !was_open) {
        wake_up();
        blank = AWAKE;
        last_input = now;
        dirty = true;
    }
    was_open = open;
}

static bool screen_blanking(void)
{
    watch_lid();
    uint64_t now = uptime_ms();
    if (blank == AWAKE) {
        if (now - last_input < IDLE_MS || !fade_pixels)
            return false;
        if (dirty) {
            render();
            dirty = false;
        }
        blank = FADING;
        fade_start = now;
    }
    if (blank == FADING) {
        uint64_t elapsed = now - fade_start;
        if (elapsed >= FADE_MS) {
            fade_frame(0);
            blank = BLACK;
        } else {
            fade_frame((int)(256 - elapsed * 256 / FADE_MS));
        }
    }
    return true;
}

static void tick(uint64_t *last_blink)
{
    wobble_tick();
    if (dock_bouncing() || session_tick())
        dirty = true;
    if (session_active() && windows[WINDOW_SETTINGS].visible && settings_tick())
        dirty = true;
    uint64_t blink = uptime_ms() / 500;
    int minute = (int)(local_time() / 60 % 1440);
    if (minute != last_minute) {
        last_minute = minute;
        dirty = true;
    }
    if (blink != *last_blink) {
        *last_blink = blink;
        if (session_active() && windows[WINDOW_TERMINAL].visible && top_window() == &windows[WINDOW_TERMINAL])
            dirty = true;
    }
}

int main(void)
{
    struct flint_fb_info info;
    fb_info(&info);
    screen = (struct surface){ 0, (int)info.width, (int)info.height, (int)info.width };
    screen.pixels = malloc((size_t)screen.width * screen.height * 4);
    if (!screen.pixels) {
        puts("desktop: out of memory");
        return 1;
    }
    fallback_install();
    wallpaper_init();
    session_init();
    shell_set_user_names(session_user_name);
    init_windows();
    mouse_x = screen.width / 2;
    mouse_y = screen.height / 2;
    uint64_t console_position = 0;
    printf("welcome to flint %s by vinbid. type help, or try fetch\n", FLINT_VERSION);
    uint64_t last_blink = 0;
    fade_pixels = malloc((size_t)screen.width * screen.height * 4);
    last_input = uptime_ms();
    session_resume();
    for (;;) {
        pump_events();
        pump_console(&console_position);
        if (session_active())
            sync_apps();
        tick(&last_blink);
        if (screen_blanking()) {
            cursor_moved = false;
            sleep_ms(blank == BLACK ? 50 : 8);
            continue;
        }
        if (dirty) {
            render();
            dirty = false;
            cursor_moved = false;
        } else if (cursor_moved || trail_active()) {
            move_cursor();
            cursor_moved = false;
        }
        sleep_ms(8);
    }
}
