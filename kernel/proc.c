#include "kernel.h"

#define MAX_PROCESSES 32
#define KERNEL_STACK_SIZE 16384
#define USER_STACK_TOP 0x0000700000000000ULL
#define USER_STACK_SIZE (256 * 1024)

static struct process table[MAX_PROCESSES];
static struct process idle[MAX_CPUS];
static struct process *running[MAX_CPUS];
static int next_pid = 1;
static struct spinlock sched_lock;
static bool switch_pending[MAX_CPUS];

#define MAX_SLEEP_MS (365ULL * 24 * 3600 * 1000)
#define PROC_CLAIMED ((enum flint_proc_state)100)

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

static struct process *claim_slot(void)
{
    spin_lock(&sched_lock);
    struct process *found = 0;
    for (int i = 1; i < MAX_PROCESSES; i++) {
        if (table[i].state == PROC_UNUSED) {
            found = &table[i];
            found->state = PROC_CLAIMED;
            break;
        }
    }
    spin_unlock(&sched_lock);
    return found;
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
    if (!node)
        return -1;
    struct process *process = claim_slot();
    if (!process)
        return -1;
    process->space = vmm_create_space();
    process->kernel_stack = kmalloc(KERNEL_STACK_SIZE);
    uint64_t entry;
    uint64_t end;
    if (!process->space || !process->kernel_stack || !elf_load(process->space, node->data, node->size, &entry, &end) ||
        !vmm_map_fresh(process->space, USER_STACK_TOP - USER_STACK_SIZE, USER_STACK_SIZE)) {
        spin_lock(&sched_lock);
        release(process);
        spin_unlock(&sched_lock);
        return -1;
    }
    uint64_t args_address = USER_STACK_TOP - ARGS_MAX;
    vmm_copy_out(process->space, args_address, args, strlen(args) + 1);
    spin_lock(&sched_lock);
    process->pid = next_pid++;
    spin_unlock(&sched_lock);
    str_copy(process->name, base_name(path), sizeof(process->name));
    process->heap_end = (end + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);
    process->uid = current->euid;
    process->euid = current->euid;
    process->frame = initial_frame(process, entry, args_address);
    fpu_initial_state(process->fpu);
    int pid = process->pid;
    __atomic_store_n(&process->state, PROC_READY, __ATOMIC_RELEASE);
    return pid;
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
        if (candidate != &table[0] && candidate->state == PROC_READY && !on_some_cpu(candidate))
            return candidate;
    }
    return cpu == 0 ? &table[0] : &idle[cpu];
}

struct interrupt_frame *proc_schedule(struct interrupt_frame *frame)
{
    int cpu = cpu_index();
    spin_lock(&sched_lock);
    switch_pending[cpu] = true;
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

void proc_switch_done(void)
{
    int cpu = cpu_index();
    if (switch_pending[cpu]) {
        switch_pending[cpu] = false;
        spin_unlock(&sched_lock);
    }
}

void proc_exit(int code)
{
    struct process *self = current;
    tcp_release_owner(self->pid);
    window_release_owner(self->pid);
    spin_lock(&sched_lock);
    for (int i = 1; i < MAX_PROCESSES; i++) {
        struct process *waiter = &table[i];
        if (waiter->state == PROC_WAITING && waiter->wait_pid == self->pid) {
            waiter->frame->rax = (uint64_t)(int64_t)code;
            waiter->state = PROC_READY;
        }
    }
    memset(self->files, 0, sizeof(self->files));
    self->state = PROC_DEAD;
    spin_unlock(&sched_lock);
}

void proc_sleep(uint64_t ms)
{
    struct process *self = current;
    spin_lock(&sched_lock);
    self->wake_tick = timer_ticks() + (ms < MAX_SLEEP_MS ? ms : MAX_SLEEP_MS) * TIMER_HZ / 1000;
    self->state = PROC_SLEEPING;
    spin_unlock(&sched_lock);
}

int proc_wait(int pid)
{
    struct process *self = current;
    int result = -1;
    spin_lock(&sched_lock);
    for (int i = 1; i < MAX_PROCESSES; i++) {
        struct process *target = &table[i];
        if (target->pid == pid && target != self && target->state != PROC_UNUSED && target->state != PROC_DEAD &&
            target->state != PROC_CLAIMED) {
            self->wait_pid = pid;
            self->state = PROC_WAITING;
            result = 0;
            break;
        }
    }
    spin_unlock(&sched_lock);
    return result;
}

void proc_wake_sleepers(void)
{
    uint64_t now = timer_ticks();
    spin_lock(&sched_lock);
    for (int i = 1; i < MAX_PROCESSES; i++)
        if (table[i].state == PROC_SLEEPING && table[i].wake_tick <= now)
            table[i].state = PROC_READY;
    spin_unlock(&sched_lock);
}

int proc_list(struct flint_proc_info *out, int max)
{
    int count = 0;
    spin_lock(&sched_lock);
    for (int i = 0; i < MAX_PROCESSES && count < max; i++) {
        if (table[i].state == PROC_UNUSED || table[i].state == PROC_DEAD || table[i].state == PROC_CLAIMED)
            continue;
        out[count].pid = table[i].pid;
        out[count].state = table[i].state;
        str_copy(out[count].name, table[i].name, sizeof(out[count].name));
        out[count].cpu = table[i].last_cpu;
        out[count].switches = table[i].switches;
        count++;
    }
    spin_unlock(&sched_lock);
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
