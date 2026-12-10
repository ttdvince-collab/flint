#pragma once

struct flint_image {
    int width;
    int height;
    const unsigned char *pixels;
};

extern const unsigned char flint_font[128][16];
extern const struct flint_image flint_logo_large;
extern const struct flint_image flint_logo_medium;
extern const struct flint_image flint_logo_small;
extern const char *const flint_logo_ascii[];
