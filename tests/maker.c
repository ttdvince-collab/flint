#include <sys/wait.h>
#include <unistd.h>

#include "world.h"

#include "../user/fli.h"

int appmaker_main(int argc, char **argv);
int runapp_main(int argc, char **argv);
int flint_main(int argc, char **argv);
int open_file(const char *path);
bool picture_decode(void *p, const char *data, size_t length, int width) { return false; }
void picture_draw(struct surface *s, int x, int y, int w, int h, const void *p, int c, bool m) {}

static int failures;
#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            printf("  FAIL line %d: %s\n", __LINE__, #condition); \
            failures++; \
        } \
    } while (0)

static bool mistake;
static int presents;
static void watch(const uint32_t *pixels, int w, int h)
{
    presents++;
    mistake = pixels[0] == 0xdc2626 && pixels[w * 3 + w - 1] == 0xdc2626;
}

static void wait_ticks(int count)
{
    while (count--)
        events[event_count++] = (struct flint_event){ .type = EVENT_NONE };
}
static void mouse(int x, int y, int buttons)
{
    events[event_count++] = (struct flint_event){ .type = EVENT_MOUSE, .x = x, .y = y, .buttons = buttons };
}
static void tap(int x, int y)
{
    /* like the desktop, which only tells an app about the mouse once it is pressed */
    mouse(x, y, MOUSE_LEFT);
    mouse(x, y, 0);
    wait_ticks(1);
}
static void type(const char *text)
{
    for (; *text; text++)
        events[event_count++] = (struct flint_event){ .type = EVENT_KEY, .key = *text };
}
static void start(int (*program)(int, char **), const char *path)
{
    char *argv[] = { "app", (char *)path, 0 };
    event_next = 0;
    if (!setjmp(finished))
        program(path ? 2 : 1, argv);
    event_count = 0;
}

#define RUN tap(640, 20)
#define SAVE tap(710, 20)
#define INSTALL tap(790, 20)
#define OPEN tap(710, 60)
#define TITLE tap(30, 20)
#define AUTHOR tap(350, 20)
#define CODE tap(500, 500)
#define EXAMPLE(i) tap(100, 88 + 44 + 10 + (i) * 34)
#define PROJECT(i) tap(100, 88 + 44 + 10 + (3 + (i)) * 34 + 44)

static bool parse(const char *path, struct fli_package *package)
{
    const char *error;
    struct file *file = find(path);
    return file && fli_parse(file->data, file->size, package, &error);
}

static void script(const char *code)
{
    put("disk/test.app", code, strlen(code), 1000);
}
static bool saved(const char *text)
{
    struct file *file = find("disk/test.save");
    if (file)
        file->data[file->size] = 0;
    bool same = file && !strcmp((char *)file->data, text);
    if (!same)
        printf("  saved: %s\n", file ? (char *)file->data : "nothing");
    return same;
}

static void make_and_install(void)
{
    struct fli_package package;
    SAVE;
    start(appmaker_main, 0);
    CHECK(!find("disk/counter.fli"));
}

static void whole_trip(void)
{
    struct fli_package package;
    AUTHOR;
    type("me");
    SAVE;
    RUN;
    INSTALL;
    start(appmaker_main, 0);
    CHECK(parse("disk/counter.fli", &package) && package.script && !strcmp(package.info.author, "me"));
    CHECK(!strcmp(spawned, "bin/appinstall"));
    CHECK(!find("disk/unsaved-app-1000.fli"));
    wait_ticks(40);
    tap(350, 290);
    start(flint_main, "disk/counter.fli");
    CHECK(find("disk/counter.app"));
    CHECK(open_file("disk/counter.app") > 0 && !strcmp(spawned, "bin/runapp"));
    put("disk/counter.save", "{\"count\":41}", 12, 1000);
    tap(60, 100);
    start(runapp_main, "disk/counter.app");
    struct file *save = find("disk/counter.save");
    CHECK(!mistake && !strcmp(window_title, "Counter") && save->size == 12 && !memcmp(save->data, "{\"count\":42}", 12));
}

static void no_overwriting(void)
{
    put("disk/counter.fli", "precious", 8, 1000);
    AUTHOR;
    type("me");
    SAVE;
    start(appmaker_main, 0);
    CHECK(find("disk/counter.fli")->size == 8);
}

static void overwriting_twice(void)
{
    put("disk/counter.fli", "precious", 8, 1000);
    AUTHOR;
    type("me");
    SAVE;
    SAVE;
    start(appmaker_main, 0);
    CHECK(find("disk/counter.fli")->size > 1000);
}

static void unsaved_work(void)
{
    struct fli_package package;
    CODE;
    type("\n// my idea");
    start(appmaker_main, 0);
    CHECK(parse("disk/unsaved-app-1000.fli", &package));
    CHECK(memmem(package.program, package.program_size, "// my idea", 10));
}

static void unsaved_disk_full(void)
{
    struct fli_package package;
    disk_limit = 100;
    CODE;
    type("// my idea");
    OPEN;
    EXAMPLE(1);
    RUN;
    start(appmaker_main, 0);
    struct file *run = find("appmaker-1000.run");
    CHECK(run && memmem(run->data, run->size, "my idea", 7));
}

static void edit_project(void)
{
    struct fli_package package;
    struct fli_info info = { "old", "Old App", "2.0", "someone", "About it." };
    uint8_t out[16384];
    size_t size = fli_build(&info, "let a = 1", 9, "\x89PNG\r\n\x1a\nicon", 12, out, sizeof(out));
    CHECK(size);
    put("disk/old.fli", out, size, 1000);
    OPEN;
    PROJECT(0);
    type("//");
    SAVE;
    OPEN;
    start(appmaker_main, 0);
    CHECK(!find("disk/old-app.fli") || parse("disk/old-app.fli", &package));
    const char *path = find("disk/old-app.fli") ? "disk/old-app.fli" : "disk/old.fli";
    CHECK(parse(path, &package) && package.program_size == 11 && !memcmp(package.program, "//let a = 1", 11));
    CHECK(package.icon_size == 12 && !strcmp(package.info.version, "2.0") && !strcmp(package.info.about, "About it."));
}

static int example_number;
static void examples_run(void)
{
    OPEN;
    EXAMPLE(example_number);
    RUN;
    start(appmaker_main, 0);
    CHECK(find("appmaker-1000.run") && !strcmp(spawned, "bin/runapp"));
    srand(example_number);
    for (int i = 0; i < 400; i++) {
        if (rand() % 3)
            mouse(rand() % 520, rand() % 420, rand() % 2);
        else if (rand() % 2)
            events[event_count++] = (struct flint_event){ .type = EVENT_KEY, .key = KEY_UP + rand() % 9 };
        else
            wait_ticks(1);
    }
    start(runapp_main, "appmaker-1000.run");
    CHECK(!mistake && presents > 30);
}

static void game_ends(void)
{
    OPEN;
    EXAMPLE(2);
    RUN;
    start(appmaker_main, 0);
    for (int i = 0; i < 12; i++)
        events[event_count++] = (struct flint_event){ .type = EVENT_KEY, .key = KEY_LEFT };
    wait_ticks(480);
    start(runapp_main, "appmaker-1000.run");
    CHECK(!mistake);
}

static void handlers(void)
{
    script("let log = []\nconst note = x => { log.push(x); save('log', log) }\n"
           "const key = k => note(k)\nfunction click(x, y) { note(x * 1000 + y) }\n"
           "let drag = (x, y) => note('d' + x)\nlet ticks = 0\n"
           "function tick() { if (++ticks == 3) note('tick') }");
    type("a\n");
    events[event_count++] = (struct flint_event){ .type = EVENT_KEY, .key = KEY_LEFT };
    mouse(5, 7, 0);
    mouse(5, 7, 1);
    mouse(9, 7, 1);
    mouse(9, 7, 0);
    wait_ticks(20);
    start(runapp_main, "disk/test.app");
    CHECK(saved("{\"log\":[\"a\",\"Enter\",\"ArrowLeft\",5007,\"d9\",\"tick\"]}"));
}

static const char *bad_code;
static void mistakes(void)
{
    script(bad_code);
    tap(50, 50);
    wait_ticks(10);
    start(runapp_main, "disk/test.app");
    CHECK(mistake);
}

static void walls(void)
{
    script("const known = new Set(['size','clear','rect','circle','text','textWidth','button','save','load','random',"
           "'width','height','console','known','extra']);\n"
           "const extra = Object.getOwnPropertyNames(globalThis).filter(n => !known.has(n) && !/^[A-Z]/.test(n));\n"
           "save('extra', extra.sort());"
           "let blocked = 0; try { import('disk/accounts.cfg').catch(() => save('import', 'blocked')) } catch { blocked = 1 }");
    wait_ticks(3);
    start(runapp_main, "disk/test.app");
    struct file *file = find("disk/test.save");
    CHECK(file);
    if (file) {
        file->data[file->size] = 0;
        const char *risky[] = { "__read", "__write", "std", "os", "require", "fetch", "scriptArgs", "loadFile" };
        char quoted[32];
        for (int i = 0; i < 8; i++) {
            snprintf(quoted, sizeof(quoted), "\"%s\"", risky[i]);
            CHECK(!strstr((char *)file->data, quoted));
        }
        CHECK(strstr((char *)file->data, "blocked"));
    }
    int count = 0;
    for (int i = 0; i < 16; i++)
        count += files[i].name[0] != 0;
    CHECK(count == 2);
}

static void wild_drawing(void)
{
    script("const v = [0, -1, 1, 7, 99, 479, 480, 1e9, -1e9, NaN, Infinity, -Infinity, 1e308, undefined, null, 'x', {}, []];\n"
           "const p = () => v[random(0, v.length - 1)];\n"
           "function draw() { for (let i = 0; i < 1500; i++) { rect(p(), p(), p(), p(), p()); "
           "circle(p(), p(), random(0, 3) ? random(0, 90) : p(), '#12f'); text('hi\\nthere \\u{1f600}', p(), p(), p(), 'blue');"
           "if (i < 60) button('b', p(), p(), p(), draw) } }");
    tap(50, 50);
    start(runapp_main, "disk/test.app");
    CHECK(!mistake && presents);
}

static void check(const char *name, void (*run)(void))
{
    fflush(stdout);
    pid_t child = fork();
    if (!child) {
        failures = 0;
        run();
        fflush(stdout);
        _exit(failures != 0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    printf("%s %s\n", status ? "FAIL" : "ok  ", name);
    failures += status != 0;
}

int main(void)
{
    setbuf(stdout, 0);
    world_present = watch;
    check("maker asks for your name", make_and_install);
    check("maker, install, run", whole_trip);
    check("maker does not replace other files", no_overwriting);
    check("maker replaces when asked twice", overwriting_twice);
    check("maker keeps unsaved work", unsaved_work);
    check("maker with a full disk", unsaved_disk_full);
    check("maker edits a saved app", edit_project);
    for (example_number = 0; example_number < 3; example_number++)
        check("example", examples_run);
    check("game", game_ends);
    check("app input", handlers);
    const char *bad[] = { "let = 5 +", "nothing()", "function draw() { for (;;) {} }", "function click() { null.x }",
                          "function tick() { size(1, 2) }", "button('x', 1, 1)", "function draw(){ draw() }",
                          "let a = []; for (;;) a.push('x'.repeat(100000))", "throw 'text'", "save('x', 'y'.repeat(300000))" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        bad_code = bad[i];
        check(bad[i], mistakes);
    }
    check("app stays in its box", walls);
    check("wild drawing", wild_drawing);
    return failures != 0;
}
