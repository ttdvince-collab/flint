#include "ui.h"

#define CELL 20
#define COLUMNS 24
#define ROWS 20
#define BAR 40
#define WIDTH (COLUMNS * CELL)
#define HEIGHT (ROWS * CELL + BAR)
#define MAX_LENGTH (COLUMNS * ROWS)

struct point {
    int x, y;
};

static struct surface canvas;
static int window_id;
static struct point body[MAX_LENGTH];
static int length;
static int dx = 1, dy;
static int next_dx = 1, next_dy;
static struct point food;
static int score;
static int best;
static bool over;
static bool waiting = true;
static uint32_t seed;

static uint32_t next_random(void)
{
    seed = seed * 1664525u + 1013904223u;
    return seed >> 8;
}

static bool on_snake(int x, int y)
{
    for (int i = 0; i < length; i++)
        if (body[i].x == x && body[i].y == y)
            return true;
    return false;
}

static void place_food(void)
{
    do {
        food.x = (int)(next_random() % COLUMNS);
        food.y = (int)(next_random() % ROWS);
    } while (on_snake(food.x, food.y));
}

static void restart(void)
{
    length = 4;
    for (int i = 0; i < length; i++)
        body[i] = (struct point){ COLUMNS / 2 - i, ROWS / 2 };
    dx = next_dx = 1;
    dy = next_dy = 0;
    score = 0;
    over = false;
    waiting = true;
    place_food();
}

static void step(void)
{
    if (over || waiting)
        return;
    dx = next_dx;
    dy = next_dy;
    struct point head = { body[0].x + dx, body[0].y + dy };
    if (head.x < 0 || head.y < 0 || head.x >= COLUMNS || head.y >= ROWS || on_snake(head.x, head.y)) {
        over = true;
        best = score > best ? score : best;
        return;
    }
    bool eat = head.x == food.x && head.y == food.y;
    if (eat && length < MAX_LENGTH)
        length++;
    for (int i = length - 1; i > 0; i--)
        body[i] = body[i - 1];
    body[0] = head;
    if (eat) {
        score++;
        place_food();
    }
}

static void steer(int key)
{
    if (over && (key == ' ' || key == '\n')) {
        restart();
        return;
    }
    int x = key == KEY_LEFT || key == 'a' ? -1 : key == KEY_RIGHT || key == 'd' ? 1 : 0;
    int y = key == KEY_UP || key == 'w' ? -1 : key == KEY_DOWN || key == 's' ? 1 : 0;
    if ((x || y) && !(x == -dx && y == -dy)) {
        next_dx = x;
        next_dy = y;
        waiting = false;
    }
}

static void draw(void)
{
    gfx_fill(&canvas, 0, 0, WIDTH, BAR, 0x14532d);
    char text[48];
    format(text, sizeof(text), "Score %d    Best %d", score, best);
    ui_text(&canvas, 14, 12, text, &face_ui_bold, 0xffffff);
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLUMNS; x++)
            gfx_fill(&canvas, x * CELL, BAR + y * CELL, CELL, CELL, (x + y) % 2 ? 0xa3d977 : 0xaadf7e);
    ui_circle(&canvas, food.x * CELL + 2, BAR + food.y * CELL + 2, CELL - 4, 0xe11d48);
    for (int i = length - 1; i >= 0; i--)
        ui_round_rect(&canvas, body[i].x * CELL + 1, BAR + body[i].y * CELL + 1, CELL - 2, CELL - 2, 6,
                      i ? 0x2563eb : 0x1d4ed8);
    if (waiting && !over)
        ui_text_center(&canvas, 0, BAR + 220, WIDTH, "Press an arrow key to start", &face_ui_bold, 0x14532d);
    if (over) {
        ui_round_tint(&canvas, WIDTH / 2 - 130, BAR + 140, 260, 100, 14, 0x000000, 170);
        ui_text_center(&canvas, WIDTH / 2 - 130, BAR + 160, 260, "Game over", &face_h2, 0xffffff);
        ui_text_center(&canvas, WIDTH / 2 - 130, BAR + 200, 260, "Press Space to play again", &face_small, 0xe5e7eb);
    }
    win_present(window_id, canvas.pixels);
}

int main(void)
{
    canvas = (struct surface){ malloc(WIDTH * HEIGHT * 4), WIDTH, HEIGHT, WIDTH };
    window_id = win_create("snake", WIDTH, HEIGHT);
    if (!canvas.pixels || window_id < 0)
        return 1;
    seed = (uint32_t)uptime_ms() ^ (uint32_t)unix_time();
    restart();
    uint64_t next_step = uptime_ms();
    draw();
    for (;;) {
        struct flint_event event;
        while (win_poll(window_id, &event) > 0) {
            if (event.type == EVENT_CLOSE) {
                win_destroy(window_id);
                return 0;
            }
            if (event.type == EVENT_KEY) {
                steer(event.key);
                draw();
            }
        }
        uint64_t now = uptime_ms();
        if (now >= next_step) {
            step();
            draw();
            int delay = 140 - score * 3;
            next_step = now + (uint64_t)(delay < 60 ? 60 : delay);
        }
        sleep_ms(10);
    }
}
