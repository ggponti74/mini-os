#ifndef PROCESS_H
#define PROCESS_H

#include <stdint.h>
#include "paging.h"

#define PROCESS_MAX_COUNT 8u
#define PROCESS_NAME_MAX 64u
#define PROCESS_KERNEL_STACK_SIZE 16384u
#define PROCESS_TASK_STACK_SIZE 16384u

typedef enum {
    PROCESS_UNUSED = 0,
    PROCESS_CREATED,
    PROCESS_READY,
    PROCESS_BLOCKED,
    PROCESS_RUNNING,
    PROCESS_EXITED
} process_state_t;

typedef void (*process_task_entry_t)(void *argument);

/*
 * Fixed-size process descriptors keep process metadata independent of the
 * kernel heap. The address space and both stacks have descriptor lifetime.
 */
typedef struct process {
    uint32_t pid;
    uint32_t parent_pid;
    uint32_t slot;
    process_state_t state;
    int32_t exit_status;
    char name[PROCESS_NAME_MAX];
    /* Ring-3 privilege-transition stack, installed in TSS.esp0. */
    uint8_t kernel_stack[PROCESS_KERNEL_STACK_SIZE] __attribute__((aligned(16)));
    /* Separate ring-0 continuation stack used by cooperative kernel tasks. */
    uint8_t task_stack[PROCESS_TASK_STACK_SIZE] __attribute__((aligned(16)));
    uint32_t *saved_kernel_esp;
    uint64_t wake_tick;
    uint32_t sleep_pending;
    uint32_t wait_pending;
    uint32_t wait_target_pid;
    uint32_t wait_claimed;
    process_task_entry_t task_entry;
    void *task_argument;
    paging_address_space_t address_space;
} process_t;

process_t *process_create(const char *name, uint32_t parent_pid);
int process_set_current(process_t *process);
int process_mark_ready(process_t *process);
int process_cancel_ready(process_t *process);
int process_mark_blocked(process_t *process);
int process_wake(process_t *process);
process_t *process_current(void);
uint32_t process_current_pid(void);
uint32_t process_slot_index(const process_t *process);
uintptr_t process_kernel_stack_top(const process_t *process);
void process_mark_exited(process_t *process, int32_t status);
void process_release(process_t *process);

#endif
