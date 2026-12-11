#include <stddef.h>
#include <stdint.h>

#include "display.h"
#include "fs/initrd.h"
#include "fs/vfs.h"
#include "keyboard.h"
#include "memory.h"
#include "memory_layout.h"
#include "paging.h"
#include "sys/syscall.h"

extern int exec_app_call(int (*entry)(int argc, char **argv), int argc,
                         char **argv, uintptr_t stack_top);

static void exec_zero_binary_window(uint8_t *image) {
  for (uintptr_t i = 0; i < USER_APP_MAX_SIZE; i++) {
    image[i] = 0;
  }
}

/*
 * Copy argv strings and the pointer vector into the application's private
 * stack. The assembly entry helper will add the ordinary cdecl call frame.
 */
static int exec_build_user_arguments(int argc, char **argv,
                                     uintptr_t stack_top,
                                     char ***user_argv_out,
                                     uintptr_t *call_stack_out) {
  if (argc < 0 || (argc != 0 && !argv) || !user_argv_out ||
      !call_stack_out) {
    return -1;
  }

  if ((uintptr_t)argc >= USER_APP_STACK_SIZE / sizeof(uint32_t)) {
    return -1;
  }
  uintptr_t pointer_bytes = ((uintptr_t)argc + 1u) * sizeof(uint32_t);
  if (pointer_bytes > USER_APP_STACK_SIZE) {
    return -1;
  }

  uintptr_t user_argv_address = stack_top - pointer_bytes;
  char **user_argv = (char **)user_argv_address;
  user_argv[argc] = 0;
  uintptr_t cursor = user_argv_address;

  for (int i = argc - 1; i >= 0; i--) {
    if (!argv[i]) {
      return -1;
    }

    size_t length = 0;
    while (argv[i][length] != '\0') {
      if (length >= USER_APP_STACK_SIZE) {
        return -1;
      }
      length++;
    }

    if ((uintptr_t)length + 1u > cursor - USER_APP_STACK_BASE) {
      return -1;
    }

    cursor -= (uintptr_t)length + 1u;
    for (size_t j = 0; j <= length; j++) {
      ((char *)cursor)[j] = argv[i][j];
    }
    user_argv[i] = (char *)cursor;
  }

  cursor &= ~(uintptr_t)0x0Fu;
  if (cursor < USER_APP_STACK_BASE + 32u) {
    return -1;
  }

  *user_argv_out = user_argv;
  *call_stack_out = cursor;
  return 0;
}

int exec_flat_binary(const char *path, int argc, char **argv) {
  vfs_node_t *file = initrd_find_file(path);
  if (!file) {
    return -1;
  }
  if (file->length == 0) {
    return -1;
  }
  if (file->length > USER_APP_MAX_SIZE) {
    return -3;
  }

  uint8_t *binary_image = (uint8_t *)USER_APP_LOAD_BASE;
  exec_zero_binary_window(binary_image);
  if (vfs_read(file, 0, file->length, binary_image) != file->length) {
    return -3;
  }

  paging_address_space_t address_space = {0};
  if (paging_address_space_create(&address_space) != 0) {
    return -3;
  }

  /*
   * Map the complete application window, not just file-backed pages: flat
   * binaries use the remaining zero-filled area for BSS and the app heap.
   * These physical frames are the reserved USER_APP_LOAD_BASE window and
   * remain owned by the kernel's flat-binary loader.
   */
  for (uintptr_t offset = 0; offset < USER_APP_MAX_SIZE; offset += PAGE_SIZE) {
    if (paging_address_space_map(
            &address_space, USER_APP_LOAD_BASE + offset,
            USER_APP_LOAD_BASE + offset,
            PAGING_PAGE_PRESENT | PAGING_PAGE_USER |
                PAGING_PAGE_WRITABLE) != 0) {
      paging_address_space_destroy(&address_space);
      return -3;
    }
  }

  uintptr_t user_stack_top = 0;
  if (paging_address_space_create_user_stack(&address_space,
                                             &user_stack_top) != 0) {
    paging_address_space_destroy(&address_space);
    return -3;
  }

  if (paging_address_space_activate(&address_space) != 0) {
    paging_address_space_destroy(&address_space);
    return -3;
  }

  char **user_argv = 0;
  uintptr_t user_call_stack = 0;
  if (exec_build_user_arguments(argc, argv, user_stack_top, &user_argv,
                                &user_call_stack) != 0) {
    (void)paging_address_space_deactivate(&address_space);
    paging_address_space_destroy(&address_space);
    return -3;
  }

  keyboard_clear_queue();
  syscall_reset_app_heap();

  typedef int (*binary_main_t)(int argc, char **argv);
  binary_main_t entry = (binary_main_t)binary_image;

  /*
   * The application now runs with its private mappings and initial stack.
   * This transition intentionally remains CPL0 for this integration step;
   * the next step will replace the call with the Ring-3 iret entry path.
   */
  int result = exec_app_call(entry, argc, user_argv, user_call_stack);

  (void)paging_address_space_deactivate(&address_space);
  paging_address_space_destroy(&address_space);
  syscall_reset_app_heap();
  return result;
}
