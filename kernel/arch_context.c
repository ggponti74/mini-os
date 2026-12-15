#include "arch_context.h"

extern void arch_context_entry_trampoline(void);

int arch_context_init(uintptr_t stack_bottom, uintptr_t stack_top,
                      void (*entry)(void *), void *argument,
                      uint32_t **saved_stack_pointer) {
    if (!entry || !saved_stack_pointer || stack_top <= stack_bottom) {
        return -1;
    }
    uintptr_t aligned_top = stack_top & ~(uintptr_t)0x0Fu;
    const uintptr_t frame_bytes = 8u * sizeof(uint32_t);
    if (aligned_top < stack_bottom || aligned_top - stack_bottom < frame_bytes) {
        return -1;
    }
    uint32_t *frame = (uint32_t *)(aligned_top - frame_bytes);
    frame[0] = 0; /* edi */
    frame[1] = 0; /* esi */
    frame[2] = 0; /* ebx */
    frame[3] = 0; /* ebp */
    frame[4] = 0x00000002u; /* EFLAGS with interrupts initially disabled */
    frame[5] = (uint32_t)(uintptr_t)arch_context_entry_trampoline;
    frame[6] = (uint32_t)(uintptr_t)entry;
    frame[7] = (uint32_t)(uintptr_t)argument;
    *saved_stack_pointer = frame;
    return 0;
}

void arch_context_returned(void) {
    for (;;) {
        __asm__ volatile("cli; hlt" ::: "memory");
    }
}
