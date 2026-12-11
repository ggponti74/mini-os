#ifndef MEMORY_LAYOUT_H
#define MEMORY_LAYOUT_H

#define MINI_OS_RAM_SIZE (16u * 1024u * 1024u)
#define KERNEL_HEAP_SIZE (256u * 1024u)

#define KERNEL_STACK_BASE 0x002E0000u
#define KERNEL_STACK_TOP 0x002F0000u

#define INITRD_FILE_STORAGE_BASE 0x00300000u
#define USER_APP_LOAD_BASE 0x00400000u
#define USER_APP_MAX_SIZE 0x00100000u
#define USER_APP_HEAP_LIMIT (USER_APP_LOAD_BASE + USER_APP_MAX_SIZE)

/*
 * A bounded 256 KiB user stack at the top of the private 4-8 MiB window.
 * The top 64 KiB is committed at launch; lower pages grow on demand.
 * One permanently unmapped guard page sits immediately below the limit.
 */
#define USER_APP_STACK_BASE 0x007C0000u
#define USER_APP_STACK_SIZE 0x00040000u
#define USER_APP_STACK_INITIAL_SIZE 0x00010000u
#define USER_APP_STACK_TOP (USER_APP_STACK_BASE + USER_APP_STACK_SIZE)
#define USER_APP_STACK_INITIAL_BASE (USER_APP_STACK_TOP - USER_APP_STACK_INITIAL_SIZE)
#define USER_APP_STACK_GUARD_BASE (USER_APP_STACK_BASE - PAGE_SIZE)

#endif
