#ifndef ARCH_CONTEXT_H
#define ARCH_CONTEXT_H
#include <stdint.h>

/* Save the current kernel continuation and resume another saved stack. */
void arch_context_switch(uint32_t **old_stack_pointer,
                         uint32_t *new_stack_pointer);

/* Build an initial ring-0 continuation in a caller-owned stack. */
int arch_context_init(uintptr_t stack_bottom, uintptr_t stack_top,
                      void (*entry)(void *), void *argument,
                      uint32_t **saved_stack_pointer);

#endif
