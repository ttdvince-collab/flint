#include "html.h"
#include "http.h"

#define COLUMNS 92
#define CELL ((ui_advance(&face_mono, ' ') + 32) >> 6)

static void show_progress(void *context, const char *message)
{
    (void)context;
    printf("\x1b[90mweb: %s\x1b[0m\n", message);
}

static const char *style_color(int style)
{
    if (style & STYLE_LINK)
        return "\x1b[94m";
    if (style & (STYLE_HEADING | STYLE_H1 | STYLE_H2))
        return "\x1b[93m";
    if (style & STYLE_BOLD)
        return "\x1b[97m";
    if (style & STYLE_CODE)
        return "\x1b[96m";
    if (style & STYLE_QUIET)
        return "\x1b[90m";
    return "\x1b[0m";
}

static void print_page(const struct page *page)
{
    char *line = malloc(65536);
    if (!line)
        return;
    for (int i = 0; i < page->line_count; i++) {
        const struct line *current = &page->lines[i];
        int used = 0;
        int column = 0;
        for (int r = 0; r < current->run_count; r++) {
            const struct run *run = &page->runs[current->first_run + r];
            while (column < run->x / CELL) {
                line[used++] = ' ';
                column++;
            }
            const char *color = style_color(run->style);
            memcpy(line + used, color, strlen(color));
            used += (int)strlen(color);
            memcpy(line + used, page->text + run->text, (size_t)run->length);
            used += run->length;
            column += run->width / CELL;
        }
        memcpy(line + used, "\x1b[0m\n", 5);
        write(1, line, (size_t)used + 5);
    }
    free(line);
}

int main(int argc, char **argv)
{
    bool raw = false;
    const char *form_body = 0;
    const char *target = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r"))
            raw = true;
        else if (!strcmp(argv[i], "-d") && i + 1 < argc)
            form_body = argv[++i];
        else
            target = argv[i];
    }
    if (!target) {
        puts("usage: web [-r] [-d form-data] <address>, for example: web en.wikipedia.org/wiki/Linux");
        return 1;
    }
    struct http_result result;
    if (!http_request(target, form_body, &result, show_progress, 0)) {
        printf("web: %s\n", result.error);
        return 1;
    }
    printf("web: %s, status %d, %u bytes of %s\n", result.url, result.status, (unsigned)result.body_length,
           result.content_type);
    if (raw) {
        write(1, result.body, result.body_length);
        puts("");
    } else {
        bool html = !strncmp(result.content_type, "text/html", 9) || !strncmp(result.content_type, "application/xhtml", 17);
        struct page_context context = { .base_url = result.url, .monospace = true };
        struct page *page = html ? page_from_html(result.body, COLUMNS * CELL, &context)
                                 : page_from_text(result.body, COLUMNS * CELL, true);
        if (page) {
            if (page->title[0])
                printf("\x1b[93m%s\x1b[0m\n\n", page->title);
            print_page(page);
            page_free(page);
        }
    }
    http_result_free(&result);
    return 0;
}
