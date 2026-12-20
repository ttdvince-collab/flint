#include "kernel.h"

#define MAX_PROCESSES 32
#define KERNEL_STACK_SIZE 16384
#define USER_STACK_TOP 0x0000700000000000ULL
#define USER_STACK_SIZE (256 * 1024)

static struct process table[MAX_PROCESSES];
static struct process idle[MAX_CPUS];
static struct process *running[MAX_CPUS];
static int next_pid = 1;

#define current (running[cpu_index()])

void proc_init(void)
{
    running[0] = &table[0];
    table[0].pid = 0;
    table[0].state = PROC_RUNNING;
    table[0].space = read_cr3() & 0x000ffffffffff000ULL;
    str_copy(table[0].name, "idle", sizeof(table[0].name));
}

void proc_cpu_start(int cpu)
{
    idle[cpu].pid = 0;
    idle[cpu].state = PROC_RUNNING;
    idle[cpu].space = table[0].space;
    str_copy(idle[cpu].name, "idle", sizeof(idle[cpu].name));
    running[cpu] = &idle[cpu];
}

struct process *proc_current(void)
{
    return current;
}

static bool on_some_cpu(const struct process *process)
{
    for (int cpu = 0; cpu < MAX_CPUS; cpu++)
        if (running[cpu] == process)
            return true;
    return false;
}

static struct process *free_slot(void)
{
    for (int i = 1; i < MAX_PROCESSES; i++)
        if (table[i].state == PROC_UNUSED)
            return &table[i];
    return 0;
}

static const char *base_name(const char *path)
{
    const char *name = path;
    for (const char *c = path; *c; c++)
        if (*c == '/')
            name = c + 1;
    return name;
}

static void release(struct process *process)
{
    if (process->space)
        vmm_destroy_space(process->space);
    kfree(process->kernel_stack);
    memset(process, 0, sizeof(*process));
}

static struct interrupt_frame *initial_frame(struct process *process, uint64_t entry, uint64_t args)
{
    struct interrupt_frame *frame =
        (struct interrupt_frame *)(process->kernel_stack + KERNEL_STACK_SIZE - sizeof(struct interrupt_frame));
    memset(frame, 0, sizeof(*frame));
    frame->rip = entry;
    frame->cs = USER_CODE;
    frame->rflags = 0x202;
    frame->rsp = args - 8;
    frame->rdi = args;
    frame->ss = USER_DATA;
    return frame;
}

int proc_spawn(const char *path, const char *args)
{
    struct file_node *node = fs_find(path);
    struct process *process = free_slot();
    if (!node || !process)
        return -1;
    process->space = vmm_create_space();
    process->kernel_stack = kmalloc(KERNEL_STACK_SIZE);
    uint64_t entry;
    uint64_t end;
    if (!process->space || !process->kernel_stack || !elf_load(process->space, node->data, node->size, &entry, &end) ||
        !vmm_map_fresh(process->space, USER_STACK_TOP - USER_STACK_SIZE, USER_STACK_SIZE)) {
        release(process);
        return -1;
    }
    uint64_t args_address = USER_STACK_TOP - ARGS_MAX;
    vmm_copy_out(process->space, args_address, args, strlen(args) + 1);
    process->pid = next_pid++;
    str_copy(process->name, base_name(path), sizeof(process->name));
    process->heap_end = (end + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);
    process->frame = initial_frame(process, entry, args_address);
    fpu_initial_state(process->fpu);
    process->state = PROC_READY;
    return process->pid;
}

static void reap(void)
{
    for (int i = 1; i < MAX_PROCESSES; i++)
        if (table[i].state == PROC_DEAD && !on_some_cpu(&table[i]))
            release(&table[i]);
}

static struct process *pick_next(int cpu, struct process *previous)
{
    int start = previous >= table && previous < table + MAX_PROCESSES ? (int)(previous - table) : 0;
    for (int offset = 1; offset <= MAX_PROCESSES; offset++) {
        struct process *candidate = &table[(start + offset) % MAX_PROCESSES];
        if (candidate != &table[0] && candidate->state == PROC_READY)
            return candidate;
    }
    return cpu == 0 ? &table[0] : &idle[cpu];
}

struct interrupt_frame *proc_schedule(struct interrupt_frame *frame)
{
    int cpu = cpu_index();
    struct process *previous = running[cpu];
    previous->frame = frame;
    __asm__ volatile("fxsave %0" : "=m"(previous->fpu) : : "memory");
    if (previous->state == PROC_RUNNING)
        previous->state = PROC_READY;
    reap();
    struct process *next = pick_next(cpu, previous);
    next->state = PROC_RUNNING;
    if (next != previous)
        next->switches++;
    next->last_cpu = cpu;
    running[cpu] = next;
    __asm__ volatile("fxrstor %0" : : "m"(next->fpu) : "memory");
    if (next->kernel_stack)
        tss_set_kernel_stack((uint64_t)(next->kernel_stack + KERNEL_STACK_SIZE));
    if ((read_cr3() & 0x000ffffffffff000ULL) != next->space)
        write_cr3(next->space);
    return next->frame;
}

void proc_exit(int code)
{
    for (int i = 1; i < MAX_PROCESSES; i++) {
        struct process *waiter = &table[i];
        if (waiter->state == PROC_WAITING && waiter->wait_pid == current->pid) {
            waiter->frame->rax = (uint64_t)(int64_t)code;
            waiter->state = PROC_READY;
        }
    }
    memset(current->files, 0, sizeof(current->files));
    tcp_release_owner(current->pid);
    window_release_owner(current->pid);
    current->state = PROC_DEAD;
}

void proc_sleep(uint64_t ms)
{
    current->wake_tick = timer_ticks() + ms * TIMER_HZ / 1000;
    current->state = PROC_SLEEPING;
}

int proc_wait(int pid)
{
    for (int i = 1; i < MAX_PROCESSES; i++) {
        struct process *target = &table[i];
        if (target->pid == pid && target != current && target->state != PROC_UNUSED && target->state != PROC_DEAD) {
            current->wait_pid = pid;
            current->state = PROC_WAITING;
            return 0;
        }
    }
    return -1;
}

void proc_wake_sleepers(void)
{
    uint64_t now = timer_ticks();
    for (int i = 1; i < MAX_PROCESSES; i++)
        if (table[i].state == PROC_SLEEPING && table[i].wake_tick <= now)
            table[i].state = PROC_READY;
}

int proc_list(struct flint_proc_info *out, int max)
{
    int count = 0;
    for (int i = 0; i < MAX_PROCESSES && count < max; i++) {
        if (table[i].state == PROC_UNUSED || table[i].state == PROC_DEAD)
            continue;
        out[count].pid = table[i].pid;
        out[count].state = table[i].state;
        str_copy(out[count].name, table[i].name, sizeof(out[count].name));
        out[count].cpu = table[i].last_cpu;
        out[count].switches = table[i].switches;
        count++;
    }
    return count;
}

int proc_count(void)
{
    struct flint_proc_info scratch[MAX_PROCESSES];
    return proc_list(scratch, MAX_PROCESSES);
}

bool proc_file_in_use(struct file_node *node)
{
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (table[i].state == PROC_UNUSED)
            continue;
        for (int fd = 0; fd < MAX_FILES; fd++)
            if (table[i].files[fd].node == node)
                return true;
    }
    return false;
}
