#include "kernel.h"

#define COM1 0x3f8
#define RING_SIZE 16384
#define TEXT_COLOR 0x5a5f6e
#define BACKGROUND 0xffffff

static struct surface screen;
static int text_top;
static int cursor_x;
static int cursor_y;
static bool attached;
static char ring[RING_SIZE];
static uint64_t ring_written;

void serial_init(void)
{
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x01);
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);
    outb(COM1 + 2, 0xc7);
    outb(COM1 + 4, 0x0b);
}

void serial_write(const char *text, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        if (text[i] == '\n') {
            while (!(inb(COM1 + 5) & 0x20))
                ;
            outb(COM1, '\r');
        }
        while (!(inb(COM1 + 5) & 0x20))
            ;
        outb(COM1, (uint8_t)text[i]);
    }
}

void fb_init(void *address, uint64_t width, uint64_t height, uint64_t pitch)
{
    screen.pixels = address;
    screen.width = (int)width;
    screen.height = (int)height;
    screen.pitch = (int)(pitch / 4);
}

struct surface *fb_surface(void)
{
    return &screen;
}

void fb_blit_user(const uint32_t *pixels, int x, int y, int w, int h)
{
    for (int row = y; row < y + h; row++)
        memcpy(screen.pixels + row * screen.pitch + x, pixels + row * screen.width + x, (size_t)w * 4);
}

void console_init(int top)
{
    text_top = top;
    cursor_x = 0;
    cursor_y = top;
    attached = screen.pixels != 0;
}

void console_detach(void)
{
    attached = false;
}

static void console_newline(void)
{
    cursor_x = 0;
    cursor_y += FONT_HEIGHT;
    if (cursor_y + FONT_HEIGHT > screen.height) {
        cursor_y = text_top;
        gfx_fill(&screen, 0, text_top, screen.width, screen.height - text_top, BACKGROUND);
    }
}

static void console_draw(char c)
{
    int margin = screen.width / 2 - 40 * FONT_WIDTH;
    if (c == '\n') {
        console_newline();
        return;
    }
    if (margin + cursor_x + FONT_WIDTH > screen.width)
        console_newline();
    gfx_char(&screen, margin + cursor_x, cursor_y, c, TEXT_COLOR, 1);
    cursor_x += FONT_WIDTH;
}

void console_write(const char *text, size_t length)
{
    serial_write(text, length);
    for (size_t i = 0; i < length; i++) {
        ring[ring_written % RING_SIZE] = text[i];
        ring_written++;
        if (attached)
            console_draw(text[i]);
    }
}

size_t console_read(char *buffer, size_t length, uint64_t *position)
{
    if (*position + RING_SIZE < ring_written)
        *position = ring_written - RING_SIZE;
    size_t count = 0;
    while (count < length && *position < ring_written) {
        buffer[count++] = ring[*position % RING_SIZE];
        (*position)++;
    }
    return count;
}

void kprintf(const char *fmt, ...)
{
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    int length = vformat(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    console_write(buffer, length < (int)sizeof(buffer) ? (size_t)length : sizeof(buffer) - 1);
}

void panic(const char *fmt, ...)
{
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    vformat(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    __asm__ volatile("cli");
    serial_write("\npanic: ", 8);
    serial_write(buffer, strlen(buffer));
    serial_write("\n", 1);
    if (screen.pixels) {
        gfx_fill(&screen, 0, 0, screen.width, 48, 0xb00020);
        gfx_text(&screen, 16, 16, "flint panic:", 0xffffff, 1);
        gfx_text(&screen, 16 + 13 * FONT_WIDTH, 16, buffer, 0xffffff, 1);
    }
    for (;;)
        __asm__ volatile("hlt");
}
