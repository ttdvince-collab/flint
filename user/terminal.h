#pragma once

#include "flint.h"

#define TERM_COLS 96

void terminal_clear(void);
void terminal_feed(const char *text, size_t length);
void terminal_draw(struct surface *s, int x, int y, int w, int h, const char *input);
int terminal_cell_width(void);
int terminal_pixel_width(void);
int terminal_pixel_height(int rows);
