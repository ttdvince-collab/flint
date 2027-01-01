/* Signs in to vinbid, restarts, locks and logs out with the real login code and a fake vinbid. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int fork(void);
int waitpid(int, int *, int);
void _exit(int);

#include "desktop.h"
#include "http.h"
#include "network.h"

static struct { char name[64]; char data[8192]; size_t size; } files[8];
static int opened;
static size_t position;
static uint32_t user;
static bool disk = true, development = true;
static const char *answer = "{\"ok\":true,\"name\":\"vin\"}";
static int asked, failures;
struct surface screen;
int mouse_x, mouse_y;
const struct icon vinbid_small, vinbid_large, app_about_large;

static int find(const char *name)
{
    for (int i = 0; i < 8; i++)
        if (!strcmp(files[i].name, name))
            return i;
    return -1;
}
int flint_open(const char *path, int flags)
{
    int index = find(path);
    if (user != FLINT_ROOT)
        return -1;
    if (index < 0 && flags & FLINT_O_CREATE)
        strcpy(files[index = find("")].name, path);
    if (index < 0)
        return -1;
    if (flags & FLINT_O_CREATE)
        files[index].size = 0;
    opened = index;
    position = 0;
    return 3;
}
long flint_read(int fd, void *out, size_t length)
{
    size_t left = files[opened].size - position;
    length = length < left ? length : left;
    memcpy(out, files[opened].data + position, length);
    position += length;
    return (long)length;
}
long flint_write(int fd, const void *data, size_t length)
{
    memcpy(files[opened].data + files[opened].size, data, length);
    files[opened].size += length;
    return (long)length;
}
int flint_close(int fd) { return 0; }
void str_copy(char *dest, const char *src, size_t size) { snprintf(dest, size, "%s", src); }
uint32_t geteuid(void) { return user; }
int seteuid(uint32_t uid) { user = uid; return 0; }
uint32_t become_system(void) { uint32_t saved = user; user = FLINT_ROOT; return saved; }
void return_from_system(uint32_t saved) { user = saved; }
void sysinfo(struct flint_sysinfo *info) { memset(info, 0, sizeof(*info)); info->disk_mounted = disk; }
void random_bytes(void *out, size_t size) { memset(out, 7, size); }
static uint64_t now = 1000;
uint64_t uptime_ms(void) { return now; }
void net_info(struct flint_net_info *info) { memset(info, 0, sizeof(*info)); }
void power(enum flint_power action) {}
bool power_safe_mode(void) { return true; }
bool development_build(void) { return development; }
int update_downgrade(char *status, size_t size) { return 0; }
void desktop_present_now(void) { session_draw(); }
void desktop_after_login(void) {}
void wallpaper_draw(struct surface *target) {}
bool picture_load(const char *path, struct picture *out, int limit) { return false; }
bool timezone_detect(void) { return false; }
void timezone_step(int direction) {}
void timezone_text(char *out, size_t size) { str_copy(out, "UTC", size); }
uint64_t local_time(void) { return 0; }
void format_time_of_day(char *out, size_t size, int seconds) { str_copy(out, "12:00", size); }
static int wifi_count, wifi_first;
static struct flint_wifi_connect joined;
int wifi_info(struct flint_wifi_info *info)
{
    memset(info, 0, sizeof(*info));
    info->state = wifi_count ? WIFI_READY : WIFI_ABSENT;
    strcpy(info->chip, "Intel AX211");
    snprintf(info->status, sizeof(info->status), "Found %d networks. Pick one and type its password.", wifi_count);
    return 0;
}
int wifi_networks(struct flint_wifi_network *list, int max)
{
    for (int i = 0; i < wifi_count; i++) {
        memset(&list[i], 0, sizeof(list[i]));
        snprintf(list[i].ssid, sizeof(list[i].ssid), "Network %d", (i + wifi_first) % wifi_count + 1);
        list[i].signal = (int8_t)(-40 - i);
        list[i].secure = 1;
    }
    return wifi_count;
}
int wifi_scan(void) { return 0; }
int wifi_start(void) { return 0; }
int wifi_connect(const struct flint_wifi_connect *request) { joined = *request; return 0; }
void format_ip(char *out, size_t size, uint32_t ip) { str_copy(out, "0.0.0.0", size); }
void install_panel_draw(struct surface *s, int x, int y, int width, bool dark) {}
bool install_panel_click(int x, int y, int width) { return false; }
bool install_panel_key(int key) { return false; }
bool install_panel_pending(void) { return false; }
void install_panel_run(void) {}
bool http_post_json(const char *address, const char *json, struct http_result *result)
{
    memset(result, 0, sizeof(*result));
    asked++;
    result->status = 200;
    result->body = strdup(answer);
    return true;
}
void http_result_free(struct http_result *result) { free(result->body); }

#define CHECK(x) do { if (!(x)) { printf("  FAIL line %d: %s\n", __LINE__, #x); failures++; } } while (0)

static void restart(void)
{
    user = FLINT_ROOT;
    session_init();
    session_resume();
    if (!session_active())
        session_draw();
}
static void type(const char *text) { while (*text) session_key(*text++); }
static void set_up(const char *email)
{
    restart();
    for (int i = 0; i < 4; i++)
        session_key('\n');
    type(email);
    session_key('\n');
    type("secret\n");
}
static void log_in(const char *password) { type(password); session_key('\n'); }
static bool signed_in(const char *email)
{
    return session_active() && !strcmp(session_user()->email, email) && user == session_user()->uid;
}
static bool asks(void) { return !session_active() && !session_user() && user == FLINT_ROOT; }

static void stays(void)
{
    set_up("vin@vinbid.store");
    CHECK(signed_in("vin@vinbid.store"));
    int before = asked;
    for (int i = 0; i < 3; i++) {
        restart();
        CHECK(signed_in("vin@vinbid.store"));
    }
    CHECK(asked == before);
    int settings = find("disk/settings.cfg");
    CHECK(settings >= 0 && !memmem(files[settings].data, files[settings].size, "secret", 6));
}
static void locked(void)
{
    set_up("vin@vinbid.store");
    session_lock();
    CHECK(asks());
    restart();
    CHECK(asks());
    restart();
    CHECK(asks());
    answer = "{\"ok\":false,\"error\":\"Wrong password\"}";
    log_in("wrong");
    CHECK(asks());
    restart();
    CHECK(asks());
    log_in("secret");
    CHECK(signed_in("vin@vinbid.store"));
    restart();
    CHECK(signed_in("vin@vinbid.store"));
}
static void local_account(void)
{
    char error[96];
    development = false;
    session_init();
    CHECK(session_add("local", "secret", error, sizeof(error)));
    restart();
    log_in("secret");
    CHECK(session_active() && !session_user()->email[0]);
    restart();
    CHECK(asks());
}
static void two_accounts(void)
{
    char error[96];
    set_up("vin@vinbid.store");
    CHECK(session_add("second", "secret", error, sizeof(error)));
    int count;
    strcpy(session_accounts(&count)[1].email, "two@vinbid.store");
    CHECK(session_save());
    setting_save("signed_in", "two@vinbid.store");
    restart();
    CHECK(signed_in("two@vinbid.store"));
    session_remove(0);
    restart();
    CHECK(signed_in("two@vinbid.store"));
}
static void removed(void)
{
    set_up("vin@vinbid.store");
    setting_save("signed_in", "gone@vinbid.store");
    restart();
    CHECK(asks());
    setting_save("signed_in", "");
    restart();
    CHECK(asks());
}
static void staff_only(void)
{
    development = false;
    set_up("someone@example.com");
    /* setup starts on a local account in a release, so add the vinbid one by hand */
    char error[96];
    session_init();
    CHECK(session_add("someone", "secret", error, sizeof(error)));
    int count;
    struct account *list = session_accounts(&count);
    strcpy(list[count - 1].email, "someone@example.com");
    CHECK(session_save());
    setting_save("signed_in", "someone@example.com");
    restart();
    CHECK(signed_in("someone@example.com"));
    development = true;
    restart();
    CHECK(asks());
}
static void other_settings(void)
{
    setting_save("wallpaper", "wallpapers/dunes.jpg");
    set_up("vin@vinbid.store");
    session_lock();
    char value[64];
    setting_load("wallpaper", value, sizeof(value));
    CHECK(!strcmp(value, "wallpapers/dunes.jpg"));
}

static void network_step(int count)
{
    wifi_count = count;
    now += 1000;
    restart();
    session_key('\n');
    session_draw();
}
static void wifi_wheel(void)
{
    network_step(20);
    for (int i = 0; i < 30; i++)
        session_scroll(1);
    session_draw();
    /* the last row sits just above the password box, which ends above the buttons */
    for (mouse_x = 640, mouse_y = 800; mouse_y > 0 && !network_panel_focused(); mouse_y -= 7)
        if (mouse_y < 500)
            session_click();
    type("pass\n");
    CHECK(!strcmp(joined.ssid, "Network 20") || !strcmp(joined.ssid, "Network 19"));
    CHECK(!strcmp(joined.password, "pass"));
    for (int i = 0; i < 30; i++)
        session_scroll(-1);
    session_draw();
}
static void wifi_keys(void)
{
    for (int count = 1; count <= 32; count++) {
        network_step(count);
        for (int i = 0; i < 40; i++) {
            session_key(KEY_DOWN);
            session_draw();
        }
        memset(&joined, 0, sizeof(joined));
        type("abc\n");
        char last[33];
        snprintf(last, sizeof(last), "Network %d", count);
        CHECK(!strcmp(joined.ssid, last) && !strcmp(joined.password, "abc"));
        for (int i = 0; i < 40; i++)
            session_key(KEY_UP);
        session_key('\n');
        CHECK(!strcmp(joined.ssid, "Network 1") && (count == 1 || !joined.password[0]));
    }
}
static void wifi_reordered(void)
{
    network_step(20);
    for (int i = 0; i < 12; i++)
        session_key(KEY_DOWN);
    wifi_first = 5;
    now += 1000;
    CHECK(session_tick());
    CHECK(!session_tick());
    now += 1000;
    CHECK(!session_tick());
    type("x\n");
    CHECK(!strcmp(joined.ssid, "Network 12"));
    wifi_count = 3;
    wifi_first = 0;
    now += 1000;
    session_draw();
    memset(&joined, 0, sizeof(joined));
    type("x\n");
    CHECK(!joined.ssid[0]);
}
static void wifi_screens(void)
{
    static const int sizes[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 800 } };
    for (int i = 0; i < 4; i++) {
        screen.width = screen.pitch = sizes[i][0];
        screen.height = sizes[i][1];
        network_step(32);
        /* every click anywhere is safe, whatever the size of the screen */
        for (mouse_y = screen.height / 3; mouse_y < screen.height; mouse_y += 9)
            for (mouse_x = 8; mouse_x < screen.width; mouse_x += 40) {
                session_click();
                session_scroll(mouse_x & 8 ? 1 : -1);
                session_draw();
            }
    }
}

static int run(const char *name, void (*test)(void))
{
    fflush(stdout);
    int child = fork();
    if (!child) {
        test();
        fflush(stdout);
        _exit(failures != 0);
    }
    int status;
    waitpid(child, &status, 0);
    printf("%s %s\n", status ? "FAIL" : "ok  ", name);
    return status != 0;
}

int main(void)
{
    static uint32_t pixels[1280 * 800];
    screen = (struct surface){ pixels, 1280, 800, 1280 };
    int bad = run("stays signed in after restarts", stays);
    bad += run("lock and log out ask after a restart", locked);
    bad += run("flint accounts still ask", local_account);
    bad += run("the right account opens", two_accounts);
    bad += run("removed and empty accounts ask", removed);
    bad += run("development builds still need staff", staff_only);
    bad += run("other settings are kept", other_settings);
    bad += run("every wi-fi network can be reached", wifi_keys);
    bad += run("the wi-fi list scrolls with the wheel", wifi_wheel);
    bad += run("the picked network stays picked", wifi_reordered);
    bad += run("wi-fi fits every screen", wifi_screens);
    return bad != 0;
}
