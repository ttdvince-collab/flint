#pragma once

#include "ui.h"

struct editor {
    char *text;
    size_t length;
    size_t capacity;
    size_t caret;
    int top_row;
    int x, y, width, height;
    bool numbers;
    bool indent;
    bool edited;
};

bool editor_set(struct editor *e, const char *text, size_t length);
void editor_key(struct editor *e, int key);
void editor_click(struct editor *e, int x, int y);
void editor_scroll(struct editor *e, int wheel);
void editor_draw(struct editor *e, struct surface *s, bool focused);
