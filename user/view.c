#include "image.h"
#include "ui.h"

#define MAX_WIDTH 900
#define MAX_HEIGHT 620
#define MIN_WIDTH 360
#define MIN_HEIGHT 240

static struct surface canvas;

static void fit(const struct picture *picture, int *width, int *height)
{
    *width = picture->natural_width;
    *height = picture->natural_height;
    if (*width > MAX_WIDTH) {
        *height = *height * MAX_WIDTH / *width;
        *width = MAX_WIDTH;
    }
    if (*height > MAX_HEIGHT) {
        *width = *width * MAX_HEIGHT / *height;
        *height = MAX_HEIGHT;
    }
}

static void draw(const struct picture *picture, const char *name, bool ok)
{
    gfx_fill(&canvas, 0, 0, canvas.width, canvas.height, 0x1c1c1e);
    if (!ok) {
        ui_text_center(&canvas, 0, canvas.height / 2 - 20, canvas.width, "This picture could not be opened",
                       &face_ui_bold, 0xe5e5ea);
        ui_text_center(&canvas, 0, canvas.height / 2 + 4, canvas.width, name, &face_small, 0x8e8e93);
        return;
    }
    int width, height;
    fit(picture, &width, &height);
    picture_draw(&canvas, (canvas.width - width) / 2, (canvas.height - height) / 2, width, height, picture, 0,
                 false);
}

int main(int argc, char **argv)
{
    char name[FLINT_NAME_MAX] = "";
    size_t used = 0;
    for (int i = 1; i < argc && used < sizeof(name); i++)
        used += (size_t)format(name + used, sizeof(name) - used, i > 1 ? " %s" : "%s", argv[i]);
    struct picture picture = { 0 };
    bool ok = name[0] && picture_load(name, &picture, MAX_WIDTH);
    int width = MIN_WIDTH;
    int height = MIN_HEIGHT;
    if (ok) {
        fit(&picture, &width, &height);
        width = width < MIN_WIDTH ? MIN_WIDTH : width;
        height = height < MIN_HEIGHT ? MIN_HEIGHT : height;
    }
    canvas = (struct surface){ malloc((size_t)width * height * 4), width, height, width };
    int window = win_create("preview", width, height);
    if (!canvas.pixels || window < 0) {
        puts("view: cannot open a window");
        return 1;
    }
    draw(&picture, name, ok);
    win_present(window, canvas.pixels);
    for (;;) {
        struct flint_event event;
        while (win_poll(window, &event) > 0) {
            if (event.type == EVENT_CLOSE) {
                win_destroy(window);
                return 0;
            }
        }
        sleep_ms(30);
    }
}
