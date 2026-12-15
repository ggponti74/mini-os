#include "scheduler.h"

#include "arch_context.h"
#include "hal/timer.h"

static process_t *ready_queue[PROCESS_MAX_COUNT];
static uint32_t ready_count;
static process_t *owned_tasks[PROCESS_MAX_COUNT];
static uint32_t owned_task_count;
static uint32_t *bootstrap_stack_pointer;
static uint32_t scheduler_running;
static uint32_t scheduler_initial_interrupts_enabled;

static uint32_t scheduler_irq_save(void) {
    uint32_t flags;
#ifdef SCHEDULER_TEST
    __asm__ volatile("pushfl; popl %0" : "=r"(flags) : : "memory");
#else
    __asm__ volatile("pushfl; popl %0; cli" : "=r"(flags) : : "memory");
#endif
    return flags;
}

static void scheduler_irq_restore(uint32_t flags) {
#ifndef SCHEDULER_TEST
    if (flags & (1u << 9)) {
        __asm__ volatile("sti" ::: "memory");
    }
#else
    (void)flags;
#endif
}

static void scheduler_halt(void) __attribute__((noreturn));
static void scheduler_halt(void) {
    for (;;) {
        __asm__ volatile("cli; hlt" ::: "memory");
    }
}

static void scheduler_task_trampoline(void *argument) {
    process_t *process = (process_t *)argument;
    if (!process || !process->task_entry) {
        scheduler_exit(-1);
    }

#ifndef SCHEDULER_TEST
    if (scheduler_initial_interrupts_enabled) {
        __asm__ volatile("sti" ::: "memory");
    }
#endif

    process->task_entry(process->task_argument);
    scheduler_exit(0);
}

void scheduler_init(void) {
    uint32_t flags = scheduler_irq_save();
    for (uint32_t i = 0; i < PROCESS_MAX_COUNT; i++) {
        ready_queue[i] = 0;
        owned_tasks[i] = 0;
    }
    ready_count = 0;
    owned_task_count = 0;
    bootstrap_stack_pointer = 0;
    scheduler_running = 0;
    scheduler_initial_interrupts_enabled = 0;
    scheduler_irq_restore(flags);
}

static int scheduler_has_live_tasks(void) {
    for (uint32_t i = 0; i < owned_task_count; i++) {
        process_t *process = owned_tasks[i];
        if (process && process->state != PROCESS_EXITED &&
            process->state != PROCESS_UNUSED) {
            return 1;
        }
    }
    return 0;
}

uint32_t scheduler_ready_count(void) {
    return ready_count;
}

static int scheduler_contains(const process_t *process) {
    for (uint32_t i = 0; i < ready_count; i++) {
        if (ready_queue[i] == process) {
            return 1;
        }
    }
    return 0;
}

int scheduler_enqueue(process_t *process) {
    uint32_t flags = scheduler_irq_save();
    if (!process || scheduler_contains(process) ||
        ready_count >= PROCESS_MAX_COUNT ||
        (process->state != PROCESS_CREATED &&
         process->state != PROCESS_READY)) {
        scheduler_irq_restore(flags);
        return -1;
    }

    if (process->state == PROCESS_CREATED &&
        process_mark_ready(process) != 0) {
        scheduler_irq_restore(flags);
        return -1;
    }

    ready_queue[ready_count++] = process;
    scheduler_irq_restore(flags);
    return 0;
}

process_t *scheduler_pick_next(void) {
    uint32_t flags = scheduler_irq_save();
    if (process_current() || ready_count == 0) {
        scheduler_irq_restore(flags);
        return 0;
    }

    process_t *next = ready_queue[0];
    for (uint32_t i = 1; i < ready_count; i++) {
        ready_queue[i - 1] = ready_queue[i];
    }
    ready_queue[--ready_count] = 0;

    if (process_set_current(next) != 0) {
        scheduler_irq_restore(flags);
        return 0;
    }
    scheduler_irq_restore(flags);
    return next;
}

int scheduler_requeue_current(void) {
    uint32_t flags = scheduler_irq_save();
    process_t *current = process_current();
    if (!current || ready_count >= PROCESS_MAX_COUNT) {
        scheduler_irq_restore(flags);
        return -1;
    }

    if (process_mark_ready(current) != 0) {
        scheduler_irq_restore(flags);
        return -1;
    }
    ready_queue[ready_count++] = current;
    scheduler_irq_restore(flags);
    return 0;
}

int scheduler_wake(process_t *process) {
    uint32_t flags = scheduler_irq_save();
    if (!process || process->state != PROCESS_BLOCKED ||
        ready_count >= PROCESS_MAX_COUNT || scheduler_contains(process)) {
        scheduler_irq_restore(flags);
        return -1;
    }
    process->sleep_pending = 0;
    if (process_wake(process) != 0) {
        scheduler_irq_restore(flags);
        return -1;
    }
    ready_queue[ready_count++] = process;
    scheduler_irq_restore(flags);
    return 0;
}

int scheduler_block_current(void) {
    uint32_t flags = scheduler_irq_save();
    process_t *current = process_current();
    if (!scheduler_running || !current ||
        process_mark_blocked(current) != 0) {
        scheduler_irq_restore(flags);
        return -1;
    }

    current->sleep_pending = 0;
    process_t *next = scheduler_pick_next();
    if (next) {
        if (!next->saved_kernel_esp) scheduler_halt();
        arch_context_switch(&current->saved_kernel_esp, next->saved_kernel_esp);
        scheduler_irq_restore(flags);
        return 0;
    }

    if (!bootstrap_stack_pointer) scheduler_halt();
    arch_context_switch(&current->saved_kernel_esp, bootstrap_stack_pointer);
    scheduler_irq_restore(flags);
    return 0;
}

int scheduler_sleep_current(uint64_t ticks) {
    if (ticks > 0x7FFFFFFFFFFFFFFFULL) {
        return -1;
    }
    if (ticks == 0) {
        return scheduler_running && process_current() ? 0 : -1;
    }

    uint32_t flags = scheduler_irq_save();
    process_t *current = process_current();
    if (!scheduler_running || !current ||
        process_mark_blocked(current) != 0) {
        scheduler_irq_restore(flags);
        return -1;
    }

    current->wake_tick = hal_timer_get_ticks() + ticks;
    current->sleep_pending = 1;

    process_t *next = scheduler_pick_next();
    if (next) {
        if (!next->saved_kernel_esp) scheduler_halt();
        arch_context_switch(&current->saved_kernel_esp, next->saved_kernel_esp);
    } else {
        if (!bootstrap_stack_pointer) scheduler_halt();
        arch_context_switch(&current->saved_kernel_esp, bootstrap_stack_pointer);
    }

    scheduler_irq_restore(flags);
    return 0;
}

int32_t scheduler_waitpid(uint32_t pid, int32_t *exit_status) {
    uint32_t flags = scheduler_irq_save();
    process_t *parent = process_current();
    if (!scheduler_running || !parent || pid == 0 || pid == parent->pid) {
        scheduler_irq_restore(flags);
        return -1;
    }

    process_t *child = 0;
    for (uint32_t i = 0; i < owned_task_count; i++) {
        process_t *candidate = owned_tasks[i];
        if (candidate && candidate->pid == pid &&
            candidate->parent_pid == parent->pid &&
            candidate->state != PROCESS_UNUSED) {
            child = candidate;
            break;
        }
    }
    if (!child || child->wait_claimed) {
        scheduler_irq_restore(flags);
        return -1;
    }

    child->wait_claimed = 1;
    if (child->state == PROCESS_EXITED) {
        if (exit_status) *exit_status = child->exit_status;
        scheduler_irq_restore(flags);
        return (int32_t)pid;
    }

    parent->wait_pending = 1;
    parent->wait_target_pid = pid;
    if (process_mark_blocked(parent) != 0) {
        parent->wait_pending = 0;
        parent->wait_target_pid = 0;
        child->wait_claimed = 0;
        scheduler_irq_restore(flags);
        return -1;
    }

    process_t *next = scheduler_pick_next();
    if (next) {
        if (!next->saved_kernel_esp) scheduler_halt();
        arch_context_switch(&parent->saved_kernel_esp, next->saved_kernel_esp);
    } else {
        if (!bootstrap_stack_pointer) scheduler_halt();
        arch_context_switch(&parent->saved_kernel_esp, bootstrap_stack_pointer);
    }

    parent->wait_pending = 0;
    parent->wait_target_pid = 0;
    if (child->state != PROCESS_EXITED) {
        scheduler_irq_restore(flags);
        return -1;
    }
    if (exit_status) *exit_status = child->exit_status;
    scheduler_irq_restore(flags);
    return (int32_t)pid;
}

int scheduler_semaphore_wait(scheduler_semaphore_t *semaphore) {
    if (!semaphore) {
        return -1;
    }

    uint32_t flags = scheduler_irq_save();
    if (!scheduler_running || !process_current()) {
        scheduler_irq_restore(flags);
        return -1;
    }
    if (semaphore->count != 0) {
        semaphore->count--;
        scheduler_irq_restore(flags);
        return 0;
    }

    process_t *current = process_current();
    if (semaphore->waiter_count >= PROCESS_MAX_COUNT) {
        scheduler_irq_restore(flags);
        return -1;
    }
    semaphore->waiters[semaphore->waiter_count++] = current;
    if (process_mark_blocked(current) != 0) {
        semaphore->waiters[--semaphore->waiter_count] = 0;
        scheduler_irq_restore(flags);
        return -1;
    }
    current->sleep_pending = 0;

    process_t *next = scheduler_pick_next();
    if (next) {
        if (!next->saved_kernel_esp) scheduler_halt();
        arch_context_switch(&current->saved_kernel_esp, next->saved_kernel_esp);
    } else {
        if (!bootstrap_stack_pointer) scheduler_halt();
        arch_context_switch(&current->saved_kernel_esp, bootstrap_stack_pointer);
    }

    scheduler_irq_restore(flags);
    return 0;
}

void scheduler_mutex_init(scheduler_mutex_t *mutex) {
    if (!mutex) return;
    uint32_t flags = scheduler_irq_save();
    mutex->owner = 0;
    mutex->waiter_count = 0;
    for (uint32_t i = 0; i < PROCESS_MAX_COUNT; i++) {
        mutex->waiters[i] = 0;
    }
    scheduler_irq_restore(flags);
}

int scheduler_mutex_trylock(scheduler_mutex_t *mutex) {
    if (!mutex) return -1;
    uint32_t flags = scheduler_irq_save();
    process_t *current = process_current();
    if (!scheduler_running || !current || mutex->owner == current) {
        scheduler_irq_restore(flags);
        return -1;
    }
    if (mutex->owner) {
        scheduler_irq_restore(flags);
        return 1;
    }
    mutex->owner = current;
    scheduler_irq_restore(flags);
    return 0;
}

int scheduler_mutex_lock(scheduler_mutex_t *mutex) {
    if (!mutex) return -1;
    uint32_t flags = scheduler_irq_save();
    process_t *current = process_current();
    if (!scheduler_running || !current || mutex->owner == current) {
        scheduler_irq_restore(flags);
        return -1;
    }
    if (!mutex->owner) {
        mutex->owner = current;
        scheduler_irq_restore(flags);
        return 0;
    }
    if (mutex->waiter_count >= PROCESS_MAX_COUNT) {
        scheduler_irq_restore(flags);
        return -1;
    }

    mutex->waiters[mutex->waiter_count++] = current;
    if (process_mark_blocked(current) != 0) {
        mutex->waiters[--mutex->waiter_count] = 0;
        scheduler_irq_restore(flags);
        return -1;
    }
    current->sleep_pending = 0;

    process_t *next = scheduler_pick_next();
    if (next) {
        if (!next->saved_kernel_esp) scheduler_halt();
        arch_context_switch(&current->saved_kernel_esp, next->saved_kernel_esp);
    } else {
        if (!bootstrap_stack_pointer) scheduler_halt();
        arch_context_switch(&current->saved_kernel_esp, bootstrap_stack_pointer);
    }

    /* Unlock transfers ownership before waking us, so no retry is needed. */
    scheduler_irq_restore(flags);
    return mutex->owner == current ? 0 : -1;
}

/* Caller holds the scheduler interrupt lock. */
static int scheduler_mutex_unlock_locked(scheduler_mutex_t *mutex,
                                         process_t *current) {
    if (!mutex || !current || mutex->owner != current) return -1;
    if (mutex->waiter_count == 0) {
        mutex->owner = 0;
        return 0;
    }

    process_t *next_owner = mutex->waiters[0];
    if (!next_owner || next_owner->state != PROCESS_BLOCKED ||
        ready_count >= PROCESS_MAX_COUNT || scheduler_contains(next_owner) ||
        scheduler_wake(next_owner) != 0) {
        return -1;
    }
    for (uint32_t i = 1; i < mutex->waiter_count; i++) {
        mutex->waiters[i - 1] = mutex->waiters[i];
    }
    mutex->waiters[--mutex->waiter_count] = 0;
    mutex->owner = next_owner;
    return 0;
}

int scheduler_mutex_unlock(scheduler_mutex_t *mutex) {
    if (!mutex) return -1;
    uint32_t flags = scheduler_irq_save();
    process_t *current = process_current();
    if (!scheduler_running || !current ||
        scheduler_mutex_unlock_locked(mutex, current) != 0) {
        scheduler_irq_restore(flags);
        return -1;
    }
    scheduler_irq_restore(flags);
    return 0;
}

void scheduler_condition_init(scheduler_condition_t *condition) {
    if (!condition) return;
    uint32_t flags = scheduler_irq_save();
    condition->waiter_count = 0;
    for (uint32_t i = 0; i < PROCESS_MAX_COUNT; i++) {
        condition->waiters[i] = 0;
    }
    scheduler_irq_restore(flags);
}

int scheduler_condition_wait(scheduler_condition_t *condition,
                             scheduler_mutex_t *mutex) {
    if (!condition || !mutex) return -1;
    uint32_t flags = scheduler_irq_save();
    process_t *current = process_current();
    if (!scheduler_running || !current || mutex->owner != current ||
        condition->waiter_count >= PROCESS_MAX_COUNT) {
        scheduler_irq_restore(flags);
        return -1;
    }

    /* Validate handoff before changing either wait queue or task state. */
    if (mutex->waiter_count != 0) {
        process_t *next_owner = mutex->waiters[0];
        if (!next_owner || next_owner->state != PROCESS_BLOCKED ||
            ready_count >= PROCESS_MAX_COUNT ||
            scheduler_contains(next_owner)) {
            scheduler_irq_restore(flags);
            return -1;
        }
    }

    condition->waiters[condition->waiter_count++] = current;
    if (process_mark_blocked(current) != 0) {
        condition->waiters[--condition->waiter_count] = 0;
        scheduler_irq_restore(flags);
        return -1;
    }
    current->sleep_pending = 0;
    if (scheduler_mutex_unlock_locked(mutex, current) != 0) {
        /* The preflight above makes this unreachable absent queue corruption. */
        scheduler_halt();
    }

    process_t *next = scheduler_pick_next();
    if (next) {
        if (!next->saved_kernel_esp) scheduler_halt();
        arch_context_switch(&current->saved_kernel_esp, next->saved_kernel_esp);
    } else {
        if (!bootstrap_stack_pointer) scheduler_halt();
        arch_context_switch(&current->saved_kernel_esp, bootstrap_stack_pointer);
    }

    scheduler_irq_restore(flags);
    /* POSIX-style condition waits return with the mutex reacquired. */
    return scheduler_mutex_lock(mutex);
}

static int scheduler_condition_wake_one_locked(
    scheduler_condition_t *condition) {
    if (!condition || condition->waiter_count == 0) return 0;
    process_t *waiter = condition->waiters[0];
    if (!waiter || waiter->state != PROCESS_BLOCKED ||
        ready_count >= PROCESS_MAX_COUNT || scheduler_contains(waiter) ||
        scheduler_wake(waiter) != 0) {
        return -1;
    }
    for (uint32_t i = 1; i < condition->waiter_count; i++) {
        condition->waiters[i - 1] = condition->waiters[i];
    }
    condition->waiters[--condition->waiter_count] = 0;
    return 0;
}

int scheduler_condition_signal(scheduler_condition_t *condition) {
    if (!condition) return -1;
    uint32_t flags = scheduler_irq_save();
    if (!scheduler_running || !process_current()) {
        scheduler_irq_restore(flags);
        return -1;
    }
    int result = scheduler_condition_wake_one_locked(condition);
    scheduler_irq_restore(flags);
    return result;
}

int scheduler_condition_broadcast(scheduler_condition_t *condition) {
    if (!condition) return -1;
    uint32_t flags = scheduler_irq_save();
    if (!scheduler_running || !process_current()) {
        scheduler_irq_restore(flags);
        return -1;
    }
    while (condition->waiter_count != 0) {
        if (scheduler_condition_wake_one_locked(condition) != 0) {
            scheduler_irq_restore(flags);
            return -1;
        }
    }
    scheduler_irq_restore(flags);
    return 0;
}

void scheduler_semaphore_init(scheduler_semaphore_t *semaphore,
                              uint32_t initial_count) {
    if (!semaphore) {
        return;
    }
    uint32_t flags = scheduler_irq_save();
    semaphore->count = initial_count;
    semaphore->waiter_count = 0;
    for (uint32_t i = 0; i < PROCESS_MAX_COUNT; i++) {
        semaphore->waiters[i] = 0;
    }
    scheduler_irq_restore(flags);
}

int scheduler_semaphore_post(scheduler_semaphore_t *semaphore) {
    if (!semaphore) {
        return -1;
    }
    uint32_t flags = scheduler_irq_save();
    if (semaphore->waiter_count != 0) {
        process_t *waiter = semaphore->waiters[0];
        if (!waiter || scheduler_wake(waiter) != 0) {
            scheduler_irq_restore(flags);
            return -1;
        }
        for (uint32_t i = 1; i < semaphore->waiter_count; i++) {
            semaphore->waiters[i - 1] = semaphore->waiters[i];
        }
        semaphore->waiters[--semaphore->waiter_count] = 0;
    } else {
        if (semaphore->count == 0xFFFFFFFFu) {
            scheduler_irq_restore(flags);
            return -1;
        }
        semaphore->count++;
    }
    scheduler_irq_restore(flags);
    return 0;
}

int scheduler_remove(process_t *process) {
    uint32_t flags = scheduler_irq_save();
    if (!process) {
        scheduler_irq_restore(flags);
        return -1;
    }

    for (uint32_t i = 0; i < ready_count; i++) {
        if (ready_queue[i] != process) {
            continue;
        }

        for (uint32_t j = i + 1; j < ready_count; j++) {
            ready_queue[j - 1] = ready_queue[j];
        }
        ready_queue[--ready_count] = 0;
        int result = process_cancel_ready(process);
        scheduler_irq_restore(flags);
        return result;
    }
    scheduler_irq_restore(flags);
    return -1;
}

int32_t scheduler_spawn(const char *name, process_task_entry_t entry,
                        void *argument) {
    if (!name || !entry) {
        return -1;
    }

    uint32_t flags = scheduler_irq_save();
    if (owned_task_count >= PROCESS_MAX_COUNT) {
        scheduler_irq_restore(flags);
        return -1;
    }
    process_t *process = process_create(name, process_current_pid());
    if (!process) {
        scheduler_irq_restore(flags);
        return -1;
    }

    process->task_entry = entry;
    process->task_argument = argument;
    uintptr_t stack_bottom = (uintptr_t)process->task_stack;
    uintptr_t stack_top = stack_bottom + sizeof(process->task_stack);
    if (arch_context_init(stack_bottom, stack_top, scheduler_task_trampoline,
                          process, &process->saved_kernel_esp) != 0) {
        process_release(process);
        scheduler_irq_restore(flags);
        return -1;
    }

    if (scheduler_enqueue(process) != 0) {
        process_release(process);
        scheduler_irq_restore(flags);
        return -1;
    }

    owned_tasks[owned_task_count++] = process;
    int32_t pid = (int32_t)process->pid;
    scheduler_irq_restore(flags);
    return pid;
}

int scheduler_run(void) {
    uint32_t flags = scheduler_irq_save();
    if (scheduler_running || process_current()) {
        scheduler_irq_restore(flags);
        return -1;
    }
    for (uint32_t i = 0; i < ready_count; i++) {
        if (!ready_queue[i] || !ready_queue[i]->saved_kernel_esp) {
            scheduler_irq_restore(flags);
            return -1;
        }
    }
    scheduler_running = 1;
#ifdef SCHEDULER_TEST
    scheduler_initial_interrupts_enabled = 0;
#else
    scheduler_initial_interrupts_enabled = (flags & (1u << 9)) != 0;
#endif

    while (scheduler_has_live_tasks()) {
        if (ready_count == 0) {
            /* A blocked task may be awakened by a future device interrupt. */
            if (!scheduler_initial_interrupts_enabled) {
                scheduler_running = 0;
                scheduler_irq_restore(flags);
                return -1;
            }
#ifndef SCHEDULER_TEST
            __asm__ volatile("sti; hlt; cli" ::: "memory");
#else
            scheduler_running = 0;
            scheduler_irq_restore(flags);
            return -1;
#endif
            continue;
        }
        process_t *next = scheduler_pick_next();
        if (!next || !next->saved_kernel_esp) {
            scheduler_running = 0;
            scheduler_irq_restore(flags);
            return -1;
        }
        arch_context_switch(&bootstrap_stack_pointer, next->saved_kernel_esp);
    }

    scheduler_running = 0;
    for (uint32_t i = 0; i < owned_task_count; i++) {
        process_t *process = owned_tasks[i];
        if (process && process->state == PROCESS_EXITED) {
            process_release(process);
        }
        owned_tasks[i] = 0;
    }
    owned_task_count = 0;
    bootstrap_stack_pointer = 0;
    scheduler_irq_restore(flags);
    return 0;
}

/* Called after the PIT has acknowledged its IRQ; safe to switch stacks here. */
void scheduler_timer_tick(void) {
    if (!scheduler_running) {
        return;
    }

    uint64_t now = hal_timer_get_ticks();
    for (uint32_t i = 0; i < owned_task_count; i++) {
        process_t *process = owned_tasks[i];
        if (!process || process->state != PROCESS_BLOCKED ||
            !process->sleep_pending) {
            continue;
        }
        if ((int64_t)(now - process->wake_tick) >= 0) {
            process->sleep_pending = 0;
            (void)scheduler_wake(process);
        }
    }

    if (process_current() && ready_count != 0) {
        (void)scheduler_yield();
    }
}

int scheduler_yield(void) {
    if (!scheduler_running || !process_current()) {
        return -1;
    }

    uint32_t flags = scheduler_irq_save();
    if (ready_count == 0) {
        scheduler_irq_restore(flags);
        return 0;
    }

    process_t *current = process_current();
    if (scheduler_requeue_current() != 0) {
        scheduler_irq_restore(flags);
        return -1;
    }
    process_t *next = scheduler_pick_next();
    if (!next || !next->saved_kernel_esp) {
        scheduler_halt();
    }

    arch_context_switch(&current->saved_kernel_esp, next->saved_kernel_esp);
    scheduler_irq_restore(flags);
    return 0;
}

void scheduler_exit(int32_t status) {
    (void)scheduler_irq_save();
    process_t *current = process_current();
    if (!scheduler_running || !current) {
        scheduler_halt();
    }

    process_mark_exited(current, status);
    for (uint32_t i = 0; i < owned_task_count; i++) {
        process_t *waiter = owned_tasks[i];
        if (waiter && waiter->state == PROCESS_BLOCKED &&
            waiter->wait_pending && waiter->wait_target_pid == current->pid) {
            (void)scheduler_wake(waiter);
            break;
        }
    }
    process_t *next = scheduler_pick_next();
    if (next) {
        if (!next->saved_kernel_esp) {
            scheduler_halt();
        }
        arch_context_switch(&current->saved_kernel_esp, next->saved_kernel_esp);
    } else {
        if (!bootstrap_stack_pointer) {
            scheduler_halt();
        }
        arch_context_switch(&current->saved_kernel_esp, bootstrap_stack_pointer);
    }
    scheduler_halt();
}
