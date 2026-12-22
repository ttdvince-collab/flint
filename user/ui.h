#pragma once

#include "flint.h"

struct typeface;
struct glyph {
    uint32_t code;
    int16_t left;
    int16_t top;
    uint16_t width;
    uint16_t height;
    uint16_t advance;
    uint32_t offset;
};

struct typeface {
    int size;
    int ascent;
    int descent;
    int glyph_count;
    const struct glyph *glyphs;
    const unsigned char *alpha;
};

struct icon {
    int width;
    int height;
    int channels;
    const unsigned char *pixels;
};

extern const struct typeface face_ui, face_ui_bold, face_small, face_title, face_h1, face_h2, face_h3, face_large,
    face_text17, face_text21, face_display, face_mono, face_mono_bold;
extern const struct icon icon_back, icon_forward, icon_reload, icon_home, icon_lock, icon_plus, dock_files,
    dock_terminal, dock_browser, dock_settings, dock_notes, dock_about, app_about_large, icon_file,
    icon_image, icon_program, icon_save, icon_menu_logo, icon_start_logo, cursor_arrow, vinbid_small, vinbid_large;

#define UI_FIELD_MAX 64
#define UI_FIELD_HEIGHT 30

struct ui_field {
    char text[UI_FIELD_MAX];
    bool secret;
};

uint32_t ui_decode(const char **cursor);
int ui_encode(uint32_t code, char *out);
const struct glyph *ui_glyph(const struct typeface *face, uint32_t code);
int ui_advance(const struct typeface *face, uint32_t code);
int ui_text_width_n(const struct typeface *face, const char *text, size_t length);
int ui_text_width(const struct typeface *face, const char *text);
int ui_line_height(const struct typeface *face);
int ui_text_n(struct surface *s, int x, int top, const char *text, size_t length, const struct typeface *face,
              uint32_t color);
int ui_text(struct surface *s, int x, int top, const char *text, const struct typeface *face, uint32_t color);
void ui_text_center(struct surface *s, int x, int top, int width, const char *text, const struct typeface *face,
                    uint32_t color);
size_t ui_fit(const struct typeface *face, const char *text, int width);

struct surface ui_clip(const struct surface *s, int x, int y, int w, int h);
uint32_t ui_mix(uint32_t below, uint32_t color, int alpha);
void ui_tint(struct surface *s, int x, int y, int w, int h, uint32_t color, int alpha);
void ui_round_rect(struct surface *s, int x, int y, int w, int h, int radius, uint32_t color);
void ui_round_frame(struct surface *s, int x, int y, int w, int h, int radius, uint32_t color);
void ui_round_tint(struct surface *s, int x, int y, int w, int h, int radius, uint32_t color, int alpha);
void ui_circle(struct surface *s, int x, int y, int diameter, uint32_t color);
void ui_shadow(struct surface *s, int x, int y, int w, int h, int radius, int size, int strength, int offset);
void ui_icon(struct surface *s, int x, int y, const struct icon *icon, uint32_t tint);
void ui_icon_scaled(struct surface *s, int x, int y, int size, const struct icon *icon);
int ui_coverage(int px, int py, int x, int y, int w, int h, int radius);
void ui_field_draw(struct surface *s, int x, int y, int w, const struct ui_field *field, const char *placeholder,
                   bool focused);
bool ui_field_key(struct ui_field *field, int key);
void ui_button(struct surface *s, int x, int y, int w, const char *label, bool primary);

extern const struct glyph *(*ui_fallback)(const struct typeface *face, uint32_t code);
extern const unsigned char *ui_fallback_alpha;
void fallback_install(void);
