#include "network.h"
#include "install.h"
#include "desktop.h"

#define SIDEBAR 170
#define PAD 24
#define PHOTO_SIZE 44
#define PHOTO_CHOICES 8
#define THUMB_WIDTH 176
#define THUMB_HEIGHT 99
#define FIELD_WIDTH 220

enum page { PAGE_GENERAL, PAGE_NETWORK, PAGE_STORE, PAGE_ACCOUNT, PAGE_USERS, PAGE_WALLPAPER, PAGE_INSTALL, PAGE_COUNT };
enum field_id { FIELD_NAME, FIELD_CURRENT, FIELD_NEW, FIELD_ADD_NAME, FIELD_ADD_PASSWORD, FIELD_COUNT };

static const char *const page_names[PAGE_COUNT] = { "General", "Network", "App Store", "Account", "Users", "Wallpaper",
                                                     "Install" };

static enum page page;
static struct ui_field fields[FIELD_COUNT];
static int focus = -1;
static char message[96];
static bool message_good;
static char photo_paths[PHOTO_CHOICES][FLINT_NAME_MAX];
static int photo_count;
static struct wallpaper_choice wallpapers[WALLPAPER_CHOICES];
static uint32_t *thumbnails[WALLPAPER_CHOICES];
static int wallpaper_count;
static char update_status[96] = "Press Check to see the versions on GitHub.";
static bool override_pending;
static char store_status[96];
static uint64_t reset_armed;

static void say(bool good, const char *text)
{
    message_good = good;
    str_copy(message, text, sizeof(message));
}

static void load_photo_choices(void)
{
    photo_count = 1;
    photo_paths[0][0] = 0;
    char name[FLINT_NAME_MAX];
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; photo_count < PHOTO_CHOICES && readdir(i, name, sizeof(name)) >= 0; i++) {
            bool saved = !strncmp(name, "disk/", 5);
            struct flint_stat info;
            uint32_t me = geteuid();
            bool readable = file_stat(name, &info) == 0 &&
                            (me == FLINT_ROOT || (info.owner == me ? (info.mode & FLINT_OWNER_READ)
                                                                   : (info.mode & FLINT_OTHER_READ)));
            if (image_file(name) && readable && saved == (pass == 0))
                str_copy(photo_paths[photo_count++], name, FLINT_NAME_MAX);
        }
    }
}

static void load_wallpapers(void)
{
    for (int i = 0; i < wallpaper_count; i++)
        free(thumbnails[i]);
    wallpaper_count = wallpaper_choices(wallpapers, WALLPAPER_CHOICES);
    for (int i = 0; i < wallpaper_count; i++) {
        thumbnails[i] = malloc(THUMB_WIDTH * THUMB_HEIGHT * 4);
        if (thumbnails[i])
            wallpaper_thumbnail(wallpapers[i].path, thumbnails[i], THUMB_WIDTH, THUMB_HEIGHT);
    }
}

static void show_page(enum page next)
{
    page = next;
    focus = -1;
    message[0] = 0;
    memset(fields, 0, sizeof(fields));
    fields[FIELD_CURRENT].secret = true;
    fields[FIELD_NEW].secret = true;
    fields[FIELD_ADD_PASSWORD].secret = true;
    if (page == PAGE_ACCOUNT) {
        str_copy(fields[FIELD_NAME].text, session_user()->name, UI_FIELD_MAX);
        load_photo_choices();
    } else if (page == PAGE_WALLPAPER) {
        load_wallpapers();
    } else if (page == PAGE_STORE && !store_count()) {
        str_copy(store_status, "Loading the App Store...", sizeof(store_status));
        desktop_present_now();
        store_refresh(store_status, sizeof(store_status));
    }
}

void settings_open(void)
{
    show_page(page);
}

static int content_x(void)
{
    return SIDEBAR + PAD;
}

static void draw_sidebar(int x, int y, int h)
{
    gfx_fill(&screen, x, y, SIDEBAR, h, 0xf2f2f5);
    gfx_fill(&screen, x + SIDEBAR - 1, y, 1, h, 0xdedee3);
    for (int i = 0; i < PAGE_COUNT; i++) {
        int row = y + 16 + i * 34;
        if (i == (int)page)
            ui_round_rect(&screen, x + 10, row, SIDEBAR - 20, 28, 7, 0x2f7cf6);
        ui_text(&screen, x + 22, row + 5, page_names[i], &face_ui, i == (int)page ? 0xffffff : 0x1d1d1f);
    }
}

static void label(int x, int y, const char *text)
{
    ui_text(&screen, x, y, text, &face_ui_bold, 0x1d1d1f);
}

static int photo_x(int index)
{
    return content_x() + index * (PHOTO_SIZE + 12);
}

static void draw_account(int x, int y)
{
    struct account *user = session_user();
    draw_avatar(&screen, x + content_x(), y + PAD, 72, user);
    ui_text(&screen, x + content_x() + 90, y + PAD + 14, user->name, &face_h2, 0x1d1d1f);
    ui_text(&screen, x + content_x() + 90, y + PAD + 44,
            accounts_persistent() ? "Saved on the FLINT disk" : "Kept until shutdown, no FLINT disk", &face_small,
            0x86868b);
    label(x + content_x(), y + 120, "Photo");
    ui_text(&screen, x + content_x() + 56, y + 122,
            "Click one to use it. Save more from the browser.", &face_small, 0x86868b);
    for (int i = 0; i < photo_count; i++) {
        struct account choice = *user;
        str_copy(choice.photo, photo_paths[i], sizeof(choice.photo));
        bool selected = !strcmp(user->photo, photo_paths[i]);
        if (selected)
            ui_circle(&screen, x + photo_x(i) - 3, y + 145, PHOTO_SIZE + 6, 0x2f7cf6);
        draw_avatar(&screen, x + photo_x(i), y + 148, PHOTO_SIZE, &choice);
    }
    label(x + content_x(), y + 210, "Name");
    ui_field_draw(&screen, x + content_x(), y + 234, FIELD_WIDTH, &fields[FIELD_NAME], "Name", focus == FIELD_NAME);
    ui_button(&screen, x + content_x() + FIELD_WIDTH + 12, y + 234, 90, "Rename", false);
    label(x + content_x(), y + 284, "Password");
    ui_field_draw(&screen, x + content_x(), y + 308, FIELD_WIDTH, &fields[FIELD_CURRENT], "Current password",
                  focus == FIELD_CURRENT);
    ui_field_draw(&screen, x + content_x(), y + 348, FIELD_WIDTH, &fields[FIELD_NEW], "New password",
                  focus == FIELD_NEW);
    ui_button(&screen, x + content_x() + FIELD_WIDTH + 12, y + 348, 90, "Change", false);
}

static int user_row(int index)
{
    return 56 + index * 44;
}

static void draw_users(int x, int y, int w)
{
    int count;
    struct account *list = session_accounts(&count);
    label(x + content_x(), y + PAD, "Accounts on this computer");
    for (int i = 0; i < count; i++) {
        int row = y + user_row(i);
        draw_avatar(&screen, x + content_x(), row, 32, &list[i]);
        ui_text(&screen, x + content_x() + 44, row + 7, list[i].name, &face_ui, 0x1d1d1f);
        if (&list[i] == session_user())
            ui_text(&screen, x + w - PAD - 60, row + 7, "You", &face_small, 0x86868b);
        else
            ui_button(&screen, x + w - PAD - 90, row + 1, 90, "Remove", false);
    }
    int add_top = y + user_row(count) + 16;
    label(x + content_x(), add_top, "Add an account");
    ui_field_draw(&screen, x + content_x(), add_top + 24, FIELD_WIDTH, &fields[FIELD_ADD_NAME], "Name",
                  focus == FIELD_ADD_NAME);
    ui_field_draw(&screen, x + content_x(), add_top + 64, FIELD_WIDTH, &fields[FIELD_ADD_PASSWORD], "Password",
                  focus == FIELD_ADD_PASSWORD);
    ui_button(&screen, x + content_x() + FIELD_WIDTH + 12, add_top + 64, 90, "Add", true);
}

static void thumb_position(int index, int *tx, int *ty)
{
    *tx = content_x() + (index % 2) * (THUMB_WIDTH + 20);
    *ty = 56 + (index / 2) * (THUMB_HEIGHT + 40);
}

static void draw_thumbnail(int x, int y, const uint32_t *pixels)
{
    for (int row = 0; row < THUMB_HEIGHT; row++) {
        int py = y + row;
        if (py < 0 || py >= screen.height)
            continue;
        for (int column = 0; column < THUMB_WIDTH; column++) {
            int px = x + column;
            int coverage = px >= 0 && px < screen.width ? ui_coverage(px, py, x, y, THUMB_WIDTH, THUMB_HEIGHT, 8) : 0;
            if (coverage) {
                uint32_t *pixel = screen.pixels + (size_t)py * screen.width + px;
                *pixel = ui_mix(*pixel, pixels[row * THUMB_WIDTH + column], coverage * 16);
            }
        }
    }
}

static void draw_wallpapers(int x, int y)
{
    label(x + content_x(), y + PAD, "Choose a wallpaper");
    for (int i = 0; i < wallpaper_count; i++) {
        int tx, ty;
        thumb_position(i, &tx, &ty);
        if (!strcmp(wallpapers[i].path, wallpaper_current()))
            ui_round_rect(&screen, x + tx - 4, y + ty - 4, THUMB_WIDTH + 8, THUMB_HEIGHT + 8, 11, 0x2f7cf6);
        if (thumbnails[i])
            draw_thumbnail(x + tx, y + ty, thumbnails[i]);
        ui_text_center(&screen, x + tx, y + ty + THUMB_HEIGHT + 8, THUMB_WIDTH, wallpapers[i].name, &face_small,
                       0x3a3a3c);
    }
    ui_text(&screen, x + content_x(), y + 56 + ((wallpaper_count + 1) / 2) * (THUMB_HEIGHT + 40),
            "Pictures (.jpg, .png) in your files show up here too.", &face_small, 0x86868b);
}

static bool hit(int px, int py, int x, int y, int w, int h);

static int general_row(int index)
{
    static const int rows[] = { 64, 178, 338 };
    return rows[index];
}

static void draw_update(int left, int top)
{
    label(left, top, "Software Update");
    ui_text(&screen, left, top + 24, update_status, &face_small, 0x3a3a3c);
    char choice[64];
    update_choice_text(choice, sizeof(choice));
    ui_button(&screen, left, top + 46, 36, "\xe2\x80\xb9", false);
    ui_text(&screen, left + 48, top + 52, choice, &face_ui, 0x1d1d1f);
    ui_button(&screen, left + 250, top + 46, 36, "\xe2\x80\xba", false);
    ui_button(&screen, left + 298, top + 46, 90, "Check", false);
    const char *action = update_ready() ? "Restart Now" : override_pending ? "Install Anyway" : "Install";
    ui_button(&screen, left, top + 90, 140, action, true);
    char installed[32];
    if (update_installed(installed, sizeof(installed)))
        ui_button(&screen, left + 152, top + 90, 236, "Use the Boot Disk Version", false);
}

static void draw_general(int x, int y, int w)
{
    int left = x + content_x();
    ui_text(&screen, left, y + PAD, "flint " FLINT_VERSION, &face_h2, 0x1d1d1f);
    ui_text(&screen, left + ui_text_width(&face_h2, "flint " FLINT_VERSION) + 12, y + PAD + 8, "by vinbid",
            &face_small, 0x86868b);
    int top = y + general_row(0);
    label(left, top, "Time Zone");
    char zone[64];
    timezone_text(zone, sizeof(zone));
    ui_button(&screen, left, top + 24, 36, "\xe2\x80\xb9", false);
    ui_text(&screen, left + 48, top + 30, zone, &face_ui, 0x1d1d1f);
    ui_button(&screen, left + 250, top + 24, 36, "\xe2\x80\xba", false);
    ui_button(&screen, left + 298, top + 24, 90, "Detect", false);
    ui_button(&screen, left, top + 62, 190, clock_24_hour() ? "24-Hour Time: On" : "24-Hour Time: Off", false);
    draw_update(left, y + general_row(1));
    top = y + general_row(2);
    label(left, top, "Factory Reset");
    ui_text(&screen, left, top + 24, "Erases every account, setting and file on the FLINT disk, then restarts.",
            &face_small, 0x3a3a3c);
    bool armed = reset_armed && uptime_ms() - reset_armed < 5000;
    ui_round_rect(&screen, left, top + 46, 190, UI_FIELD_HEIGHT, 8, armed ? 0x991b1b : 0xdc2626);
    ui_text_center(&screen, left, top + 52, 190, armed ? "Click Again to Erase" : "Erase Everything",
                   &face_ui_bold, 0xffffff);
    (void)w;
}

static void install_selected(void)
{
    if (update_ready()) {
        power(POWER_REBOOT);
        return;
    }
    int result = update_install(update_status, sizeof(update_status), override_pending);
    override_pending = result < 0;
}

static void click_update(int x, int y)
{
    int top = general_row(1);
    if (hit(x, y, content_x(), top + 46, 36, UI_FIELD_HEIGHT)) {
        update_step(-1);
        override_pending = false;
    } else if (hit(x, y, content_x() + 250, top + 46, 36, UI_FIELD_HEIGHT)) {
        update_step(1);
        override_pending = false;
    } else if (hit(x, y, content_x() + 298, top + 46, 90, UI_FIELD_HEIGHT)) {
        str_copy(update_status, "Checking GitHub...", sizeof(update_status));
        desktop_present_now();
        update_refresh(update_status, sizeof(update_status));
        override_pending = false;
    } else if (hit(x, y, content_x(), top + 90, 140, UI_FIELD_HEIGHT)) {
        install_selected();
    } else if (hit(x, y, content_x() + 152, top + 90, 236, UI_FIELD_HEIGHT)) {
        char installed[32];
        if (update_installed(installed, sizeof(installed)))
            update_remove(update_status, sizeof(update_status));
    }
}

static void click_general(int x, int y)
{
    int top = general_row(0) + 24;
    if (hit(x, y, content_x(), top, 36, UI_FIELD_HEIGHT))
        timezone_step(-1);
    else if (hit(x, y, content_x() + 250, top, 36, UI_FIELD_HEIGHT))
        timezone_step(1);
    else if (hit(x, y, content_x() + 298, top, 90, UI_FIELD_HEIGHT))
        say(timezone_detect(), "Time zone detected");
    else if (hit(x, y, content_x(), general_row(0) + 62, 190, UI_FIELD_HEIGHT))
        clock_set_24_hour(!clock_24_hour());
    click_update(x, y);
    if (hit(x, y, content_x(), general_row(2) + 46, 190, UI_FIELD_HEIGHT)) {
        if (reset_armed && uptime_ms() - reset_armed < 5000)
            factory_reset();
        else
            reset_armed = uptime_ms();
    }
}

static int store_row(int index)
{
    return 64 + index * 64;
}

static void draw_store(int x, int y, int w)
{
    int left = x + content_x();
    ui_text(&screen, left, y + PAD, "App Store", &face_h2, 0x1d1d1f);
    ui_button(&screen, x + w - PAD - 90, y + PAD - 2, 90, "Refresh", false);
    ui_text(&screen, left, y + PAD + 30, store_status, &face_small, 0x86868b);
    for (int i = 0; i < store_count(); i++) {
        int top = y + store_row(i) + 20;
        ui_round_rect(&screen, left - 8, top - 6, w - content_x() - PAD + 16, 54, 10, 0xf5f5f7);
        ui_text(&screen, left, top, store_title(i), &face_ui_bold, 0x1d1d1f);
        ui_text(&screen, left, top + 22, store_about(i), &face_small, 0x6e6e73);
        if (store_installed(i)) {
            ui_button(&screen, x + w - PAD - 178, top + 6, 84, "Open", true);
            ui_button(&screen, x + w - PAD - 86, top + 6, 86, "Remove", false);
        } else {
            ui_button(&screen, x + w - PAD - 86, top + 6, 86, "Install", true);
        }
    }
}

static void click_store(int x, int y, int w)
{
    if (hit(x, y, w - PAD - 90, PAD - 2, 90, UI_FIELD_HEIGHT)) {
        str_copy(store_status, "Loading the App Store...", sizeof(store_status));
        desktop_present_now();
        store_refresh(store_status, sizeof(store_status));
        return;
    }
    for (int i = 0; i < store_count(); i++) {
        int top = store_row(i) + 20 + 6;
        if (store_installed(i)) {
            if (hit(x, y, w - PAD - 178, top, 84, UI_FIELD_HEIGHT))
                store_open(i);
            else if (hit(x, y, w - PAD - 86, top, 86, UI_FIELD_HEIGHT))
                store_remove(i, store_status, sizeof(store_status));
        } else if (hit(x, y, w - PAD - 86, top, 86, UI_FIELD_HEIGHT)) {
            store_install(i, store_status, sizeof(store_status));
        }
    }
}

void settings_draw(int x, int y, int w, int h)
{
    gfx_fill(&screen, x, y, w, h, 0xffffff);
    draw_sidebar(x, y, h);
    if (!session_user())
        return;
    if (page == PAGE_GENERAL)
        draw_general(x, y, w);
    else if (page == PAGE_NETWORK)
        network_panel_draw(&screen, x + content_x(), y + PAD, w - content_x() - PAD, false);
    else if (page == PAGE_STORE)
        draw_store(x, y, w);
    else if (page == PAGE_ACCOUNT)
        draw_account(x, y);
    else if (page == PAGE_USERS)
        draw_users(x, y, w);
    else if (page == PAGE_INSTALL)
        install_panel_draw(&screen, x + content_x(), y + PAD, w - content_x() - PAD, false);
    else
        draw_wallpapers(x, y);
    if (message[0])
        ui_text(&screen, x + content_x(), y + h - 32, message, &face_ui_bold, message_good ? 0x16a34a : 0xdc2626);
}

static bool hit(int px, int py, int x, int y, int w, int h)
{
    return px >= x && px < x + w && py >= y && py < y + h;
}

static void rename_user(void)
{
    struct account *user = session_user();
    char *name = fields[FIELD_NAME].text;
    int count;
    struct account *list = session_accounts(&count);
    if (!name[0]) {
        say(false, "Type a name");
        return;
    }
    for (int i = 0; i < count; i++) {
        if (&list[i] != user && !strcmp(list[i].name, name)) {
            say(false, "That name is already used");
            return;
        }
    }
    for (char *c = name; *c; c++)
        if (*c == '\t')
            *c = ' ';
    str_copy(user->name, name, sizeof(user->name));
    say(session_save(), "Name saved");
}

static void change_password(void)
{
    struct account *user = session_user();
    if (!account_check(user, fields[FIELD_CURRENT].text)) {
        say(false, "The current password is wrong");
        return;
    }
    if (!fields[FIELD_NEW].text[0]) {
        say(false, "Type a new password");
        return;
    }
    account_set_password(user, fields[FIELD_NEW].text);
    memset(fields[FIELD_CURRENT].text, 0, UI_FIELD_MAX);
    memset(fields[FIELD_NEW].text, 0, UI_FIELD_MAX);
    say(session_save(), "Password changed");
}

static void add_user(void)
{
    char error[96];
    if (session_add(fields[FIELD_ADD_NAME].text, fields[FIELD_ADD_PASSWORD].text, error, sizeof(error)) &&
        !error[0]) {
        memset(fields[FIELD_ADD_NAME].text, 0, UI_FIELD_MAX);
        memset(fields[FIELD_ADD_PASSWORD].text, 0, UI_FIELD_MAX);
        say(true, "Account added");
    } else {
        say(false, error);
    }
}

static void click_account(int x, int y)
{
    for (int i = 0; i < photo_count; i++) {
        if (hit(x, y, photo_x(i), 148, PHOTO_SIZE, PHOTO_SIZE)) {
            str_copy(session_user()->photo, photo_paths[i], FLINT_NAME_MAX);
            say(session_save(), "Photo saved");
        }
    }
    if (hit(x, y, content_x(), 234, FIELD_WIDTH, UI_FIELD_HEIGHT))
        focus = FIELD_NAME;
    else if (hit(x, y, content_x(), 308, FIELD_WIDTH, UI_FIELD_HEIGHT))
        focus = FIELD_CURRENT;
    else if (hit(x, y, content_x(), 348, FIELD_WIDTH, UI_FIELD_HEIGHT))
        focus = FIELD_NEW;
    else if (hit(x, y, content_x() + FIELD_WIDTH + 12, 234, 90, UI_FIELD_HEIGHT))
        rename_user();
    else if (hit(x, y, content_x() + FIELD_WIDTH + 12, 348, 90, UI_FIELD_HEIGHT))
        change_password();
}

static void click_users(int x, int y, int w)
{
    int count;
    struct account *list = session_accounts(&count);
    for (int i = 0; i < count; i++) {
        if (&list[i] != session_user() && hit(x, y, w - PAD - 90, user_row(i) + 1, 90, UI_FIELD_HEIGHT)) {
            session_remove(i);
            say(true, "Account removed");
            return;
        }
    }
    int add_top = user_row(count) + 16;
    if (hit(x, y, content_x(), add_top + 24, FIELD_WIDTH, UI_FIELD_HEIGHT))
        focus = FIELD_ADD_NAME;
    else if (hit(x, y, content_x(), add_top + 64, FIELD_WIDTH, UI_FIELD_HEIGHT))
        focus = FIELD_ADD_PASSWORD;
    else if (hit(x, y, content_x() + FIELD_WIDTH + 12, add_top + 64, 90, UI_FIELD_HEIGHT))
        add_user();
}

static void click_wallpapers(int x, int y)
{
    for (int i = 0; i < wallpaper_count; i++) {
        int tx, ty;
        thumb_position(i, &tx, &ty);
        if (hit(x, y, tx, ty, THUMB_WIDTH, THUMB_HEIGHT)) {
            wallpaper_apply(wallpapers[i].path);
            setting_save("wallpaper", wallpapers[i].path);
            say(true, "Wallpaper changed");
        }
    }
}

void settings_click(int x, int y)
{
    for (int i = 0; i < PAGE_COUNT; i++) {
        if (hit(x, y, 10, 16 + i * 34, SIDEBAR - 20, 28)) {
            show_page((enum page)i);
            return;
        }
    }
    focus = -1;
    if (page == PAGE_GENERAL)
        click_general(x, y);
    else if (page == PAGE_NETWORK)
        network_panel_click(x - content_x(), y - PAD, SETTINGS_WIDTH - content_x() - PAD);
    else if (page == PAGE_STORE)
        click_store(x, y, SETTINGS_WIDTH);
    else if (page == PAGE_ACCOUNT)
        click_account(x, y);
    else if (page == PAGE_USERS)
        click_users(x, y, SETTINGS_WIDTH);
    else if (page == PAGE_INSTALL) {
        if (install_panel_click(x - content_x(), y - PAD, SETTINGS_WIDTH - content_x() - PAD) &&
            install_panel_pending()) {
            desktop_present_now();
            install_panel_run();
        }
    } else
        click_wallpapers(x, y);
}

bool settings_key(int key)
{
    if (page == PAGE_NETWORK)
        return network_panel_key(key);
    if (page == PAGE_INSTALL) {
        bool used = install_panel_key(key);
        if (install_panel_pending()) {
            desktop_present_now();
            install_panel_run();
        }
        return used;
    }
    if (focus < 0)
        return false;
    if (key == '\n') {
        if (focus == FIELD_NAME)
            rename_user();
        else if (focus == FIELD_CURRENT)
            focus = FIELD_NEW;
        else if (focus == FIELD_NEW)
            change_password();
        else if (focus == FIELD_ADD_NAME)
            focus = FIELD_ADD_PASSWORD;
        else
            add_user();
    } else if (key == '\t') {
        int first = page == PAGE_ACCOUNT ? FIELD_NAME : FIELD_ADD_NAME;
        int last = page == PAGE_ACCOUNT ? FIELD_NEW : FIELD_ADD_PASSWORD;
        focus = focus >= last ? first : focus + 1;
    } else if (key == 27) {
        focus = -1;
    } else {
        ui_field_key(&fields[focus], key);
    }
    return true;
}
