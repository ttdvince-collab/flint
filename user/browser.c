#include <stdlib.h>

#include "fli.h"
#include "html.h"
#include "http.h"
#include "image.h"
#include "script.h"

#define TAB_HEIGHT 32
#define TOOLBAR_HEIGHT (TAB_HEIGHT + 46)
#define TABS_MAX 8
#define CONTENT_MARGIN 16
#define HISTORY_MAX 32
#define MAX_IMAGES 80
#define RELAYOUT_MS 400
#define STATUS_MS 2500
#define QUEUE_MAX 32
#define FIELD_HEIGHT 26
#define HOME_URL "about:home"
#define SCRIPT_TICK_MS 30

#define COLOR_TEXT 0x1d1d1f
#define COLOR_LINK 0x0066cc
#define COLOR_UNDERLINE 0xa8c8ec
#define COLOR_CODE 0x9a3b8f
#define COLOR_CODE_BACKGROUND 0xf2f2f5
#define COLOR_QUIET 0x86868b
#define COLOR_TOOLBAR 0xe4e4e7
#define COLOR_BORDER 0xc8c8cc
#define COLOR_ICON 0x48484d
#define COLOR_DISABLED 0xb4b4b9
#define COLOR_FOCUS 0x3b82f6
#define COLOR_RING 0xbfdbfe
#define COLOR_PLACEHOLDER 0xf2f2f5

enum tool { TOOL_BACK, TOOL_FORWARD, TOOL_RELOAD, TOOL_HOME, TOOL_COUNT };

struct image {
    char url[URL_MAX];
    struct picture picture;
    bool failed;
};

static const char home_page[] =
    "<html><head><title>Start Page</title><style>"
    "body{max-width:760px;margin:0 auto;padding-top:24px;color:#1d1d1f}"
    "h1{font-size:28px;margin-bottom:6px}h2{color:#3a3a3c;margin-top:22px}"
    ".lead{color:#6e6e73}a{color:#0066cc;text-decoration:none}li{margin-bottom:4px}"
    "</style></head><body>"
    "<h1>Start Page</h1>"
    "<p class=\"lead\">This browser runs on flint. It speaks HTTP and HTTPS with real certificate checks, unpacks gzip, follows "
    "redirects and links, shows PNG, JPEG, GIF, BMP and SVG images, fills in and submits forms, and uses page "
    "stylesheets for colors, sizes and layout. It runs JavaScript with QuickJS.</p>"
    "<h2>Search</h2>"
    "<form action=\"https://en.wikipedia.org/w/index.php\"><input name=\"search\" size=\"40\" "
    "placeholder=\"Search Wikipedia\"> <input type=\"submit\" value=\"Search\"></form>"
    "<form action=\"https://html.duckduckgo.com/html/\" method=\"post\"><input name=\"q\" size=\"40\" "
    "placeholder=\"Search the web with DuckDuckGo\"> <input type=\"submit\" value=\"Search\"></form>"
    "<h2>Favorites</h2><ul>"
    "<li><a href=\"https://html.duckduckgo.com/html/\">DuckDuckGo</a></li>"
    "<li><a href=\"https://en.wikipedia.org/wiki/Cat\">Wikipedia: Cat</a></li>"
    "<li><a href=\"https://news.ycombinator.com/\">Hacker News</a></li>"
    "<li><a href=\"https://lite.cnn.com/\">CNN Lite</a></li>"
    "<li><a href=\"https://text.npr.org/\">NPR text edition</a></li>"
    "<li><a href=\"https://github.com/ttdvince-collab/flint\">flint on GitHub</a></li>"
    "<li><a href=\"http://info.cern.ch/\">info.cern.ch, the first website</a></li>"
    "</ul><h2>Keys</h2><ul>"
    "<li>Click the address bar or press / to type an address, Enter to go.</li>"
    "<li>Click a text box to type in it. Enter submits, Tab moves to the next box, Escape leaves it.</li>"
    "<li>Arrows, Page Up, Page Down, Home, End, space and the mouse wheel scroll.</li>"
    "<li>Backspace goes back.</li>"
    "</ul></body></html>";

static struct surface canvas;
static int window_id;
static struct page *page;
static char *source;
static char page_url[URL_MAX] = HOME_URL;
static char current_url[URL_MAX] = HOME_URL;
static char address[URL_MAX];
static int address_length;
static bool editing = true;
static bool loading;
static int focused = -1;
static int scroll_y;
static char status[200];
static uint64_t status_until;
static char back_stack[HISTORY_MAX][URL_MAX];
static int back_count;
static char forward_stack[HISTORY_MAX][URL_MAX];
static int forward_count;
static int page_width;
static int page_left;
static struct css sheet;
static bool ignore_styles;
static int plain_text_length;
static struct image images[MAX_IMAGES];
static int image_count;
static char pending[MAX_IMAGES + STYLESHEETS_MAX][URL_MAX];
static int pending_count;
static int pending_next;
static int stylesheet_count;
static bool layout_stale;
static uint64_t last_layout;
static struct flint_event queued[QUEUE_MAX];
static int queued_count;
static int buttons_down;
static bool status_visible;
static bool fields_from_dom;
static uint64_t last_script_tick;

struct tab {
    char url[URL_MAX];
    char title[64];
    int scroll;
    int back_count;
    int forward_count;
};

static struct tab tabs[TABS_MAX];
static char tab_back[TABS_MAX][HISTORY_MAX][URL_MAX];
static char tab_forward[TABS_MAX][HISTORY_MAX][URL_MAX];
static int tab_count = 1;
static int active_tab;

static int view_height(void)
{
    return canvas.height - TOOLBAR_HEIGHT;
}

static int max_scroll(void)
{
    int limit = page ? page->height + CONTENT_MARGIN * 2 - view_height() : 0;
    return limit > 0 ? limit : 0;
}

static void scroll_by(int pixels)
{
    scroll_y += pixels;
    scroll_y = scroll_y < 0 ? 0 : scroll_y > max_scroll() ? max_scroll() : scroll_y;
}

static int tool_x(int tool)
{
    return tool == TOOL_HOME ? canvas.width - 44 : 10 + tool * 34;
}

static int address_left(void)
{
    return tool_x(TOOL_RELOAD) + 46;
}

static int address_width(void)
{
    return tool_x(TOOL_HOME) - 12 - address_left();
}

static bool tool_enabled(int tool)
{
    if (tool == TOOL_BACK)
        return back_count > 0;
    if (tool == TOOL_FORWARD)
        return forward_count > 0;
    return true;
}

static void draw_tool(int tool)
{
    static const struct icon *const icons[TOOL_COUNT] = { &icon_back, &icon_forward, &icon_reload, &icon_home };
    const struct icon *icon = icons[tool];
    int x = tool_x(tool) + (30 - icon->width) / 2;
    int y = TAB_HEIGHT + 8 + (30 - icon->height) / 2;
    ui_icon(&canvas, x, y, icon, tool_enabled(tool) ? COLOR_ICON : COLOR_DISABLED);
}

static void host_of(const char *url, char *host, size_t size)
{
    struct url parsed;
    if (strcmp(url, HOME_URL) && url_parse(url, &parsed))
        str_copy(host, parsed.host, size);
    else
        str_copy(host, "Start Page", size);
}

static void draw_address_text(struct surface *field, int width)
{
    if (editing) {
        int text_width = ui_text_width(&face_ui, address);
        int x = text_width + 12 > width ? width - 12 - text_width : 10;
        int end = ui_text(field, x, 7, address, &face_ui, COLOR_TEXT);
        gfx_fill(field, end + 1, 7, 2, 17, COLOR_FOCUS);
        return;
    }
    char host[160];
    host_of(current_url, host, sizeof(host));
    bool secure = !strncmp(current_url, "https://", 8);
    int text_width = ui_text_width(&face_ui, host) + (secure ? icon_lock.width + 6 : 0);
    int x = (width - text_width) / 2;
    if (secure) {
        ui_icon(field, x, 9, &icon_lock, 0x6e6e73);
        x += icon_lock.width + 6;
    }
    ui_text(field, x, 7, host, &face_ui, COLOR_TEXT);
}

static void draw_progress(void)
{
    if (!loading)
        return;
    int done = pending_count ? pending_next * canvas.width / pending_count : canvas.width / 5;
    gfx_fill(&canvas, 0, TOOLBAR_HEIGHT - 2, done, 2, COLOR_FOCUS);
}

static int tab_width(void)
{
    int width = (canvas.width - 60) / tab_count;
    return width > 220 ? 220 : width;
}

static void current_title(char *out, size_t size)
{
    if (page && page->title[0])
        str_copy(out, page->title, size);
    else
        host_of(current_url, out, size);
}

static void draw_tabs(void)
{
    gfx_fill(&canvas, 0, 0, canvas.width, TAB_HEIGHT, 0xd4d4d8);
    int width = tab_width();
    for (int i = 0; i < tab_count; i++) {
        int x = 8 + i * width;
        bool active = i == active_tab;
        if (active)
            ui_round_rect(&canvas, x, 4, width - 4, TAB_HEIGHT, 8, COLOR_TOOLBAR);
        else if (i + 1 != active_tab && i + 1 < tab_count)
            gfx_fill(&canvas, x + width - 4, 10, 1, TAB_HEIGHT - 18, 0xa8a8ae);
        char title[64];
        if (active)
            current_title(title, sizeof(title));
        else
            str_copy(title, tabs[i].title[0] ? tabs[i].title : "New Tab", sizeof(title));
        title[ui_fit(&face_small, title, width - 40)] = 0;
        ui_text(&canvas, x + 12, 11, title, &face_small, active ? COLOR_TEXT : 0x48484d);
        ui_text(&canvas, x + width - 22, 9, "x", &face_ui, 0x6e6e73);
    }
    int plus = 8 + tab_count * width + 6;
    if (tab_count < TABS_MAX)
        ui_text(&canvas, plus, 6, "+", &face_ui_bold, 0x48484d);
}

static void draw_toolbar(void)
{
    gfx_fill(&canvas, 0, TAB_HEIGHT, canvas.width, TOOLBAR_HEIGHT - TAB_HEIGHT, COLOR_TOOLBAR);
    draw_tabs();
    gfx_fill(&canvas, 0, TOOLBAR_HEIGHT - 1, canvas.width, 1, 0xd2d2d6);
    for (int tool = 0; tool < TOOL_COUNT; tool++)
        draw_tool(tool);
    int left = address_left();
    int width = address_width();
    if (editing)
        ui_round_rect(&canvas, left - 3, TAB_HEIGHT + 5, width + 6, 36, 11, COLOR_RING);
    ui_round_rect(&canvas, left, TAB_HEIGHT + 8, width, 30, 8, editing ? 0xffffff : 0xf4f4f6);
    ui_round_frame(&canvas, left, TAB_HEIGHT + 8, width, 30, 8, editing ? COLOR_FOCUS : COLOR_BORDER);
    struct surface field = ui_clip(&canvas, left + 2, TAB_HEIGHT + 8, width - 4, 30);
    draw_address_text(&field, width - 4);
    draw_progress();
}

static uint32_t run_color(int style)
{
    if (style & STYLE_LINK)
        return COLOR_LINK;
    if (style & STYLE_CODE)
        return COLOR_CODE;
    if (style & STYLE_QUIET)
        return COLOR_QUIET;
    return COLOR_TEXT;
}

static void draw_text_field(struct surface *s, const struct run *run, const struct field *field, int x, int y)
{
    bool active = focused == run->field;
    if (active)
        ui_round_rect(s, x - 3, y - 3, run->width + 6, FIELD_HEIGHT + 6, 9, COLOR_RING);
    ui_round_rect(s, x, y, run->width, FIELD_HEIGHT, 6, 0xffffff);
    ui_round_frame(s, x, y, run->width, FIELD_HEIGHT, 6, active ? COLOR_FOCUS : COLOR_BORDER);
    char shown[FIELD_VALUE_MAX];
    str_copy(shown, field->value, sizeof(shown));
    if (field->type == FIELD_PASSWORD)
        for (char *c = shown; *c; c++)
            *c = '*';
    if (x < 0 || y < 0 || x + run->width > s->width || y + FIELD_HEIGHT > s->height)
        return;
    struct surface inside = ui_clip(s, x + 2, y, run->width - 4, FIELD_HEIGHT);
    if (!shown[0] && !active) {
        ui_text(&inside, 6, 4, field->placeholder, &face_ui, 0xa1a1a6);
        return;
    }
    int width = ui_text_width(&face_ui, shown);
    int text_x = width + 14 > inside.width ? inside.width - 10 - width : 6;
    int end = ui_text(&inside, text_x, 4, shown, &face_ui, COLOR_TEXT);
    if (active)
        gfx_fill(&inside, end + 1, 4, 2, 18, COLOR_FOCUS);
}

static void draw_button(struct surface *s, const struct run *run, int x, int y, bool quiet)
{
    gfx_gradient(s, x + 1, y + 1, run->width - 2, FIELD_HEIGHT - 2, 0xffffff, 0xf0f0f3);
    ui_round_frame(s, x, y, run->width, FIELD_HEIGHT, 6, 0xbdbdc2);
    const struct typeface *face = quiet ? &face_ui : &face_ui_bold;
    char label[96];
    int length = run->length < (int)sizeof(label) - 1 ? run->length : (int)sizeof(label) - 1;
    memcpy(label, page->text + run->text, (size_t)length);
    label[length] = 0;
    ui_text_center(s, x, y + 4, run->width, label, face, COLOR_TEXT);
}

static void draw_check(struct surface *s, const struct field *field, int x, int y)
{
    bool radio = field->type == FIELD_RADIO;
    int top = y + 5;
    if (field->checked) {
        ui_round_rect(s, x, top, 16, 16, radio ? 8 : 4, COLOR_FOCUS);
        if (radio)
            ui_circle(s, x + 5, top + 5, 6, 0xffffff);
        else
            ui_text(s, x + 2, top - 1, "\xe2\x9c\x93", &face_ui_bold, 0xffffff);
    } else {
        ui_round_rect(s, x, top, 16, 16, radio ? 8 : 4, 0xffffff);
        ui_round_frame(s, x, top, 16, 16, radio ? 8 : 4, 0xa1a1a6);
    }
}

static void draw_field(const struct run *run, const struct line *line, int x, int line_top)
{
    const struct field *field = &page->fields[run->field];
    int y = line_top + line->ascent - (FIELD_HEIGHT - 8);
    if (run->style & STYLE_FIELD)
        draw_text_field(&canvas, run, field, x, y);
    else if (run->style & STYLE_CHECK)
        draw_check(&canvas, field, x, y);
    else
        draw_button(&canvas, run, x, y, field->type == FIELD_SELECT);
}

static bool has_color(int value)
{
    return value != CSS_UNSET && value != CSS_TRANSPARENT;
}

static void draw_run(const struct run *run, const struct line *line, int line_top, int shift)
{
    int x = page_left + shift + run->x;
    if (run->field >= 0 && (run->style & (STYLE_FIELD | STYLE_CHECK | STYLE_BUTTON | STYLE_QUIET))) {
        draw_field(run, line, x, line_top);
        return;
    }
    const struct typeface *face = page_face(page, run->face);
    int top = line_top + line->ascent - face->ascent;
    int text_height = face->ascent + face->descent;
    if (has_color(run->background))
        ui_round_rect(&canvas, x - 3, top - 2, run->width + 6, text_height + 4, 4, (uint32_t)run->background);
    else if (run->style & STYLE_CODE)
        ui_round_rect(&canvas, x - 2, top - 1, run->width + 4, text_height + 2, 4, COLOR_CODE_BACKGROUND);
    uint32_t color = has_color(run->color) ? (uint32_t)run->color : run_color(run->style);
    ui_text_n(&canvas, x, top, page->text + run->text, (size_t)run->length, face, color);
    if ((run->style & STYLE_LINK) && !(run->style & STYLE_PLAIN))
        gfx_fill(&canvas, x, top + face->ascent + 2, run->width, 1,
                 has_color(run->color) ? ui_mix(color, page->background, 140) : COLOR_UNDERLINE);
}

static void draw_boxes(int origin)
{
    for (int i = 0; i < page->box_count; i++) {
        const struct box *box = &page->boxes[i];
        if (box->last_line < box->first_line || box->first_line < 0)
            continue;
        const struct line *first = &page->lines[box->first_line];
        const struct line *last = &page->lines[box->last_line];
        int top = origin + first->y;
        int bottom = origin + last->y + last->height;
        if (bottom < TOOLBAR_HEIGHT || top >= canvas.height)
            continue;
        int clipped_top = top < TOOLBAR_HEIGHT ? TOOLBAR_HEIGHT : top;
        if (has_color(box->color))
            gfx_fill(&canvas, page_left + box->x, clipped_top, box->width, bottom - clipped_top,
                     (uint32_t)box->color);
        if (has_color(box->border) && bottom - 1 >= TOOLBAR_HEIGHT)
            gfx_fill(&canvas, page_left + box->x, bottom - 1, box->width, 1, (uint32_t)box->border);
    }
}

static struct image *find_image(const char *url)
{
    for (int i = 0; i < image_count; i++)
        if (!strcmp(images[i].url, url))
            return &images[i];
    return 0;
}

static void draw_image(const struct line *line, int top)
{
    const struct image_ref *ref = &page->images[line->image];
    const struct image *image = find_image(ref->url);
    int x = page_left + ref->x + line_offset(page, line);
    if (!image || !image->picture.pixels)
        ui_round_rect(&canvas, x, top, ref->width, ref->height, 6, COLOR_PLACEHOLDER);
    else
        picture_draw(&canvas, x, top, ref->width, ref->height, &image->picture, TOOLBAR_HEIGHT, ref->multiply);
}

static void draw_inline_image(const struct run *run, const struct line *line, int top, int shift)
{
    const struct image_ref *ref = &page->images[run->image];
    const struct image *image = find_image(ref->url);
    int x = page_left + shift + run->x;
    int y = top + (line->height - ref->height) / 2;
    if (image && image->picture.pixels)
        picture_draw(&canvas, x, y, ref->width, ref->height, &image->picture, TOOLBAR_HEIGHT, ref->multiply);
}

static void draw_scrollbar(void)
{
    int total = page->height + CONTENT_MARGIN * 2;
    if (total <= view_height())
        return;
    int track = view_height() - 8;
    int thumb = track * view_height() / total;
    thumb = thumb < 30 ? 30 : thumb;
    int y = TOOLBAR_HEIGHT + 4 + (track - thumb) * scroll_y / max_scroll();
    ui_round_tint(&canvas, canvas.width - 10, y, 6, thumb, 3, 0x000000, 90);
}

static void draw_content(void)
{
    gfx_fill(&canvas, 0, TOOLBAR_HEIGHT, canvas.width, view_height(), page ? (uint32_t)page->background : 0xffffff);
    if (!page)
        return;
    int origin = TOOLBAR_HEIGHT + CONTENT_MARGIN - scroll_y;
    draw_boxes(origin);
    for (int i = 0; i < page->line_count; i++) {
        const struct line *line = &page->lines[i];
        int top = origin + line->y;
        if (top + line->height < TOOLBAR_HEIGHT || top >= canvas.height)
            continue;
        if (line->image >= 0)
            draw_image(line, top);
        else if (line->image == LINE_RULE)
            gfx_fill(&canvas, page_left, top + line->height / 2, page_width, 1, 0xe5e5ea);
        int shift = line_offset(page, line);
        for (int r = 0; r < line->run_count; r++) {
            const struct run *run = &page->runs[line->first_run + r];
            if (run->image >= 0)
                draw_inline_image(run, line, top, shift);
            else
                draw_run(run, line, top, shift);
        }
    }
    draw_scrollbar();
}

static void draw_status(void)
{
    status_visible = status[0] && (loading || uptime_ms() <= status_until);
    if (!status_visible)
        return;
    char text[200];
    str_copy(text, status, sizeof(text));
    text[ui_fit(&face_small, text, canvas.width / 2)] = 0;
    int w = ui_text_width(&face_small, text) + 20;
    int y = canvas.height - 30;
    ui_round_tint(&canvas, 8, y, w, 22, 7, 0xf6f6f8, 235);
    ui_round_frame(&canvas, 8, y, w, 22, 7, COLOR_BORDER);
    ui_text(&canvas, 18, y + 4, text, &face_small, 0x48484d);
}

static void present(void)
{
    draw_content();
    draw_toolbar();
    draw_status();
    win_present(window_id, canvas.pixels);
}

static void set_status(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vformat(status, sizeof(status), fmt, args);
    va_end(args);
    status_until = uptime_ms() + STATUS_MS;
}

static void show_progress(void *context, const char *message)
{
    (void)context;
    set_status("%s", message);
    present();
}

static int image_size(void *context, const char *url, int *width, int *height)
{
    (void)context;
    const struct image *image = find_image(url);
    if (!image)
        return 0;
    if (image->failed)
        return -1;
    *width = image->picture.natural_width;
    *height = image->picture.natural_height;
    return 1;
}

static struct page *build_page(bool styles)
{
    struct page_context context = { page_url, &sheet, !styles, false, image_size, 0 };
    return page_from_html(source, page_width, &context);
}

static void keep_field_values(struct page *next)
{
    if (!page || !next || page->field_count != next->field_count)
        return;
    for (int i = 0; i < next->field_count; i++) {
        str_copy(next->fields[i].value, page->fields[i].value, FIELD_VALUE_MAX);
        next->fields[i].checked = page->fields[i].checked;
    }
}

static bool decode_inline_svgs(void)
{
    bool decoded = false;
    for (int i = 0; i < page->image_count && image_count < MAX_IMAGES; i++) {
        const char *url = page->images[i].url;
        if (strncmp(url, "inline-svg:", 11) || find_image(url) || page->images[i].source < 0)
            continue;
        const char *start = page->text + page->images[i].source;
        const char *end = start;
        while (*end && strncmp(end, "</svg>", 6))
            end++;
        struct image *image = &images[image_count++];
        memset(image, 0, sizeof(*image));
        str_copy(image->url, url, sizeof(image->url));
        image->failed = !*end || !picture_decode(&image->picture, start, (size_t)(end + 6 - start), page_width);
        decoded = true;
    }
    return decoded;
}

static void relayout(void)
{
    layout_stale = false;
    last_layout = uptime_ms();
    if (!source)
        return;
    struct page *next = build_page(!ignore_styles);
    if (next && !ignore_styles && next->text_length * 4 < plain_text_length) {
        ignore_styles = true;
        page_free(next);
        next = build_page(false);
    }
    if (!next)
        return;
    if (!fields_from_dom)
        keep_field_values(next);
    page_free(page);
    page = next;
    if (decode_inline_svgs()) {
        struct page *sized = build_page(!ignore_styles);
        if (sized) {
            if (!fields_from_dom)
                keep_field_values(sized);
            page_free(page);
            page = sized;
        }
    }
    if (focused >= page->field_count)
        focused = -1;
    scroll_by(0);
}

static void clear_images(void)
{
    for (int i = 0; i < image_count; i++)
        free(images[i].picture.pixels);
    image_count = 0;
    pending_count = 0;
    pending_next = 0;
}

static void queue_resource(const char *url)
{
    for (int i = 0; i < pending_count; i++)
        if (!strcmp(pending[i], url))
            return;
    if (pending_count < MAX_IMAGES + STYLESHEETS_MAX && (!strncmp(url, "http://", 7) || !strncmp(url, "https://", 8)))
        str_copy(pending[pending_count++], url, URL_MAX);
}

static void queue_resources(void)
{
    for (int i = 0; i < page->stylesheet_count; i++)
        queue_resource(page->stylesheets[i]);
    stylesheet_count = pending_count;
    for (int i = 0; i < page->image_count; i++)
        queue_resource(page->images[i].url);
    loading = pending_count > 0;
}

static void reset_page(void)
{
    clear_images();
    page_free(page);
    page = 0;
    focused = -1;
    scroll_y = 0;
}


static void script_progress_status(const char *message)
{
    set_status("%s", message);
    present();
}

static void set_source(char *html, const char *url)
{
    script_stop();
    free(source);
    source = html;
    str_copy(page_url, url, sizeof(page_url));
    css_clear(&sheet);
    css_variables_reset();
    css_set_viewport(page_width + CONTENT_MARGIN * 2 + 12);
    sheet.viewport_width = page_width + CONTENT_MARGIN * 2 + 12;
    ignore_styles = false;
    reset_page();
    struct page *plain = build_page(false);
    plain_text_length = plain ? plain->text_length : 0;
    page_free(plain);
    relayout();
    if (page)
        queue_resources();
    if (source && (!strncmp(url, "http://", 7) || !strncmp(url, "https://", 8))) {
        present();
        char *scripted = script_start(source, url, script_progress_status);
        if (scripted) {
            free(source);
            source = scripted;
            fields_from_dom = true;
            relayout();
            fields_from_dom = false;
            for (int i = 0; page && i < page->image_count; i++)
                queue_resource(page->images[i].url);
            if (pending_next < pending_count)
                loading = true;
        }
    }
}

static void show_html(const char *html, const char *url)
{
    size_t length = strlen(html);
    char *copy = malloc(length + 1);
    if (!copy)
        return;
    memcpy(copy, html, length + 1);
    set_source(copy, url);
}

static void show_error(const char *url, const char *error)
{
    char html[URL_MAX + 512];
    format(html, sizeof(html),
           "<h1>This page could not load</h1><p>%s</p><p>Address: %s</p>"
           "<p><a href=\"" HOME_URL "\">Go to the start page</a></p>",
           error, url);
    show_html(html, HOME_URL);
}

static void show_text(char *text)
{
    script_stop();
    free(source);
    source = 0;
    reset_page();
    page = page_from_text(text, page_width, false);
    free(text);
}

static void finish_load(const struct http_result *result, uint64_t started)
{
    uint64_t elapsed = uptime_ms() - started;
    const char *title = page && page->title[0] ? page->title : result->url;
    set_status("%s  \xc2\xb7  %u KB in %lu.%lu s", title, (unsigned)(result->body_length / 1024), elapsed / 1000,
               elapsed / 100 % 10);
}

static void save_package(const struct http_result *result)
{
    struct fli_package package;
    const char *error;
    if (!fli_parse(result->body, result->body_length, &package, &error)) {
        show_error(result->url, error);
        return;
    }
    struct flint_sysinfo info;
    sysinfo(&info);
    char name[FLINT_NAME_MAX];
    format(name, sizeof(name), "%s%s.fli", info.disk_mounted ? "disk/" : "", package.info.name);
    int fd = open(name, FLINT_O_CREATE);
    bool ok = fd >= 0 && write(fd, result->body, result->body_length) == (long)result->body_length;
    if (fd >= 0)
        ok = close(fd) == 0 && ok;
    if (!ok || open_file(name) < 0) {
        show_error(result->url, "The app could not be saved.");
        return;
    }
    char page_text[FLINT_NAME_MAX + 64];
    format(page_text, sizeof(page_text), "<h1>App downloaded</h1><p>Saved as %s</p>", name);
    show_html(page_text, result->url);
}

static void load(const char *url, const char *form_body)
{
    str_copy(current_url, url, sizeof(current_url));
    editing = false;
    if (!strcmp(url, HOME_URL)) {
        show_html(home_page, HOME_URL);
        return;
    }
    uint64_t started = uptime_ms();
    loading = true;
    pending_count = 0;
    set_status("Loading %s", url);
    present();
    struct http_result result;
    bool ok = http_request(url, form_body, &result, show_progress, 0);
    loading = false;
    if (!ok) {
        if (strcmp(result.error, "stopped")) {
            show_error(url, result.error);
            set_status("Failed: %s", result.error);
        } else {
            set_status("Stopped");
        }
        return;
    }
    str_copy(current_url, result.url, sizeof(current_url));
    const char *type = result.content_type;
    if (result.status == 200 && fli_detect(result.body, result.body_length)) {
        save_package(&result);
    } else if (!strncmp(type, "text/html", 9) || !strncmp(type, "application/xhtml", 17)) {
        set_source(result.body, result.url);
        result.body = 0;
    } else if (!strncmp(type, "text/", 5)) {
        show_text(result.body);
        result.body = 0;
    } else if (!strncmp(type, "image/", 6)) {
        char wrapper[URL_MAX + 64];
        format(wrapper, sizeof(wrapper), "<img src=\"%s\" alt=\"image\">", result.url);
        show_html(wrapper, result.url);
    } else {
        show_error(result.url, "This file is not a page or an image, so the browser cannot show it.");
    }
    finish_load(&result, started);
    http_result_free(&result);
}

static void push_history(char stack[][URL_MAX], int *count, const char *url)
{
    if (*count == HISTORY_MAX) {
        memmove(stack[0], stack[1], sizeof(stack[0]) * (HISTORY_MAX - 1));
        (*count)--;
    }
    str_copy(stack[(*count)++], url, URL_MAX);
}

static void navigate_with(const char *url, const char *form_body)
{
    push_history(back_stack, &back_count, current_url);
    forward_count = 0;
    load(url, form_body);
}

static void navigate(const char *url)
{
    navigate_with(url, 0);
}

static void go_back(void)
{
    if (!back_count)
        return;
    char previous[URL_MAX];
    str_copy(previous, back_stack[--back_count], sizeof(previous));
    push_history(forward_stack, &forward_count, current_url);
    load(previous, 0);
}

static void go_forward(void)
{
    if (!forward_count)
        return;
    char next[URL_MAX];
    str_copy(next, forward_stack[--forward_count], sizeof(next));
    push_history(back_stack, &back_count, current_url);
    load(next, 0);
}

static void load_image(const char *url, const struct http_result *result)
{
    if (image_count == MAX_IMAGES)
        return;
    struct image *image = &images[image_count++];
    memset(image, 0, sizeof(*image));
    str_copy(image->url, url, sizeof(image->url));
    image->failed = result->status != 200 ||
                    !picture_decode(&image->picture, result->body, result->body_length, page_width);
}

static void load_next_resource(void)
{
    const char *url = pending[pending_next];
    bool stylesheet = pending_next < stylesheet_count;
    set_status("Loading %s %d of %d", stylesheet ? "style" : "image", pending_next + 1, pending_count);
    present();
    struct http_result result;
    bool fetched = http_fetch(url, &result, 0, 0);
    if (!fetched && !strcmp(result.error, "stopped")) {
        loading = false;
        set_status("Stopped");
        return;
    }
    pending_next++;
    if (stylesheet) {
        if (fetched && result.status == 200)
            css_parse(&sheet, result.body, result.body_length);
    } else {
        load_image(url, fetched ? &result : &(struct http_result){ 0 });
    }
    if (fetched)
        http_result_free(&result);
    layout_stale = true;
    bool done = pending_next == pending_count;
    if (pending_next == stylesheet_count || done || uptime_ms() - last_layout > RELAYOUT_MS)
        relayout();
    if (done) {
        loading = false;
        set_status("%s", page && page->title[0] ? page->title : current_url);
    }
}

static void start_editing(const char *initial)
{
    editing = true;
    focused = -1;
    str_copy(address, initial, sizeof(address));
    address_length = (int)strlen(address);
}

static void submit_address(void)
{
    if (address_length)
        navigate(address);
}

static void append_encoded(char *out, size_t size, size_t *used, const char *text)
{
    static const char hex[] = "0123456789ABCDEF";
    for (; *text && *used + 4 < size; text++) {
        unsigned char c = (unsigned char)*text;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            out[(*used)++] = (char)c;
        } else if (c == ' ') {
            out[(*used)++] = '+';
        } else {
            out[(*used)++] = '%';
            out[(*used)++] = hex[c >> 4];
            out[(*used)++] = hex[c & 15];
        }
    }
    out[*used] = 0;
}

static bool field_submitted(const struct field *field, int index, int submitter)
{
    switch (field->type) {
    case FIELD_CHECKBOX:
    case FIELD_RADIO:
        return field->checked;
    case FIELD_SUBMIT:
        return index == submitter;
    default:
        return true;
    }
}

static void sync_fields(void)
{
    if (!page || !script_active())
        return;
    for (int i = 0; i < page->field_count; i++)
        if (page->fields[i].node >= 0)
            script_set_field(page->fields[i].node, page->fields[i].value, page->fields[i].checked);
}

static bool script_update(void)
{
    if (!script_active())
        return false;
    bool changed = false;
    char message[256];
    if (script_take_alert(message, sizeof(message))) {
        set_status("Page says: %s", message);
        status_until = uptime_ms() + 6000;
        changed = true;
    }
    char *html = script_take_html();
    if (html && page) {
        int focus_node = focused >= 0 && focused < page->field_count ? page->fields[focused].node : -1;
        free(source);
        source = html;
        fields_from_dom = true;
        relayout();
        fields_from_dom = false;
        focused = -1;
        for (int i = 0; focus_node >= 0 && page && i < page->field_count; i++)
            if (page->fields[i].node == focus_node)
                focused = i;
        for (int i = 0; page && i < page->image_count; i++)
            queue_resource(page->images[i].url);
        if (pending_next < pending_count)
            loading = true;
        changed = true;
    } else {
        free(html);
    }
    char target[URL_MAX];
    if (script_take_navigation(target, sizeof(target))) {
        if (!strcmp(target, "flint:back"))
            go_back();
        else
            navigate(target);
        changed = true;
    }
    return changed;
}

static bool script_allows(int node, const char *type)
{
    if (node < 0 || !script_active())
        return true;
    sync_fields();
    return script_event(node, type);
}

static void submit_form(int form, int submitter)
{
    if (form < 0 || form >= page->form_count)
        return;
    if (!script_allows(page->forms[form].node, "submit")) {
        script_update();
        return;
    }
    char query[URL_MAX];
    size_t used = 0;
    query[0] = 0;
    for (int i = 0; i < page->field_count; i++) {
        const struct field *field = &page->fields[i];
        if (field->form != form || !field->name[0] || !field_submitted(field, i, submitter))
            continue;
        if (used && used + 1 < sizeof(query))
            query[used++] = '&';
        append_encoded(query, sizeof(query), &used, field->name);
        if (used + 1 < sizeof(query))
            query[used++] = '=';
        append_encoded(query, sizeof(query), &used, field->value);
    }
    const struct form *target = &page->forms[form];
    focused = -1;
    char action[URL_MAX];
    str_copy(action, target->action, sizeof(action));
    if (target->post) {
        navigate_with(action, query);
        return;
    }
    char *mark = action;
    while (*mark && *mark != '?')
        mark++;
    format(mark, sizeof(action) - (size_t)(mark - action), "?%s", query);
    navigate(action);
}

static bool text_field(int index)
{
    return index >= 0 && (page->fields[index].type == FIELD_TEXT || page->fields[index].type == FIELD_PASSWORD);
}

static void focus_next_field(void)
{
    for (int step = 1; step <= page->field_count; step++) {
        int index = (focused + step) % page->field_count;
        if (text_field(index)) {
            focused = index;
            return;
        }
    }
}

static void delete_last_character(char *text)
{
    size_t length = strlen(text);
    while (length && ((unsigned char)text[length - 1] & 0xc0) == 0x80)
        length--;
    if (length)
        length--;
    text[length] = 0;
}

static void field_key(int key)
{
    struct field *field = &page->fields[focused];
    size_t length = strlen(field->value);
    if (key == '\n') {
        int node = field->node;
        if (node >= 0 && script_active()) {
            sync_fields();
            script_event(node, "keydown");
            script_update();
            if (!page || focused < 0)
                return;
            field = &page->fields[focused];
        }
        submit_form(field->form, -1);
        return;
    }
    else if (key == 27)
        focused = -1;
    else if (key == '\t')
        focus_next_field();
    else if (key == '\b')
        delete_last_character(field->value);
    else if (key >= ' ' && key < 127 && length + 1 < FIELD_VALUE_MAX) {
        field->value[length] = (char)key;
        field->value[length + 1] = 0;
    }
    if ((key == '\b' || (key >= ' ' && key < 127)) && field->node >= 0 && script_active()) {
        int node = field->node;
        sync_fields();
        script_event(node, "input");
        script_event(node, "keyup");
        script_update();
    }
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

static bool is_scroll_key(int key)
{
    return key == KEY_UP || key == KEY_DOWN || key == KEY_PAGE_UP || key == KEY_PAGE_DOWN || key == ' ' ||
           key == KEY_HOME || key == KEY_END;
}

static bool scroll_key(int key)
{
    int page_size = view_height() - 60;
    switch (key) {
    case KEY_UP:
        scroll_by(-40);
        return true;
    case KEY_DOWN:
        scroll_by(40);
        return true;
    case KEY_PAGE_UP:
        scroll_by(-page_size);
        return true;
    case KEY_PAGE_DOWN:
    case ' ':
        scroll_by(page_size);
        return true;
    case KEY_HOME:
        scroll_by(-(1 << 30));
        return true;
    case KEY_END:
        scroll_by(1 << 30);
        return true;
    default:
        return false;
    }
}

static void page_key(int key)
{
    if (scroll_key(key))
        return;
    if (key == '\b')
        go_back();
    else if (key == '/')
        start_editing("");
    else if (key == '\t' && page)
        focus_next_field();
}

static const struct run *run_at(const struct line *line, int x)
{
    int position = x - page_left - line_offset(page, line);
    for (int r = 0; r < line->run_count; r++) {
        const struct run *run = &page->runs[line->first_run + r];
        if (position >= run->x && position < run->x + run->width)
            return run;
    }
    return 0;
}

static bool image_hit(const struct line *line, int x)
{
    if (line->image < 0)
        return false;
    const struct image_ref *image = &page->images[line->image];
    int position = x - page_left - line_offset(page, line);
    return position >= image->x && position < image->x + image->width;
}

static const struct line *line_at(int x, int y)
{
    if (!page || y < TOOLBAR_HEIGHT)
        return 0;
    int position = y - TOOLBAR_HEIGHT - CONTENT_MARGIN + scroll_y;
    const struct line *fallback = 0;
    for (int i = 0; i < page->line_count; i++) {
        const struct line *line = &page->lines[i];
        if (position < line->y || position >= line->y + line->height)
            continue;
        if (run_at(line, x) || image_hit(line, x))
            return line;
        fallback = fallback ? fallback : line;
    }
    return fallback;
}

static void click_field(int index)
{
    struct field *field = &page->fields[index];
    int node = field->node;
    if (text_field(index)) {
        focused = index;
        if (node >= 0 && script_active()) {
            script_allows(node, "click");
            script_update();
        }
    } else if (field->type == FIELD_BUTTON) {
        script_allows(node, "click");
        script_update();
    } else if (field->type == FIELD_SUBMIT) {
        int form = field->form;
        bool allowed = script_allows(node, "click");
        script_update();
        if (allowed && page && index < page->field_count)
            submit_form(form, index);
    } else if (field->type == FIELD_CHECKBOX || field->type == FIELD_RADIO) {
        if (field->type == FIELD_CHECKBOX) {
            field->checked = !field->checked;
        } else {
            for (int i = 0; i < page->field_count; i++)
                if (page->fields[i].type == FIELD_RADIO && page->fields[i].form == field->form &&
                    !strcmp(page->fields[i].name, field->name))
                    page->fields[i].checked = false;
            field->checked = true;
        }
        if (node >= 0 && script_active()) {
            script_allows(node, "click");
            script_event(node, "input");
            script_event(node, "change");
            script_update();
        }
    } else if (field->type == FIELD_SELECT && node >= 0 && script_active()) {
        script_allows(node, "click");
        script_update();
    }
}

static bool script_link(const char *link)
{
    if (strncmp(link, "flint-js:", 9))
        return false;
    bool wrap = !strncmp(link + 9, "wrap:", 5);
    int node = (int)strtol(link + 9 + 5 + (wrap ? 0 : 1), 0, 10);
    bool allowed = script_allows(node, "click");
    char href[URL_MAX];
    if (allowed && !wrap && script_link_href(node, href, sizeof(href))) {
        if (!strncmp(href, "javascript:", 11))
            script_run_url(href + 11);
        else
            navigate(href);
    }
    script_update();
    return true;
}

static void click_toolbar(int x, int y)
{
    for (int tool = 0; tool < TOOL_COUNT; tool++) {
        if (x < tool_x(tool) || x >= tool_x(tool) + 30 || y < TAB_HEIGHT + 8 || y >= TAB_HEIGHT + 38)
            continue;
        if (tool == TOOL_BACK)
            go_back();
        else if (tool == TOOL_FORWARD)
            go_forward();
        else if (tool == TOOL_RELOAD)
            load(current_url, 0);
        else
            navigate(HOME_URL);
        return;
    }
    if (x >= address_left() && x < address_left() + address_width())
        start_editing(strcmp(current_url, HOME_URL) ? current_url : "");
}

static void save_tab(int index)
{
    struct tab *t = &tabs[index];
    str_copy(t->url, current_url, sizeof(t->url));
    current_title(t->title, sizeof(t->title));
    t->scroll = scroll_y;
    t->back_count = back_count;
    t->forward_count = forward_count;
    memcpy(tab_back[index], back_stack, sizeof(back_stack));
    memcpy(tab_forward[index], forward_stack, sizeof(forward_stack));
}

static void open_tab(int index)
{
    struct tab *t = &tabs[index];
    active_tab = index;
    back_count = t->back_count;
    forward_count = t->forward_count;
    memcpy(back_stack, tab_back[index], sizeof(back_stack));
    memcpy(forward_stack, tab_forward[index], sizeof(forward_stack));
    load(t->url[0] ? t->url : HOME_URL, 0);
    scroll_y = 0;
    scroll_by(t->scroll);
    if (!strcmp(current_url, HOME_URL))
        start_editing("");
}

static void new_tab(void)
{
    if (tab_count >= TABS_MAX)
        return;
    save_tab(active_tab);
    memset(&tabs[tab_count], 0, sizeof(tabs[tab_count]));
    str_copy(tabs[tab_count].url, HOME_URL, sizeof(tabs[tab_count].url));
    tab_count++;
    open_tab(tab_count - 1);
}

static void close_tab(int index)
{
    if (tab_count == 1) {
        memset(&tabs[0], 0, sizeof(tabs[0]));
        str_copy(tabs[0].url, HOME_URL, sizeof(tabs[0].url));
        open_tab(0);
        return;
    }
    save_tab(active_tab);
    int keep = active_tab;
    for (int i = index; i + 1 < tab_count; i++) {
        tabs[i] = tabs[i + 1];
        memcpy(tab_back[i], tab_back[i + 1], sizeof(tab_back[i]));
        memcpy(tab_forward[i], tab_forward[i + 1], sizeof(tab_forward[i]));
    }
    tab_count--;
    if (index == keep) {
        open_tab(index < tab_count ? index : tab_count - 1);
    } else {
        active_tab = keep > index ? keep - 1 : keep;
    }
}

static void click_tabs(int x)
{
    int width = tab_width();
    int index = (x - 8) / width;
    if (x >= 8 && index < tab_count) {
        int left = 8 + index * width;
        if (x >= left + width - 28) {
            close_tab(index);
        } else if (index != active_tab) {
            save_tab(active_tab);
            open_tab(index);
        }
        return;
    }
    int plus = 8 + tab_count * width;
    if (x >= plus && x < plus + 30)
        new_tab();
}

static void click(int x, int y)
{
    if (y < TAB_HEIGHT) {
        click_tabs(x);
        return;
    }
    if (y < TOOLBAR_HEIGHT) {
        click_toolbar(x, y);
        return;
    }
    editing = false;
    focused = -1;
    const struct line *line = line_at(x, y);
    if (!line)
        return;
    const struct run *run = run_at(line, x);
    if (run && run->field >= 0) {
        click_field(run->field);
        return;
    }
    const char *link = run ? page_link(page, run->link) : 0;
    if (!link && line->image >= 0)
        link = page_link(page, page->images[line->image].link);
    if (link && script_link(link))
        return;
    if (link && !strncmp(link, "javascript:", 11)) {
        script_run_url(link + 11);
        script_update();
        return;
    }
    if (link)
        navigate(link);
}

static void handle_key(int key)
{
    if (editing)
        edit_key(key);
    else if (focused >= 0 && page)
        field_key(key);
    else
        page_key(key);
}

static const char *image_url_at(int x, int y)
{
    const struct line *line = line_at(x, y);
    if (!line)
        return 0;
    const struct run *run = run_at(line, x);
    if (run && run->image >= 0)
        return page->images[run->image].url;
    if (image_hit(line, x))
        return page->images[line->image].url;
    return 0;
}

static const char *image_extension(const char *data, size_t length)
{
    const unsigned char *bytes = (const unsigned char *)data;
    if (length > 8 && bytes[0] == 0x89 && bytes[1] == 'P')
        return ".png";
    if (length > 3 && bytes[0] == 0xff && bytes[1] == 0xd8)
        return ".jpg";
    if (length > 6 && !strncmp(data, "GIF8", 4))
        return ".gif";
    if (length > 12 && !strncmp(data, "RIFF", 4) && !strncmp(data + 8, "WEBP", 4))
        return ".webp";
    if (length > 2 && bytes[0] == 'B' && bytes[1] == 'M')
        return ".bmp";
    return ".svg";
}

static void image_name(const char *url, const char *extension, char *out, size_t size)
{
    const char *start = url;
    const char *end = url;
    for (const char *p = url; *p && *p != '?' && *p != '#'; p++) {
        if (*p == '/')
            start = p + 1;
        end = p + 1;
    }
    char base[40];
    size_t used = 0;
    for (const char *p = start; p < end && used + 1 < sizeof(base); p++) {
        char c = *p;
        bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (c == '.')
            break;
        base[used++] = keep ? c : '-';
    }
    base[used] = 0;
    struct flint_sysinfo info;
    sysinfo(&info);
    format(out, size, "%s%s%s", info.disk_mounted ? "disk/" : "", used ? base : "picture", extension);
}

static void save_image(int x, int y)
{
    const char *url = image_url_at(x, y);
    if (!url) {
        set_status("Right-click a picture to save it");
        return;
    }
    set_status("Saving picture...");
    present();
    struct http_result result;
    if (!http_fetch(url, &result, 0, 0)) {
        set_status("Could not save: %s", result.error);
        return;
    }
    char name[FLINT_NAME_MAX];
    image_name(url, image_extension(result.body, result.body_length), name, sizeof(name));
    int fd = result.status == 200 ? open(name, FLINT_O_CREATE) : -1;
    bool ok = fd >= 0 && write(fd, result.body, result.body_length) == (long)result.body_length;
    if (fd >= 0)
        close(fd);
    http_result_free(&result);
    if (ok)
        set_status("Saved %s, pick it in Settings > Account", name);
    else
        set_status("Could not save the picture");
}

static void handle_event(const struct flint_event *event)
{
    if (event->type == EVENT_CLOSE) {
        win_destroy(window_id);
        exit(0);
    }
    if (event->type == EVENT_KEY) {
        handle_key(event->key);
    } else if (event->type == EVENT_MOUSE) {
        if (event->wheel)
            scroll_by(event->wheel * 60);
        bool pressed = (event->buttons & MOUSE_LEFT) && !(buttons_down & MOUSE_LEFT);
        bool right = (event->buttons & MOUSE_RIGHT) && !(buttons_down & MOUSE_RIGHT);
        buttons_down = event->buttons;
        if (pressed)
            click(event->x, event->y);
        else if (right)
            save_image(event->x, event->y);
    }
}

static bool scrolls_only(const struct flint_event *event)
{
    if (event->type == EVENT_MOUSE)
        return !((event->buttons & MOUSE_LEFT) && !(buttons_down & MOUSE_LEFT));
    return event->type == EVENT_KEY && !editing && focused < 0 && is_scroll_key(event->key);
}

static bool while_waiting(void *context)
{
    (void)context;
    bool keep_going = true;
    bool changed = false;
    struct flint_event event;
    while (win_poll(window_id, &event) > 0) {
        if (event.type == EVENT_CLOSE) {
            win_destroy(window_id);
            exit(0);
        }
        if (scrolls_only(&event)) {
            handle_event(&event);
            changed = true;
        } else if (queued_count < QUEUE_MAX) {
            queued[queued_count++] = event;
            if (event.type != EVENT_KEY || event.key == 27)
                keep_going = false;
        }
    }
    if (changed)
        present();
    return keep_going;
}

static void handle_queued(void)
{
    while (queued_count) {
        struct flint_event event = queued[0];
        memmove(queued, queued + 1, sizeof(queued[0]) * (size_t)--queued_count);
        handle_event(&event);
    }
}

int main(int argc, char **argv)
{
    struct flint_fb_info screen;
    fb_info(&screen);
    int width = (int)screen.width - 40 < 1400 ? (int)screen.width - 40 : 1400;
    int height = (int)screen.height - 180 < 760 ? (int)screen.height - 180 : 760;
    canvas = (struct surface){ malloc((size_t)width * height * 4), width, height, width };
    window_id = win_create("browser", width, height);
    if (!canvas.pixels || window_id < 0) {
        puts("browser: cannot open a window");
        return 1;
    }
    page_width = width - CONTENT_MARGIN * 2 - 12;
    page_left = CONTENT_MARGIN;
    http_set_idle(while_waiting, 0);
    fallback_install();
    str_copy(tabs[0].url, HOME_URL, sizeof(tabs[0].url));
    load(HOME_URL, 0);
    if (argc > 1)
        navigate(argv[1]);
    else
        start_editing("");
    present();
    for (;;) {
        handle_queued();
        struct flint_event event;
        bool changed = false;
        while (win_poll(window_id, &event) > 0) {
            handle_event(&event);
            changed = true;
        }
        if (changed) {
            present();
        } else if (loading && pending_next < pending_count) {
            load_next_resource();
            present();
        } else {
            if (layout_stale)
                relayout();
            if (script_active() && uptime_ms() - last_script_tick >= SCRIPT_TICK_MS) {
                last_script_tick = uptime_ms();
                sync_fields();
                script_tick();
                if (script_update() && page)
                    present();
            }
            if (status_visible && !loading && uptime_ms() > status_until)
                present();
            sleep_ms(15);
        }
    }
}
