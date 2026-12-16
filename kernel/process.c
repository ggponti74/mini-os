#include "process.h"

static process_t process_table[PROCESS_MAX_COUNT];
static process_t *current_process;
static uint32_t next_pid = 1;

static void process_clear(process_t *process) {
    uint8_t *bytes = (uint8_t *)process;
    for (uint32_t i = 0; i < sizeof(*process); i++) {
        bytes[i] = 0;
    }
}

process_t *process_create(const char *name, uint32_t parent_pid) {
    if (!name || !name[0]) {
        return 0;
    }

    for (uint32_t i = 0; i < PROCESS_MAX_COUNT; i++) {
        process_t *process = &process_table[i];
        if (process->state != PROCESS_UNUSED) {
            continue;
        }

        process_clear(process);
        process->pid = next_pid++;
        if (next_pid == 0) {
            next_pid = 1;
        }
        process->parent_pid = parent_pid;
        process->slot = i;
        process->state = PROCESS_CREATED;

        uint32_t length = 0;
        while (name[length] && length < PROCESS_NAME_MAX - 1u) {
            process->name[length] = name[length];
            length++;
        }
        process->name[length] = '\0';
        return process;
    }

    return 0;
}

int process_set_current(process_t *process) {
    if (!process ||
        (process->state != PROCESS_CREATED &&
         process->state != PROCESS_READY) ||
        current_process) {
        return -1;
    }

    process->state = PROCESS_RUNNING;
    current_process = process;
    return 0;
}

int process_mark_ready(process_t *process) {
    if (!process ||
        (process->state != PROCESS_CREATED &&
         process->state != PROCESS_RUNNING)) {
        return -1;
    }

    if (current_process == process) {
        current_process = 0;
    }
    process->state = PROCESS_READY;
    return 0;
}

int process_cancel_ready(process_t *process) {
    if (!process || process->state != PROCESS_READY ||
        current_process == process) {
        return -1;
    }
    process->state = PROCESS_CREATED;
    return 0;
}

int process_mark_blocked(process_t *process) {
    if (!process || process->state != PROCESS_RUNNING ||
        current_process != process) {
        return -1;
    }
    current_process = 0;
    process->state = PROCESS_BLOCKED;
    return 0;
}

int process_wake(process_t *process) {
    if (!process || process->state != PROCESS_BLOCKED) {
        return -1;
    }
    process->state = PROCESS_READY;
    return 0;
}

process_t *process_current(void) {
    return current_process;
}

uint32_t process_current_pid(void) {
    return current_process ? current_process->pid : 0;
}

uintptr_t process_kernel_stack_top(const process_t *process) {
    if (!process || process->state == PROCESS_UNUSED) {
        return 0;
    }
    return (uintptr_t)(process->kernel_stack + sizeof(process->kernel_stack));
}

uint32_t process_slot_index(const process_t *process) {
    if (!process || process->state == PROCESS_UNUSED ||
        process->slot >= PROCESS_MAX_COUNT) {
        return PROCESS_MAX_COUNT;
    }
    return process->slot;
}

void process_mark_exited(process_t *process, int32_t status) {
    if (!process || process->state != PROCESS_RUNNING) {
        return;
    }

    process->exit_status = status;
    process->state = PROCESS_EXITED;
    if (current_process == process) {
        current_process = 0;
    }
}

void process_release(process_t *process) {
    if (!process || process->state == PROCESS_UNUSED ||
        process->state == PROCESS_RUNNING ||
        process->state == PROCESS_READY ||
        current_process == process) {
        return;
    }

    process_clear(process);
}
