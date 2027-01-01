#include "network.h"
#include "install.h"
#include "desktop.h"

#define FIELD_WIDTH 260
#define SWITCH_SIZE 52
#define POWER_WIDTH 96
#define ZONE_ARROW 36
#define CARD_W 560
#define CARD_H 480
#define NETWORK_CARD_H 620
#define PANEL_TOP 130
#define CARD_PAD 60
#define STEP_BUTTON 140
#define GREETING_MS 2200
#define REMEMBER_KEY "signed_in"

enum session_state { SESSION_SETUP, SESSION_LOGIN, SESSION_ACTIVE };
enum setup_field { SETUP_NAME, SETUP_PASSWORD, SETUP_CONFIRM, SETUP_FIELDS };
enum setup_step { STEP_HELLO, STEP_NETWORK, STEP_INSTALL, STEP_ZONE, STEP_ACCOUNT, STEP_COUNT };

struct photo_cache {
    char path[FLINT_NAME_MAX];
    struct picture picture;
    bool failed;
};

static enum session_state state;
static struct account accounts[ACCOUNTS_MAX];
static int account_count;
static int current;
static struct ui_field fields[SETUP_FIELDS];
static int focus;
static char message[96];
static struct photo_cache photos[ACCOUNTS_MAX + 8];
static int photo_count;
static bool zone_detected;
static int detect_tries;
static enum setup_step step;
static uint64_t detect_next;
static bool use_vinbid;
static bool need_code;
static bool adding;
static bool locked_out;
static char downgrade_status[96];

static const uint32_t avatar_colors[] = { 0x3b82f6, 0x8b5cf6, 0xec4899, 0xf97316, 0x10b981, 0x06b6d4, 0xef4444 };

static void reset_fields(void)
{
    memset(fields, 0, sizeof(fields));
    need_code = false;
    fields[SETUP_PASSWORD].secret = true;
    fields[SETUP_CONFIRM].secret = state == SESSION_SETUP && !use_vinbid;
    focus = state == SESSION_SETUP ? SETUP_NAME : SETUP_PASSWORD;
}

void session_init(void)
{
    account_count = accounts_load(accounts, ACCOUNTS_MAX);
    state = account_count ? SESSION_LOGIN : SESSION_SETUP;
    current = 0;
    step = STEP_HELLO;
    use_vinbid = development_build();
    message[0] = 0;
    reset_fields();
}

/* The vinbid account to open at the next start. Locking and logging out forget it, so restarting a
   locked computer still asks for the password. */
static void remember(const char *email)
{
    char saved[ACCOUNT_EMAIL_MAX];
    setting_load(REMEMBER_KEY, saved, sizeof(saved));
    if (strcmp(saved, email))
        setting_save(REMEMBER_KEY, email);
}

bool session_active(void)
{
    return state == SESSION_ACTIVE;
}

struct account *session_user(void)
{
    return state == SESSION_ACTIVE ? &accounts[current] : 0;
}

struct account *session_accounts(int *count)
{
    *count = account_count;
    return accounts;
}

bool session_save(void)
{
    return accounts_save(accounts, account_count);
}

const char *session_user_name(uint32_t uid)
{
    if (uid == FLINT_ROOT)
        return "system";
    for (int i = 0; i < account_count; i++)
        if (accounts[i].uid == uid)
            return accounts[i].name;
    return "unknown";
}

void session_lock(void)
{
    seteuid(FLINT_ROOT);
    remember("");
    state = SESSION_LOGIN;
    message[0] = 0;
    reset_fields();
}

static bool valid_name(const char *name, char *error, size_t size)
{
    if (!name[0]) {
        str_copy(error, "Type a name", size);
        return false;
    }
    for (const char *c = name; *c; c++) {
        if (*c == '\t') {
            str_copy(error, "Names cannot contain tabs", size);
            return false;
        }
    }
    for (int i = 0; i < account_count; i++) {
        if (!strcmp(accounts[i].name, name)) {
            str_copy(error, "That name is already used", size);
            return false;
        }
    }
    return true;
}

bool session_add(const char *name, const char *password, char *error, size_t size)
{
    if (account_count == ACCOUNTS_MAX) {
        str_copy(error, "No room for more accounts", size);
        return false;
    }
    if (!valid_name(name, error, size))
        return false;
    if (!password[0]) {
        str_copy(error, "Type a password", size);
        return false;
    }
    struct account *account = &accounts[account_count++];
    memset(account, 0, sizeof(*account));
    str_copy(account->name, name, sizeof(account->name));
    account->uid = 1000;
    for (int i = 0; i < account_count - 1; i++)
        if (accounts[i].uid >= account->uid)
            account->uid = accounts[i].uid + 1;
    account_set_password(account, password);
    if (!session_save()) {
        str_copy(error, "Could not save the account", size);
        return true;
    }
    error[0] = 0;
    return true;
}

void session_remove(int index)
{
    if (index < 0 || index >= account_count || index == current)
        return;
    memmove(&accounts[index], &accounts[index + 1], sizeof(accounts[0]) * (size_t)(account_count - index - 1));
    account_count--;
    if (current > index)
        current--;
    session_save();
}

static const struct picture *photo_for(const char *path)
{
    for (int i = 0; i < photo_count; i++)
        if (!strcmp(photos[i].path, path))
            return photos[i].failed ? 0 : &photos[i].picture;
    if (photo_count == (int)(sizeof(photos) / sizeof(photos[0]))) {
        free(photos[0].picture.pixels);
        memmove(&photos[0], &photos[1], sizeof(photos[0]) * (size_t)(photo_count - 1));
        photo_count--;
    }
    struct photo_cache *entry = &photos[photo_count++];
    memset(entry, 0, sizeof(*entry));
    str_copy(entry->path, path, sizeof(entry->path));
    entry->failed = !picture_load(path, &entry->picture, 256);
    return entry->failed ? 0 : &entry->picture;
}

static void draw_photo(struct surface *s, int x, int y, int size, const struct picture *picture)
{
    int side = picture->width < picture->height ? picture->width : picture->height;
    int offset_x = (picture->width - side) / 2;
    int offset_y = (picture->height - side) / 2;
    for (int row = 0; row < size; row++) {
        int py = y + row;
        if (py < 0 || py >= s->height)
            continue;
        const uint32_t *source = picture->pixels + (size_t)(offset_y + row * side / size) * picture->width;
        for (int column = 0; column < size; column++) {
            int px = x + column;
            int coverage = px >= 0 && px < s->width ? ui_coverage(px, py, x, y, size, size, size / 2) : 0;
            if (!coverage)
                continue;
            uint32_t *pixel = s->pixels + (size_t)py * s->pitch + px;
            *pixel = ui_mix(*pixel, source[offset_x + column * side / size], coverage * 16);
        }
    }
}

void draw_avatar(struct surface *s, int x, int y, int size, const struct account *account)
{
    const struct picture *picture = account->photo[0] ? photo_for(account->photo) : 0;
    if (picture) {
        draw_photo(s, x, y, size, picture);
        return;
    }
    uint32_t hash = 0;
    for (const char *c = account->name; *c; c++)
        hash = hash * 31 + (unsigned char)*c;
    ui_circle(s, x, y, size, avatar_colors[hash % (sizeof(avatar_colors) / sizeof(avatar_colors[0]))]);
    char initial[5] = { 0 };
    const char *cursor = account->name;
    uint32_t code = *cursor ? ui_decode(&cursor) : '?';
    code = code >= 'a' && code <= 'z' ? code - 32 : code;
    ui_encode(code, initial);
    const struct typeface *face = size >= 80 ? &face_h1 : size >= 44 ? &face_h2 : size >= 28 ? &face_ui_bold : &face_small;
    int top = y + (size - face->ascent - face->descent) / 2;
    ui_text_center(s, x, top, size, initial, face, 0xffffff);
}

static int center_x(int width)
{
    return (screen.width - width) / 2;
}

static int avatar_top(void)
{
    return screen.height / 2 - 150;
}

static int card_x(void)
{
    return center_x(CARD_W);
}

/* The network step gets a taller card so more Wi-Fi networks fit, as long as the footer stays clear. */
static int card_h(void)
{
    int room = screen.height - 180;
    if (state != SESSION_SETUP || step != STEP_NETWORK || locked_out || room < CARD_H)
        return CARD_H;
    return room < NETWORK_CARD_H ? room : NETWORK_CARD_H;
}

static int card_y(void)
{
    return (screen.height - card_h()) / 2 - 20;
}

static int field_top(int index)
{
    int base = state == SESSION_SETUP ? card_y() + 140 : avatar_top() + 160;
    return base + index * (UI_FIELD_HEIGHT + 14);
}

static int switcher_top(void)
{
    return field_top(SETUP_PASSWORD) + 90;
}

static int switcher_x(int index)
{
    int width = account_count * (SWITCH_SIZE + 28) - 28;
    return center_x(width) + index * (SWITCH_SIZE + 28);
}

static int power_x(int index)
{
    return screen.width - (2 - index) * (POWER_WIDTH + 12) - 12;
}

static int power_top(void)
{
    return screen.height - UI_FIELD_HEIGHT - 20;
}

static void draw_clock(void)
{
    uint64_t now = local_time();
    int seconds = (int)(now % 86400);
    char time[16];
    format_time_of_day(time, sizeof(time), seconds);
    ui_text_center(&screen, 0, 60, screen.width, time, &face_h1, 0xffffff);
}

static void draw_footer(void)
{
    const char *label = "flint by vinbid";
    int width = vinbid_small.width + 8 + ui_text_width(&face_small, label);
    int x = center_x(width);
    int y = screen.height - 40;
    ui_icon(&screen, x, y, &vinbid_small, 0);
    ui_text(&screen, x + vinbid_small.width + 8, y + 4, label, &face_small, 0xd8dbe2);
    ui_button(&screen, power_x(-1), power_top(), POWER_WIDTH, "Safe Mode", false);
    ui_button(&screen, power_x(0), power_top(), POWER_WIDTH, "Restart", false);
    ui_button(&screen, power_x(1), power_top(), POWER_WIDTH, "Shut Down", false);
}

static void draw_message(int y)
{
    if (message[0])
        ui_text_center(&screen, 0, y, screen.width, message, &face_ui_bold, 0xfca5a5);
}

static void try_detect_zone(void)
{
    if (zone_detected || detect_tries >= 3 || uptime_ms() < detect_next)
        return;
    struct flint_net_info info;
    net_info(&info);
    if (!info.configured)
        return;
    detect_tries++;
    detect_next = uptime_ms() + 5000;
    zone_detected = timezone_detect();
}

static void draw_zone_picker(int top)
{
    int x = center_x(FIELD_WIDTH);
    ui_button(&screen, x, top, ZONE_ARROW, "\xe2\x80\xb9", false);
    ui_button(&screen, x + FIELD_WIDTH - ZONE_ARROW, top, ZONE_ARROW, "\xe2\x80\xba", false);
    char text[64];
    timezone_text(text, sizeof(text));
    ui_text_center(&screen, x + ZONE_ARROW, top + 6, FIELD_WIDTH - ZONE_ARROW * 2, text, &face_ui, 0x1d1d1f);
    const char *hint = zone_detected ? "Detected from your network" : "Pick your time zone with the arrows";
    ui_text_center(&screen, 0, top + UI_FIELD_HEIGHT + 10, screen.width, hint, &face_small, 0x6e6e73);
}

static const char *const greetings[] = { "hello", "hola", "bonjour", "ciao", "hallo", "ol\xc3\xa1", "hej", "salut" };

static int next_top(void)
{
    return card_y() + card_h() - CARD_PAD - UI_FIELD_HEIGHT + 20;
}

static void draw_hello(void)
{
    int count = (int)(sizeof(greetings) / sizeof(greetings[0]));
    const char *word = greetings[(uptime_ms() / GREETING_MS) % (uint64_t)count];
    int top = screen.height / 2 - 150;
    ui_icon_scaled(&screen, center_x(96), top, 96, &app_about_large);
    ui_text_center(&screen, 0, top + 130, screen.width, word, &face_display, 0xffffff);
    ui_text_center(&screen, 0, top + 210, screen.width, "Welcome to flint", &face_ui, 0xd1d5db);
    ui_button(&screen, center_x(200), top + 260, 200, "Get Started", true);
}

static void draw_steps(void)
{
    int dots = STEP_COUNT - 1;
    int x = center_x(dots * 18 - 10);
    for (int i = 0; i < dots; i++)
        ui_circle(&screen, x + i * 18, card_y() + card_h() + 18, 8, i + 1 == (int)step ? 0xffffff : 0x6b7280);
}

static void draw_card(const char *title, const char *subtitle)
{
    int x = card_x(), y = card_y();
    ui_shadow(&screen, x, y, CARD_W, card_h(), 18, 30, 120, 8);
    ui_round_tint(&screen, x, y, CARD_W, card_h(), 18, 0xffffff, 245);
    ui_text_center(&screen, x, y + 36, CARD_W, title, &face_h2, 0x1d1d1f);
    ui_text_center(&screen, x, y + 82, CARD_W, subtitle, &face_ui, 0x6e6e73);
    ui_button(&screen, x + CARD_PAD, next_top(), STEP_BUTTON, "Back", false);
    const char *next = step != STEP_ACCOUNT ? "Continue" : use_vinbid ? "Sign In" : "Create Account";
    ui_button(&screen, x + CARD_W - CARD_PAD - STEP_BUTTON, next_top(), STEP_BUTTON, next, true);
    draw_steps();
}

static void draw_setup(void)
{
    if (step == STEP_HELLO) {
        draw_hello();
        return;
    }
    int inner_x = card_x() + CARD_PAD;
    int inner_w = CARD_W - CARD_PAD * 2;
    if (step == STEP_NETWORK) {
        draw_card("Connect to the Internet", "Pick a Wi-Fi network, or use a cable.");
        network_panel_draw(&screen, inner_x, card_y() + PANEL_TOP, inner_w, next_top() - 10 - card_y() - PANEL_TOP,
                           false);
    } else if (step == STEP_INSTALL) {
        draw_card("Install flint", "Keep flint on this computer, or keep trying it.");
        install_panel_draw(&screen, inner_x, card_y() + 130, inner_w, false);
    } else if (step == STEP_ZONE) {
        draw_card("Time Zone", "flint uses it for the clock.");
        draw_zone_picker(card_y() + 190);
    } else {
        if (use_vinbid)
            draw_card("Sign In with vinbid", "Use the email and password of your vinbid.store account.");
        else
            draw_card("Create Your Account", "You use it to log in to flint.");
        static const char *const local_names[SETUP_FIELDS] = { "Name", "Password", "Confirm password" };
        static const char *const vinbid_names[SETUP_FIELDS] = { "Email", "Password", "Authenticator code" };
        int shown = use_vinbid && !need_code ? SETUP_CONFIRM : SETUP_FIELDS;
        for (int i = 0; i < shown; i++)
            ui_field_draw(&screen, center_x(FIELD_WIDTH), field_top(i), FIELD_WIDTH, &fields[i],
                          use_vinbid ? vinbid_names[i] : local_names[i], focus == i);
        if (!accounts_persistent())
            ui_text_center(&screen, 0, field_top(SETUP_FIELDS) + 4, screen.width,
                           "No FLINT disk found, so this account lasts until shutdown", &face_small, 0x6e6e73);
        if (development_build())
            ui_text_center(&screen, 0, field_top(SETUP_FIELDS) + 36, screen.width,
                           "This development build needs an @vinbid.store account.", &face_small, 0x6e6e73);
        else
            ui_button(&screen, center_x(FIELD_WIDTH), field_top(SETUP_FIELDS) + 30, FIELD_WIDTH,
                      use_vinbid ? "Make a flint Account Instead" : "Sign In with vinbid", false);
    }
    if (message[0])
        ui_text_center(&screen, 0, next_top() - 34, screen.width, message, &face_ui_bold, 0xdc2626);
}

bool session_tick(void)
{
    static uint64_t last = 0;
    if (state == SESSION_SETUP && step == STEP_NETWORK && !locked_out)
        return network_panel_tick();
    if (state != SESSION_SETUP || step != STEP_HELLO)
        return false;
    uint64_t now = uptime_ms() / GREETING_MS;
    if (now == last)
        return false;
    last = now;
    return true;
}

static void draw_login(void)
{
    const struct account *account = &accounts[current];
    draw_avatar(&screen, center_x(112), avatar_top(), 112, account);
    ui_text_center(&screen, 0, avatar_top() + 122, screen.width, account->name, &face_h2, 0xffffff);
    if (account->email[0])
        ui_text_center(&screen, 0, avatar_top() + 156, screen.width,
                       account_admin(account) ? "vinbid admin" : account->email, &face_small, 0xd1d5db);
    ui_field_draw(&screen, center_x(FIELD_WIDTH), field_top(SETUP_PASSWORD), FIELD_WIDTH,
                  &fields[SETUP_PASSWORD], "Enter password", focus == SETUP_PASSWORD);
    int below = field_top(SETUP_PASSWORD) + 40;
    if (need_code) {
        ui_field_draw(&screen, center_x(FIELD_WIDTH), field_top(SETUP_CONFIRM), FIELD_WIDTH, &fields[SETUP_CONFIRM],
                      "Authenticator code", focus == SETUP_CONFIRM);
        below += UI_FIELD_HEIGHT + 14;
    }
    ui_text_center(&screen, 0, below, screen.width, "Press Enter to log in", &face_small, 0xd1d5db);
    draw_message(below + 22);
    ui_button(&screen, 24, power_top(), 200, "Add a vinbid Account", false);
    if (account_count < 2 || need_code)
        return;
    for (int i = 0; i < account_count; i++) {
        int x = switcher_x(i);
        if (i == current)
            ui_circle(&screen, x - 3, switcher_top() - 3, SWITCH_SIZE + 6, 0xffffff);
        draw_avatar(&screen, x, switcher_top(), SWITCH_SIZE, &accounts[i]);
        char name[ACCOUNT_NAME_MAX];
        str_copy(name, accounts[i].name, sizeof(name));
        name[ui_fit(&face_small, name, SWITCH_SIZE + 24)] = 0;
        ui_text_center(&screen, x - 12, switcher_top() + SWITCH_SIZE + 6, SWITCH_SIZE + 24, name, &face_small,
                       0xffffff);
    }
}

static bool inside(int x, int y, int w, int h);

static int locked_button_top(void)
{
    return card_y() + CARD_H - CARD_PAD - UI_FIELD_HEIGHT;
}

static void draw_locked(void)
{
    int x = card_x(), y = card_y();
    ui_shadow(&screen, x, y, CARD_W, CARD_H, 18, 30, 120, 8);
    ui_round_tint(&screen, x, y, CARD_W, CARD_H, 18, 0xffffff, 245);
    ui_icon_scaled(&screen, center_x(64), y + 40, 64, &vinbid_large);
    ui_text_center(&screen, x, y + 124, CARD_W, "Development Build", &face_h2, 0x1d1d1f);
    ui_text_center(&screen, x, y + 172, CARD_W, "This build of flint is only for vinbid staff.", &face_ui, 0x3a3a3c);
    ui_text_center(&screen, x, y + 198, CARD_W, "Sign in with an @vinbid.store account to use it,", &face_ui,
                   0x6e6e73);
    ui_text_center(&screen, x, y + 222, CARD_W, "or go back to the newest flint release.", &face_ui, 0x6e6e73);
    if (downgrade_status[0])
        ui_text_center(&screen, x, y + 280, CARD_W, downgrade_status, &face_ui_bold, 0x2f7cf6);
    ui_button(&screen, x + CARD_PAD, locked_button_top(), 200, "Use Another Account", false);
    ui_button(&screen, x + CARD_W - CARD_PAD - 200, locked_button_top(), 200, "Downgrade Now", true);
}

static void click_locked(void)
{
    if (inside(card_x() + CARD_PAD, locked_button_top(), 200, UI_FIELD_HEIGHT)) {
        locked_out = false;
        downgrade_status[0] = 0;
        if (state == SESSION_SETUP) {
            step = STEP_ACCOUNT;
            use_vinbid = true;
            reset_fields();
        } else {
            session_lock();
        }
    } else if (inside(card_x() + CARD_W - CARD_PAD - 200, locked_button_top(), 200, UI_FIELD_HEIGHT)) {
        update_downgrade(downgrade_status, sizeof(downgrade_status));
    }
}

void session_draw(void)
{
    wallpaper_draw(&screen);
    ui_tint(&screen, 0, 0, screen.width, screen.height, 0x000000, state == SESSION_SETUP ? 150 : 110);
    if (locked_out) {
        draw_locked();
    } else if (state == SESSION_SETUP) {
        try_detect_zone();
        draw_setup();
    } else {
        draw_clock();
        draw_login();
    }
    draw_footer();
}

static void open_session(void)
{
    seteuid(accounts[current].uid);
    state = SESSION_ACTIVE;
    message[0] = 0;
    reset_fields();
    desktop_after_login();
}

void session_resume(void)
{
    char email[ACCOUNT_EMAIL_MAX];
    setting_load(REMEMBER_KEY, email, sizeof(email));
    if (state != SESSION_LOGIN || !email[0])
        return;
    for (int i = 0; i < account_count; i++) {
        if (strcmp(accounts[i].email, email))
            continue;
        if (development_build() && !account_admin(&accounts[i]))
            return;
        current = i;
        open_session();
        return;
    }
}

static void finish_login(void)
{
    if (development_build() && !account_admin(&accounts[current])) {
        locked_out = true;
        message[0] = 0;
        reset_fields();
        return;
    }
    remember(accounts[current].email);
    open_session();
}

static void create_account(void)
{
    if (!valid_name(fields[SETUP_NAME].text, message, sizeof(message)))
        return;
    if (!fields[SETUP_PASSWORD].text[0]) {
        str_copy(message, "Type a password", sizeof(message));
        return;
    }
    if (strcmp(fields[SETUP_PASSWORD].text, fields[SETUP_CONFIRM].text)) {
        str_copy(message, "The passwords do not match", sizeof(message));
        return;
    }
    if (!session_add(fields[SETUP_NAME].text, fields[SETUP_PASSWORD].text, message, sizeof(message)))
        return;
    current = account_count - 1;
    finish_login();
}

static enum vinbid_result ask_vinbid(const char *email, char *name, size_t size)
{
    str_copy(message, "Checking with vinbid...", sizeof(message));
    desktop_present_now();
    enum vinbid_result result = vinbid_sign_in(email, fields[SETUP_PASSWORD].text, fields[SETUP_CONFIRM].text, name,
                                               size, message, sizeof(message));
    if (result == VINBID_NEED_CODE) {
        need_code = true;
        focus = SETUP_CONFIRM;
    }
    return result;
}

static bool add_vinbid_account(const char *email, const char *display)
{
    char candidates[2][ACCOUNT_NAME_MAX];
    str_copy(candidates[0], display, sizeof(candidates[0]));
    str_copy(candidates[1], email, sizeof(candidates[1]));
    for (char *c = candidates[1]; *c; c++)
        if (*c == '@')
            *c = 0;
    char error[96];
    for (int i = 0; i < 2; i++) {
        if (!candidates[i][0] || !valid_name(candidates[i], error, sizeof(error)))
            continue;
        if (!session_add(candidates[i], fields[SETUP_PASSWORD].text, message, sizeof(message)))
            return false;
        str_copy(accounts[account_count - 1].email, email, ACCOUNT_EMAIL_MAX);
        session_save();
        current = account_count - 1;
        return true;
    }
    str_copy(message, "An account with that name is already on this computer", sizeof(message));
    return false;
}

static void sign_in_vinbid(void)
{
    char email[ACCOUNT_EMAIL_MAX];
    str_copy(email, fields[SETUP_NAME].text, sizeof(email));
    for (char *c = email; *c; c++)
        if (*c >= 'A' && *c <= 'Z')
            *c += 32;
    bool has_at = false;
    for (const char *c = email; *c; c++)
        has_at |= *c == '@';
    if (!has_at || !fields[SETUP_PASSWORD].text[0]) {
        str_copy(message, "Type your vinbid email and password", sizeof(message));
        return;
    }
    char name[ACCOUNT_NAME_MAX];
    if (ask_vinbid(email, name, sizeof(name)) != VINBID_OK)
        return;
    if (development_build() && !vinbid_staff(email)) {
        locked_out = true;
        message[0] = 0;
        reset_fields();
        return;
    }
    for (int i = 0; i < account_count; i++) {
        if (!strcmp(accounts[i].email, email)) {
            account_set_password(&accounts[i], fields[SETUP_PASSWORD].text);
            session_save();
            current = i;
            adding = false;
            finish_login();
            return;
        }
    }
    if (!add_vinbid_account(email, name))
        return;
    adding = false;
    finish_login();
}

static void try_login(void)
{
    struct account *account = &accounts[current];
    if (!need_code && account_check(account, fields[SETUP_PASSWORD].text)) {
        finish_login();
        return;
    }
    if (account->email[0] && fields[SETUP_PASSWORD].text[0]) {
        char name[ACCOUNT_NAME_MAX];
        enum vinbid_result result = ask_vinbid(account->email, name, sizeof(name));
        if (result == VINBID_OK) {
            account_set_password(account, fields[SETUP_PASSWORD].text);
            session_save();
            finish_login();
        }
        if (result != VINBID_FAILED)
            return;
    } else {
        str_copy(message, "Wrong password, try again", sizeof(message));
    }
    memset(fields[SETUP_PASSWORD].text, 0, sizeof(fields[SETUP_PASSWORD].text));
    need_code = false;
    focus = SETUP_PASSWORD;
}

static void step_back(void)
{
    message[0] = 0;
    if (adding) {
        adding = false;
        use_vinbid = development_build();
        session_lock();
        return;
    }
    step--;
}

static void step_forward(void)
{
    message[0] = 0;
    if (step == STEP_ACCOUNT) {
        if (use_vinbid)
            sign_in_vinbid();
        else
            create_account();
        return;
    }
    step++;
    if (step == STEP_ACCOUNT)
        focus = SETUP_NAME;
}

void session_key(int key)
{
    if (locked_out)
        return;
    if (state == SESSION_SETUP && step != STEP_ACCOUNT) {
        if (step == STEP_NETWORK && network_panel_key(key))
            return;
        if (step == STEP_INSTALL && install_panel_key(key)) {
            if (install_panel_pending()) {
                desktop_present_now();
                install_panel_run();
            }
            return;
        }
        if (key == '\n')
            step_forward();
        return;
    }
    int shown = use_vinbid && !need_code ? SETUP_CONFIRM : SETUP_FIELDS;
    if (key == '\t' && state == SESSION_SETUP) {
        focus = (focus + 1) % shown;
    } else if (key == '\n') {
        if (state == SESSION_SETUP && focus < shown - 1)
            focus++;
        else if (state == SESSION_SETUP)
            step_forward();
        else
            try_login();
    } else {
        ui_field_key(&fields[focus], key);
    }
}

static bool inside(int x, int y, int w, int h)
{
    return mouse_x >= x && mouse_x < x + w && mouse_y >= y && mouse_y < y + h;
}

void session_scroll(int wheel)
{
    if (state == SESSION_SETUP && step == STEP_NETWORK && !locked_out)
        network_panel_scroll(wheel > 0 ? 2 : -2);
}

void session_click(void)
{
    if (inside(power_x(-1), power_top(), POWER_WIDTH, UI_FIELD_HEIGHT)) {
        if (!power_safe_mode())
            str_copy(message, "Safe mode needs flint installed or a FLINT disk", sizeof(message));
        return;
    }
    if (inside(power_x(0), power_top(), POWER_WIDTH, UI_FIELD_HEIGHT)) {
        power(POWER_REBOOT);
        return;
    }
    if (inside(power_x(1), power_top(), POWER_WIDTH, UI_FIELD_HEIGHT)) {
        power(POWER_OFF);
        return;
    }
    if (locked_out) {
        click_locked();
        return;
    }
    if (state == SESSION_SETUP) {
        if (step == STEP_HELLO) {
            if (inside(center_x(200), screen.height / 2 + 110, 200, UI_FIELD_HEIGHT))
                step_forward();
            return;
        }
        if (inside(card_x() + CARD_PAD, next_top(), STEP_BUTTON, UI_FIELD_HEIGHT)) {
            step_back();
            return;
        }
        if (inside(card_x() + CARD_W - CARD_PAD - STEP_BUTTON, next_top(), STEP_BUTTON, UI_FIELD_HEIGHT)) {
            step_forward();
            return;
        }
        int inner_x = card_x() + CARD_PAD;
        int inner_w = CARD_W - CARD_PAD * 2;
        if (step == STEP_NETWORK) {
            network_panel_click(mouse_x - inner_x, mouse_y - (card_y() + PANEL_TOP), inner_w);
        } else if (step == STEP_INSTALL) {
            if (install_panel_click(mouse_x - inner_x, mouse_y - (card_y() + 130), inner_w) &&
                install_panel_pending()) {
                desktop_present_now();
                install_panel_run();
            }
        } else if (step == STEP_ZONE) {
            int zone_top = card_y() + 190;
            if (inside(center_x(FIELD_WIDTH), zone_top, ZONE_ARROW, UI_FIELD_HEIGHT))
                timezone_step(-1);
            if (inside(center_x(FIELD_WIDTH) + FIELD_WIDTH - ZONE_ARROW, zone_top, ZONE_ARROW, UI_FIELD_HEIGHT))
                timezone_step(1);
        } else {
            int shown = use_vinbid && !need_code ? SETUP_CONFIRM : SETUP_FIELDS;
            for (int i = 0; i < shown; i++)
                if (inside(center_x(FIELD_WIDTH), field_top(i), FIELD_WIDTH, UI_FIELD_HEIGHT))
                    focus = i;
            if (!development_build() &&
                inside(center_x(FIELD_WIDTH), field_top(SETUP_FIELDS) + 30, FIELD_WIDTH, UI_FIELD_HEIGHT)) {
                use_vinbid = !use_vinbid;
                message[0] = 0;
                reset_fields();
            }
        }
        return;
    }
    if (inside(24, power_top(), 200, UI_FIELD_HEIGHT)) {
        state = SESSION_SETUP;
        step = STEP_ACCOUNT;
        use_vinbid = true;
        adding = true;
        message[0] = 0;
        reset_fields();
        return;
    }
    if (need_code && inside(center_x(FIELD_WIDTH), field_top(SETUP_CONFIRM), FIELD_WIDTH, UI_FIELD_HEIGHT)) {
        focus = SETUP_CONFIRM;
        return;
    }
    if (inside(center_x(FIELD_WIDTH), field_top(SETUP_PASSWORD), FIELD_WIDTH, UI_FIELD_HEIGHT)) {
        focus = SETUP_PASSWORD;
        return;
    }
    for (int i = 0; i < account_count && account_count > 1; i++) {
        if (inside(switcher_x(i), switcher_top(), SWITCH_SIZE, SWITCH_SIZE) && i != current) {
            current = i;
            message[0] = 0;
            reset_fields();
        }
    }
}
