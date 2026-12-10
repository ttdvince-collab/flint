#include "html.h"
#include "http.h"

#define TOOLBAR_HEIGHT 36
#define STATUS_HEIGHT 22
#define LINE_HEIGHT 18
#define MARGIN 14
#define SCROLLBAR_WIDTH 8
#define HISTORY_MAX 32
#define HOME_URL "about:home"

#define COLOR_TEXT 0x1f2937
#define COLOR_LINK 0x1d4ed8
#define COLOR_HEADING 0x0f172a
#define COLOR_CODE 0x0f766e
#define COLOR_CODE_BACKGROUND 0xf1f5f9
#define COLOR_QUIET 0x6b7280
#define COLOR_TOOLBAR 0xe5e7eb
#define COLOR_BUTTON 0xf9fafb
#define COLOR_BORDER 0x9ca3af

struct button {
    const char *label;
    int x;
    int w;
};

static const char home_page[] =
    "<html><head><title>flint browser</title></head><body>"
    "<h1>flint browser</h1>"
    "<p>A small web browser that runs on the flint kernel. It speaks HTTP and HTTPS with real certificate checks, "
    "follows redirects and links, and renders pages as text. It does not run JavaScript or load images.</p>"
    "<h2>Try a site</h2><ul>"
    "<li><a href=\"https://en.wikipedia.org/wiki/Linux\">Wikipedia: Linux</a></li>"
    "<li><a href=\"https://news.ycombinator.com/\">Hacker News</a></li>"
    "<li><a href=\"https://lite.cnn.com/\">CNN Lite</a></li>"
    "<li><a href=\"https://text.npr.org/\">NPR text edition</a></li>"
    "<li><a href=\"https://github.com/ttdvince-collab/flint\">flint on GitHub</a></li>"
    "<li><a href=\"https://example.com/\">example.com</a></li>"
    "<li><a href=\"http://info.cern.ch/\">info.cern.ch, the first website</a></li>"
    "</ul><h2>Keys</h2><ul>"
    "<li>Click the address bar or press / to type an address, Enter to go.</li>"
    "<li>Arrows, Page Up, Page Down, Home, End, space and the mouse wheel scroll.</li>"
    "<li>Backspace goes back. Click links to follow them.</li>"
    "</ul></body></html>";

static struct surface canvas;
static int window_id;
static struct page *page;
static char current_url[URL_MAX] = HOME_URL;
static char address[URL_MAX];
static int address_length;
static bool editing = true;
static int scroll_line;
static char status[200] = "ready";
static char history[HISTORY_MAX][URL_MAX];
static int history_count;
static int columns;
static int visible_lines;
static struct button buttons[3];

static void layout_buttons(void)
{
    buttons[0] = (struct button){ "back", 8, 48 };
    buttons[1] = (struct button){ "reload", 62, 64 };
    buttons[2] = (struct button){ "go", canvas.width - 44, 36 };
}

static void draw_button(const struct button *button)
{
    gfx_fill(&canvas, button->x, 6, button->w, 24, COLOR_BUTTON);
    gfx_frame(&canvas, button->x, 6, button->w, 24, COLOR_BORDER);
    int text_x = button->x + (button->w - (int)strlen(button->label) * FONT_WIDTH) / 2;
    gfx_text(&canvas, text_x, 10, button->label, COLOR_TEXT, 1);
}

static int address_left(void)
{
    return buttons[1].x + buttons[1].w + 8;
}

static int address_width(void)
{
    return buttons[2].x - 8 - address_left();
}

static void draw_toolbar(void)
{
    gfx_fill(&canvas, 0, 0, canvas.width, TOOLBAR_HEIGHT, COLOR_TOOLBAR);
    gfx_fill(&canvas, 0, TOOLBAR_HEIGHT - 1, canvas.width, 1, COLOR_BORDER);
    for (int i = 0; i < 3; i++)
        draw_button(&buttons[i]);
    int left = address_left();
    int width = address_width();
    gfx_fill(&canvas, left, 6, width, 24, 0xffffff);
    gfx_frame(&canvas, left, 6, width, 24, editing ? 0x2563eb : COLOR_BORDER);
    const char *text = editing ? address : current_url;
    int fit = (width - 12) / FONT_WIDTH;
    int length = (int)strlen(text);
    const char *shown = editing && length > fit - 1 ? text + length - (fit - 1) : text;
    char clipped[URL_MAX];
    str_copy(clipped, shown, (size_t)(fit > 0 ? fit + 1 : 1));
    gfx_text(&canvas, left + 6, 10, clipped, COLOR_TEXT, 1);
    if (editing) {
        int caret = left + 6 + (int)strlen(clipped) * FONT_WIDTH;
        gfx_fill(&canvas, caret, 10, 2, FONT_HEIGHT, 0x2563eb);
    }
}

static uint32_t run_color(int style)
{
    if (style & STYLE_LINK)
        return COLOR_LINK;
    if (style & STYLE_HEADING)
        return COLOR_HEADING;
    if (style & STYLE_CODE)
        return COLOR_CODE;
    if (style & STYLE_QUIET)
        return COLOR_QUIET;
    return COLOR_TEXT;
}

static void draw_run(const struct run *run, int y)
{
    int x = MARGIN + run->column * FONT_WIDTH;
    uint32_t color = run_color(run->style);
    bool bold = run->style & (STYLE_BOLD | STYLE_HEADING);
    if (run->style & STYLE_CODE)
        gfx_fill(&canvas, x, y, run->length * FONT_WIDTH, FONT_HEIGHT, COLOR_CODE_BACKGROUND);
    for (int i = 0; i < run->length; i++) {
        char c = page->text[run->text + i];
        gfx_char(&canvas, x + i * FONT_WIDTH, y, c, color, 1);
        if (bold)
            gfx_char(&canvas, x + i * FONT_WIDTH + 1, y, c, color, 1);
    }
    if (run->style & STYLE_LINK)
        gfx_fill(&canvas, x, y + FONT_HEIGHT - 1, run->length * FONT_WIDTH, 1, color);
}

static void draw_content(void)
{
    int top = TOOLBAR_HEIGHT;
    int height = canvas.height - TOOLBAR_HEIGHT - STATUS_HEIGHT;
    gfx_fill(&canvas, 0, top, canvas.width, height, 0xffffff);
    if (!page)
        return;
    for (int i = 0; i < visible_lines && scroll_line + i < page->line_count; i++) {
        const struct line *line = &page->lines[scroll_line + i];
        for (int r = 0; r < line->run_count; r++)
            draw_run(&page->runs[line->first_run + r], top + 6 + i * LINE_HEIGHT);
    }
    if (page->line_count > visible_lines) {
        int track_x = canvas.width - SCROLLBAR_WIDTH - 3;
        int thumb_h = height * visible_lines / page->line_count;
        thumb_h = thumb_h < 20 ? 20 : thumb_h;
        int thumb_y = top + (height - thumb_h) * scroll_line / (page->line_count - visible_lines);
        gfx_fill(&canvas, track_x, top, SCROLLBAR_WIDTH, height, 0xf3f4f6);
        gfx_fill(&canvas, track_x, thumb_y, SCROLLBAR_WIDTH, thumb_h, 0x9ca3af);
    }
}

static void draw_status(void)
{
    int top = canvas.height - STATUS_HEIGHT;
    gfx_fill(&canvas, 0, top, canvas.width, STATUS_HEIGHT, 0xf3f4f6);
    gfx_fill(&canvas, 0, top, canvas.width, 1, 0xd1d5db);
    char position[48] = "";
    if (page && page->line_count > visible_lines)
        format(position, sizeof(position), "line %d of %d", scroll_line + 1, page->line_count);
    int position_width = (int)strlen(position) * FONT_WIDTH;
    int fit = (canvas.width - position_width - 24) / FONT_WIDTH;
    char text[200];
    str_copy(text, status, (size_t)(fit > 0 ? (fit < 199 ? fit + 1 : 200) : 1));
    gfx_text(&canvas, 8, top + 3, text, 0x374151, 1);
    gfx_text(&canvas, canvas.width - position_width - 8, top + 3, position, COLOR_QUIET, 1);
}

static void present(void)
{
    draw_toolbar();
    draw_content();
    draw_status();
    win_present(window_id, canvas.pixels);
}

static void set_status(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vformat(status, sizeof(status), fmt, args);
    va_end(args);
}

static void show_progress(void *context, const char *message)
{
    (void)context;
    set_status("%s", message);
    present();
}

static void set_page(struct page *next)
{
    page_free(page);
    page = next;
    scroll_line = 0;
}

static void show_error(const char *url, const char *error)
{
    char html[URL_MAX + 512];
    format(html, sizeof(html),
           "<h1>This page could not load</h1><p>%s</p><p>Address: %s</p>"
           "<p><a href=\"" HOME_URL "\">Go to the start page</a></p>",
           error, url);
    set_page(page_from_html(html, columns, HOME_URL));
}

static void load(const char *url)
{
    str_copy(current_url, url, sizeof(current_url));
    editing = false;
    if (!strcmp(url, HOME_URL)) {
        set_page(page_from_html(home_page, columns, HOME_URL));
        set_status("start page");
        return;
    }
    uint64_t started = uptime_ms();
    set_status("loading %s", url);
    present();
    struct http_result result;
    if (!http_fetch(url, &result, show_progress, 0)) {
        show_error(url, result.error);
        set_status("failed: %s", result.error);
        return;
    }
    str_copy(current_url, result.url, sizeof(current_url));
    bool html = !strncmp(result.content_type, "text/html", 9) || !strncmp(result.content_type, "application/xhtml", 17);
    bool text = !strncmp(result.content_type, "text/", 5);
    if (html)
        set_page(page_from_html(result.body, columns, result.url));
    else if (text)
        set_page(page_from_text(result.body, columns));
    else
        show_error(result.url, "this file is not text, so the browser cannot show it");
    uint64_t elapsed = uptime_ms() - started;
    const char *title = page && page->title[0] ? page->title : result.url;
    set_status("%s  (%d, %u KiB in %lu.%lus)", title, result.status, (unsigned)(result.body_length / 1024),
               elapsed / 1000, elapsed / 100 % 10);
    http_result_free(&result);
}

static void navigate(const char *url)
{
    if (history_count == HISTORY_MAX) {
        memmove(history[0], history[1], sizeof(history[0]) * (HISTORY_MAX - 1));
        history_count--;
    }
    str_copy(history[history_count++], current_url, URL_MAX);
    load(url);
}

static void go_back(void)
{
    if (!history_count)
        return;
    char previous[URL_MAX];
    str_copy(previous, history[--history_count], sizeof(previous));
    load(previous);
}

static void start_editing(const char *initial)
{
    editing = true;
    str_copy(address, initial, sizeof(address));
    address_length = (int)strlen(address);
}

static void scroll_by(int lines)
{
    int max = page && page->line_count > visible_lines ? page->line_count - visible_lines : 0;
    scroll_line += lines;
    scroll_line = scroll_line < 0 ? 0 : scroll_line > max ? max : scroll_line;
}

static void submit_address(void)
{
    if (!address_length)
        return;
    navigate(address);
}

static void edit_key(int key)
{
    if (key == '\n')
        submit_address();
    else if (key == 27)
        editing = false;
    else if (key == '\b' && address_length)
        address[--address_length] = 0;
    else if (key >= ' ' && key < 127 && address_length < URL_MAX - 1) {
        address[address_length++] = (char)key;
        address[address_length] = 0;
    }
}

static void page_key(int key)
{
    int page_size = visible_lines - 2;
    switch (key) {
    case KEY_UP:
        scroll_by(-1);
        break;
    case KEY_DOWN:
        scroll_by(1);
        break;
    case KEY_PAGE_UP:
        scroll_by(-page_size);
        break;
    case KEY_PAGE_DOWN:
    case ' ':
        scroll_by(page_size);
        break;
    case KEY_HOME:
        scroll_by(-(1 << 30));
        break;
    case KEY_END:
        scroll_by(1 << 30);
        break;
    case '\b':
        go_back();
        break;
    case '/':
        start_editing("");
        break;
    }
}

static const struct run *run_at(int x, int y)
{
    if (!page || y < TOOLBAR_HEIGHT + 6)
        return 0;
    int index = scroll_line + (y - TOOLBAR_HEIGHT - 6) / LINE_HEIGHT;
    if (index >= page->line_count)
        return 0;
    int column = (x - MARGIN) / FONT_WIDTH;
    const struct line *line = &page->lines[index];
    for (int r = 0; r < line->run_count; r++) {
        const struct run *run = &page->runs[line->first_run + r];
        if (column >= run->column && column < run->column + run->length)
            return run;
    }
    return 0;
}

static bool on_button(const struct button *button, int x, int y)
{
    return x >= button->x && x < button->x + button->w && y >= 6 && y < 30;
}

static void click(int x, int y)
{
    if (y < TOOLBAR_HEIGHT) {
        if (on_button(&buttons[0], x, y))
            go_back();
        else if (on_button(&buttons[1], x, y))
            load(current_url);
        else if (on_button(&buttons[2], x, y))
            editing ? submit_address() : load(current_url);
        else if (x >= address_left() && x < address_left() + address_width())
            start_editing(current_url);
        return;
    }
    editing = false;
    const struct run *run = run_at(x, y);
    const char *link = run ? page_link(page, run->link) : 0;
    if (link)
        navigate(link);
}

static void handle_event(const struct flint_event *event, int *previous_buttons)
{
    if (event->type == EVENT_CLOSE) {
        win_destroy(window_id);
        exit(0);
    }
    if (event->type == EVENT_KEY) {
        if (editing)
            edit_key(event->key);
        else
            page_key(event->key);
    } else if (event->type == EVENT_MOUSE) {
        if (event->wheel)
            scroll_by(event->wheel * 3);
        bool pressed = (event->buttons & MOUSE_LEFT) && !(*previous_buttons & MOUSE_LEFT);
        *previous_buttons = event->buttons;
        if (pressed)
            click(event->x, event->y);
    }
}

int main(int argc, char **argv)
{
    struct flint_fb_info screen;
    fb_info(&screen);
    int width = (int)screen.width - 120 < 1040 ? (int)screen.width - 120 : 1040;
    int height = (int)screen.height - 140 < 680 ? (int)screen.height - 140 : 680;
    canvas = (struct surface){ malloc((size_t)width * height * 4), width, height, width };
    window_id = win_create("browser", width, height);
    if (!canvas.pixels || window_id < 0) {
        puts("browser: cannot open a window");
        return 1;
    }
    layout_buttons();
    columns = (width - MARGIN * 2 - SCROLLBAR_WIDTH) / FONT_WIDTH;
    visible_lines = (height - TOOLBAR_HEIGHT - STATUS_HEIGHT - 8) / LINE_HEIGHT;
    load(HOME_URL);
    if (argc > 1)
        navigate(argv[1]);
    else
        start_editing("");
    present();
    int buttons_down = 0;
    for (;;) {
        struct flint_event event;
        bool changed = false;
        while (win_poll(window_id, &event) > 0) {
            handle_event(&event, &buttons_down);
            changed = true;
        }
        if (changed)
            present();
        sleep_ms(15);
    }
}
