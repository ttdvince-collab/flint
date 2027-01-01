#include "shell.h"
#include "terminal.h"

#define MAX_ARGS 16

static const char *const state_names[] = { "unused", "ready", "running", "sleeping", "waiting", "dead" };

static void command_help(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    puts("commands: help ls cat open write cp rm chmod whoami ps run net wifi dmesg lsdev echo uptime clear reboot shutdown");
    puts("programs: fetch web browser hello crash panic");
    puts("open <app>.fli installs an app");
    puts("any program in bin/ can be started by name, for example: web example.com");
}

static const char *default_user_name(uint32_t uid)
{
    return uid == FLINT_ROOT ? "system" : "user";
}

static const char *(*user_name)(uint32_t uid) = default_user_name;

void shell_set_user_names(const char *(*lookup)(uint32_t uid))
{
    user_name = lookup ? lookup : default_user_name;
}

static const char *mode_name(uint32_t mode)
{
    if ((mode & FLINT_MODE_PUBLIC) == FLINT_MODE_PUBLIC)
        return "public";
    if ((mode & FLINT_MODE_SHARED) == FLINT_MODE_SHARED)
        return "shared";
    if ((mode & FLINT_MODE_PRIVATE) == FLINT_MODE_PRIVATE)
        return "private";
    return "locked";
}

static void command_ls(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    char name[FLINT_NAME_MAX];
    long size;
    for (int i = 0; (size = readdir(i, name, sizeof(name))) >= 0; i++) {
        struct flint_stat info;
        if (file_stat(name, &info) == 0)
            printf("  %-36s %-8s %-10s %ld bytes\n", name, mode_name(info.mode), user_name(info.owner), size);
        else
            printf("  %-36s %ld bytes\n", name, size);
    }
}

static bool line_has(const char *line, size_t length, const char *word)
{
    size_t size = strlen(word);
    for (size_t i = 0; i + size <= length; i++)
        if (!strncmp(line + i, word, size))
            return true;
    return false;
}

static void command_dmesg(int argc, char **argv)
{
    size_t capacity = 131072;
    char *log = malloc(capacity);
    if (!log)
        return;
    memset(log, 0, capacity);
    size_t used = 0;
    uint64_t position = 0;
    size_t count;
    while (used < capacity && (count = console_read(log + used, capacity - used, &position)) > 0)
        used += count;
    if (argc < 2) {
        write(1, log, used);
        free(log);
        return;
    }
    size_t start = 0;
    for (size_t i = 0; i < used; i++) {
        if (log[i] != '\n')
            continue;
        if (line_has(log + start, i - start, argv[1]))
            write(1, log + start, i + 1 - start);
        start = i + 1;
    }
    free(log);
}

static void command_wifi(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    struct flint_wifi_info info;
    if (wifi_info(&info) < 0) {
        puts("wifi: no information");
        return;
    }
    printf("chip: %s\n", info.chip[0] ? info.chip : "none found");
    puts("status:");
    const char *text = info.status;
    while (*text) {
        int length = 0;
        while (text[length] && length < 60)
            length++;
        if (text[length]) {
            int cut = length;
            while (cut > 0 && text[cut] != ' ')
                cut--;
            if (cut > 0)
                length = cut;
        }
        char piece[64];
        memcpy(piece, text, (size_t)length);
        piece[length] = 0;
        printf("  %s\n", piece);
        text += length;
        while (*text == ' ')
            text++;
    }
}

static void command_whoami(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    uint32_t uid = geteuid();
    printf("%s (user id %u)\n", user_name(uid), uid);
}

static void command_chmod(int argc, char **argv)
{
    if (argc < 3) {
        puts("usage: chmod <private|shared|public> <file>");
        puts("  private: only you can open it, shared: everyone can read it, public: everyone can change it");
        return;
    }
    uint32_t mode = !strcmp(argv[1], "private") ? FLINT_MODE_PRIVATE
                    : !strcmp(argv[1], "shared") ? FLINT_MODE_SHARED
                    : !strcmp(argv[1], "public") ? FLINT_MODE_PUBLIC
                                                 : 0;
    if (!mode) {
        printf("chmod: %s is not private, shared or public\n", argv[1]);
        return;
    }
    if (chmod(argv[2], mode) < 0)
        printf("chmod: %s: not your file or no such file\n", argv[2]);
}

static void command_cat(int argc, char **argv)
{
    if (argc < 2) {
        puts("usage: cat <file>");
        return;
    }
    int fd = open(argv[1], 0);
    if (fd < 0) {
        printf("cat: %s: no such file, or it is not yours\n", argv[1]);
        return;
    }
    char buffer[512];
    long count;
    char last = '\n';
    while ((count = read(fd, buffer, sizeof(buffer))) > 0) {
        write(1, buffer, (size_t)count);
        last = buffer[count - 1];
    }
    if (last != '\n')
        write(1, "\n", 1);
    close(fd);
}

static void command_write(int argc, char **argv)
{
    if (argc < 3) {
        puts("usage: write <file> <text...>");
        return;
    }
    int fd = open(argv[1], FLINT_O_CREATE);
    if (fd < 0) {
        printf("write: cannot open %s\n", argv[1]);
        return;
    }
    for (int i = 2; i < argc; i++) {
        write(fd, argv[i], strlen(argv[i]));
        write(fd, i + 1 < argc ? " " : "\n", 1);
    }
    close(fd);
    printf("wrote %s\n", argv[1]);
}

static void command_cp(int argc, char **argv)
{
    if (argc < 3) {
        puts("usage: cp <from> <to>");
        return;
    }
    int from = open(argv[1], 0);
    if (from < 0) {
        printf("cp: %s: no such file\n", argv[1]);
        return;
    }
    int to = open(argv[2], FLINT_O_CREATE);
    if (to < 0) {
        close(from);
        printf("cp: cannot create %s\n", argv[2]);
        return;
    }
    char buffer[4096];
    long count;
    long total = 0;
    while ((count = read(from, buffer, sizeof(buffer))) > 0)
        total += write(to, buffer, (size_t)count);
    close(from);
    close(to);
    printf("copied %ld bytes to %s\n", total, argv[2]);
}

static void command_rm(int argc, char **argv)
{
    if (argc < 2 || unlink(argv[1]) < 0)
        printf("rm: cannot remove %s (missing, open, or not yours)\n", argc < 2 ? "(nothing)" : argv[1]);
}

static void command_ps(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    struct flint_proc_info list[32];
    int count = proc_list(list, 32);
    puts("  pid  state     core  switches  name");
    for (int i = 0; i < count; i++)
        printf("  %-4d %-9s %-5d %-9d %s\n", list[i].pid, state_names[list[i].state], list[i].cpu, list[i].switches,
               list[i].name);
}

static void command_echo(int argc, char **argv)
{
    for (int i = 1; i < argc; i++)
        printf("%s%s", argv[i], i + 1 < argc ? " " : "");
    puts("");
}

static void command_uptime(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    uint64_t seconds = uptime_ms() / 1000;
    printf("up %luh %lum %lus\n", seconds / 3600, seconds / 60 % 60, seconds % 60);
}

static void command_clear(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    terminal_clear();
}

static void launch(int argc, char **argv)
{
    char path[FLINT_NAME_MAX];
    char args[256];
    size_t used = 0;
    int has_slash = 0;
    for (const char *c = argv[0]; *c; c++)
        has_slash |= *c == '/';
    format(path, sizeof(path), has_slash ? "%s" : "bin/%s", argv[0]);
    args[0] = 0;
    for (int i = 0; i < argc && used < sizeof(args); i++)
        used += (size_t)format(args + used, sizeof(args) - used, i ? " %s" : "%s", argv[i]);
    if ((app_file(path) ? open_file(path) : spawn(path, args)) < 0)
        printf("%s: command not found\n", argv[0]);
}

static void command_open(int argc, char **argv)
{
    if (argc < 2) {
        puts("usage: open <file>");
        return;
    }
    char path[FLINT_NAME_MAX];
    size_t used = 0;
    path[0] = 0;
    for (int i = 1; i < argc && used < sizeof(path); i++)
        used += (size_t)format(path + used, sizeof(path) - used, i > 1 ? " %s" : "%s", argv[i]);
    if (open_file(path) < 0)
        printf("open: cannot open %s\n", path);
}

static void command_run(int argc, char **argv)
{
    if (argc < 2) {
        puts("usage: run <program> [args...]");
        return;
    }
    launch(argc - 1, argv + 1);
}

static void command_net(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    struct flint_net_info info;
    char ip[16], gateway[16], dns[16];
    net_info(&info);
    if (!info.present) {
        puts("net: no network card");
        return;
    }
    format_ip(ip, sizeof(ip), info.ip);
    format_ip(gateway, sizeof(gateway), info.gateway);
    format_ip(dns, sizeof(dns), info.dns);
    printf("card %s  mac %x:%x:%x:%x:%x:%x\n", info.card, info.mac[0], info.mac[1], info.mac[2], info.mac[3], info.mac[4], info.mac[5]);
    if (info.configured)
        printf("ip %s  gateway %s  dns %s\n", ip, gateway, dns);
    else
        puts("waiting for dhcp");
}

static void command_lsdev(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    static char names[96][FLINT_DEVICE_NAME];
    int count = device_list(names, 96);
    for (int i = 0; i < count; i++)
        puts(names[i]);
}

static void command_reboot(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    power(POWER_REBOOT);
}

static void command_shutdown(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    power(POWER_OFF);
}

struct command {
    const char *name;
    void (*run)(int argc, char **argv);
};

static const struct command commands[] = {
    { "help", command_help }, { "ls", command_ls }, { "whoami", command_whoami }, { "dmesg", command_dmesg }, { "wifi", command_wifi }, { "chmod", command_chmod },         { "cat", command_cat },
    { "write", command_write }, { "cp", command_cp }, { "open", command_open }, { "rm", command_rm },       { "ps", command_ps },
    { "echo", command_echo },   { "uptime", command_uptime }, { "clear", command_clear },
    { "run", command_run },     { "net", command_net },       { "lsdev", command_lsdev },
    { "reboot", command_reboot }, { "shutdown", command_shutdown },
};

void shell_execute(const char *input)
{
    char line[256];
    char *argv[MAX_ARGS];
    str_copy(line, input, sizeof(line));
    printf("\x1b[92mflint \xe2\x80\xba\x1b[0m %s\n", line);
    int argc = split_args(line, argv, MAX_ARGS);
    if (!argc)
        return;
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        if (!strcmp(argv[0], commands[i].name)) {
            commands[i].run(argc, argv);
            return;
        }
    }
    launch(argc, argv);
}
