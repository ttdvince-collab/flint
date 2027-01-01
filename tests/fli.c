#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <flint/abi.h>

#include "../user/fli.h"

static int failures;
#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            printf("  FAIL line %d: %s\n", __LINE__, #condition); \
            failures++; \
        } \
    } while (0)

#include "world.h"

/* drawing is replaced by a list of the words that were drawn */
static char drawn[8192];
static void note(const char *text, size_t length)
{
    size_t used = strlen(drawn);
    if (used + length + 2 < sizeof(drawn))
        sprintf(drawn + used, "%.*s ", (int)length, text);
}
struct typeface { int size, ascent, descent, count; const void *glyphs; const void *alpha; };
const struct typeface face_ui = { 15, 12, 3 }, face_h1, face_h2;
void gfx_fill(struct surface *s, int x, int y, int w, int h, uint32_t c) { drawn[0] = 0; }
struct surface ui_clip(const struct surface *s, int x, int y, int w, int h) { return *s; }
int ui_text(struct surface *s, int x, int y, const char *t, const void *f, uint32_t c) { note(t, strlen(t)); return 0; }
int ui_text_n(struct surface *s, int x, int y, const char *t, size_t n, const void *f, uint32_t c) { note(t, n); return 0; }
void ui_text_center(struct surface *s, int x, int y, int w, const char *t, const void *f, uint32_t c) {}
void ui_round_rect(struct surface *s, int x, int y, int w, int h, int r, uint32_t c) {}
void ui_button(struct surface *s, int x, int y, int w, const char *t, bool p) { note(t, strlen(t)); }
size_t ui_fit(const void *face, const char *t, int width) { size_t n = strlen(t); return n < (size_t)width / 8 ? n : (size_t)width / 8; }
uint32_t ui_decode(const char **cursor) { return (uint32_t)*(*cursor)++; }
bool picture_decode(void *p, const char *data, size_t length, int width) { return false; }
void picture_draw(struct surface *s, int x, int y, int w, int h, const void *p, int c, bool m) {}

int flint_main(int argc, char **argv);

static void click_at(int x)
{
    /* like the desktop, which only tells an app about the mouse once it is pressed */
    events[event_count++] = (struct flint_event){ .type = EVENT_MOUSE, .x = x, .y = 290, .buttons = MOUSE_LEFT };
    events[event_count++] = (struct flint_event){ .type = EVENT_MOUSE, .x = x, .y = 290 };
    events[event_count++] = (struct flint_event){ .type = EVENT_NONE };
}
#define ACCEPT 350
#define CANCEL 230

/* runs the installer with the given clicks, and keeps the last thing it drew */
static void run(const char *path, int first, int second)
{
    char *argv[] = { "appinstall", (char *)path, 0 };
    event_count = event_next = 0;
    spawned[0] = 0;
    /* a double click on the file reaches the new window, and must not install anything */
    click_at(ACCEPT);
    for (int i = 0; i < 40; i++)
        events[event_count++] = (struct flint_event){ .type = EVENT_NONE };
    if (first)
        click_at(first);
    if (second)
        click_at(second);
    if (!setjmp(finished))
        flint_main(2, argv);
}

static uint8_t *load(const char *path, size_t *size)
{
    FILE *file = fopen(path, "rb");
    uint8_t *data = malloc(1 << 20);
    *size = fread(data, 1, 1 << 20, file);
    fclose(file);
    return data;
}

static void fix_checksum(uint8_t *header)
{
    unsigned sum = 0;
    for (int i = 0; i < 512; i++)
        sum += i >= 148 && i < 156 ? ' ' : header[i];
    sprintf((char *)header + 148, "%06o", sum);
}

int main(int argc, char **argv)
{
    setbuf(stdout, 0);
    size_t size, program_size;
    uint8_t *good = load(argv[1], &size);
    uint8_t *program = load(argv[2], &program_size);
    struct fli_package package;
    const char *error;

    CHECK(fli_parse(good, size, &package, &error));
    CHECK(!strcmp(package.info.name, "demo") && !strcmp(package.info.title, "Demo App"));
    CHECK(!strcmp(package.info.version, "1.2") && !strcmp(package.info.author, "tester"));
    CHECK(package.program_size == program_size && !memcmp(package.program, program, program_size) && package.icon);

    size_t content = (size_t)(package.icon + package.icon_size - good);
    for (size_t cut = 0; cut < content; cut++) {
        uint8_t *exact = malloc(cut ? cut : 1);
        memcpy(exact, good, cut);
        CHECK(!fli_parse(exact, cut, &package, &error) && error);
        free(exact);
    }
    uint8_t *copy = malloc(size);
    size_t program_at = 512 * 3;
    int accepted = 0;
    for (size_t i = 0; i < content; i++) {
        for (int bit = 0; bit < 8; bit++) {
            memcpy(copy, good, size);
            copy[i] ^= (uint8_t)(1 << bit);
            bool ok = fli_parse(copy, size, &package, &error);
            if (ok && i >= program_at && i < program_at + program_size)
                accepted++;
        }
    }
    CHECK(!accepted);
    srand(1);
    for (int round = 0; round < 200000; round++) {
        memcpy(copy, good, size);
        for (int i = rand() % 6; i >= 0; i--)
            copy[rand() % (rand() % 2 ? content : 1536)] = (uint8_t)rand();
        fix_checksum(copy);
        fix_checksum(copy + 1024);
        fli_parse(copy, size, &package, &error);
    }

    const char *names[] = { "name = ../x", "name = a/bcd", "name = DEMO", "name = -emo", "name =     " };
    for (int i = 0; i < 5; i++) {
        memcpy(copy, good, size);
        char *at = strstr((char *)copy + 512, "name = demo");
        memcpy(at, names[i], 11);
        CHECK(!fli_parse(copy, size, &package, &error));
    }
    memcpy(copy, good, size);
    *(strstr((char *)copy + 512, "format = 1") + 9) = '2';
    CHECK(!fli_parse(copy, size, &package, &error) && strstr(error, "newer"));
    printf("%s packages\n", failures ? "FAIL" : "ok  ");

    int before = failures;
    put("disk/demo.fli", good, size, 1000);
    run("disk/demo.fli", CANCEL, 0);
    CHECK(!find("disk/demo.app") && strstr(drawn, "Demo App") && strstr(drawn, "trust"));
    run("disk/demo.fli", ACCEPT, ACCEPT);
    struct file *app = find("disk/demo.app");
    struct fli_info info;
    CHECK(app && app->size > program_size && !memcmp(app->data, program, program_size));
    CHECK(app && fli_footer_read(app->data, app->size, &info) && !strcmp(info.version, "1.2"));
    CHECK(!strcmp(spawned, "disk/demo.app"));
    run("disk/demo.fli", 0, 0);
    CHECK(strstr(drawn, "Replaces version 1.2 by tester") && strstr(drawn, "Replace "));
    CHECK(!spawned[0]);
    put("disk/demo.app", "the old app", 11, 1000);
    disk_limit = 1000;
    run("disk/demo.fli", ACCEPT, 0);
    app = find("disk/demo.app");
    CHECK(strstr(drawn, "old version was kept") && app && app->size == 11 && !memcmp(app->data, "the old app", 11));
    flint_unlink("disk/demo.app");
    run("disk/demo.fli", ACCEPT, 0);
    CHECK(strstr(drawn, "disk may be full") && !find("disk/demo.app"));
    disk_limit = 0;
    put("disk/demo.app", "someone else", 12, 1001);
    run("disk/demo.fli", ACCEPT, 0);
    CHECK(strstr(drawn, "Another account") && find("disk/demo.app")->size == 12);
    put("disk/broken app.fli", good, size - 9000, 1000);
    run("disk/broken app.fli", ACCEPT, 0);
    CHECK(strstr(drawn, "Could not install"));
    uint8_t *huge = calloc(FLI_MAX_SIZE + 4096, 1);
    memcpy(huge, good, size);
    CHECK(!fli_parse(huge, FLI_MAX_SIZE + 1, &package, &error) && strstr(error, "8 MB"));
    put("disk/huge.fli", huge, FLI_MAX_SIZE + 4096, 1000);
    run("disk/huge.fli", ACCEPT, 0);
    CHECK(strstr(drawn, "8 MB"));
    free(huge);
    run("disk/missing.fli", ACCEPT, 0);
    CHECK(strstr(drawn, "could not be opened"));
    printf("%s installer\n", failures > before ? "FAIL" : "ok  ");
    return failures != 0;
}
