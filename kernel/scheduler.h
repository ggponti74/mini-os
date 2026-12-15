#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <stdint.h>
#include "process.h"

/*
 * Fixed-capacity FIFO ready queue. This module selects logical runnable
 * processes only; it does not save CPU registers, switch stacks, change CR3,
 * or enable timer-driven preemption. Callers must serialize queue operations
 * against interrupts before connecting it to a live scheduler.
 */
void scheduler_init(void);
int scheduler_enqueue(process_t *process);
process_t *scheduler_pick_next(void);
int scheduler_requeue_current(void);
int scheduler_remove(process_t *process);
uint32_t scheduler_ready_count(void);

#endif
