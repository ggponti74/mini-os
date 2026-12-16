#include <stddef.h>
#include <stdint.h>

#include "display.h"
#include "gdt.h"
#include "fs/initrd.h"
#include "fs/vfs.h"
#include "keyboard.h"
#include "memory.h"
#include "memory_layout.h"
#include "paging.h"
#include "process.h"
#include "sys/syscall.h"

extern int exec_app_call(int (*entry)(int argc, char **argv), int argc,
                         char **argv, uintptr_t stack_top);
extern void exec_app_exit(int status) __attribute__((noreturn));

void exec_user_exit(int status) __attribute__((noreturn));
void exec_user_page_fault(uint32_t error_code, uint32_t instruction,
                          uint32_t code_segment,
                          uintptr_t user_stack_pointer);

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

  if ((uintptr_t)argc >= USER_APP_STACK_INITIAL_SIZE / sizeof(uint32_t)) {
    return -1;
  }
  uintptr_t pointer_bytes = ((uintptr_t)argc + 1u) * sizeof(uint32_t);
  if (pointer_bytes > USER_APP_STACK_INITIAL_SIZE) {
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
      if (length >= USER_APP_STACK_INITIAL_SIZE) {
        return -1;
      }
      length++;
    }

    if ((uintptr_t)length + 1u > cursor - USER_APP_STACK_INITIAL_BASE) {
      return -1;
    }

    cursor -= (uintptr_t)length + 1u;
    for (size_t j = 0; j <= length; j++) {
      ((char *)cursor)[j] = argv[i][j];
    }
    user_argv[i] = (char *)cursor;
  }

  /* A tiny user-mode return trampoline turns main()'s ret into SYS_EXIT. */
  static const uint8_t exit_trampoline[] = {
      0x89, 0xC3,                   /* mov ebx, eax */
      0xB8, 0x01, 0x00, 0x00, 0x00, /* mov eax, SYS_EXIT */
      0xCD, 0x80,                   /* int 0x80 */
      0xEB, 0xFE                    /* jmp $ if SYS_EXIT unexpectedly returns */
  };
  uintptr_t trampoline = USER_APP_STACK_INITIAL_BASE + 16u;
  for (size_t i = 0; i < sizeof(exit_trampoline); i++) {
    ((uint8_t *)trampoline)[i] = exit_trampoline[i];
  }

  cursor &= ~(uintptr_t)0x0Fu;
  if (cursor < USER_APP_STACK_INITIAL_BASE + 64u) {
    return -1;
  }
  cursor -= 20u; /* Match the i386 cdecl entry alignment (ESP mod 16 = 12). */
  uint32_t *initial_frame = (uint32_t *)cursor;
  initial_frame[0] = (uint32_t)trampoline;
  initial_frame[1] = (uint32_t)argc;
  initial_frame[2] = (uint32_t)(uintptr_t)user_argv;

  *user_argv_out = user_argv;
  *call_stack_out = cursor;
  return 0;
}

#define APP_IMAGE_MAGIC 0x4D4F5341u /* "ASOM" */
typedef struct {
  uint32_t magic;
  uint32_t entry_offset;
  uint32_t text_end;
  uint32_t rodata_end;
  uint32_t image_end;
} app_image_header_t;

static int exec_validate_image(const uint8_t *image, uint32_t file_length,
                               uint32_t *entry_offset,
                               uint32_t *readonly_end) {
  if (!image || !entry_offset || !readonly_end ||
      file_length < sizeof(app_image_header_t)) {
    return -1;
  }

  const app_image_header_t *header = (const app_image_header_t *)image;
  if (header->magic != APP_IMAGE_MAGIC ||
      header->entry_offset < sizeof(*header) ||
      header->entry_offset >= header->text_end ||
      header->text_end < PAGE_SIZE ||
      (header->text_end & (PAGE_SIZE - 1u)) != 0 ||
      header->rodata_end < header->text_end ||
      (header->rodata_end & (PAGE_SIZE - 1u)) != 0 ||
      header->image_end < header->rodata_end ||
      (header->image_end & (PAGE_SIZE - 1u)) != 0 ||
      header->image_end > USER_APP_MAX_SIZE ||
      header->entry_offset >= file_length ||
      file_length > header->image_end) {
    return -1;
  }

  *entry_offset = header->entry_offset;
  *readonly_end = header->rodata_end;
  return 0;
}

int exec_flat_binary(const char *path, int argc, char **argv) {
  vfs_node_t *file = initrd_find_file(path);
  if (!file) {
    return -1;
  }

  const uint8_t *binary_image = 0;
  uint32_t file_length = 0;
  if (initrd_exec_acquire(file, &binary_image, &file_length) != 0) {
    return -3;
  }
  if (file_length > USER_APP_MAX_SIZE) {
    initrd_exec_release(file);
    return -3;
  }

  uint32_t entry_offset = 0;
  uint32_t readonly_end = 0;
  if (exec_validate_image(binary_image, file_length,
                           &entry_offset, &readonly_end) != 0) {
    initrd_exec_release(file);
    return -3;
  }

  process_t *process = process_create(path, 0);
  if (!process) {
    initrd_exec_release(file);
    return -3;
  }
  paging_address_space_t *address_space = &process->address_space;
  if (paging_address_space_create(address_space) != 0) {
    process_release(process);
  initrd_exec_release(file);
    return -3;
  }

  /* Keep the executable's backing bytes stable until its address space dies. */
  if (paging_address_space_set_readonly_end(
          address_space, USER_APP_LOAD_BASE + readonly_end) != 0 ||
      paging_address_space_set_backing(address_space, binary_image,
                                       file_length) != 0) {
    paging_address_space_destroy(address_space);
    process_release(process);
    initrd_exec_release(file);
    return -3;
  }

  /* All image pages, including text and rodata, are populated on first use. */
  uintptr_t user_stack_top = 0;
  if (paging_address_space_create_user_stack(address_space,
                                             &user_stack_top) != 0) {
    paging_address_space_destroy(address_space);
    process_release(process);
    initrd_exec_release(file);
    return -3;
  }

  if (paging_address_space_activate(address_space) != 0) {
    paging_address_space_destroy(address_space);
    process_release(process);
    initrd_exec_release(file);
    return -3;
  }

  char **user_argv = 0;
  uintptr_t user_call_stack = 0;
  if (exec_build_user_arguments(argc, argv, user_stack_top, &user_argv,
                                &user_call_stack) != 0) {
    (void)paging_address_space_deactivate(address_space);
    paging_address_space_destroy(address_space);
    process_release(process);
    initrd_exec_release(file);
    return -3;
  }

  keyboard_clear_queue();
  syscall_reset_app_heap();

  typedef int (*binary_main_t)(int argc, char **argv);
  binary_main_t entry =
      (binary_main_t)(USER_APP_LOAD_BASE + entry_offset);

  /*
   * Ring 3 uses a private TSS entry stack for interrupts and syscalls. The
   * suspended kernel caller remains on its original stack until SYS_EXIT.
   */
  if (process_set_current(process) != 0) {
    (void)paging_address_space_deactivate(address_space);
    paging_address_space_destroy(address_space);
    process_release(process);
    initrd_exec_release(file);
    return -3;
  }
  uintptr_t kernel_stack_top = process_kernel_stack_top(process);
  if (!kernel_stack_top || (kernel_stack_top & 0x0Fu) != 0) {
    process_mark_exited(process, -3);
    (void)paging_address_space_deactivate(address_space);
    paging_address_space_destroy(address_space);
    process_release(process);
    initrd_exec_release(file);
    return -3;
  }
  gdt_set_kernel_stack(kernel_stack_top);
  int result = exec_app_call(entry, argc, user_argv, user_call_stack);

  process_mark_exited(process, result);
  if (paging_address_space_is_active(address_space)) {
    (void)paging_address_space_deactivate(address_space);
  }
  gdt_set_kernel_stack(KERNEL_STACK_TOP);
  paging_address_space_destroy(address_space);
  process_release(process);
    initrd_exec_release(file);
  syscall_reset_app_heap();
  return result;
}

/* Called from the ring-0 syscall path while running on the TSS kernel stack. */
void exec_user_exit(int status) {
  process_t *process = process_current();
  if (process && paging_address_space_is_active(&process->address_space)) {
    (void)paging_address_space_deactivate(&process->address_space);
  }
  if (process) {
    syscall_process_cleanup(process_slot_index(process));
    process_mark_exited(process, status);
  }
  syscall_reset_app_heap();
  gdt_set_kernel_stack(KERNEL_STACK_TOP);
  exec_app_exit(status);
}

/* Page faults in user mode terminate only the current application. */
void exec_user_page_fault(uint32_t error_code, uint32_t instruction,
                          uint32_t code_segment,
                          uintptr_t user_stack_pointer) {
  process_t *process = process_current();
  if ((code_segment & 3u) == 3u && process &&
      process->state == PROCESS_RUNNING &&
      paging_address_space_is_active(&process->address_space)) {
    if (paging_address_space_resolve_fault(error_code, user_stack_pointer)) {
      return;
    }
    kprint_color("\nApplication page fault at ", COLOR_DEFAULT);
    print_hex32(instruction);
    kprint_color(" (error ", COLOR_DEFAULT);
    print_hex32(error_code);
    kprint_color(")\n", COLOR_DEFAULT);
    exec_user_exit(-1);
  }
  page_fault_handler(error_code);
}


/* All architecturally defined CPU exceptions terminate a ring-3 app. */
void exec_user_exception(uint32_t vector, uint32_t error_code,
                         uint32_t instruction, uint32_t code_segment,
                         uintptr_t user_stack_pointer);
void exec_user_exception(uint32_t vector, uint32_t error_code,
                         uint32_t instruction, uint32_t code_segment,
                         uintptr_t user_stack_pointer) {
  process_t *process = process_current();
  if ((code_segment & 3u) == 3u && process &&
      process->state == PROCESS_RUNNING &&
      paging_address_space_is_active(&process->address_space)) {
    if (vector == 14u &&
        paging_address_space_resolve_fault(error_code, user_stack_pointer)) {
      return;
    }
    kprint_color("\nApplication exception ", COLOR_DEFAULT);
    print_hex32(vector);
    kprint_color(" at ", COLOR_DEFAULT);
    print_hex32(instruction);
    kprint_color(" (error ", COLOR_DEFAULT);
    print_hex32(error_code);
    kprint_color(")\n", COLOR_DEFAULT);
    exec_user_exit(-128 - (int)vector);
  }

  kprint_color("\nFATAL CPU EXCEPTION ", COLOR_DEFAULT);
  print_hex32(vector);
  kprint_color(" at ", COLOR_DEFAULT);
  print_hex32(instruction);
  kprint_color(" (error ", COLOR_DEFAULT);
  print_hex32(error_code);
  kprint_color(")\n", COLOR_DEFAULT);
  for (;;) {
    __asm__ volatile("cli; hlt");
  }
}
