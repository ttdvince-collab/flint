#pragma once

#include "accounts.h"
#include "image.h"
#include "ui.h"

#define WALLPAPER_CHOICES 64
#define PICTURE_LIST_MAX 1024
#define DEFAULT_WALLPAPER "wallpapers/dunes.jpg"
#define STARS_WALLPAPER "wallpapers/stars.jpg"
#define SETTINGS_WIDTH 640
#define SETTINGS_HEIGHT 520

struct wallpaper_choice {
    char name[40];
    char path[FLINT_NAME_MAX];
};

extern struct surface screen;
extern int mouse_x;
extern int mouse_y;

void desktop_redraw(void);
void desktop_present_now(void);
void desktop_after_login(void);
void desktop_close_apps(void);


void wallpaper_init(void);
void wallpaper_apply(const char *path);
const char *wallpaper_current(void);
void wallpaper_draw(struct surface *target);
int wallpaper_choices(struct wallpaper_choice *out, int max);
bool picture_list_get(const char *list, int index, char *out, size_t size);
void picture_list_add(const char *key, const char *path);
bool wallpaper_thumbnail(const char *path, uint32_t *out, int width, int height);

void session_init(void);
void session_resume(void);
bool session_active(void);
void session_draw(void);
enum vinbid_result { VINBID_OK, VINBID_NEED_CODE, VINBID_FAILED };
enum vinbid_result vinbid_sign_in(const char *email, const char *password, const char *code, char *name,
                                  size_t name_size, char *error, size_t error_size);
bool session_tick(void);
void session_key(int key);
void session_click(void);
void session_scroll(int wheel);
void session_lock(void);
const char *session_user_name(uint32_t uid);
struct account *session_user(void);
struct account *session_accounts(int *count);
bool session_save(void);
bool session_add(const char *name, const char *password, char *message, size_t size);
void session_remove(int index);
void draw_avatar(struct surface *s, int x, int y, int size, const struct account *account);

uint64_t local_time(void);
bool clock_24_hour(void);
void clock_set_24_hour(bool on);
void format_time_of_day(char *out, size_t size, int seconds);
void timezone_text(char *out, size_t size);
void timezone_step(int direction);
void timezone_set(int minutes, const char *name);
void timezone_reload(void);
bool timezone_detect(void);

int update_refresh(char *status, size_t size);
void update_step(int direction);
void update_choice_text(char *out, size_t size);
int update_install(char *status, size_t size, bool force);
bool update_ready(void);
bool update_installed(char *version, size_t size);
void update_remove(char *status, size_t size);
void factory_reset(void);
int update_downgrade(char *status, size_t size);
bool development_build(void);
int store_refresh(char *status, size_t size);
int store_count(void);
const char *store_title(int index);
const char *store_about(int index);
bool store_installed(int index);
bool store_install(int index, char *status, size_t size);
void store_open(int index);
void store_remove(int index, char *status, size_t size);

void settings_open(void);
void settings_draw(int x, int y, int w, int h);
void settings_click(int x, int y);
bool settings_key(int key);
void settings_scroll(int wheel);
bool settings_tick(void);
const char *logo_current(void);
void logo_set(const char *choice);
void draw_logo(struct surface *s, int x, int y, int size, const char *choice);
bool effects_enabled(void);
void effects_set(bool on);
