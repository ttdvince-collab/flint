#pragma once

#include "accounts.h"
#include "image.h"
#include "ui.h"

#define WALLPAPER_CHOICES 10
#define DEFAULT_WALLPAPER "wallpapers/stars.jpg"
#define AURORA_WALLPAPER "aurora"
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
void desktop_after_login(void);
void desktop_close_apps(void);

bool picture_load(const char *path, struct picture *picture, int max_width);
bool image_file(const char *name);

void wallpaper_init(void);
void wallpaper_apply(const char *path);
const char *wallpaper_current(void);
void wallpaper_draw(struct surface *target);
int wallpaper_choices(struct wallpaper_choice *out, int max);
void wallpaper_thumbnail(const char *path, uint32_t *out, int width, int height);

void session_init(void);
bool session_active(void);
void session_draw(void);
void session_key(int key);
void session_click(void);
void session_lock(void);
struct account *session_user(void);
struct account *session_accounts(int *count);
bool session_save(void);
bool session_add(const char *name, const char *password, char *message, size_t size);
void session_remove(int index);
void draw_avatar(struct surface *s, int x, int y, int size, const struct account *account);

void settings_open(void);
void settings_draw(int x, int y, int w, int h);
void settings_click(int x, int y);
bool settings_key(int key);
