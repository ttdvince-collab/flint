#include "flint.h"
#include "ui.h"

extern const uint32_t unifont_count;
extern const uint16_t unifont_codes[];
extern const uint8_t unifont_wide[];
extern const uint8_t unifont_bits[];

#define CACHE_SLOTS 4096
#define POOL_BYTES (2u << 20)

struct cached {
    const struct typeface *face;
    struct glyph glyph;
};

static struct cached cache[CACHE_SLOTS];
static unsigned char *pool;
static size_t pool_used;

static int find_code(uint32_t code)
{
    int low = 0;
    int high = (int)unifont_count - 1;
    while (low <= high) {
        int middle = (low + high) / 2;
        uint32_t found = unifont_codes[middle];
        if (found == code)
            return middle;
        if (found < code)
            low = middle + 1;
        else
            high = middle - 1;
    }
    return -1;
}

static bool source_bit(int index, int x, int y)
{
    const uint8_t *rows = unifont_bits + (size_t)index * 32;
    uint32_t row = (uint32_t)rows[y * 2] << 8 | rows[y * 2 + 1];
    return (row >> (15 - x)) & 1;
}

static const struct glyph *fallback(const struct typeface *face, uint32_t code)
{
    if (code > 0xffff || !pool)
        return 0;
    unsigned slot = (code * 2654435761u ^ (unsigned)(uintptr_t)face) % CACHE_SLOTS;
    struct cached *entry = &cache[slot];
    if (entry->face == face && entry->glyph.code == code)
        return &entry->glyph;
    int index = find_code(code);
    if (index < 0)
        return 0;
    int source_width = (unifont_wide[index / 8] >> (index % 8)) & 1 ? 16 : 8;
    int cell = face->size + face->size / 8;
    if (cell < 8)
        cell = 8;
    int width = cell * source_width / 16;
    if (width < 1)
        width = 1;
    size_t bytes = (size_t)width * cell;
    if (pool_used + bytes > POOL_BYTES) {
        pool_used = 0;
        memset(cache, 0, sizeof(cache));
    }
    unsigned char *out = pool + pool_used;
    for (int y = 0; y < cell; y++) {
        int y0 = y * 16 / cell;
        int y1 = (y + 1) * 16 / cell;
        if (y1 <= y0)
            y1 = y0 + 1;
        for (int x = 0; x < width; x++) {
            int x0 = x * source_width / width;
            int x1 = (x + 1) * source_width / width;
            if (x1 <= x0)
                x1 = x0 + 1;
            int on = 0, total = 0;
            for (int sy = y0; sy < y1 && sy < 16; sy++)
                for (int sx = x0; sx < x1 && sx < source_width; sx++) {
                    on += source_bit(index, sx, sy);
                    total++;
                }
            out[y * width + x] = (unsigned char)(total ? on * 255 / total : 0);
        }
    }
    entry->face = face;
    entry->glyph = (struct glyph){ code, 0, (int16_t)-(cell * 14 / 16), (uint16_t)width, (uint16_t)cell,
                                   (uint16_t)(width << 6), (uint32_t)(0x80000000u | pool_used) };
    pool_used += bytes;
    return &entry->glyph;
}

void fallback_install(void)
{
    if (pool)
        return;
    pool = malloc(POOL_BYTES);
    if (!pool)
        return;
    ui_fallback = fallback;
    ui_fallback_alpha = pool;
}
