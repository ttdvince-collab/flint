#include <limine.h>

#include "kernel.h"

#define LAPIC_ID 0x20
#define LAPIC_TPR 0x80
#define LAPIC_EOI 0xb0
#define LAPIC_SVR 0xf0
#define LAPIC_TIMER 0x320
#define LAPIC_INITIAL 0x380
#define LAPIC_CURRENT 0x390
#define LAPIC_DIVIDE 0x3e0
#define LAPIC_ICR_LOW 0x300
#define AP_STACK_SIZE 16384
#define CORE_TIMER_HZ 100

__attribute__((used, section(".limine_requests"))) static volatile struct limine_smp_request smp_request = {
    .id = LIMINE_SMP_REQUEST,
    .revision = 0,
    .flags = 0,
};

static volatile uint8_t *lapic;
static int8_t apic_to_cpu[256];
static uint8_t *ap_stacks[MAX_CPUS];
static uint64_t kernel_space;
static volatile int online = 1;

static uint64_t read_msr(uint32_t msr)
{
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return (uint64_t)high << 32 | low;
}

static uint32_t lapic_read(uint32_t offset)
{
    return *(volatile uint32_t *)(lapic + offset);
}

static void lapic_write(uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(lapic + offset) = value;
}

int cpu_index(void)
{
    if (!lapic)
        return 0;
    int cpu = apic_to_cpu[lapic_read(LAPIC_ID) >> 24];
    return cpu < 0 ? 0 : cpu;
}

int cpu_count(void)
{
    return online;
}

void smp_stop_others(void)
{
    if (!lapic || online < 2)
        return;
    lapic_write(LAPIC_ICR_LOW, (3u << 18) | (4u << 8));
}

void lapic_eoi(void)
{
    lapic_write(LAPIC_EOI, 0);
}

static uint32_t calibrate_timer(void)
{
    lapic_write(LAPIC_DIVIDE, 0x3);
    lapic_write(LAPIC_TIMER, 1u << 16);
    uint64_t start = timer_ticks();
    while (timer_ticks() == start)
        __asm__ volatile("pause");
    start = timer_ticks();
    lapic_write(LAPIC_INITIAL, 0xffffffff);
    while (timer_ticks() - start < TIMER_HZ / 20)
        __asm__ volatile("pause");
    uint32_t elapsed = 0xffffffff - lapic_read(LAPIC_CURRENT);
    lapic_write(LAPIC_INITIAL, 0);
    return elapsed * 20 / CORE_TIMER_HZ;
}

static void disable_smap(void)
{
    uint64_t cr4;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 &= ~(1ULL << 21);
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4));
}

__attribute__((noreturn)) static void ap_main(struct limine_smp_info *info)
{
    int cpu = (int)info->extra_argument;
    write_cr3(kernel_space);
    disable_smap();
    gdt_load(cpu);
    idt_load();
    fpu_enable();
    lapic_write(LAPIC_TPR, 0);
    lapic_write(LAPIC_SVR, 0x100 | SPURIOUS_VECTOR);
    proc_cpu_start(cpu);
    uint32_t count = calibrate_timer();
    lapic_write(LAPIC_DIVIDE, 0x3);
    lapic_write(LAPIC_TIMER, CORE_TIMER_VECTOR | (1u << 17));
    lapic_write(LAPIC_INITIAL, count ? count : 100000);
    __atomic_add_fetch(&online, 1, __ATOMIC_SEQ_CST);
    for (;;)
        __asm__ volatile("sti; hlt");
}

static void ap_entry(struct limine_smp_info *info)
{
    uint8_t *stack = ap_stacks[info->extra_argument];
    __asm__ volatile("mov %0, %%rsp\n"
                     "xor %%ebp, %%ebp\n"
                     "call *%2\n"
                     "ud2\n"
                     :
                     : "r"(stack + AP_STACK_SIZE), "D"(info), "r"(ap_main)
                     : "memory");
    __builtin_unreachable();
}

void smp_start(void)
{
    struct limine_smp_response *response = smp_request.response;
    for (int i = 0; i < 256; i++)
        apic_to_cpu[i] = -1;
    if (!response || response->cpu_count < 2) {
        kprintf("smp: 1 core\n");
        return;
    }
    kernel_space = read_cr3() & 0x000ffffffffff000ULL;
    lapic = vmm_map_mmio(read_msr(0x1b) & 0x000ffffffffff000ULL, 4096);
    apic_to_cpu[response->bsp_lapic_id & 0xff] = 0;
    int next = 1;
    for (uint64_t i = 0; i < response->cpu_count && next < MAX_CPUS; i++) {
        struct limine_smp_info *info = response->cpus[i];
        if (info->lapic_id == response->bsp_lapic_id || info->lapic_id > 255)
            continue;
        ap_stacks[next] = kmalloc(AP_STACK_SIZE);
        if (!ap_stacks[next])
            break;
        apic_to_cpu[info->lapic_id] = (int8_t)next;
        info->extra_argument = (uint64_t)next;
        __atomic_store_n(&info->goto_address, ap_entry, __ATOMIC_SEQ_CST);
        next++;
    }
    kprintf("smp: starting %d more cores\n", next - 1);
}
