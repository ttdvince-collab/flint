#include "kernel.h"

#define COM1 0x3f8
#define RING_SIZE 65536
#define TEXT_COLOR 0x5a5f6e
#define BACKGROUND 0xffffff

static struct surface screen;
static int text_top;
static int cursor_x;
static int cursor_y;
static bool attached;
struct spinlock fb_lock;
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
    spin_lock(&fb_lock);
    for (size_t i = 0; i < length; i++) {
        ring[ring_written % RING_SIZE] = text[i];
        ring_written++;
        if (attached)
            console_draw(text[i]);
    }
    spin_unlock(&fb_lock);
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

static volatile int panicking;

static const struct {
    const char *prefix;
    const char *meaning;
} panic_meanings[] = {
    { "page fault", "the kernel touched memory that is not there." },
    { "general protection", "the kernel did something the processor does not allow." },
    { "double fault", "something broke while the kernel was already handling another error." },
    { "divide error", "the kernel tried to divide by zero." },
    { "invalid opcode", "the processor hit an instruction it does not understand." },
    { "nmi", "the hardware sent an emergency signal (nmi) that stops everything." },
    { "machine check", "the processor or memory reported a hardware fault." },
    { "stack fault", "the kernel ran out of stack space." },
    { "out of memory", "flint ran out of memory." },
    { "panic command", "someone typed panic in the terminal, so flint stopped on purpose." },
};

static const char *panic_meaning(const char *message)
{
    for (size_t i = 0; i < sizeof(panic_meanings) / sizeof(panic_meanings[0]); i++)
        if (!strncmp(message, panic_meanings[i].prefix, strlen(panic_meanings[i].prefix)))
            return panic_meanings[i].meaning;
    return "the kernel found a problem it could not recover from.";
}

static void panic_wrapped(const char *text, int x, int y, int scale, uint32_t color)
{
    int columns = (screen.width - x - 24) / (FONT_WIDTH * scale);
    if (columns < 8)
        columns = 8;
    char line[256];
    while (*text) {
        int length = 0;
        while (text[length] && text[length] != '\n' && length < columns && length < 255)
            length++;
        if (text[length] && text[length] != '\n' && length == columns) {
            int cut = length;
            while (cut > 0 && text[cut] != ' ')
                cut--;
            if (cut > 0)
                length = cut;
        }
        memcpy(line, text, length);
        line[length] = 0;
        gfx_text(&screen, x, y, line, color, scale);
        y += (FONT_HEIGHT + 4) * scale;
        text += length;
        while (*text == ' ' || *text == '\n')
            text++;
    }
}

void panic(const char *fmt, ...)
{
    __asm__ volatile("cli");
    if (__atomic_exchange_n(&panicking, 1, __ATOMIC_SEQ_CST))
        for (;;)
            __asm__ volatile("cli; hlt");
    smp_stop_others();
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    vformat(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    serial_write("\npanic: ", 8);
    serial_write(buffer, strlen(buffer));
    serial_write("\n", 1);
    if (screen.pixels) {
        gfx_fill(&screen, 0, 0, screen.width, screen.height, 0xffffff);
        const struct flint_color_image *cat = &panic_cat;
        int x = 24, y = 24;
        gfx_color_image(&screen, x, y, cat);
        int text_x = x + cat->width + 20;
        gfx_text(&screen, text_x, y + cat->height / 2 - FONT_HEIGHT * 3 / 2, "oh shit, a kernel panic", 0x111111, 3);
        int body_y = y + cat->height + 32;
        gfx_text(&screen, x, body_y, "what went wrong:", 0x111111, 2);
        panic_wrapped(panic_meaning(buffer), x, body_y + FONT_HEIGHT * 2 + 16, 2, 0x111111);
        gfx_text(&screen, x, body_y + FONT_HEIGHT * 6 + 24, "details:", 0x6e6e73, 1);
        panic_wrapped(buffer, x, body_y + FONT_HEIGHT * 7 + 28, 1, 0xb00020);
        gfx_text(&screen, x, screen.height - FONT_HEIGHT - 24,
                 "flint stopped to keep your files safe. turn the computer off and on again to restart.", 0x6e6e73, 1);
    }
    for (;;)
        __asm__ volatile("hlt");
}
