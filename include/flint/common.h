#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flint/assets.h>

void *memset(void *dest, int value, size_t count);
void *memcpy(void *dest, const void *src, size_t count);
void *memmove(void *dest, const void *src, size_t count);
int memcmp(const void *a, const void *b, size_t count);
size_t strlen(const char *text);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t count);
void str_copy(char *dest, const char *src, size_t size);

int vformat(char *buffer, size_t size, const char *fmt, va_list args);
int format(char *buffer, size_t size, const char *fmt, ...);

struct surface {
    uint32_t *pixels;
    int width;
    int height;
    int pitch;
};

#define FONT_WIDTH 8
#define FONT_HEIGHT 16

void gfx_fill(struct surface *s, int x, int y, int w, int h, uint32_t color);
void gfx_frame(struct surface *s, int x, int y, int w, int h, uint32_t color);
void gfx_char(struct surface *s, int x, int y, char c, uint32_t color, int scale);
void gfx_text(struct surface *s, int x, int y, const char *text, uint32_t color, int scale);
void gfx_image(struct surface *s, int x, int y, const struct flint_image *image);
void gfx_color_image(struct surface *s, int x, int y, const struct flint_color_image *image);
void gfx_gradient(struct surface *s, int x, int y, int w, int h, uint32_t top, uint32_t bottom);
