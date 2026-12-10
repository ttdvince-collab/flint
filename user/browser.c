#include "stb.h"

#include "html.h"
#include "http.h"

#define TOOLBAR_HEIGHT 36
#define STATUS_HEIGHT 22
#define LINE_HEIGHT PAGE_LINE_HEIGHT
#define MARGIN 14
#define SCROLLBAR_WIDTH 8
#define HISTORY_MAX 32
#define MAX_IMAGES 80
#define MAX_IMAGE_PIXELS (6 * 1024 * 1024)
#define RELAYOUT_MS 400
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
#define COLOR_FOCUS 0x2563eb
#define COLOR_PLACEHOLDER 0xe5e7eb

struct button {
    const char *label;
    int x;
    int w;
};

struct image {
    char url[URL_MAX];
    uint32_t *pixels;
    int width;
    int height;
    int natural_width;
    int natural_height;
    bool failed;
};

static const char home_page[] =
    "<html><head><title>flint browser</title></head><body>"
    "<h1>flint browser</h1>"
    "<p>A small web browser that runs on the flint kernel. It speaks HTTP and HTTPS with real certificate checks, "
    "unpacks gzip, follows redirects and links, shows PNG, JPEG, GIF and BMP images, fills in and submits forms, "
    "and uses page stylesheets to hide what a site hides. It does not run JavaScript.</p>"
    "<h2>Search</h2>"
    "<form action=\"https://en.wikipedia.org/w/index.php\"><input name=\"search\" size=\"40\" "
    "placeholder=\"Search Wikipedia\"> <input type=\"submit\" value=\"Search\"></form>"
    "<form action=\"https://html.duckduckgo.com/html/\" method=\"post\"><input name=\"q\" size=\"40\" "
    "placeholder=\"Search the web with DuckDuckGo\"> <input type=\"submit\" value=\"Search\"></form>"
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
    "<li>Click a text box to type in it, Enter submits, Tab moves to the next box, Escape leaves it.</li>"
    "<li>Arrows, Page Up, Page Down, Home, End, space and the mouse wheel scroll.</li>"
    "<li>Backspace goes back. Click links and images with links to follow them.</li>"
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
static int focused = -1;
static int scroll_line;
static char status[200] = "ready";
static char history[HISTORY_MAX][URL_MAX];
static int history_count;
static int columns;
static int visible_lines;
static struct button buttons[3];
static struct css sheet;
static bool ignore_styles;
static int plain_text_length;
static struct image images[MAX_IMAGES];
static int image_count;
static char pending[MAX_IMAGES + 4][URL_MAX];
static int pending_count;
static int pending_next;
static int stylesheet_count;
static bool layout_stale;
static uint64_t last_layout;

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

static void draw_clipped(int x, int y, const char *text, int fit, uint32_t color, bool tail)
{
    int length = (int)strlen(text);
    const char *shown = tail && length > fit ? text + length - fit : text;
    char clipped[URL_MAX];
    str_copy(clipped, shown, (size_t)(fit > 0 ? (fit < URL_MAX - 1 ? fit + 1 : URL_MAX) : 1));
    gfx_text(&canvas, x, y, clipped, color, 1);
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
    gfx_frame(&canvas, left, 6, width, 24, editing ? COLOR_FOCUS : COLOR_BORDER);
    int fit = (width - 12) / FONT_WIDTH - 1;
    draw_clipped(left + 6, 10, editing ? address : current_url, fit, COLOR_TEXT, editing);
    if (editing) {
        int shown = address_length < fit ? address_length : fit;
        gfx_fill(&canvas, left + 6 + shown * FONT_WIDTH, 10, 2, FONT_HEIGHT, COLOR_FOCUS);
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

static void draw_text_field(const struct run *run, const struct field *field, int x, int y)
{
    int width = run->length * FONT_WIDTH;
    bool active = focused == run->field;
    gfx_fill(&canvas, x, y - 1, width, FONT_HEIGHT + 2, 0xffffff);
    gfx_frame(&canvas, x, y - 1, width, FONT_HEIGHT + 2, active ? COLOR_FOCUS : COLOR_BORDER);
    char shown[FIELD_VALUE_MAX];
    str_copy(shown, field->value, sizeof(shown));
    if (field->type == FIELD_PASSWORD)
        for (char *c = shown; *c; c++)
            *c = '*';
    int fit = run->length - 2;
    if (!shown[0] && !active)
        draw_clipped(x + 4, y, field->placeholder, fit, COLOR_BORDER, false);
    else
        draw_clipped(x + 4, y, shown, fit, COLOR_TEXT, true);
    if (active) {
        int length = (int)strlen(shown);
        int caret = length < fit ? length : fit;
        gfx_fill(&canvas, x + 4 + caret * FONT_WIDTH, y, 2, FONT_HEIGHT, COLOR_FOCUS);
    }
}

static void draw_field(const struct run *run, int x, int y)
{
    const struct field *field = &page->fields[run->field];
    if (run->style & STYLE_FIELD) {
        draw_text_field(run, field, x, y);
    } else if (run->style & STYLE_CHECK) {
        bool radio = field->type == FIELD_RADIO;
        char mark[4] = { radio ? '(' : '[', field->checked ? (radio ? '*' : 'x') : ' ', radio ? ')' : ']', 0 };
        gfx_text(&canvas, x, y, mark, COLOR_TEXT, 1);
    } else if (run->style & STYLE_BUTTON) {
        int width = run->length * FONT_WIDTH;
        gfx_fill(&canvas, x, y - 1, width, FONT_HEIGHT + 2, COLOR_BUTTON);
        gfx_frame(&canvas, x, y - 1, width, FONT_HEIGHT + 2, COLOR_BORDER);
        char label[80];
        str_copy(label, page->text + run->text + 1, (size_t)(run->length - 1 > 0 ? run->length - 1 : 1));
        gfx_text(&canvas, x + FONT_WIDTH, y, label, COLOR_TEXT, 1);
    }
}

static void draw_run(const struct run *run, int y)
{
    int x = MARGIN + run->column * FONT_WIDTH;
    if (run->field >= 0 && (run->style & (STYLE_FIELD | STYLE_CHECK | STYLE_BUTTON))) {
        draw_field(run, x, y);
        return;
    }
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

static struct image *find_image(const char *url)
{
    for (int i = 0; i < image_count; i++)
        if (!strcmp(images[i].url, url))
            return &images[i];
    return 0;
}

static void draw_image_strip(const struct line *line, int y)
{
    const struct image_ref *ref = &page->images[line->image];
    const struct image *image = find_image(ref->url);
    int x = MARGIN + ref->column * FONT_WIDTH;
    int first = line->image_row * LINE_HEIGHT;
    int last = first + LINE_HEIGHT < ref->height ? first + LINE_HEIGHT : ref->height;
    if (!image || !image->pixels) {
        gfx_fill(&canvas, x, y, ref->width, last - first, COLOR_PLACEHOLDER);
        return;
    }
    for (int row = first; row < last; row++) {
        const uint32_t *source_row = image->pixels + (size_t)(row * image->height / ref->height) * image->width;
        uint32_t *dest = canvas.pixels + (size_t)(y + row - first) * canvas.pitch + x;
        int width = x + ref->width <= canvas.width - SCROLLBAR_WIDTH - 4 ? ref->width
                                                                         : canvas.width - SCROLLBAR_WIDTH - 4 - x;
        for (int column = 0; column < width; column++)
            dest[column] = source_row[column * image->width / ref->width];
    }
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
        int y = top + 6 + i * LINE_HEIGHT;
        if (line->image >= 0)
            draw_image_strip(line, y);
        for (int r = 0; r < line->run_count; r++)
            draw_run(&page->runs[line->first_run + r], y);
    }
    if (page->line_count > visible_lines) {
        int track_x = canvas.width - SCROLLBAR_WIDTH - 3;
        int thumb_h = height * visible_lines / page->line_count;
        thumb_h = thumb_h < 20 ? 20 : thumb_h;
        int thumb_y = top + (height - thumb_h) * scroll_line / (page->line_count - visible_lines);
        gfx_fill(&canvas, track_x, top, SCROLLBAR_WIDTH, height, 0xf3f4f6);
        gfx_fill(&canvas, track_x, thumb_y, SCROLLBAR_WIDTH, thumb_h, COLOR_BORDER);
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
    draw_clipped(8, top + 3, status, (canvas.width - position_width - 40) / FONT_WIDTH, 0x374151, false);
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

static int image_size(void *context, const char *url, int *width, int *height)
{
    (void)context;
    const struct image *image = find_image(url);
    if (!image)
        return 0;
    if (image->failed)
        return -1;
    *width = image->natural_width;
    *height = image->natural_height;
    return 1;
}

static struct page *build_page(bool styles)
{
    struct page_context context = { page_url, &sheet, !styles, image_size, 0 };
    return page_from_html(source, columns, &context);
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
    keep_field_values(next);
    page_free(page);
    page = next;
    if (focused >= page->field_count)
        focused = -1;
    int max = page->line_count > visible_lines ? page->line_count - visible_lines : 0;
    scroll_line = scroll_line > max ? max : scroll_line;
}

static void clear_images(void)
{
    for (int i = 0; i < image_count; i++)
        free(images[i].pixels);
    image_count = 0;
    pending_count = 0;
    pending_next = 0;
}

static void queue_resource(const char *url)
{
    for (int i = 0; i < pending_count; i++)
        if (!strcmp(pending[i], url))
            return;
    if (pending_count < MAX_IMAGES + 4 && (!strncmp(url, "http://", 7) || !strncmp(url, "https://", 8)))
        str_copy(pending[pending_count++], url, URL_MAX);
}

static void queue_resources(void)
{
    for (int i = 0; i < page->stylesheet_count; i++)
        queue_resource(page->stylesheets[i]);
    stylesheet_count = pending_count;
    for (int i = 0; i < page->image_count; i++)
        queue_resource(page->images[i].url);
}

static void set_source(char *html, const char *url)
{
    free(source);
    source = html;
    str_copy(page_url, url, sizeof(page_url));
    css_clear(&sheet);
    sheet.viewport_width = columns * FONT_WIDTH;
    ignore_styles = false;
    clear_images();
    page_free(page);
    page = 0;
    focused = -1;
    scroll_line = 0;
    struct page *plain = build_page(false);
    plain_text_length = plain ? plain->text_length : 0;
    page_free(plain);
    relayout();
    if (page)
        queue_resources();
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
    free(source);
    source = 0;
    clear_images();
    page_free(page);
    page = page_from_text(text, columns);
    focused = -1;
    scroll_line = 0;
    free(text);
}

static void load(const char *url, const char *form_body)
{
    str_copy(current_url, url, sizeof(current_url));
    editing = false;
    if (!strcmp(url, HOME_URL)) {
        show_html(home_page, HOME_URL);
        set_status("start page");
        return;
    }
    uint64_t started = uptime_ms();
    set_status("loading %s", url);
    present();
    struct http_result result;
    if (!http_request(url, form_body, &result, show_progress, 0)) {
        show_error(url, result.error);
        set_status("failed: %s", result.error);
        return;
    }
    str_copy(current_url, result.url, sizeof(current_url));
    const char *type = result.content_type;
    bool html = !strncmp(type, "text/html", 9) || !strncmp(type, "application/xhtml", 17);
    if (html) {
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
        show_error(result.url, "this file is not a page or an image, so the browser cannot show it");
    }
    uint64_t elapsed = uptime_ms() - started;
    const char *title = page && page->title[0] ? page->title : result.url;
    set_status("%s  (%d, %u KiB in %lu.%lus)", title, result.status, (unsigned)(result.body_length / 1024),
               elapsed / 1000, elapsed / 100 % 10);
    http_result_free(&result);
}

static void navigate_with(const char *url, const char *form_body)
{
    if (history_count == HISTORY_MAX) {
        memmove(history[0], history[1], sizeof(history[0]) * (HISTORY_MAX - 1));
        history_count--;
    }
    str_copy(history[history_count++], current_url, URL_MAX);
    load(url, form_body);
}

static void navigate(const char *url)
{
    navigate_with(url, 0);
}

static void go_back(void)
{
    if (!history_count)
        return;
    char previous[URL_MAX];
    str_copy(previous, history[--history_count], sizeof(previous));
    load(previous, 0);
}

static uint32_t blend_on_white(const uint8_t *rgba)
{
    uint32_t alpha = rgba[3];
    uint32_t r = (rgba[0] * alpha + 255 * (255 - alpha)) / 255;
    uint32_t g = (rgba[1] * alpha + 255 * (255 - alpha)) / 255;
    uint32_t b = (rgba[2] * alpha + 255 * (255 - alpha)) / 255;
    return r << 16 | g << 8 | b;
}

static uint32_t *shrink(const uint8_t *rgba, int width, int height, int out_width, int out_height)
{
    uint32_t *pixels = malloc((size_t)out_width * out_height * 4);
    if (!pixels)
        return 0;
    for (int y = 0; y < out_height; y++) {
        int y0 = y * height / out_height;
        int y1 = (y + 1) * height / out_height;
        y1 = y1 > y0 ? y1 : y0 + 1;
        for (int x = 0; x < out_width; x++) {
            int x0 = x * width / out_width;
            int x1 = (x + 1) * width / out_width;
            x1 = x1 > x0 ? x1 : x0 + 1;
            uint32_t sum[3] = { 0, 0, 0 };
            uint32_t count = 0;
            for (int sy = y0; sy < y1; sy++) {
                for (int sx = x0; sx < x1; sx++) {
                    uint32_t color = blend_on_white(rgba + ((size_t)sy * width + sx) * 4);
                    sum[0] += color >> 16;
                    sum[1] += (color >> 8) & 0xff;
                    sum[2] += color & 0xff;
                    count++;
                }
            }
            pixels[(size_t)y * out_width + x] = (sum[0] / count) << 16 | (sum[1] / count) << 8 | sum[2] / count;
        }
    }
    return pixels;
}

static void decode_image(struct image *image, const char *data, size_t length)
{
    int width, height, channels;
    if (!stbi_info_from_memory((const stbi_uc *)data, (int)length, &width, &height, &channels) ||
        (int64_t)width * height > MAX_IMAGE_PIXELS)
        return;
    stbi_uc *rgba = stbi_load_from_memory((const stbi_uc *)data, (int)length, &width, &height, &channels, 4);
    if (!rgba)
        return;
    int max_width = columns * FONT_WIDTH;
    int out_width = width > max_width ? max_width : width;
    int out_height = (int)((int64_t)height * out_width / width);
    image->pixels = shrink(rgba, width, height, out_width, out_height > 0 ? out_height : 1);
    stbi_image_free(rgba);
    if (!image->pixels)
        return;
    image->width = out_width;
    image->height = out_height > 0 ? out_height : 1;
    image->natural_width = width;
    image->natural_height = height;
    image->failed = false;
}

static void load_image(const char *url, const struct http_result *result)
{
    if (image_count == MAX_IMAGES)
        return;
    struct image *image = &images[image_count++];
    memset(image, 0, sizeof(*image));
    str_copy(image->url, url, sizeof(image->url));
    image->failed = true;
    if (result->status == 200)
        decode_image(image, result->body, result->body_length);
}

static void load_next_resource(void)
{
    const char *url = pending[pending_next];
    bool stylesheet = pending_next < stylesheet_count;
    set_status("loading %s %d of %d", stylesheet ? "style" : "image", pending_next + 1, pending_count);
    present();
    pending_next++;
    struct http_result result;
    bool fetched = http_fetch(url, &result, 0, 0);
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
    if (stylesheet || done || uptime_ms() - last_layout > RELAYOUT_MS)
        relayout();
    if (done)
        set_status("%s  (%d images)", page && page->title[0] ? page->title : current_url, image_count);
}

static void start_editing(const char *initial)
{
    editing = true;
    focused = -1;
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

static void submit_form(int form, int submitter)
{
    if (form < 0 || form >= page->form_count)
        return;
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
    if (target->post) {
        char action[URL_MAX];
        str_copy(action, target->action, sizeof(action));
        navigate_with(action, query);
        return;
    }
    char url[URL_MAX];
    str_copy(url, target->action, sizeof(url));
    char *mark = url;
    while (*mark && *mark != '?')
        mark++;
    format(mark, sizeof(url) - (size_t)(mark - url), "?%s", query);
    navigate(url);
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

static void field_key(int key)
{
    struct field *field = &page->fields[focused];
    size_t length = strlen(field->value);
    if (key == '\n')
        submit_form(field->form, -1);
    else if (key == 27)
        focused = -1;
    else if (key == '\t')
        focus_next_field();
    else if (key == '\b' && length)
        field->value[length - 1] = 0;
    else if (key >= ' ' && key < 127 && length + 1 < FIELD_VALUE_MAX) {
        field->value[length] = (char)key;
        field->value[length + 1] = 0;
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
    case '\t':
        if (page)
            focus_next_field();
        break;
    }
}

static const struct line *line_at(int y)
{
    if (!page || y < TOOLBAR_HEIGHT + 6)
        return 0;
    int index = scroll_line + (y - TOOLBAR_HEIGHT - 6) / LINE_HEIGHT;
    return index < page->line_count ? &page->lines[index] : 0;
}

static const struct run *run_at(const struct line *line, int x)
{
    int column = (x - MARGIN) / FONT_WIDTH;
    for (int r = 0; r < line->run_count; r++) {
        const struct run *run = &page->runs[line->first_run + r];
        if (column >= run->column && column < run->column + run->length)
            return run;
    }
    return 0;
}

static void click_field(int index)
{
    struct field *field = &page->fields[index];
    if (text_field(index)) {
        focused = index;
    } else if (field->type == FIELD_SUBMIT) {
        submit_form(field->form, index);
    } else if (field->type == FIELD_CHECKBOX) {
        field->checked = !field->checked;
    } else if (field->type == FIELD_RADIO) {
        for (int i = 0; i < page->field_count; i++)
            if (page->fields[i].type == FIELD_RADIO && page->fields[i].form == field->form &&
                !strcmp(page->fields[i].name, field->name))
                page->fields[i].checked = false;
        field->checked = true;
    }
}

static bool on_button(const struct button *button, int x, int y)
{
    return x >= button->x && x < button->x + button->w && y >= 6 && y < 30;
}

static void click_toolbar(int x, int y)
{
    if (on_button(&buttons[0], x, y))
        go_back();
    else if (on_button(&buttons[1], x, y))
        load(current_url, 0);
    else if (on_button(&buttons[2], x, y))
        editing ? submit_address() : load(current_url, 0);
    else if (x >= address_left() && x < address_left() + address_width())
        start_editing(current_url);
}

static void click(int x, int y)
{
    if (y < TOOLBAR_HEIGHT) {
        click_toolbar(x, y);
        return;
    }
    editing = false;
    focused = -1;
    const struct line *line = line_at(y);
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

static void handle_event(const struct flint_event *event, int *previous_buttons)
{
    if (event->type == EVENT_CLOSE) {
        win_destroy(window_id);
        exit(0);
    }
    if (event->type == EVENT_KEY) {
        handle_key(event->key);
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
    load(HOME_URL, 0);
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
        if (changed) {
            present();
        } else if (pending_next < pending_count) {
            load_next_resource();
            present();
        } else {
            if (layout_stale)
                relayout();
            sleep_ms(15);
        }
    }
}
