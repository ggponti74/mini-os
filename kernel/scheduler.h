#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <stdint.h>
#include "process.h"

/* Fixed-capacity FIFO ready queue and cooperative ring-0 task scheduler. */
void scheduler_init(void);
int scheduler_enqueue(process_t *process);
process_t *scheduler_pick_next(void);
int scheduler_requeue_current(void);
int scheduler_remove(process_t *process);
/* Block the current task; it resumes only after scheduler_wake(). */
int scheduler_block_current(void);
/* Block the current task until the requested number of PIT ticks elapses. */
int scheduler_sleep_current(uint64_t ticks);
/* Wait for a direct child task; returns its PID or -1 on error. */
int32_t scheduler_waitpid(uint32_t pid, int32_t *exit_status);
/* Make a blocked task runnable and append it to the ready queue. */
int scheduler_wake(process_t *process);
uint32_t scheduler_ready_count(void);

/* Counting semaphore with FIFO task waiters. Initialize before publishing it. */
typedef struct {
    uint32_t count;
    process_t *waiters[PROCESS_MAX_COUNT];
    uint32_t waiter_count;
} scheduler_semaphore_t;

/* Non-recursive mutex. The owning task must unlock before it exits. */
typedef struct {
    process_t *owner;
    process_t *waiters[PROCESS_MAX_COUNT];
    uint32_t waiter_count;
} scheduler_mutex_t;

/* Condition variable; waiters must hold the associated mutex when waiting. */
typedef struct {
    process_t *waiters[PROCESS_MAX_COUNT];
    uint32_t waiter_count;
} scheduler_condition_t;

void scheduler_mutex_init(scheduler_mutex_t *mutex);
int scheduler_mutex_lock(scheduler_mutex_t *mutex);
int scheduler_mutex_trylock(scheduler_mutex_t *mutex);
int scheduler_mutex_unlock(scheduler_mutex_t *mutex);

void scheduler_condition_init(scheduler_condition_t *condition);
int scheduler_condition_wait(scheduler_condition_t *condition,
                             scheduler_mutex_t *mutex);
int scheduler_condition_signal(scheduler_condition_t *condition);
int scheduler_condition_broadcast(scheduler_condition_t *condition);

void scheduler_semaphore_init(scheduler_semaphore_t *semaphore,
                              uint32_t initial_count);
int scheduler_semaphore_wait(scheduler_semaphore_t *semaphore);
int scheduler_semaphore_post(scheduler_semaphore_t *semaphore);

/*
 * Create a kernel task and queue it for execution. Returns its nonzero PID,
 * or -1 on failure. The task receives a private ring-0 stack.
 */
int32_t scheduler_spawn(const char *name, process_task_entry_t entry,
                        void *argument);

/* Run queued tasks until all have exited. This call is not reentrant. */
int scheduler_run(void);

/* Yield to the next ready task; returns when this task is scheduled again. */
int scheduler_yield(void);

/* Preempt the current kernel task from the timer interrupt when peers wait. */
void scheduler_timer_tick(void);

/* Finish the current task and never return. */
void scheduler_exit(int32_t status) __attribute__((noreturn));

#endif
