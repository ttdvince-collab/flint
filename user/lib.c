#include "flint.h"

#define HEAP_CHUNK (256 * 1024)
#define MAX_ARGS 16

int main(int argc, char **argv);

int split_args(char *line, char **argv, int max)
{
    int argc = 0;
    while (*line && argc < max) {
        while (*line == ' ')
            *line++ = 0;
        if (!*line)
            break;
        argv[argc++] = line;
        while (*line && *line != ' ')
            line++;
    }
    return argc;
}

void _start(char *args)
{
    char *argv[MAX_ARGS + 1];
    int argc = split_args(args, argv, MAX_ARGS);
    argv[argc] = 0;
    exit(main(argc, argv));
}

void exit(int code)
{
    syscall1(SYS_EXIT, code);
    for (;;)
        ;
}

static void cpuid(uint32_t leaf, uint32_t out[4])
{
    __asm__ volatile("cpuid" : "=a"(out[0]), "=b"(out[1]), "=c"(out[2]), "=d"(out[3]) : "a"(leaf), "c"(0));
}

bool image_file(const char *name)
{
    static const char *const extensions[] = { ".jpg", ".jpeg", ".png", ".gif", ".bmp", ".webp", ".svg" };
    size_t length = strlen(name);
    if (!strncmp(name, "bin/", 4))
        return false;
    for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); i++) {
        size_t ext = strlen(extensions[i]);
        if (length <= ext)
            continue;
        bool same = true;
        for (size_t j = 0; j < ext && same; j++) {
            char c = name[length - ext + j];
            same = (c >= 'A' && c <= 'Z' ? c + 32 : c) == extensions[i][j];
        }
        if (same)
            return true;
    }
    return false;
}

bool app_file(const char *name)
{
    size_t length = strlen(name);
    return length > 4 && !strcmp(name + length - 4, ".app");
}

static bool script_app(const char *path)
{
    char magic[4];
    int fd = open(path, 0);
    if (fd < 0)
        return false;
    bool script = read(fd, magic, 4) == 4 && memcmp(magic, "\x7f" "ELF", 4);
    close(fd);
    return script;
}

bool package_file(const char *name)
{
    size_t length = strlen(name);
    return length > 4 && name[length - 4] == '.' && (name[length - 3] | 32) == 'f' && (name[length - 2] | 32) == 'l' &&
           (name[length - 1] | 32) == 'i';
}

int open_file(const char *path)
{
    size_t length = strlen(path);
    char args[FLINT_NAME_MAX + 16];
    if (app_file(path)) {
        if (!script_app(path))
            return spawn(path, path);
        format(args, sizeof(args), "runapp %s", path);
        return spawn("bin/runapp", args);
    }
    if (package_file(path)) {
        format(args, sizeof(args), "appinstall %s", path);
        return spawn("bin/appinstall", args);
    }
    if (length > 4 && (path[length - 4] == '.') && (path[length - 3] | 32) == 'w' && (path[length - 2] | 32) == 'a' &&
        (path[length - 1] | 32) == 'v') {
        format(args, sizeof(args), "music %s", path);
        return spawn("bin/music", args);
    }
    if (!strncmp(path, "bin/", 4)) {
        format(args, sizeof(args), "%s", path + 4);
        return spawn(path, args);
    }
    format(args, sizeof(args), image_file(path) ? "view %s" : "edit %s", path);
    return spawn(image_file(path) ? "bin/view" : "bin/edit", args);
}

void cpu_name(char *name, size_t size)
{
    uint32_t regs[4];
    char brand[49] = { 0 };
    cpuid(0x80000000, regs);
    if (regs[0] < 0x80000004) {
        str_copy(name, "unknown x86_64", size);
        return;
    }
    for (uint32_t i = 0; i < 3; i++) {
        cpuid(0x80000002 + i, regs);
        memcpy(brand + i * 16, regs, 16);
    }
    const char *start = brand;
    while (*start == ' ')
        start++;
    str_copy(name, start, size);
}

int device_list(char (*names)[FLINT_DEVICE_NAME], int max)
{
    return (int)syscall2(SYS_DEVICES, names, max);
}

uint32_t getuid(void)
{
    return (uint32_t)syscall2(SYS_USER, USER_GET_UID, 0);
}

uint32_t geteuid(void)
{
    return (uint32_t)syscall2(SYS_USER, USER_GET_EUID, 0);
}

int seteuid(uint32_t uid)
{
    return (int)syscall2(SYS_USER, USER_SET_EUID, uid);
}

int setuid(uint32_t uid)
{
    return (int)syscall2(SYS_USER, USER_SET_UID, uid);
}

int chmod(const char *path, uint32_t mode)
{
    return (int)syscall2(SYS_CHMOD, path, mode);
}

int chown(const char *path, uint32_t owner)
{
    return (int)syscall2(SYS_CHOWN, path, owner);
}

int file_stat(const char *path, struct flint_stat *info)
{
    return (int)syscall2(SYS_STAT, path, info);
}

int wifi_info(struct flint_wifi_info *info)
{
    return (int)syscall3(SYS_WIFI, WIFI_INFO, info, sizeof(*info));
}

int install_disks(struct flint_disk *list, int max)
{
    return (int)syscall3(SYS_INSTALL, INSTALL_DISKS, list, (size_t)max * sizeof(*list));
}

int install_run(struct flint_install *request)
{
    return (int)syscall3(SYS_INSTALL, INSTALL_RUN, request, sizeof(*request));
}

int wifi_start(void)
{
    return (int)syscall3(SYS_WIFI, WIFI_START, 0, 0);
}

int wifi_scan(void)
{
    return (int)syscall3(SYS_WIFI, WIFI_SCAN, 0, 0);
}

int wifi_networks(struct flint_wifi_network *list, int max)
{
    return (int)syscall3(SYS_WIFI, WIFI_NETWORKS, list, (size_t)max * sizeof(*list));
}

int wifi_connect(const struct flint_wifi_connect *request)
{
    return (int)syscall3(SYS_WIFI, WIFI_CONNECT, request, sizeof(*request));
}

uint32_t become_system(void)
{
    uint32_t saved = geteuid();
    seteuid(FLINT_ROOT);
    return saved;
}

void return_from_system(uint32_t saved)
{
    seteuid(saved);
}

void kernel_panic(void)
{
    syscall1(SYS_PANIC, 0);
}

long audio_write(const void *data, size_t length)
{
    return syscall3(SYS_AUDIO, AUDIO_WRITE, data, length);
}

long audio_pending(void)
{
    return syscall1(SYS_AUDIO, AUDIO_PENDING);
}

void audio_stop(void)
{
    syscall1(SYS_AUDIO, AUDIO_STOP);
}

void power(enum flint_power action)
{
    syscall1(SYS_POWER, action);
}

bool power_safe_mode(void)
{
    return syscall1(SYS_POWER, POWER_SAFE) == 0;
}

int power_status(struct flint_power_status *out)
{
    return (int)syscall2(SYS_POWER, POWER_STATUS, out);
}

long write(int fd, const void *buffer, size_t length)
{
    return syscall3(SYS_WRITE, fd, buffer, length);
}

long read(int fd, void *buffer, size_t length)
{
    return syscall3(SYS_READ, fd, buffer, length);
}

int open(const char *path, int flags)
{
    return (int)syscall2(SYS_OPEN, path, flags);
}

int close(int fd)
{
    return (int)syscall1(SYS_CLOSE, fd);
}

long readdir(int index, char *name, size_t size)
{
    return syscall3(SYS_READDIR, index, name, size);
}

int unlink(const char *path)
{
    return (int)syscall1(SYS_UNLINK, path);
}

int spawn(const char *path, const char *args)
{
    return (int)syscall2(SYS_SPAWN, path, args);
}

int wait(int pid)
{
    return (int)syscall1(SYS_WAIT, pid);
}

void yield(void)
{
    syscall0(SYS_YIELD);
}

void sleep_ms(uint64_t ms)
{
    syscall1(SYS_SLEEP, ms);
}

int getpid(void)
{
    return (int)syscall0(SYS_GETPID);
}

uint64_t uptime_ms(void)
{
    return (uint64_t)syscall0(SYS_UPTIME);
}

void fb_info(struct flint_fb_info *info)
{
    syscall1(SYS_FB_INFO, info);
}

void fb_present(const uint32_t *pixels, int x, int y, int w, int h)
{
    syscall5(SYS_FB_PRESENT, (long)pixels, x, y, w, h);
}

int poll_event(struct flint_event *event)
{
    return (int)syscall1(SYS_POLL_EVENT, event);
}

size_t console_read(char *buffer, size_t length, uint64_t *position)
{
    long count = syscall3(SYS_CONSOLE_READ, buffer, length, position);
    return count > 0 ? (size_t)count : 0;
}

int proc_list(struct flint_proc_info *list, int max)
{
    return (int)syscall2(SYS_PROC_LIST, list, max);
}

void sysinfo(struct flint_sysinfo *info)
{
    syscall1(SYS_SYSINFO, info);
}

void net_info(struct flint_net_info *info)
{
    syscall1(SYS_NET_INFO, info);
}

int dns_resolve(const char *name, uint32_t *ip)
{
    return (int)syscall2(SYS_DNS_RESOLVE, name, ip);
}

int tcp_connect(uint32_t ip, uint16_t port)
{
    return (int)syscall2(SYS_TCP_CONNECT, ip, port);
}

int tcp_status(int socket)
{
    return (int)syscall1(SYS_TCP_STATUS, socket);
}

long tcp_send(int socket, const void *data, size_t length)
{
    return syscall3(SYS_TCP_SEND, socket, data, length);
}

long tcp_recv(int socket, void *buffer, size_t length)
{
    return syscall3(SYS_TCP_RECV, socket, buffer, length);
}

int tcp_close(int socket)
{
    return (int)syscall1(SYS_TCP_CLOSE, socket);
}

static bool wait_until(int (*check)(void *), void *context, uint64_t timeout_ms)
{
    uint64_t deadline = uptime_ms() + timeout_ms;
    while (uptime_ms() < deadline) {
        int result = check(context);
        if (result)
            return result > 0;
        sleep_ms(20);
    }
    return false;
}

struct resolve_request {
    const char *host;
    uint32_t *ip;
};

static int check_resolved(void *context)
{
    struct resolve_request *request = context;
    return dns_resolve(request->host, request->ip);
}

static int check_connected(void *context)
{
    int state = tcp_status(*(int *)context);
    if (state == TCP_ESTABLISHED || state == TCP_CLOSE_WAIT)
        return 1;
    return state == TCP_SYN_SENT ? 0 : -1;
}

int tcp_open(const char *host, uint16_t port, uint32_t *ip)
{
    struct resolve_request request = { host, ip };
    if (!wait_until(check_resolved, &request, 6000))
        return -1;
    int socket = tcp_connect(*ip, port);
    if (socket < 0)
        return -2;
    if (!wait_until(check_connected, &socket, 8000)) {
        tcp_close(socket);
        return -3;
    }
    return socket;
}

bool tcp_send_all(int socket, const void *data, size_t length)
{
    const uint8_t *bytes = data;
    while (length) {
        long sent = tcp_send(socket, bytes, length);
        if (sent == FLINT_AGAIN) {
            sleep_ms(10);
            continue;
        }
        if (sent < 0)
            return false;
        bytes += sent;
        length -= (size_t)sent;
    }
    return true;
}

void format_ip(char *text, size_t size, uint32_t ip)
{
    format(text, size, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
}

struct block {
    size_t size;
    struct block *next;
    bool free;
};

#define BLOCK_HEADER ((sizeof(struct block) + 15) & ~(size_t)15)
#define BIG_TAG 0x4249474249470000ULL

static struct block *heap_first;
static struct block *heap_last;

static struct block *grow_heap(size_t size)
{
    size_t request = size + BLOCK_HEADER > HEAP_CHUNK ? size + BLOCK_HEADER : HEAP_CHUNK;
    struct block *block = (struct block *)syscall1(SYS_ALLOC, request);
    if (!block)
        return 0;
    block->size = request - BLOCK_HEADER;
    block->next = 0;
    block->free = true;
    if (heap_last)
        heap_last->next = block;
    else
        heap_first = block;
    heap_last = block;
    return block;
}

static void split_block(struct block *block, size_t size)
{
    if (block->size < size + BLOCK_HEADER + 64)
        return;
    struct block *rest = (struct block *)((uint8_t *)block + BLOCK_HEADER + size);
    rest->size = block->size - size - BLOCK_HEADER;
    rest->next = block->next;
    rest->free = true;
    block->next = rest;
    block->size = size;
    if (heap_last == block)
        heap_last = rest;
}

static void *big_malloc(size_t size)
{
    size = (size + 15) & ~(size_t)15;
    struct block *block = heap_first;
    while (block && !(block->free && block->size >= size))
        block = block->next;
    if (!block && !(block = grow_heap(size)))
        return 0;
    split_block(block, size);
    block->free = false;
    *(uint64_t *)((uint8_t *)block + BLOCK_HEADER - 8) = BIG_TAG;
    return (uint8_t *)block + BLOCK_HEADER;
}

static bool adjacent(struct block *block)
{
    return block->next && (uint8_t *)block + BLOCK_HEADER + block->size == (uint8_t *)block->next;
}

static void big_free(void *pointer)
{
    struct block *block = (struct block *)((uint8_t *)pointer - BLOCK_HEADER);
    block->free = true;
    for (block = heap_first; block; block = block->next) {
        while (block->free && block->next && block->next->free && adjacent(block)) {
            if (heap_last == block->next)
                heap_last = block;
            block->size += BLOCK_HEADER + block->next->size;
            block->next = block->next->next;
        }
    }
}

static size_t big_size(void *pointer)
{
    return ((struct block *)((uint8_t *)pointer - BLOCK_HEADER))->size;
}

#define SMALL_HEADER 16
#define SMALL_CLASSES 16
#define SMALL_ARENA (256 * 1024)
#define SMALL_TAG 0x534d414c4c000000ULL

static const uint32_t small_sizes[SMALL_CLASSES] = { 16,  32,  48,   64,   96,   128,  192,  256,
                                                     384, 512, 768, 1024, 1536, 2048, 3072, 4096 };
static void *small_free_lists[SMALL_CLASSES];
static uint8_t *small_arena;
static size_t small_left;

static void *small_malloc(int index)
{
    uint8_t *chunk = small_free_lists[index];
    if (chunk) {
        small_free_lists[index] = *(void **)chunk;
        return chunk;
    }
    size_t need = small_sizes[index] + SMALL_HEADER;
    if (small_left < need) {
        small_arena = big_malloc(SMALL_ARENA);
        if (!small_arena)
            return 0;
        small_left = SMALL_ARENA;
    }
    uint8_t *block = small_arena;
    small_arena += need;
    small_left -= need;
    *(uint64_t *)block = small_sizes[index];
    *(uint64_t *)(block + 8) = SMALL_TAG | (uint64_t)index;
    return block + SMALL_HEADER;
}

static bool is_small(void *pointer)
{
    return (*(uint64_t *)((uint8_t *)pointer - 8) & ~0xffULL) == SMALL_TAG;
}

void *malloc(size_t size)
{
    if (size <= 4096) {
        int index = 0;
        while (small_sizes[index] < size)
            index++;
        return small_malloc(index);
    }
    return big_malloc(size);
}

void free(void *pointer)
{
    if (!pointer)
        return;
    if (is_small(pointer)) {
        int index = (int)(*(uint64_t *)((uint8_t *)pointer - 8) & 0xff);
        *(void **)pointer = small_free_lists[index];
        small_free_lists[index] = pointer;
        return;
    }
    big_free(pointer);
}

size_t malloc_usable_size(void *pointer)
{
    if (!pointer)
        return 0;
    return is_small(pointer) ? (size_t) * (uint64_t *)((uint8_t *)pointer - SMALL_HEADER) : big_size(pointer);
}

void *realloc(void *pointer, size_t size)
{
    if (!pointer)
        return malloc(size);
    size_t old = malloc_usable_size(pointer);
    if (old >= size)
        return pointer;
    void *bigger = malloc(size);
    if (bigger) {
        memcpy(bigger, pointer, old);
        free(pointer);
    }
    return bigger;
}

uint64_t unix_time(void)
{
    return (uint64_t)syscall0(SYS_TIME);
}

void random_bytes(void *buffer, size_t length)
{
    syscall2(SYS_RANDOM, buffer, length);
}

int win_create(const char *title, int width, int height)
{
    return (int)syscall3(SYS_WIN_CREATE, title, width, height);
}

void win_destroy(int id)
{
    syscall1(SYS_WIN_DESTROY, id);
}

void win_present(int id, const uint32_t *pixels)
{
    syscall2(SYS_WIN_PRESENT, id, pixels);
}

int win_poll(int id, struct flint_event *event)
{
    return (int)syscall2(SYS_WIN_POLL, id, event);
}

int win_send(int id, const struct flint_event *event)
{
    return (int)syscall2(SYS_WIN_SEND, id, event);
}

int win_list(struct flint_window_info *list, int max)
{
    return (int)syscall2(SYS_WIN_LIST, list, max);
}

void win_blit(int id, uint32_t *dest, int width, int height, int x, int y)
{
    uint64_t position = (uint32_t)x | (uint64_t)(uint32_t)y << 32;
    syscall5(SYS_WIN_BLIT, id, (long)dest, width, height, (long)position);
}

int printf(const char *fmt, ...)
{
    char buffer[1024];
    va_list args;
    va_start(args, fmt);
    int length = vformat(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    if (length > (int)sizeof(buffer) - 1)
        length = sizeof(buffer) - 1;
    write(1, buffer, (size_t)length);
    return length;
}

void puts(const char *text)
{
    write(1, text, strlen(text));
    write(1, "\n", 1);
}
