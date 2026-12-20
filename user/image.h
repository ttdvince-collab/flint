#pragma once

#include "flint.h"

struct picture {
    uint32_t *pixels;
    int width;
    int height;
    int natural_width;
    int natural_height;
};

bool picture_decode(struct picture *picture, const char *data, size_t length, int max_width);
void picture_draw(struct surface *s, int x, int y, int width, int height, const struct picture *picture, int clip_top,
                  bool multiply);
bool picture_load(const char *path, struct picture *picture, int max_width);
