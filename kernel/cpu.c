#include "kernel.h"

struct __attribute__((packed)) tss {
    uint32_t reserved0;
    uint64_t rsp[3];
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iopb;
};

struct __attribute__((packed)) descriptor_pointer {
    uint16_t limit;
    uint64_t base;
};

struct __attribute__((packed)) idt_gate {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t type;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t reserved;
};

extern const uint64_t isr_stub_table[256];

static uint64_t gdt[5 + 2 * MAX_CPUS];
static struct tss tss[MAX_CPUS];
static struct idt_gate idt[256];
static uint8_t double_fault_stacks[MAX_CPUS][8192] __attribute__((aligned(16)));
static volatile uint64_t ticks;
static struct spinlock big_lock;

static const char *const exception_names[32] = {
    "divide error", "debug", "nmi", "breakpoint", "overflow", "bound range", "invalid opcode",
    "device not available", "double fault", "coprocessor overrun", "invalid tss", "segment not present",
    "stack fault", "general protection", "page fault", "reserved", "x87 fault", "alignment check",
    "machine check", "simd fault", "virtualization", "control protection",
};

void gdt_init(void)
{
    gdt[1] = 0x00af9a000000ffff;
    gdt[2] = 0x00cf92000000ffff;
    gdt[3] = 0x00cff2000000ffff;
    gdt[4] = 0x00affa000000ffff;
    for (int cpu = 0; cpu < MAX_CPUS; cpu++) {
        uint64_t base = (uint64_t)&tss[cpu];
        uint64_t limit = sizeof(tss[cpu]) - 1;
        gdt[5 + cpu * 2] = (limit & 0xffff) | ((base & 0xffffff) << 16) | (0x89ULL << 40) |
                           (((limit >> 16) & 0xf) << 48) | (((base >> 24) & 0xff) << 56);
        gdt[6 + cpu * 2] = base >> 32;
        tss[cpu].iopb = sizeof(tss[cpu]);
        tss[cpu].ist[0] = (uint64_t)(double_fault_stacks[cpu] + sizeof(double_fault_stacks[cpu]));
    }
    gdt_load(0);
}

void gdt_load(int cpu)
{
    struct descriptor_pointer pointer = { sizeof(gdt) - 1, (uint64_t)gdt };
    __asm__ volatile("lgdt %0\n"
                     "pushq %1\n"
                     "leaq 1f(%%rip), %%rax\n"
                     "pushq %%rax\n"
                     "lretq\n"
                     "1:\n"
                     "movw %w2, %%ds\n"
                     "movw %w2, %%es\n"
                     "movw %w2, %%ss\n"
                     "movw %w2, %%fs\n"
                     "movw %w2, %%gs\n"
                     :
                     : "m"(pointer), "i"(KERNEL_CODE), "r"(KERNEL_DATA)
                     : "rax", "memory");
    __asm__ volatile("ltr %w0" : : "r"(TSS_SELECTOR + cpu * 16));
}

static uint8_t fpu_template[FPU_STATE_SIZE] __attribute__((aligned(16)));

void fpu_enable(void)
{
    uint64_t cr0, cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 = (cr0 & ~(1ULL << 2)) | (1ULL << 1);
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ULL << 9) | (1ULL << 10);
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4));
    uint32_t mxcsr = 0x1f80;
    __asm__ volatile("fninit; ldmxcsr %0" : : "m"(mxcsr) : "memory");
}

void fpu_init(void)
{
    fpu_enable();
    __asm__ volatile("fxsave %0" : "=m"(fpu_template) : : "memory");
}

void fpu_initial_state(uint8_t *state)
{
    memcpy(state, fpu_template, FPU_STATE_SIZE);
}

void tss_set_kernel_stack(uint64_t top)
{
    tss[cpu_index()].rsp[0] = top;
}

static void idt_set(int vector, uint64_t handler, uint8_t type, uint8_t ist)
{
    idt[vector] = (struct idt_gate){
        .offset_low = handler & 0xffff,
        .selector = KERNEL_CODE,
        .ist = ist,
        .type = type,
        .offset_mid = (handler >> 16) & 0xffff,
        .offset_high = handler >> 32,
    };
}

void idt_init(void)
{
    for (int vector = 0; vector < 256; vector++)
        idt_set(vector, isr_stub_table[vector], 0x8e, vector == 8 ? 1 : 0);
    idt_set(0x80, isr_stub_table[0x80], 0xee, 0);
    idt_load();
}

void idt_load(void)
{
    struct descriptor_pointer pointer = { sizeof(idt) - 1, (uint64_t)idt };
    __asm__ volatile("lidt %0" : : "m"(pointer));
}


void pic_init(void)
{
    outb(0x20, 0x11);
    outb(0xa0, 0x11);
    outb(0x21, 0x20);
    outb(0xa1, 0x28);
    outb(0x21, 0x04);
    outb(0xa1, 0x02);
    outb(0x21, 0x01);
    outb(0xa1, 0x01);
    outb(0x21, 0xf8);
    outb(0xa1, 0xef);
}

void pic_eoi(int irq)
{
    if (irq >= 8)
        outb(0xa0, 0x20);
    outb(0x20, 0x20);
}

void pit_init(uint32_t hz)
{
    uint32_t divisor = 1193182 / hz;
    outb(0x43, 0x36);
    outb(0x40, divisor & 0xff);
    outb(0x40, divisor >> 8);
}

uint64_t timer_ticks(void)
{
    return ticks;
}

uint64_t uptime_ms(void)
{
    return ticks * 1000 / TIMER_HZ;
}

static struct interrupt_frame *handle_exception(struct interrupt_frame *frame)
{
    const char *name = frame->vector < 32 && exception_names[frame->vector] ? exception_names[frame->vector] : "unknown";
    if ((frame->cs & 3) == 3) {
        struct process *process = proc_current();
        kprintf("flint: process %d (%s) killed: %s at %p, error %x, cr2 %p\n", process->pid, process->name, name,
                (void *)frame->rip, (unsigned)frame->error_code, (void *)read_cr2());
        proc_exit(-1);
        return proc_schedule(frame);
    }
    panic("%s at %p error %x cr2 %p", name, (void *)frame->rip, (unsigned)frame->error_code, (void *)read_cr2());
}

static struct interrupt_frame *dispatch(struct interrupt_frame *frame)
{
    switch (frame->vector) {
    case CORE_TIMER_VECTOR:
        lapic_eoi();
        return proc_schedule(frame);
    case SPURIOUS_VECTOR:
        return frame;
    case 0 ... 31:
        return handle_exception(frame);
    case 32:
        ticks++;
        pic_eoi(0);
        net_tick();
        usb_poll();
        wifi_poll();
        aml_poll();
        proc_wake_sleepers();
        if (ticks % 10 == 0)
            return proc_schedule(frame);
        return frame;
    case 33:
        keyboard_irq();
        pic_eoi(1);
        return frame;
    case 44:
        mouse_irq();
        pic_eoi(12);
        return frame;
    case 39:
    case 47:
        return frame;
    case 0x80:
        return syscall_dispatch(frame);
    default:
        if (frame->vector >= 32 && frame->vector < 48)
            pic_eoi((int)frame->vector - 32);
        return frame;
    }
}

static bool needs_big_lock(const struct interrupt_frame *frame)
{
    if (frame->vector == CORE_TIMER_VECTOR || frame->vector == SPURIOUS_VECTOR)
        return false;
    if (frame->vector < 32 && (frame->cs & 3) != 3)
        return false;
    if (frame->vector != 0x80)
        return true;
    switch (frame->rax) {
    case SYS_GETPID:
    case SYS_UPTIME:
    case SYS_TIME:
    case SYS_YIELD:
    case SYS_SLEEP:
    case SYS_ALLOC:
    case SYS_FB_INFO:
    case SYS_FB_PRESENT:
    case SYS_WIN_PRESENT:
    case SYS_WIN_POLL:
    case SYS_WIN_SEND:
    case SYS_WIN_LIST:
    case SYS_WIN_BLIT:
        return false;
    default:
        return true;
    }
}

struct interrupt_frame *interrupt_dispatch(struct interrupt_frame *frame)
{
    bool big = needs_big_lock(frame);
    if (big)
        spin_lock(&big_lock);
    struct interrupt_frame *next = dispatch(frame);
    if (big)
        spin_unlock(&big_lock);
    return next;
}

void interrupt_finish(void)
{
    proc_switch_done();
}
