#include "kernel.h"

#define PS2_DATA 0x60
#define PS2_STATUS 0x64
#define QUEUE_SIZE 256

static const char normal_keys[] = "\0\x1b"
                                  "1234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
static const char shifted_keys[] = "\0\x1b"
                                   "!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";

static struct flint_event queue[QUEUE_SIZE];
static unsigned queue_head;
static unsigned queue_tail;
static bool shift_held;
static bool caps_lock;
static bool extended;
static uint8_t mouse_packet[4];
static int mouse_packet_size = 3;
static int mouse_index;

void input_push(struct flint_event event)
{
    if (queue_head - queue_tail == QUEUE_SIZE)
        return;
    queue[queue_head++ % QUEUE_SIZE] = event;
}

bool input_poll(struct flint_event *event)
{
    if (queue_head == queue_tail)
        return false;
    *event = queue[queue_tail++ % QUEUE_SIZE];
    return true;
}

static void wait_write(void)
{
    for (int i = 0; i < 100000 && (inb(PS2_STATUS) & 2); i++)
        ;
}

static void wait_read(void)
{
    for (int i = 0; i < 100000 && !(inb(PS2_STATUS) & 1); i++)
        ;
}

static void controller_command(uint8_t command)
{
    wait_write();
    outb(PS2_STATUS, command);
}

static uint8_t mouse_command(uint8_t command)
{
    controller_command(0xd4);
    wait_write();
    outb(PS2_DATA, command);
    wait_read();
    return inb(PS2_DATA);
}

static void enable_wheel(void)
{
    static const uint8_t rates[] = { 200, 100, 80 };
    for (size_t i = 0; i < sizeof(rates); i++) {
        mouse_command(0xf3);
        mouse_command(rates[i]);
    }
    mouse_command(0xf2);
    wait_read();
    if (inb(PS2_DATA) == 3)
        mouse_packet_size = 4;
}

void input_init(void)
{
    if (inb(PS2_STATUS) == 0xff) {
        kprintf("input: no ps/2 controller\n");
        return;
    }
    while (inb(PS2_STATUS) & 1)
        inb(PS2_DATA);
    controller_command(0xa8);
    controller_command(0x20);
    wait_read();
    uint8_t config = inb(PS2_DATA);
    config |= 0x03;
    config &= ~0x20;
    controller_command(0x60);
    wait_write();
    outb(PS2_DATA, config);
    mouse_command(0xf6);
    enable_wheel();
    mouse_command(0xf4);
    kprintf("input: ps/2 keyboard and mouse enabled\n");
}

static int extended_key(uint8_t code)
{
    switch (code) {
    case 0x48:
        return KEY_UP;
    case 0x50:
        return KEY_DOWN;
    case 0x4b:
        return KEY_LEFT;
    case 0x4d:
        return KEY_RIGHT;
    case 0x1c:
        return '\n';
    case 0x49:
        return KEY_PAGE_UP;
    case 0x51:
        return KEY_PAGE_DOWN;
    case 0x47:
        return KEY_HOME;
    case 0x4f:
        return KEY_END;
    case 0x53:
        return KEY_DELETE;
    default:
        return 0;
    }
}

static int translate_key(uint8_t code)
{
    if (code >= sizeof(normal_keys) - 1)
        return 0;
    char c = shift_held ? shifted_keys[code] : normal_keys[code];
    if (caps_lock && c >= 'a' && c <= 'z')
        c -= 32;
    else if (caps_lock && c >= 'A' && c <= 'Z')
        c += 32;
    return (unsigned char)c;
}

void keyboard_irq(void)
{
    uint8_t code = inb(PS2_DATA);
    entropy_add(code);
    if (code == 0xe0) {
        extended = true;
        return;
    }
    bool released = code & 0x80;
    code &= 0x7f;
    bool was_extended = extended;
    extended = false;
    if (code == 0x2a || code == 0x36) {
        shift_held = !released;
        return;
    }
    if (released)
        return;
    if (code == 0x3a) {
        caps_lock = !caps_lock;
        return;
    }
    int key = was_extended ? extended_key(code) : translate_key(code);
    if (key)
        input_push((struct flint_event){ .type = EVENT_KEY, .key = key });
}

void mouse_irq(void)
{
    uint8_t value = inb(PS2_DATA);
    entropy_add(value);
    if (mouse_index == 0 && !(value & 0x08))
        return;
    mouse_packet[mouse_index++] = value;
    if (mouse_index < mouse_packet_size)
        return;
    mouse_index = 0;
    uint8_t flags = mouse_packet[0];
    if (flags & 0xc0)
        return;
    int dx = mouse_packet[1] - ((flags & 0x10) ? 256 : 0);
    int dy = mouse_packet[2] - ((flags & 0x20) ? 256 : 0);
    int wheel = mouse_packet_size == 4 ? (int8_t)(mouse_packet[3] << 4) >> 4 : 0;
    input_push((struct flint_event){ .type = EVENT_MOUSE, .dx = dx, .dy = -dy, .buttons = flags & 7, .wheel = wheel });
}
