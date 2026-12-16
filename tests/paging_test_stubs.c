#include "paging.h"

/* Syscall unit tests run without an active application address space. */
int paging_user_access_enabled(void) { return 0; }

int paging_user_range_valid(uintptr_t address, size_t length, int write) {
  (void)address;
  (void)length;
  (void)write;
  return 0;
}

int paging_copy_user_string(char *destination, uintptr_t source,
                            size_t capacity) {
  (void)destination;
  (void)source;
  (void)capacity;
  return -1;
}
