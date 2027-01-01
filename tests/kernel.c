#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net.h"

static int failures;
#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            printf("  FAIL line %d: %s\n", __LINE__, #condition); \
            failures++; \
        } \
    } while (0)

static uint64_t ticks = 5000;
static struct process self;
static struct surface screen;
static uint8_t *heap_area;
struct spinlock fb_lock;
const void *boot_kernel, *boot_initrd;

void str_copy(char *dest, const char *src, size_t size)
{
    size_t i = 0;
    for (; i + 1 < size && src[i]; i++)
        dest[i] = src[i];
    if (size)
        dest[i] = 0;
}
void kprintf(const char *fmt, ...) {}
void panic(const char *fmt, ...) { printf("  panic: %s\n", fmt); exit(2); }
uint64_t timer_ticks(void) { return ticks; }
uint64_t uptime_ms(void) { return ticks; }
void device_add(const char *fmt, ...) {}
int cpu_index(void) { return 0; }
int cpu_count(void) { return 1; }
struct process *proc_current(void) { return &self; }
struct surface *fb_surface(void) { return &screen; }
uint64_t pmm_alloc_contiguous(size_t pages) { return (uint64_t)aligned_alloc(4096, pages * 4096); }
void pmm_free(uint64_t phys) {}
void *phys_to_virt(uint64_t phys) { return (void *)phys; }
uint64_t vmm_translate(uint64_t space, uint64_t virt) { return virt; }
static int copies;
bool vmm_map_fresh(uint64_t space, uint64_t virt, size_t length) { return true; }
bool vmm_copy_out(uint64_t space, uint64_t virt, const void *src, size_t length) { copies++; return true; }
bool proc_file_in_use(struct file_node *node)
{
    for (int i = 0; i < MAX_FILES; i++)
        if (self.files[i].node == node)
            return true;
    return false;
}
void proc_exit(int code) { memset(self.files, 0, sizeof(self.files)); }
static bool blit_ok;
void fb_blit_user(const uint32_t *pixels, int x, int y, int w, int h)
{
    blit_ok = x >= 0 && y >= 0 && w > 0 && h > 0 && (int64_t)x + w <= screen.width && (int64_t)y + h <= screen.height;
}
static int installs;
int64_t install_call(int op, void *argument, size_t size) { installs++; return 0; }
void power_off(void) { exit(3); }
void power_reboot(void) { exit(3); }

static int64_t call(uint64_t number, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e)
{
    struct interrupt_frame frame = { .rax = number, .rdi = a, .rsi = b, .rdx = c, .r10 = d, .r8 = e };
    syscall_dispatch(&frame);
    return (int64_t)frame.rax;
}

static void test_screen(void)
{
    static uint32_t pixels[64 * 48];
    screen = (struct surface){ pixels, 64, 48, 64 };
    blit_ok = true;
    call(SYS_FB_PRESENT, (uint64_t)pixels, 0x7fffffff, 0, 1, 1);
    CHECK(blit_ok);
    call(SYS_FB_PRESENT, (uint64_t)pixels, 0, 0x7ffffff0, 1, 0x7ffffff0);
    CHECK(blit_ok);
    blit_ok = false;
    call(SYS_FB_PRESENT, (uint64_t)pixels, (uint64_t)-4, (uint64_t)-4, 200, 200);
    CHECK(blit_ok);
}

static void test_window(void)
{
    static uint32_t source[32 * 32];
    static uint32_t dest[64 * 48];
    static uint32_t pixels[64 * 48];
    screen = (struct surface){ pixels, 64, 48, 64 };
    for (int i = 0; i < 32 * 32; i++)
        source[i] = 7;
    int id = window_create(1, "w", 32, 32);
    window_present(id, 1, source);
    window_blit(id, dest, 64, 48, -16, 40);
    CHECK(dest[40 * 64] == 7 && dest[40 * 64 + 15] == 7 && dest[40 * 64 + 16] == 0);
    window_blit(id, dest, 64, 48, 0x7ffffff0, 0);
    window_blit(id, dest, 64, 48, (int)0x80000000, (int)0x80000000);
}

static void test_elf(void)
{
    uint8_t *image = calloc(1, 4096);
    memcpy(image, "\x7f" "ELF\2", 5);
    image[16] = 2;
    image[18] = 0x3e;
    *(uint64_t *)(image + 24) = 0x400000;
    *(uint64_t *)(image + 32) = 64;
    *(uint16_t *)(image + 54) = 56;
    *(uint16_t *)(image + 56) = 1;
    uint64_t *program = (uint64_t *)(image + 64);
    *(uint32_t *)program = 1;
    program[1] = 0x100;
    program[2] = 0x400000;
    program[4] = 16;
    program[5] = 32;
    uint64_t entry, end;
    CHECK(elf_load(0, image, 4096, &entry, &end) && end == 0x400020);
    program[1] = (uint64_t)-8;
    CHECK(!elf_load(0, image, 4096, &entry, &end));
    program[1] = 0x100;
    *(uint64_t *)(image + 24) = 0x8000000000000000ull;
    CHECK(!elf_load(0, image, 4096, &entry, &end));
    free(image);
}

static void test_heap(void)
{
    void *blocks[200];
    for (int round = 0; round < 50; round++) {
        for (int i = 0; i < 200; i++) {
            size_t size = (size_t)(rand() % 5000 + 1);
            blocks[i] = kmalloc(size);
            CHECK(blocks[i]);
            memset(blocks[i], i, size);
        }
        for (int i = 199; i > 0; i--) {
            int j = rand() % (i + 1);
            void *swap = blocks[i];
            blocks[i] = blocks[j];
            blocks[j] = swap;
        }
        for (int i = 0; i < 200; i++)
            kfree(blocks[i]);
    }
    CHECK(kmalloc(SIZE_MAX - 3) == 0);
    void *a = kmalloc(64), *b = kmalloc(64);
    kfree(a);
    kfree(a);
    void *c = kmalloc(64), *d = kmalloc(64);
    CHECK(c != d);
    kfree(b);
    kfree(c);
    kfree(d);
}

#define DISK_SECTORS 200000
static uint8_t *disk;
static bool disk_read(struct block_device *dev, uint64_t lba, uint32_t count, void *buffer)
{
    if (lba + count > DISK_SECTORS)
        return false;
    memcpy(buffer, disk + lba * 512, (size_t)count * 512);
    return true;
}
static bool disk_write(struct block_device *dev, uint64_t lba, uint32_t count, const void *buffer)
{
    if (lba + count > DISK_SECTORS)
        return false;
    memcpy(disk + lba * 512, buffer, (size_t)count * 512);
    return true;
}
static struct block_device device = { "ram", DISK_SECTORS, 512, disk_read, disk_write, 0 };

static void new_disk(void)
{
    while (fs_count())
        fs_unlink(fs_entry(0)->name);
    free(disk);
    disk = calloc(DISK_SECTORS, 512);
    CHECK(fat_format(&device, 0, DISK_SECTORS) && fat_use(&device, 0));
}

static uint64_t open_path(const char *path)
{
    static char text[64];
    strcpy(text, path);
    return (uint64_t)call(SYS_OPEN, (uint64_t)text, FLINT_O_CREATE, 0, 0, 0);
}

static void test_fat(void)
{
    new_disk();
    char name[40], data[64];
    for (int i = 0; i < 250; i++) {
        snprintf(name, sizeof(name), "holiday photo %d.png", i);
        int length = snprintf(data, sizeof(data), "picture number %d", i);
        CHECK(fat_save(name, (uint8_t *)data, (size_t)length));
    }
    uint32_t fat_sectors = *(uint32_t *)(disk + 36);
    uint8_t *root = disk + (32 + 2 * (uint64_t)fat_sectors) * 512;
    static char seen[4096][11];
    int count = 0, bad = 0;
    uint32_t *table = (uint32_t *)(disk + 32 * 512);
    for (uint32_t cluster = 2; cluster < 0x0ffffff8; cluster = table[cluster] & 0x0fffffff) {
        uint8_t *at = root + (uint64_t)(cluster - 2) * 4096;
        if (!at[127 * 32] && (table[cluster] & 0x0fffffff) < 0x0ffffff8)
            bad++;
        for (int i = 0; i < 128 && at[i * 32]; i++) {
            uint8_t *raw = at + i * 32;
            if (raw[0] == 0xe5 || raw[11] == 0x0f)
                continue;
            if (memcmp(raw + 8, "PNG", 3))
                bad++;
            for (int k = 0; k < count; k++)
                if (!memcmp(seen[k], raw, 11))
                    bad++;
            memcpy(seen[count++], raw, 11);
        }
    }
    CHECK(count == 250);
    CHECK(bad == 0);
    for (int i = 0; i < 250; i += 2) {
        snprintf(name, sizeof(name), "holiday photo %d.png", i);
        CHECK(fat_delete(name));
    }
    CHECK(fat_save("holiday photo 249.png", (uint8_t *)"new", 3));
    CHECK(fat_use(&device, 0));
    int loaded = 0;
    for (int i = 0; i < fs_count(); i++)
        loaded += !strncmp(fs_entry(i)->name, "disk/holiday", 12);
    CHECK(loaded == 125);
    struct file_node *last = fs_find("disk/holiday photo 249.png");
    CHECK(last && last->size == 3 && !memcmp(last->data, "new", 3));
}

static void test_exit_saves(void)
{
    new_disk();
    memset(&self, 0, sizeof(self));
    self.uid = self.euid = 1000;
    uint64_t fd = open_path("disk/story.txt");
    static char text[] = "do not lose me";
    call(SYS_WRITE, fd, (uint64_t)text, sizeof(text), 0, 0);
    call(SYS_EXIT, 0, 0, 0, 0, 0);
    fs_unlink("disk/story.txt");
    CHECK(fat_use(&device, 0));
    struct file_node *node = fs_find("disk/story.txt");
    CHECK(node && node->size == sizeof(text) && !memcmp(node->data, text, sizeof(text)));
}

static void test_full_disk(void)
{
    new_disk();
    memset(&self, 0, sizeof(self));
    self.uid = self.euid = 1000;
    uint64_t fd = open_path("disk/small.app");
    static char text[] = "fits";
    call(SYS_WRITE, fd, (uint64_t)text, sizeof(text), 0, 0);
    CHECK((int64_t)call(SYS_CLOSE, fd, 0, 0, 0, 0) == 0);
    size_t size = 8 << 20;
    char *big = calloc(size, 1);
    char name[16];
    for (int i = 0; i < 100; i++) {
        snprintf(name, sizeof(name), "fill%d", i);
        if (!fat_save(name, (uint8_t *)big, size))
            break;
    }
    fd = open_path("disk/big.app");
    CHECK((size_t)call(SYS_WRITE, fd, (uint64_t)big, size, 0, 0) == size);
    CHECK((int64_t)call(SYS_CLOSE, fd, 0, 0, 0, 0) < 0);
    free(big);
}

static void test_permissions(void)
{
    new_disk();
    memset(&self, 0, sizeof(self));
    self.uid = self.euid = 1000;
    CHECK((int64_t)open_path("disk/a\n15 1000 disk/secret") < 0);
    CHECK((int64_t)open_path("disk/update.tar") < 0);
    CHECK((int64_t)open_path("disk/boot-started") < 0);
    CHECK((int64_t)open_path("disk/mine.txt") >= 0);
    static struct flint_install request;
    call(SYS_INSTALL, INSTALL_RUN, (uint64_t)&request, sizeof(request), 0, 0);
    CHECK(installs == 0);
    self.uid = 0;
    call(SYS_INSTALL, INSTALL_RUN, (uint64_t)&request, sizeof(request), 0, 0);
    CHECK(installs == 1);
    self.euid = 0;
    CHECK((int64_t)open_path("disk/update.tar") >= 0);
}

static void test_partitions(void)
{
    free(disk);
    disk = calloc(DISK_SECTORS, 512);
    memcpy(disk + 512, "EFI PART", 8);
    disk[512 + 72] = 2;
    disk[512 + 80] = 4;
    *(uint32_t *)(disk + 512 + 84) = 1024;
    block_register(&device);
    storage_init();
}

static uint8_t sent[32][1600];
static size_t sent_length[32];
static int sent_count;
static uint8_t incoming[1600];
static size_t incoming_length;
static const uint8_t my_mac[6] = { 2, 0, 0, 0, 0, 1 };
static void nic_send(const void *frame, size_t length)
{
    if (sent_count < 32) {
        memcpy(sent[sent_count], frame, length);
        sent_length[sent_count++] = length;
    }
}
static size_t nic_receive(void *buffer, size_t size)
{
    size_t length = incoming_length;
    memcpy(buffer, incoming, length);
    incoming_length = 0;
    return length;
}
static void deliver(uint32_t from, uint32_t to, uint8_t protocol, const uint8_t *payload, size_t length)
{
    memset(incoming, 0, sizeof(incoming));
    put16(incoming + 12, 0x0800);
    uint8_t *ip = incoming + 14;
    ip[0] = 0x45;
    put16(ip + 2, (uint16_t)(20 + length));
    ip[8] = 64;
    ip[9] = protocol;
    put32(ip + 12, from);
    put32(ip + 16, to);
    put16(ip + 10, checksum_finish(checksum_add(0, ip, 20)));
    memcpy(ip + 20, payload, length);
    if (protocol == 6) {
        put16(ip + 36, 0);
        uint32_t sum = checksum_add(0, ip + 12, 8) + 6 + (uint32_t)length;
        put16(ip + 36, checksum_finish(checksum_add(sum, ip + 20, length)));
    }
    incoming_length = 34 + length;
    ticks++;
    net_tick();
}
#define ME 0x0a000002u
#define ROUTER 0x0a000001u
static void deliver_udp(uint32_t from, uint32_t to, uint16_t source, uint16_t port, const uint8_t *data, size_t length)
{
    uint8_t datagram[1400] = { 0 };
    put16(datagram, source);
    put16(datagram + 2, port);
    put16(datagram + 4, (uint16_t)(length + 8));
    memcpy(datagram + 8, data, length);
    deliver(from, to, 17, datagram, length + 8);
}
static void deliver_tcp(uint16_t port, uint32_t sequence, uint32_t ack, uint8_t flags, uint16_t window,
                        const void *data, size_t length, int mss)
{
    uint8_t segment[1500] = { 0 };
    size_t header = mss ? 24 : 20;
    put16(segment, 80);
    put16(segment + 2, port);
    put32(segment + 4, sequence);
    put32(segment + 8, ack);
    segment[12] = (uint8_t)(header << 2);
    segment[13] = flags;
    put16(segment + 14, window);
    if (mss) {
        segment[20] = 2;
        segment[21] = 4;
        put16(segment + 22, (uint16_t)mss);
    }
    memcpy(segment + header, data, length);
    deliver(ROUTER, ME, 6, segment, header + length);
}

static void dhcp_reply(uint8_t type)
{
    uint8_t message[300] = { 2, 1, 6 };
    memcpy(message + 4, sent[sent_count - 1] + 42 + 4, 4);
    put32(message + 16, ME);
    put32(message + 236, 0x63825363);
    uint8_t options[] = { 53, 1, type, 1, 4, 255, 255, 255, 0, 3, 4, 10, 0, 0, 1, 6, 4, 10, 0, 0, 1, 54, 4, 10, 0, 0, 1, 255 };
    memcpy(message + 240, options, sizeof(options));
    deliver_udp(ROUTER, 0xffffffff, 67, 68, message, sizeof(message));
}

static void test_network(void)
{
    struct nic card = { "test", nic_send, nic_receive };
    net_attach(&card, my_mac);
    dhcp_reply(2);
    dhcp_reply(5);
    CHECK(net_local_ip() == ME);
    uint8_t arp[28] = { 0, 1, 8, 0, 6, 4, 0, 2, 2, 0, 0, 0, 0, 9 };
    put32(arp + 14, ROUTER);
    put32(arp + 24, ME);
    memset(incoming, 0, 64);
    put16(incoming + 12, 0x0806);
    memcpy(incoming + 14, arp, 28);
    incoming_length = 42;
    net_tick();

    uint32_t ip = 0;
    sent_count = 0;
    CHECK(net_resolve("example.com", &ip) == 0 && sent_count == 1);
    uint8_t *query = sent[0] + 42;
    uint16_t port = get16(sent[0] + 34);
    size_t query_length = sent_length[0] - 42;
    uint8_t answer[512] = { 0 };
    memcpy(answer, query, query_length);
    put16(answer + 2, 0x8180);
    put16(answer + 6, 1);
    uint8_t record[] = { 0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 6, 6, 6, 6 };
    memcpy(answer + query_length, record, sizeof(record));
    deliver_udp(0x08080808, ME, 53, port, answer, query_length + sizeof(record));
    CHECK(net_resolve("example.com", &ip) == 0);
    answer[query_length + 12] = 9;
    deliver_udp(ROUTER, ME, 53, port, answer, query_length + sizeof(record));
    CHECK(net_resolve("example.com", &ip) == 1 && ip == 0x09060606);
    CHECK(net_resolve("bad..name", &ip) == -1);
    CHECK(net_resolve("one.example", &ip) == 0);
    uint16_t first_id = get16(sent[sent_count - 1] + 42);
    int before = sent_count;
    CHECK(net_resolve("two.example", &ip) == 0 && sent_count == before);
    CHECK(first_id != get16(query) + 1 || get16(sent[before - 1] + 34) != port);

    sent_count = 0;
    int socket = tcp_connect(ROUTER, 80, 1);
    CHECK(socket >= 0 && sent_count == 1);
    port = get16(sent[0] + 34);
    uint32_t mine = get32(sent[0] + 38) + 1;
    uint32_t theirs = 1000;
    deliver_tcp(port, 0, 0, 0x04, 0, 0, 0, 0);
    CHECK(tcp_status(socket, 1) == TCP_SYN_SENT);
    deliver_tcp(port, theirs++, mine, 0x12, 8000, 0, 0, 500);
    CHECK(tcp_status(socket, 1) == TCP_ESTABLISHED);
    deliver_tcp(port, theirs + 5000000, mine, 0x04, 8000, 0, 0, 0);
    CHECK(tcp_status(socket, 1) == TCP_ESTABLISHED);
    char data[2000];
    memset(data, 'x', sizeof(data));
    sent_count = 0;
    tcp_send(socket, 1, data, 1000);
    CHECK(sent_count == 2 && get16(sent[0] + 16) == 540);
    mine += 1000;
    deliver_tcp(port, theirs, mine, 0x10, 8000, "hello", 5, 0);
    deliver_tcp(port, theirs, mine, 0x10, 8000, "hello world", 11, 0);
    char text[32] = { 0 };
    CHECK(tcp_recv(socket, 1, text, 32) == 11 && !strcmp(text, "hello world"));
    theirs += 11;
    sent_count = 0;
    deliver_tcp(port, theirs - 1, mine, 0x10, 8000, 0, 0, 0);
    CHECK(sent_count == 1);
    deliver_tcp(port, theirs, mine, 0x10, 0, 0, 0, 0);
    sent_count = 0;
    tcp_send(socket, 1, "stuck", 5);
    CHECK(sent_count == 0);
    for (int i = 0; i < 8000; i++) {
        ticks++;
        net_tick();
        if (sent_count && i % 700 == 0)
            deliver_tcp(port, theirs, mine, 0x10, 0, 0, 0, 0);
    }
    CHECK(sent_count > 3 && tcp_status(socket, 1) == TCP_ESTABLISHED);
    sent_count = 0;
    deliver_tcp(port, theirs, mine + 1, 0x10, 8000, 0, 0, 0);
    CHECK(sent_count == 1 && !memcmp(sent[0] + 54, "tuck", 4));
    deliver_tcp(port, theirs, mine + 5, 0x04, 8000, 0, 0, 0);
    CHECK(tcp_status(socket, 1) == TCP_RESET);
}

#ifndef OLD_KERNEL
static void test_random(void)
{
    uint32_t input[16] = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574, 0x03020100, 0x07060504, 0x0b0a0908, 0x0f0e0d0c,
                           0x13121110, 0x17161514, 0x1b1a1918, 0x1f1e1d1c, 1, 0x09000000, 0x4a000000, 0 };
    uint32_t output[16];
    chacha20_block(input, output);
    CHECK(output[0] == 0xe4e7f110 && output[1] == 0x15593bd1 && output[15] == 0x4e3c50a2);
    uint8_t a[100], b[100];
    random_fill(a, sizeof(a));
    random_fill(b, sizeof(b));
    CHECK(memcmp(a, b, sizeof(a)));
}
#else
static void test_random(void) {}
#endif

static const struct { const char *name; void (*run)(void); } tests[] = {
    { "screen", test_screen },         { "window", test_window },   { "elf", test_elf },
    { "heap", test_heap },             { "fat", test_fat },         { "exit", test_exit_saves },
    { "full disk", test_full_disk },
    { "permissions", test_permissions }, { "partitions", test_partitions }, { "network", test_network },
    { "random", test_random },
};

int main(int argc, char **argv)
{
    setbuf(stdout, 0);
    heap_init(64 << 20);
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        if (argc > 1 && strcmp(argv[1], tests[i].name))
            continue;
        int before = failures;
        tests[i].run();
        printf("%s %s\n", failures == before ? "ok  " : "FAIL", tests[i].name);
    }
    return failures != 0;
}
