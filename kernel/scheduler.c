#include "scheduler.h"

static process_t *ready_queue[PROCESS_MAX_COUNT];
static uint32_t ready_count;

void scheduler_init(void) {
    for (uint32_t i = 0; i < PROCESS_MAX_COUNT; i++) {
        ready_queue[i] = 0;
    }
    ready_count = 0;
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
    if (!process || scheduler_contains(process) ||
        ready_count >= PROCESS_MAX_COUNT ||
        (process->state != PROCESS_CREATED &&
         process->state != PROCESS_READY)) {
        return -1;
    }

    if (process->state == PROCESS_CREATED &&
        process_mark_ready(process) != 0) {
        return -1;
    }

    ready_queue[ready_count++] = process;
    return 0;
}

process_t *scheduler_pick_next(void) {
    if (process_current() || ready_count == 0) {
        return 0;
    }

    process_t *next = ready_queue[0];
    for (uint32_t i = 1; i < ready_count; i++) {
        ready_queue[i - 1] = ready_queue[i];
    }
    ready_queue[--ready_count] = 0;

    if (process_set_current(next) != 0) {
        return 0;
    }
    return next;
}

int scheduler_requeue_current(void) {
    process_t *current = process_current();
    if (!current || ready_count >= PROCESS_MAX_COUNT) {
        return -1;
    }

    if (process_mark_ready(current) != 0) {
        return -1;
    }
    ready_queue[ready_count++] = current;
    return 0;
}

int scheduler_remove(process_t *process) {
    if (!process) {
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
        return process_cancel_ready(process);
    }
    return -1;
}
