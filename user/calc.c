#include "ui.h"

#define WIDTH 280
#define HEIGHT 456
#define DISPLAY 110
#define KEY_SIZE 62
#define GAP 6

static struct surface canvas;
static int window_id;
static char display[32] = "0";
static double stored;
static char pending;
static bool fresh = true;
static int buttons_down;

static const char *const keys[5][4] = {
    { "C", "+/-", "%", "/" },
    { "7", "8", "9", "*" },
    { "4", "5", "6", "-" },
    { "1", "2", "3", "+" },
    { "0", ".", "<", "=" },
};

static double parse(const char *text)
{
    double value = 0;
    double scale = 0;
    bool negative = *text == '-';
    text += negative;
    for (; *text; text++) {
        if (*text == '.') {
            scale = 1;
            continue;
        }
        value = value * 10 + (*text - '0');
        if (scale)
            scale *= 10;
    }
    if (scale)
        value /= scale;
    return negative ? -value : value;
}

static void show(double value)
{
    if (value != value || value > 1e15 || value < -1e15) {
        str_copy(display, "Error", sizeof(display));
        return;
    }
    bool negative = value < 0;
    if (negative)
        value = -value;
    long whole = (long)value;
    long fraction = (long)((value - (double)whole) * 1000000 + 0.5);
    if (fraction >= 1000000) {
        whole++;
        fraction -= 1000000;
    }
    if (!fraction) {
        format(display, sizeof(display), "%s%ld", negative ? "-" : "", whole);
        return;
    }
    char digits[8];
    format(digits, sizeof(digits), "%06ld", fraction);
    int end = 6;
    while (end > 0 && digits[end - 1] == '0')
        digits[--end] = 0;
    format(display, sizeof(display), "%s%ld.%s", negative ? "-" : "", whole, digits);
}

static bool has_dot(void)
{
    for (const char *c = display; *c; c++)
        if (*c == '.')
            return true;
    return false;
}

static double apply(double left, double right, char op)
{
    switch (op) {
    case '+':
        return left + right;
    case '-':
        return left - right;
    case '*':
        return left * right;
    case '/':
        return right == 0 ? 0.0 / 0.0 : left / right;
    default:
        return right;
    }
}

static void press(const char *key)
{
    size_t length = strlen(display);
    if (!strcmp(display, "Error") && strcmp(key, "C"))
        return;
    if ((key[0] >= '0' && key[0] <= '9') || !strcmp(key, ".")) {
        if (fresh) {
            str_copy(display, key[0] == '.' ? "0." : key, sizeof(display));
            fresh = false;
        } else if (length + 1 < 16 && !(key[0] == '.' && has_dot())) {
            if (!strcmp(display, "0") && key[0] != '.')
                display[0] = 0;
            str_copy(display + strlen(display), key, sizeof(display) - strlen(display));
        }
    } else if (!strcmp(key, "C")) {
        str_copy(display, "0", sizeof(display));
        stored = 0;
        pending = 0;
        fresh = true;
    } else if (!strcmp(key, "<")) {
        if (!fresh && length > 1)
            display[length - 1] = 0;
        else
            str_copy(display, "0", sizeof(display));
    } else if (!strcmp(key, "+/-")) {
        show(-parse(display));
    } else if (!strcmp(key, "%")) {
        show(parse(display) / 100);
    } else {
        double value = parse(display);
        if (pending && !fresh)
            value = apply(stored, value, pending);
        show(value);
        stored = value;
        pending = key[0] == '=' ? 0 : key[0];
        fresh = true;
    }
}

static int key_x(int column)
{
    return GAP + column * (KEY_SIZE + GAP);
}

static int key_y(int row)
{
    return DISPLAY + GAP + row * (KEY_SIZE + GAP);
}

static void draw(void)
{
    gfx_fill(&canvas, 0, 0, WIDTH, HEIGHT, 0x1c1c1e);
    int width = ui_text_width(&face_display, display);
    const struct typeface *face = width < WIDTH - 24 ? &face_display : &face_h1;
    width = ui_text_width(face, display);
    ui_text(&canvas, WIDTH - 16 - width, DISPLAY - face->ascent - 24, display, face, 0xffffff);
    for (int row = 0; row < 5; row++) {
        for (int column = 0; column < 4; column++) {
            const char *key = keys[row][column];
            bool op = column == 3;
            bool top = row == 0 && !op;
            uint32_t color = op ? 0xff9f0a : top ? 0xa5a5aa : 0x3a3a3c;
            ui_round_rect(&canvas, key_x(column), key_y(row), KEY_SIZE, KEY_SIZE, KEY_SIZE / 2, color);
            ui_text_center(&canvas, key_x(column), key_y(row) + 18, KEY_SIZE, key, &face_h2,
                           top ? 0x1c1c1e : 0xffffff);
        }
    }
    win_present(window_id, canvas.pixels);
}

static void click(int x, int y)
{
    for (int row = 0; row < 5; row++)
        for (int column = 0; column < 4; column++)
            if (x >= key_x(column) && x < key_x(column) + KEY_SIZE && y >= key_y(row) && y < key_y(row) + KEY_SIZE)
                press(keys[row][column]);
}

static void type(int key)
{
    char text[2] = { (char)key, 0 };
    if ((key >= '0' && key <= '9') || key == '.' || key == '+' || key == '-' || key == '*' || key == '/' ||
        key == '%' || key == '=')
        press(text);
    else if (key == '\n')
        press("=");
    else if (key == '\b')
        press("<");
    else if (key == 27 || key == 'c')
        press("C");
}

int main(void)
{
    canvas = (struct surface){ malloc(WIDTH * HEIGHT * 4), WIDTH, HEIGHT, WIDTH };
    window_id = win_create("calculator", WIDTH, HEIGHT);
    if (!canvas.pixels || window_id < 0)
        return 1;
    draw();
    for (;;) {
        struct flint_event event;
        bool changed = false;
        while (win_poll(window_id, &event) > 0) {
            if (event.type == EVENT_CLOSE) {
                win_destroy(window_id);
                return 0;
            }
            if (event.type == EVENT_KEY) {
                type(event.key);
            } else if (event.type == EVENT_MOUSE) {
                if ((event.buttons & MOUSE_LEFT) && !(buttons_down & MOUSE_LEFT))
                    click(event.x, event.y);
                buttons_down = event.buttons;
            }
            changed = true;
        }
        if (changed)
            draw();
        sleep_ms(15);
    }
}
