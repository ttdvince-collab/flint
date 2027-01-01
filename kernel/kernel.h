#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flint/abi.h>
#include <flint/common.h>

#define PAGE_SIZE 4096
#define KERNEL_CODE 0x08
#define KERNEL_DATA 0x10
#define USER_DATA 0x1b
#define USER_CODE 0x23
#define TSS_SELECTOR 0x28
#define TIMER_HZ 1000
#define USER_TOP 0x0000800000000000ULL

struct interrupt_frame {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector, error_code;
    uint64_t rip, cs, rflags, rsp, ss;
};

static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outl(uint16_t port, uint32_t value)
{
    __asm__ volatile("outl %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint32_t inl(uint16_t port)
{
    uint32_t value;
    __asm__ volatile("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline uint64_t read_cr2(void)
{
    uint64_t value;
    __asm__ volatile("mov %%cr2, %0" : "=r"(value));
    return value;
}

static inline uint64_t read_cr3(void)
{
    uint64_t value;
    __asm__ volatile("mov %%cr3, %0" : "=r"(value));
    return value;
}

static inline void write_cr3(uint64_t value)
{
    __asm__ volatile("mov %0, %%cr3" : : "r"(value) : "memory");
}

void serial_init(void);
void serial_write(const char *text, size_t length);

void fb_init(void *address, uint64_t width, uint64_t height, uint64_t pitch);
struct surface *fb_surface(void);
void fb_blit_user(const uint32_t *pixels, int x, int y, int w, int h);
void console_init(int top);
void console_write(const char *text, size_t length);
void console_detach(void);
size_t console_read(char *buffer, size_t length, uint64_t *position);
void kprintf(const char *fmt, ...);
__attribute__((noreturn)) void panic(const char *fmt, ...);

#define MAX_CPUS 16

struct spinlock {
    volatile int value;
};

static inline void spin_lock(struct spinlock *lock)
{
    while (__atomic_exchange_n(&lock->value, 1, __ATOMIC_ACQUIRE))
        while (__atomic_load_n(&lock->value, __ATOMIC_RELAXED))
            __asm__ volatile("pause");
}

static inline void spin_unlock(struct spinlock *lock)
{
    __atomic_store_n(&lock->value, 0, __ATOMIC_RELEASE);
}
#define CORE_TIMER_VECTOR 0x40
#define SPURIOUS_VECTOR 0xff

void gdt_init(void);
void gdt_load(int cpu);
void idt_load(void);
void fpu_enable(void);
void fpu_init(void);
int cpu_index(void);
int cpu_count(void);
void lapic_eoi(void);
void smp_start(void);
void smp_stop_others(void);
void proc_switch_done(void);
extern struct spinlock fb_lock;
void interrupt_finish(void);
void proc_cpu_start(int cpu);
void fpu_initial_state(uint8_t *state);
void tss_set_kernel_stack(uint64_t top);
void idt_init(void);
void pic_init(void);
void pic_eoi(int irq);
void pit_init(uint32_t hz);
uint64_t timer_ticks(void);
uint64_t uptime_ms(void);

void pmm_init(void);
uint64_t pmm_alloc(void);
uint64_t pmm_alloc_contiguous(size_t pages);
void pmm_free(uint64_t phys);
uint64_t pmm_total_bytes(void);
uint64_t pmm_used_bytes(void);
void *phys_to_virt(uint64_t phys);

#define PTE_PRESENT 1ULL
#define PTE_WRITE 2ULL
#define PTE_USER 4ULL

void vmm_init(void);
uint64_t vmm_create_space(void);
void vmm_destroy_space(uint64_t space);
bool vmm_map(uint64_t space, uint64_t virt, uint64_t phys, uint64_t flags);
uint64_t vmm_translate(uint64_t space, uint64_t virt);
bool vmm_map_fresh(uint64_t space, uint64_t virt, size_t length);
bool vmm_copy_out(uint64_t space, uint64_t virt, const void *src, size_t length);
bool vmm_copy_in(uint64_t space, void *dest, uint64_t virt, size_t length);

void heap_init(size_t bytes);
void *kmalloc(size_t size);
void *kzalloc(size_t size);
void kfree(void *pointer);

void input_init(void);
void keyboard_irq(void);
void mouse_irq(void);
bool input_poll(struct flint_event *event);
void input_push(struct flint_event event);

struct file_node {
    char name[FLINT_NAME_MAX];
    uint8_t *data;
    size_t size;
    size_t capacity;
    bool dirty;
    uint32_t owner;
    uint32_t mode;
    struct file_node *next;
};

bool perm_can_read(const struct file_node *node, uint32_t user);
bool perm_can_write(const struct file_node *node, uint32_t user);
bool perm_can_create(const char *path, uint32_t user);
void perm_load(void);
void perm_save(void);

void fs_init(const void *archive, size_t size);
void update_apply(void);
void hda_init(void);
int64_t hda_write(const uint8_t *data, size_t length);
int64_t hda_pending(void);
void hda_stop(void);
bool hda_present(void);
struct file_node *fs_find(const char *name);
struct file_node *fs_create(const char *name);
bool fs_unlink(const char *name);
struct file_node *fs_entry(int index);
int fs_count(void);
size_t fs_read(struct file_node *node, size_t offset, void *buffer, size_t length);
size_t fs_write(struct file_node *node, size_t offset, const void *buffer, size_t length);
void fs_truncate(struct file_node *node);

bool elf_load(uint64_t space, const uint8_t *image, size_t size, uint64_t *entry, uint64_t *end);

#define MAX_FILES 16

struct open_file {
    struct file_node *node;
    size_t offset;
};

#define FPU_STATE_SIZE 512

struct process {
    uint8_t fpu[FPU_STATE_SIZE] __attribute__((aligned(16)));
    int pid;
    enum flint_proc_state state;
    char name[32];
    uint64_t space;
    uint8_t *kernel_stack;
    struct interrupt_frame *frame;
    uint64_t wake_tick;
    int wait_pid;
    uint64_t heap_end;
    int last_cpu;
    int switches;
    uint32_t uid;
    uint32_t euid;
    struct open_file files[MAX_FILES];
};

void proc_init(void);
#define ARGS_MAX 256

int proc_spawn(const char *path, const char *args);
struct process *proc_current(void);
struct interrupt_frame *proc_schedule(struct interrupt_frame *frame);
void proc_exit(int code);
void proc_sleep(uint64_t ms);
int proc_wait(int pid);
void proc_wake_sleepers(void);
int proc_list(struct flint_proc_info *out, int max);
int proc_count(void);
bool proc_file_in_use(struct file_node *node);

struct interrupt_frame *syscall_dispatch(struct interrupt_frame *frame);

struct pci_device {
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    uint8_t class;
    uint8_t subclass;
    uint8_t prog_if;
    uint16_t vendor;
    uint16_t device;
};

void pci_init(void);
uint32_t pci_read(const struct pci_device *dev, uint8_t offset);
void pci_write(const struct pci_device *dev, uint8_t offset, uint32_t value);
struct pci_device *pci_find_id(const uint32_t *ids, size_t count);
struct pci_device *pci_find_class(uint8_t class, uint8_t subclass, uint8_t prog_if, int index);
void *pci_map_bar(const struct pci_device *dev, int index, size_t length);
void *vmm_map_mmio(uint64_t phys, size_t length);

void device_add(const char *fmt, ...);
void device_remove_prefix(const char *fmt, ...);
int device_list(char (*out)[FLINT_DEVICE_NAME], int max);

struct block_device {
    char name[16];
    uint64_t sectors;
    uint32_t sector_size;
    bool (*read)(struct block_device *dev, uint64_t lba, uint32_t count, void *buffer);
    bool (*write)(struct block_device *dev, uint64_t lba, uint32_t count, const void *buffer);
    void *driver;
};

void block_register(struct block_device *dev);
void storage_init(void);
void ahci_init(void);
void nvme_init(void);
bool fat_mount(struct block_device *dev, uint64_t start);
bool fat_mount_installed(struct block_device *dev, uint64_t start);
bool fat_save(const char *name, const uint8_t *data, size_t size);
bool fat_delete(const char *name);
bool fat_owns(const char *path);
#define SAFE_MODE_NODE "disk/safe-mode"
#define BOOT_MARK_NODE "disk/boot-started"
struct block_device *fat_device(void);
bool fat_format(struct block_device *dev, uint64_t start, uint64_t sectors);
bool fat_use(struct block_device *dev, uint64_t start);
bool fat_write_in(const char *first, const char *second, const char *name, const uint8_t *data, size_t size);
int block_count(void);
struct block_device *block_get(int index);
int64_t install_call(int op, void *argument, size_t size);
bool wifi_connected(void);
void wifi_autostart(void);
extern const void *boot_initrd;
extern size_t boot_initrd_size;
extern const void *boot_kernel;
extern size_t boot_kernel_size;
const char *fat_name(const char *path);

void usb_init(void);
void usb_poll(void);

void acpi_init(void);
void aml_init(const uint8_t *dsdt, const uint8_t *const *ssdts, int ssdt_count, const uint8_t *ecdt);
void aml_poll(void);
void acpi_late_init(void);
void aml_status(struct flint_power_status *out);
void aml_backlight(bool on);
__attribute__((noreturn)) void power_off(void);
__attribute__((noreturn)) void power_reboot(void);

struct nic {
    const char *name;
    void (*send)(const void *frame, size_t length);
    size_t (*receive)(void *buffer, size_t size);
};

bool e1000_init(uint8_t mac[6], struct nic *nic);
bool rtl8169_init(uint8_t mac[6], struct nic *nic);

void net_init(void);
void wifi_init(void);
int64_t wifi_call(int op, void *argument, size_t size);
void wifi_set_state(int state, const char *fmt, ...);
void wifi_set_chip(const char *name);
void wifi_add_network(const char *ssid, int signal, bool secure, int channel);
bool iwl_probe(void);
void iwl_start(void);
int iwl_scan(void);
uint32_t net_local_ip(void);
void iwl_poll(void);
void wifi_poll(void);
void wifi_scan_finished(void);
int iwl_connect(const char *ssid, const char *password);
void iwl_disconnect(void);
bool net_attach(struct nic *card, const uint8_t mac[6]);
void net_detach(void);
void net_tick(void);
void net_info(struct flint_net_info *info);
int net_resolve(const char *name, uint32_t *ip);

int tcp_connect(uint32_t ip, uint16_t port, int owner);
int tcp_status(int socket, int owner);
int64_t tcp_send(int socket, int owner, const void *data, size_t length);
int64_t tcp_recv(int socket, int owner, void *buffer, size_t length);
int tcp_close(int socket, int owner);
void tcp_release_owner(int owner);

void clock_init(void);
uint64_t clock_unix_time(void);
bool clock_has_rdrand(void);
void entropy_add(uint64_t value);
void random_fill(uint8_t *buffer, size_t length);
void chacha20_block(const uint32_t input[16], uint32_t output[16]);

int window_create(int owner, const char *title, int width, int height);
int window_destroy(int id, int owner);
void window_release_owner(int owner);
int window_present(int id, int owner, const uint32_t *pixels);
size_t window_pixel_bytes(int id);
int window_poll(int id, int owner, struct flint_event *event);
int window_send(int id, const struct flint_event *event);
int window_list(struct flint_window_info *out, int max);
int window_blit(int id, uint32_t *dest, int dest_width, int dest_height, int x, int y);
