#include <stddef.h>
#include <stdint.h>

#include "../display.h"
#include "../fs/initrd.h"
#include "../fs/vfs.h"
#include "../keyboard.h"
#include "../hal/timer.h"
#include "../rtc.h"
#include "../memory.h"
#include "../memory_layout.h"
#include "../paging.h"
#include "../process.h"
#include "../shell.h"
#include "../errno.h"
#include "syscall.h"
#include "stat.h"

#define SYSCALL_FD_COUNT 8
#define SYSCALL_PATH_LENGTH 128
#define STDIN_LINE_CAPACITY 128

typedef struct {
  vfs_node_t *node;
  char path[SYSCALL_PATH_LENGTH];
  uint32_t offset;
  uint8_t readable;
  uint8_t writable;
  uint8_t append;
  uint8_t references;
} syscall_open_file_t;

typedef struct {
  syscall_open_file_t *file;
  uint8_t used;
  uint8_t flags;
} syscall_fd_t;

typedef struct {
  syscall_fd_t fd_table[SYSCALL_FD_COUNT];
  uint8_t stdio_fd_flags[3];
  syscall_open_file_t file_table[SYSCALL_FD_COUNT];
  uint8_t stdin_buffer[STDIN_LINE_CAPACITY];
  uint32_t stdin_length;
  uint32_t stdin_offset;
  uint8_t stdin_ready;
  uint32_t heap_base;
  uint32_t heap_break;
  uint32_t heap_limit;
  uint8_t heap_initialized;
  uint32_t umask_value;
  char current_directory[SYSCALL_PATH_LENGTH];
  uint8_t initialized;
} syscall_context_t;

static syscall_context_t kernel_syscall_context = {
    .umask_value = 0022,
    .initialized = 1
};
static syscall_context_t process_syscall_contexts[PROCESS_MAX_COUNT];

static syscall_context_t *syscall_current_context(void) {
  process_t *process = process_current();
  if (!process) {
    return &kernel_syscall_context;
  }

  uint32_t slot = process_slot_index(process);
  if (slot >= PROCESS_MAX_COUNT) {
    return &kernel_syscall_context;
  }

  syscall_context_t *context = &process_syscall_contexts[slot];
  if (!context->initialized) {
    char cwd[SYSCALL_PATH_LENGTH];
    context->umask_value = 0022;
    if (shell_get_current_directory(cwd, sizeof(cwd)) == 0) {
      uint32_t i = 0;
      while (cwd[i] == '/') i++;
      uint32_t j = 0;
      while (cwd[i] && j + 1 < sizeof(context->current_directory)) {
        context->current_directory[j++] = cwd[i++];
      }
      context->current_directory[j] = '\\0';
    }
    context->initialized = 1;
  }
  return context;
}

#define descriptors (syscall_current_context()->fd_table)
#define standard_descriptor_flags (syscall_current_context()->stdio_fd_flags)
#define open_files (syscall_current_context()->file_table)
#define stdin_line (syscall_current_context()->stdin_buffer)
#define stdin_line_length (syscall_current_context()->stdin_length)
#define stdin_line_offset (syscall_current_context()->stdin_offset)
#define stdin_line_ready (syscall_current_context()->stdin_ready)
#define app_heap_base (syscall_current_context()->heap_base)
#define app_heap_break (syscall_current_context()->heap_break)
#define app_heap_limit (syscall_current_context()->heap_limit)
#define app_heap_initialized (syscall_current_context()->heap_initialized)
#define process_umask (syscall_current_context()->umask_value)
 
/*
 * Resolve application paths against the calling process's current directory.
 * The kernel shell retains its existing directory implementation; each user
 * process gets an independent normalized path in its syscall context.
 */
static int syscall_resolve_path(const char *path, char *resolved,
                               uint32_t size) {
  process_t *process = process_current();
  if (!process) {
    return shell_resolve_path(path, resolved, size);
  }
  if (!path || !resolved || size == 0) return -1;

  uint32_t length = 0;
  syscall_context_t *context = syscall_current_context();
  if (path[0] != '/') {
    while (context->current_directory[length]) {
      if (length + 1 >= size) return -1;
      resolved[length] = context->current_directory[length];
      length++;
    }
  }
  resolved[length] = '\\0';

  while (*path) {
    while (*path == '/') path++;
    if (!*path) break;
    const char *component = path;
    uint32_t component_length = 0;
    while (path[component_length] && path[component_length] != '/') {
      component_length++;
    }
    path += component_length;
    if (component_length == 1 && component[0] == '.') continue;
    if (component_length == 2 && component[0] == '.' &&
        component[1] == '.') {
      if (length) {
        while (length && resolved[length - 1] != '/') length--;
        if (length) length--;
        resolved[length] = '\\0';
      }
      continue;
    }
    uint32_t separator = length ? 1u : 0u;
    if (length + separator + component_length >= size) return -1;
    if (separator) resolved[length++] = '/';
    for (uint32_t i = 0; i < component_length; i++) {
      resolved[length++] = component[i];
    }
    resolved[length] = '\\0';
  }
  return 0;
}

static int syscall_set_current_directory(const char *path) {
  process_t *process = process_current();
  if (!process) return shell_set_current_directory(path);
  if (!path) return -1;
  uint32_t i = 0;
  while (path[i]) {
    if (i + 1 >= sizeof(syscall_current_context()->current_directory)) {
      return -1;
    }
    syscall_current_context()->current_directory[i] = path[i];
    i++;
  }
  syscall_current_context()->current_directory[i] = '\\0';
  return 0;
}

static int syscall_get_current_directory(char *buffer, uint32_t size) {
  process_t *process = process_current();
  if (!process) return shell_get_current_directory(buffer, size);
  if (!buffer || size < 2) return -1;
  uint32_t length = 0;
  buffer[length++] = '/';
  const char *cwd = syscall_current_context()->current_directory;
  for (uint32_t i = 0; cwd[i]; i++) {
    if (length + 1 >= size) return -1;
    buffer[length++] = cwd[i];
  }
  buffer[length] = '\\0';
  return 0;
}

typedef struct { int32_t tv_sec; int32_t tv_nsec; } syscall_timespec_t;
typedef struct { int32_t tv_sec; int32_t tv_usec; } syscall_timeval_t;
typedef struct { int32_t offset; uint32_t count; } syscall_positional_io_t;
typedef struct { uint32_t flags; uint32_t mode; } syscall_openat_request_t;
typedef struct { struct stat *status; uint32_t flags; } syscall_fstatat_request_t;
typedef struct { int32_t newdirfd; const char *newpath; } syscall_renameat_request_t;
typedef struct { uint32_t mode; uint32_t flags; } syscall_at_mode_flags_t;
typedef struct { void *base; uint32_t length; } syscall_iovec_t;
typedef struct { int32_t offset; uint32_t vector_count; } syscall_positional_iovec_request_t;

#define SYSCALL_IOV_MAX 16

/* Divide a 64-bit value by a 32-bit divisor without libgcc helpers. */
static uint32_t syscall_divide_u64_u32(uint64_t dividend, uint32_t divisor,
                                       uint64_t *quotient) {
  uint64_t result = 0;
  uint32_t remainder = 0;
  for (int bit = 63; bit >= 0; bit--) {
    remainder = (remainder << 1) | (uint32_t)((dividend >> bit) & 1u);
    result <<= 1;
    if (remainder >= divisor) {
      remainder -= divisor;
      result |= 1u;
    }
  }
  *quotient = result;
  return remainder;
}

static int32_t syscall_clock_gettime(uint32_t clock_id, syscall_timespec_t *time) {
  if (!time) return -EFAULT;
  if (clock_id == CLOCK_REALTIME) {
    uint32_t epoch;
    if (rtc_get_epoch(&epoch) != 0) return -EIO;
    if (epoch > INT32_MAX) return -EOVERFLOW;
    time->tv_sec = (int32_t)epoch;
    time->tv_nsec = 0;
    return 0;
  }
  if (clock_id != CLOCK_MONOTONIC) return -EINVAL;
  uint64_t ticks = hal_timer_get_ticks();
  uint64_t seconds;
  uint32_t milliseconds = syscall_divide_u64_u32(ticks, 1000u, &seconds);
  if (seconds > INT32_MAX) return -EOVERFLOW;
  time->tv_sec = (int32_t)seconds;
  time->tv_nsec = (int32_t)(milliseconds * 1000000u);
  return 0;
}

static int32_t syscall_gettimeofday(syscall_timeval_t *time) {
  if (!time) return -EFAULT;
  uint32_t epoch;
  if (rtc_get_epoch(&epoch) != 0) return -EIO;
  if (epoch > INT32_MAX) return -EOVERFLOW;
  time->tv_sec = (int32_t)epoch;
  time->tv_usec = 0;
  return 0;
}

static int32_t syscall_nanosleep(const syscall_timespec_t *request,
                                 syscall_timespec_t *remaining) {
  if (!request) return -EFAULT;
  if (request->tv_sec < 0 || request->tv_nsec < 0 ||
      request->tv_nsec >= 1000000000) return -EINVAL;
  uint64_t milliseconds = (uint64_t)(uint32_t)request->tv_sec * 1000u;
  milliseconds += ((uint32_t)request->tv_nsec + 999999u) / 1000000u;
  while (milliseconds) {
    uint32_t chunk = milliseconds > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)milliseconds;
    hal_sleep(chunk);
    milliseconds -= chunk;
  }
  if (remaining) { remaining->tv_sec = 0; remaining->tv_nsec = 0; }
  return 0;
}

void syscall_reset_app_heap(void) {
  app_heap_base = 0;
  app_heap_break = 0;
  app_heap_limit = 0;
  app_heap_initialized = 0;
}

void syscall_process_cleanup(uint32_t process_slot) {
  if (process_slot >= PROCESS_MAX_COUNT) {
    return;
  }

  syscall_context_t *context = &process_syscall_contexts[process_slot];
  for (uint32_t fd = 0; fd < SYSCALL_FD_COUNT; fd++) {
    syscall_fd_t *descriptor = &context->fd_table[fd];
    if (descriptor->used && descriptor->file &&
        descriptor->file->references > 0) {
      descriptor->file->references--;
    }
  }

  uint8_t *bytes = (uint8_t *)context;
  for (uint32_t i = 0; i < sizeof(*context); i++) {
    bytes[i] = 0;
  }
  context->umask_value = 0022;
  context->initialized = 1;
}

static int32_t app_sbrk(int32_t increment, uint32_t base, uint32_t limit) {
  if (!app_heap_initialized) {
    if (base < USER_APP_LOAD_BASE || base > USER_APP_HEAP_LIMIT ||
        limit != USER_APP_HEAP_LIMIT) {
      return -EINVAL;
    }
    app_heap_base = base;
    app_heap_break = base;
    app_heap_limit = limit;
    app_heap_initialized = 1;
  } else if (base != app_heap_base || limit != app_heap_limit) {
    return -EINVAL;
  }

  uint32_t previous_break = app_heap_break;
  if (increment >= 0) {
    uint32_t amount = (uint32_t)increment;
    if (amount > app_heap_limit - app_heap_break) {
      return -ENOMEM;
    }
    app_heap_break += amount;
  } else {
    uint32_t amount = 0u - (uint32_t)increment;
    if (amount > app_heap_break - app_heap_base) {
      return -ENOMEM;
    }
    app_heap_break -= amount;
  }
  return (int32_t)previous_break;
}

static int open_file(const char *path, uint32_t flags, uint32_t mode) {
  uint32_t access_mode = flags & O_ACCMODE;
  uint32_t supported_flags = O_ACCMODE | O_CREAT | O_TRUNC | O_APPEND |
                                O_EXCL | O_DIRECTORY | O_CLOEXEC;
  if ((flags & ~supported_flags) != 0 || access_mode == 3 ||
      ((flags & O_TRUNC) && access_mode == O_RDONLY) ||
      ((flags & O_DIRECTORY) && (flags & O_CREAT))) {
    return -EINVAL;
  }
  if (!path) {
    return -EFAULT;
  }
  if (*path == '\0') {
    return -ENOENT;
  }

  uint32_t length = 0;
  while (path[length] != '\0' && length < SYSCALL_PATH_LENGTH) {
    length++;
  }
  if (length == SYSCALL_PATH_LENGTH) {
    return -ENAMETOOLONG;
  }

  char resolved_path[SYSCALL_PATH_LENGTH];
  if (syscall_resolve_path(path, resolved_path, sizeof(resolved_path)) != 0) {
    return -ENOENT;
  }
  uint32_t resolved_length = 0;
  while (resolved_length < SYSCALL_PATH_LENGTH &&
         resolved_path[resolved_length] != '\0') {
    resolved_length++;
  }
  if (resolved_length == SYSCALL_PATH_LENGTH) {
    return -ENAMETOOLONG;
  }
  vfs_node_t *node = vfs_lookup(fs_root, resolved_path);
  int created = 0;
  if (!node && (flags & OPEN_CREAT)) {
    int descriptor_available = 0;
    for (int fd = 3; fd < SYSCALL_FD_COUNT; fd++) {
      if (!descriptors[fd].used) {
        descriptor_available = 1;
        break;
      }
    }
    if (!descriptor_available) {
      return -EMFILE;
    }
  }
  if (node && (flags & O_CREAT) && (flags & O_EXCL)) {
    return -EEXIST;
  }
  if (!node && (flags & OPEN_CREAT)) {
    node = vfs_create(fs_root, resolved_path, FS_FILE);
    created = node != NULL;
  }
  if (!node) {
    return -ENOENT;
  }
  if ((flags & O_DIRECTORY) && !(node->flags & FS_DIRECTORY)) {
    return -ENOTDIR;
  }
  if ((node->flags & FS_DIRECTORY) && access_mode != O_RDONLY) {
    return -EISDIR;
  }
  if (created) {
    node->mode = mode & ~process_umask & 0777;
  }

  uint32_t permissions = node->mode & 0777;
  if (!created &&
      ((access_mode != O_WRONLY && !(permissions & S_IRUSR)) ||
       ((access_mode == O_WRONLY || access_mode == O_RDWR) &&
        !(permissions & S_IWUSR)))) {
    return -EACCES;
  }

  for (int fd = 3; fd < SYSCALL_FD_COUNT; fd++) {
    if (!descriptors[fd].used) {
      syscall_open_file_t *file = NULL;
      for (int i = 0; i < SYSCALL_FD_COUNT; i++) {
        if (open_files[i].references == 0) {
          file = &open_files[i];
          break;
        }
      }
      if (!file) {
        return -EMFILE;
      }
      file->node = node;
      for (uint32_t i = 0; i <= resolved_length; i++) {
        file->path[i] = resolved_path[i];
      }
      file->offset = (flags & O_APPEND) ? node->length : 0;
      file->readable = access_mode != O_WRONLY;
      file->writable = access_mode == O_WRONLY || access_mode == O_RDWR;
      file->append = (flags & O_APPEND) != 0;
      file->references = 1;
      descriptors[fd].file = file;
      descriptors[fd].used = 1;
      descriptors[fd].flags = (flags & O_CLOEXEC) ? FD_CLOEXEC : 0;
      if (flags & O_TRUNC) {
        node->length = 0;
        file->offset = 0;
      }
      return fd;
    }
  }
  return -EMFILE;
}


static int resolve_at_path(int dirfd, const char *path,
                           char *resolved_path) {
  if (!path) return -EFAULT;
  if (!path[0]) return -ENOENT;

  uint32_t path_length = 0;
  while (path[path_length] && path_length < SYSCALL_PATH_LENGTH) {
    path_length++;
  }
  if (path_length == SYSCALL_PATH_LENGTH) return -ENAMETOOLONG;

  if (path[0] == '/' || dirfd == AT_FDCWD) {
    return syscall_resolve_path(path, resolved_path,
                              SYSCALL_PATH_LENGTH) == 0
               ? 0 : -ENAMETOOLONG;
  }

  if (dirfd < 3 || dirfd >= SYSCALL_FD_COUNT ||
      !descriptors[dirfd].used) {
    return -EBADF;
  }

  syscall_open_file_t *directory = descriptors[dirfd].file;
  if (!(directory->node->flags & FS_DIRECTORY)) return -ENOTDIR;
  if (!(directory->node->mode & S_IXUSR)) return -EACCES;

  uint32_t base_length = 0;
  while (directory->path[base_length] &&
         base_length < SYSCALL_PATH_LENGTH) {
    base_length++;
  }
  if (base_length == SYSCALL_PATH_LENGTH) return -ENAMETOOLONG;

  uint32_t separator = base_length > 0 &&
                       directory->path[base_length - 1] != '/';
  if (1u + base_length + separator + path_length >=
      SYSCALL_PATH_LENGTH) {
    return -ENAMETOOLONG;
  }

  char combined[SYSCALL_PATH_LENGTH];
  uint32_t offset = 0;
  combined[offset++] = '/';
  for (uint32_t i = 0; i < base_length; i++) {
    combined[offset++] = directory->path[i];
  }
  if (separator) combined[offset++] = '/';
  for (uint32_t i = 0; i <= path_length; i++) {
    combined[offset + i] = path[i];
  }

  return syscall_resolve_path(combined, resolved_path,
                            SYSCALL_PATH_LENGTH) == 0
             ? 0 : -ENAMETOOLONG;
}

static void fill_node_stat(struct stat *status, const vfs_node_t *node) {
  status->st_dev = 0;
  status->st_ino = node->inode;
  status->st_mode = (node->flags & FS_DIRECTORY ? S_IFDIR : S_IFREG) |
                    (node->mode & 0777);
  status->st_nlink = 1;
  status->st_uid = 0;
  status->st_gid = 0;
  status->st_rdev = 0;
  status->st_size = node->length;
  status->st_atim.tv_sec = 0;
  status->st_atim.tv_nsec = 0;
  status->st_mtim.tv_sec = 0;
  status->st_mtim.tv_nsec = 0;
  status->st_ctim.tv_sec = 0;
  status->st_ctim.tv_nsec = 0;
  status->st_blksize = 512;
  status->st_blocks = (node->length + 511) / 512;
  status->st_spare4[0] = 0;
  status->st_spare4[1] = 0;
}

static int32_t syscall_vector_io(uint32_t operation, int fd,
                                    const syscall_iovec_t *vectors,
                                    int vector_count) {
  if (vector_count < 0 || vector_count > SYSCALL_IOV_MAX) return -EINVAL;
  if (vector_count > 0 && !vectors) return -EFAULT;

  uint32_t total_length = 0;
  for (int i = 0; i < vector_count; i++) {
    if (vectors[i].length != 0 && !vectors[i].base) return -EFAULT;
    if (vectors[i].length > (uint32_t)INT32_MAX - total_length)
      return -EINVAL;
    total_length += vectors[i].length;
  }

  if (total_length == 0) {
    if (operation == SYS_READV) {
      if (fd == 0) return 0;
      if (fd < 3 || fd >= SYSCALL_FD_COUNT || !descriptors[fd].used ||
          !descriptors[fd].file->readable) return -EBADF;
    } else {
      if (fd == 1 || fd == 2) return 0;
      if (fd < 3 || fd >= SYSCALL_FD_COUNT || !descriptors[fd].used ||
          !descriptors[fd].file->writable) return -EBADF;
    }
    if (descriptors[fd].file->node->flags & FS_DIRECTORY) return -EISDIR;
    return 0;
  }

  int32_t transferred = 0;
  uint32_t syscall_number = operation == SYS_READV ? SYS_READ : SYS_WRITE;
  for (int i = 0; i < vector_count; i++) {
    if (vectors[i].length == 0) continue;
    int32_t result = syscall_dispatch(syscall_number, (uint32_t)fd,
                                      (uint32_t)vectors[i].base,
                                      vectors[i].length);
    if (result < 0) return transferred > 0 ? transferred : result;
    transferred += result;
    if ((uint32_t)result < vectors[i].length) break;
  }
  return transferred;
}

static int32_t syscall_positional_vector_io(uint32_t operation, int fd,
                                                  const syscall_iovec_t *vectors,
                                                  int vector_count,
                                                  int32_t offset) {
  if (offset < 0) return -EINVAL;
  if (vector_count < 0 || vector_count > SYSCALL_IOV_MAX) return -EINVAL;
  if (vector_count > 0 && !vectors) return -EFAULT;

  uint32_t total_length = 0;
  for (int i = 0; i < vector_count; i++) {
    if (vectors[i].length != 0 && !vectors[i].base) return -EFAULT;
    if (vectors[i].length > (uint32_t)INT32_MAX - total_length)
      return -EINVAL;
    total_length += vectors[i].length;
  }
  if (total_length > (uint32_t)(INT32_MAX - offset)) return -EINVAL;

  if (fd < 3 || fd >= SYSCALL_FD_COUNT || !descriptors[fd].used)
    return -EBADF;
  syscall_open_file_t *file = descriptors[fd].file;
  if (file->node->flags & FS_DIRECTORY) return -EISDIR;
  if (operation == SYS_PREADV && !file->readable) return -EBADF;
  if (operation == SYS_PWRITEV && !file->writable) return -EBADF;

  int32_t transferred = 0;
  uint32_t syscall_number = operation == SYS_PREADV ? SYS_PREAD : SYS_PWRITE;
  for (int i = 0; i < vector_count; i++) {
    if (vectors[i].length == 0) continue;
    uint32_t position = (uint32_t)(offset + transferred);
    uint32_t result;
    if (operation == SYS_PREADV) {
      result = vfs_read(file->node, position, vectors[i].length,
                        (uint8_t *)vectors[i].base);
    } else {
      result = vfs_write(file->node, position, vectors[i].length,
                         (const uint8_t *)vectors[i].base);
    }
    transferred += (int32_t)result;
    if (result < vectors[i].length) break;
  }
  return transferred;
}

static int32_t read_stdin(uint8_t *buffer, uint32_t count) {
  while (!stdin_line_ready) {
    int key;
    while ((key = keyboard_read_key()) < 0) {
      __asm__ volatile("pause");
    }

    if (key == '\b' || key == 0x7F) {
      if (stdin_line_length > 0) {
        stdin_line_length--;
        kputchar_color('\b', COLOR_DEFAULT);
      }
    } else if (key == '\n' || key == '\r') {
      if (stdin_line_length < STDIN_LINE_CAPACITY) {
        stdin_line[stdin_line_length++] = '\n';
      }
      kputchar_color('\n', COLOR_DEFAULT);
      stdin_line_ready = 1;
    } else if ((key == '\t' || (key >= ' ' && key <= '~')) &&
               stdin_line_length < STDIN_LINE_CAPACITY - 1) {
      stdin_line[stdin_line_length++] = (uint8_t)key;
      kputchar_color((char)key, COLOR_DEFAULT);
    }
  }

  uint32_t available = stdin_line_length - stdin_line_offset;
  uint32_t bytes = count < available ? count : available;
  for (uint32_t i = 0; i < bytes; i++) {
    buffer[i] = stdin_line[stdin_line_offset + i];
  }
  stdin_line_offset += bytes;
  if (stdin_line_offset == stdin_line_length) {
    stdin_line_length = 0;
    stdin_line_offset = 0;
    stdin_line_ready = 0;
  }
  return (int32_t)bytes;
}


/*
 * Validate the complete pointer graph for a syscall before the dispatcher
 * dereferences any application-controlled address. This kernel is currently
 * single-CPU and does not schedule another address space during a syscall.
 */
static int syscall_user_string_valid(uintptr_t address) {
  if (address == 0) return 1; /* Preserve each syscall's existing null policy. */
  char temporary[SYSCALL_PATH_LENGTH];
  return paging_copy_user_string(temporary, address, sizeof(temporary)) == 0;
}

static int syscall_user_range(uintptr_t address, uint32_t length, int write) {
  return paging_user_range_valid(address, length, write);
}

static int syscall_validate_iovecs(uintptr_t address, uint32_t count,
                                   int buffer_write) {
  if (count > SYSCALL_IOV_MAX) return 1; /* Let the syscall return -EINVAL. */
  if (!syscall_user_range(address, count * sizeof(syscall_iovec_t), 0))
    return 0;
  const syscall_iovec_t *vectors = (const syscall_iovec_t *)address;
  for (uint32_t i = 0; i < count; i++) {
    if (!syscall_user_range((uintptr_t)vectors[i].base, vectors[i].length,
                            buffer_write)) {
      return 0;
    }
  }
  return 1;
}

static int syscall_validate_user_args(uint32_t number, uint32_t a1,
                                      uint32_t a2, uint32_t a3) {
  if (!paging_user_access_enabled()) return 1;

  switch (number) {
  case SYS_OPEN:
    return syscall_user_string_valid(a1);
  case SYS_OPENAT:
    return syscall_user_string_valid(a2) &&
           syscall_user_range(a3, sizeof(syscall_openat_request_t), 0);
  case SYS_READ:
    return syscall_user_range(a2, a3, 1);
  case SYS_WRITE:
    return syscall_user_range(a2, a3, 0);
  case SYS_PREAD:
  case SYS_PWRITE: {
    if (!syscall_user_range(a3, sizeof(syscall_positional_io_t), 0))
      return 0;
    const syscall_positional_io_t *request =
        (const syscall_positional_io_t *)a3;
    return syscall_user_range(a2, request->count, number == SYS_PREAD);
  }
  case SYS_READDIR:
    return syscall_user_range(a3, sizeof(vfs_dirent_t), 1);
  case SYS_FSTAT:
    return syscall_user_range(a2, sizeof(struct stat), 1);
  case SYS_STAT:
    return syscall_user_string_valid(a1) &&
           syscall_user_range(a2, sizeof(struct stat), 1);
  case SYS_UNLINKAT:
  case SYS_MKDIRAT:
    return syscall_user_string_valid(a2);
  case SYS_RENAMEAT: {
    if (!syscall_user_string_valid(a2) ||
        !syscall_user_range(a3, sizeof(syscall_renameat_request_t), 0))
      return 0;
    const syscall_renameat_request_t *request =
        (const syscall_renameat_request_t *)a3;
    return syscall_user_string_valid((uintptr_t)request->newpath);
  }
  case SYS_FSTATAT: {
    if (!syscall_user_string_valid(a2) ||
        !syscall_user_range(a3, sizeof(syscall_fstatat_request_t), 0))
      return 0;
    const syscall_fstatat_request_t *request =
        (const syscall_fstatat_request_t *)a3;
    return syscall_user_range((uintptr_t)request->status, sizeof(struct stat),
                              1);
  }
  case SYS_FACCESSAT:
  case SYS_FCHMODAT:
    return syscall_user_string_valid(a2) &&
           syscall_user_range(a3, sizeof(syscall_at_mode_flags_t), 0);
  case SYS_READV:
    return syscall_validate_iovecs(a2, a3, 1);
  case SYS_WRITEV:
    return syscall_validate_iovecs(a2, a3, 0);
  case SYS_PREADV:
  case SYS_PWRITEV: {
    if (!syscall_user_range(a3,
                            sizeof(syscall_positional_iovec_request_t), 0))
      return 0;
    const syscall_positional_iovec_request_t *request =
        (const syscall_positional_iovec_request_t *)a3;
    return syscall_validate_iovecs(a2, request->vector_count,
                                   number == SYS_PREADV);
  }
  case SYS_MKDIR:
  case SYS_RMDIR:
  case SYS_UNLINK:
  case SYS_ACCESS:
  case SYS_CHMOD:
  case SYS_CHDIR:
    return syscall_user_string_valid(a1);
  case SYS_RENAME:
    return syscall_user_string_valid(a1) && syscall_user_string_valid(a2);
  case SYS_GETCWD:
    return syscall_user_range(a1, a2, 1);
  case SYS_CLOCK_GETTIME:
    return syscall_user_range(a2, sizeof(syscall_timespec_t), 1);
  case SYS_NANOSLEEP:
    return syscall_user_range(a1, sizeof(syscall_timespec_t), 0) &&
           (a2 == 0 ||
            syscall_user_range(a2, sizeof(syscall_timespec_t), 1));
  case SYS_GETTIMEOFDAY:
    return syscall_user_range(a1, sizeof(syscall_timeval_t), 1);
  default:
    return 1;
  }
}

int32_t syscall_dispatch(uint32_t number, uint32_t arg1, uint32_t arg2,
                         uint32_t arg3) {
  if (!syscall_validate_user_args(number, arg1, arg2, arg3)) {
    return -EFAULT;
  }
  if (number == SYS_SBRK) {
    void *result = ksbrk((int32_t)arg1);
    return result == (void *)-1 ? -ENOMEM : (int32_t)result;
  }
  if (number == SYS_APP_SBRK) {
    return app_sbrk((int32_t)arg1, arg2, arg3);
  }
  if (number == SYS_EXIT) {
    return (int32_t)arg1;
  }
  if (number == SYS_GETPID) {
    return (int32_t)process_current_pid();
  }
  if (number == SYS_OPEN) {
    return open_file((const char *)arg1, arg2, arg3);
  }
  if (number == SYS_OPENAT) {
    int dirfd = (int)arg1;
    const char *path = (const char *)arg2;
    const syscall_openat_request_t *request =
        (const syscall_openat_request_t *)arg3;
    if (!request) return -EFAULT;
    char resolved_path[SYSCALL_PATH_LENGTH];
    int result = resolve_at_path(dirfd, path, resolved_path);
    if (result != 0) return result;
    return open_file(resolved_path, request->flags, request->mode);
  }
  if (number == SYS_READV || number == SYS_WRITEV) {
    return syscall_vector_io(number, (int)arg1,
                             (const syscall_iovec_t *)arg2, (int)arg3);
  }
  if (number == SYS_PREADV || number == SYS_PWRITEV) {
    const syscall_positional_iovec_request_t *request =
        (const syscall_positional_iovec_request_t *)arg3;
    if (!request) return -EFAULT;
    return syscall_positional_vector_io(number, (int)arg1,
                                        (const syscall_iovec_t *)arg2,
                                        (int)request->vector_count,
                                        request->offset);
  }
  if (number == SYS_READDIR) {
    int fd = (int)arg1;
    vfs_dirent_t *entry = (vfs_dirent_t *)arg3;
    if (!entry) return -EFAULT;
    if (fd < 3 || fd >= SYSCALL_FD_COUNT || !descriptors[fd].used)
      return -EBADF;
    syscall_open_file_t *file = descriptors[fd].file;
    if (!(file->node->flags & FS_DIRECTORY)) return -ENOTDIR;
    if (!file->readable) return -EBADF;
    return vfs_readdir(file->node, arg2, entry);
  }
  if (number == SYS_READ) {
    int fd = (int)arg1;
    if (arg3 == 0) {
      return 0;
    }
    if (!arg2) {
      return -EFAULT;
    }
    if (fd == 0) {
      return read_stdin((uint8_t *)arg2, arg3);
    }
    if (fd < 3 || fd >= SYSCALL_FD_COUNT || !descriptors[fd].used ||
        !descriptors[fd].file->readable) {
      return -EBADF;
    }
    if (descriptors[fd].file->node->flags & FS_DIRECTORY) {
      return -EISDIR;
    }
    uint32_t bytes = vfs_read(descriptors[fd].file->node,
                              descriptors[fd].file->offset,
                              arg3, (uint8_t *)arg2);
    descriptors[fd].file->offset += bytes;
    return (int32_t)bytes;
  }
  if (number == SYS_WRITE) {
    int fd = (int)arg1;
    const uint8_t *buffer = (const uint8_t *)arg2;
    if (arg3 == 0) {
      return 0;
    }
    if (!buffer) {
      return -EFAULT;
    }
    if (fd == 1 || fd == 2) {
      for (uint32_t i = 0; i < arg3; i++) {
        kputchar_color((char)buffer[i], COLOR_DEFAULT);
      }
      return (int32_t)arg3;
    }
    if (fd < 3 || fd >= SYSCALL_FD_COUNT || !descriptors[fd].used ||
        !descriptors[fd].file->writable) {
      return -EBADF;
    }
    if (descriptors[fd].file->node->flags & FS_DIRECTORY) {
      return -EISDIR;
    }
    if (descriptors[fd].file->append) {
      descriptors[fd].file->offset = descriptors[fd].file->node->length;
    }
    uint32_t bytes = vfs_write(descriptors[fd].file->node,
                               descriptors[fd].file->offset, arg3, buffer);
    descriptors[fd].file->offset += bytes;
    return (int32_t)bytes;
  }
  if (number == SYS_PREAD || number == SYS_PWRITE) {
    int fd = (int)arg1;
    void *buffer = (void *)arg2;
    const syscall_positional_io_t *request =
        (const syscall_positional_io_t *)arg3;
    if (!request) return -EFAULT;
    if (request->offset < 0) return -EINVAL;
    if (request->count == 0) return 0;
    if (!buffer) return -EFAULT;
    if (fd < 3 || fd >= SYSCALL_FD_COUNT || !descriptors[fd].used) {
      return -EBADF;
    }
    syscall_open_file_t *file = descriptors[fd].file;
    if (file->node->flags & FS_DIRECTORY) return -EISDIR;
    if (number == SYS_PREAD) {
      if (!file->readable) return -EBADF;
      return (int32_t)vfs_read(file->node, (uint32_t)request->offset,
                               request->count, (uint8_t *)buffer);
    }
    if (!file->writable) return -EBADF;
    return (int32_t)vfs_write(file->node, (uint32_t)request->offset,
                              request->count, (const uint8_t *)buffer);
  }
  if (number == SYS_CLOSE) {
    int fd = (int)arg1;
    if (fd < 3 || fd >= SYSCALL_FD_COUNT || !descriptors[fd].used) {
      return -EBADF;
    }
    descriptors[fd].file->references--;
    descriptors[fd].file = NULL;
    descriptors[fd].used = 0;
    return 0;
  }
  if (number == SYS_FSTAT) {
    int fd = (int)arg1;
    struct stat *status = (struct stat *)arg2;
    if (!status) {
      return -EFAULT;
    }

    if (fd >= 0 && fd < 3) {
      status->st_dev = 0;
      status->st_ino = 0;
      status->st_mode = S_IFCHR | S_IRUSR | S_IWUSR;
      status->st_nlink = 1;
      status->st_uid = 0;
      status->st_gid = 0;
      status->st_rdev = 0;
      status->st_size = 0;
      status->st_atim.tv_sec = status->st_atim.tv_nsec = 0;
      status->st_mtim.tv_sec = status->st_mtim.tv_nsec = 0;
      status->st_ctim.tv_sec = status->st_ctim.tv_nsec = 0;
      status->st_blksize = 512;
      status->st_blocks = 0;
      status->st_spare4[0] = status->st_spare4[1] = 0;
      return 0;
    }
    if (fd >= SYSCALL_FD_COUNT || fd < 0 || !descriptors[fd].used) {
      return -EBADF;
    }
    fill_node_stat(status, descriptors[fd].file->node);
    return 0;
  }
  if (number == SYS_STAT) {
    const char *path = (const char *)arg1;
    struct stat *status = (struct stat *)arg2;
    char resolved_path[SYSCALL_PATH_LENGTH];
    if (!path || !status) {
      return -EFAULT;
    }
    if (!path[0]) {
      return -ENOENT;
    }
    if (syscall_resolve_path(path, resolved_path, sizeof(resolved_path)) != 0) {
      return -ENAMETOOLONG;
    }
    vfs_node_t *node = vfs_lookup(fs_root, resolved_path);
    if (!node) {
      return -ENOENT;
    }
    fill_node_stat(status, node);
    return 0;
  }

  if (number == SYS_UNLINKAT) {
    int dirfd = (int)arg1;
    const char *path = (const char *)arg2;
    uint32_t flags = arg3;
    if (flags != 0 && flags != AT_REMOVEDIR) return -EINVAL;
    char resolved_path[SYSCALL_PATH_LENGTH];
    int result = resolve_at_path(dirfd, path, resolved_path);
    if (result != 0) return result;
    vfs_node_t *node = vfs_lookup(fs_root, resolved_path);
    if (!node) return -ENOENT;
    if (flags == AT_REMOVEDIR) {
      if (!(node->flags & FS_DIRECTORY)) return -ENOTDIR;
      result = initrd_remove_directory(resolved_path);
      if (result == 0) return 0;
      if (result == -2) return -ENOTEMPTY;
      return -ENOENT;
    }
    if (node->flags & FS_DIRECTORY) return -EISDIR;
    return initrd_remove_file(resolved_path) == 0 ? 0 : -ENOENT;
  }
  if (number == SYS_RENAMEAT) {
    int olddirfd = (int)arg1;
    const char *oldpath = (const char *)arg2;
    const syscall_renameat_request_t *request =
        (const syscall_renameat_request_t *)arg3;
    if (!request || !request->newpath) return -EFAULT;
    char old_resolved[SYSCALL_PATH_LENGTH];
    char new_resolved[SYSCALL_PATH_LENGTH];
    int result = resolve_at_path(olddirfd, oldpath, old_resolved);
    if (result != 0) return result;
    result = resolve_at_path(request->newdirfd, request->newpath,
                             new_resolved);
    if (result != 0) return result;
    if (!vfs_lookup(fs_root, old_resolved)) return -ENOENT;
    return initrd_move_file(old_resolved, new_resolved) == 0 ? 0 : -EACCES;
  }
  if (number == SYS_FSTATAT) {
    int dirfd = (int)arg1;
    const char *path = (const char *)arg2;
    const syscall_fstatat_request_t *request =
        (const syscall_fstatat_request_t *)arg3;
    if (!request || !request->status) return -EFAULT;
    if (request->flags != 0) return -EINVAL;
    char resolved_path[SYSCALL_PATH_LENGTH];
    int result = resolve_at_path(dirfd, path, resolved_path);
    if (result != 0) return result;
    vfs_node_t *node = vfs_lookup(fs_root, resolved_path);
    if (!node) return -ENOENT;
    fill_node_stat(request->status, node);
    return 0;
  }
  if (number == SYS_FACCESSAT) {
    int dirfd = (int)arg1;
    const char *path = (const char *)arg2;
    const syscall_at_mode_flags_t *request =
        (const syscall_at_mode_flags_t *)arg3;
    if (!request) return -EFAULT;
    if (request->flags != 0) return -EINVAL;
    if (request->mode & ~(R_OK | W_OK | X_OK)) return -EINVAL;
    char resolved_path[SYSCALL_PATH_LENGTH];
    int result = resolve_at_path(dirfd, path, resolved_path);
    if (result != 0) return result;
    vfs_node_t *node = vfs_lookup(fs_root, resolved_path);
    if (!node) return -ENOENT;
    if (request->mode == F_OK) return 0;
    uint32_t permissions = node->mode & 0777;
    if ((request->mode & R_OK) && !(permissions & S_IRUSR)) return -EACCES;
    if ((request->mode & W_OK) && !(permissions & S_IWUSR)) return -EACCES;
    if ((request->mode & X_OK) && !(permissions & S_IXUSR)) return -EACCES;
    return 0;
  }
  if (number == SYS_MKDIRAT) {
    int dirfd = (int)arg1;
    const char *path = (const char *)arg2;
    char resolved_path[SYSCALL_PATH_LENGTH];
    int result = resolve_at_path(dirfd, path, resolved_path);
    if (result != 0) return result;
    if (vfs_lookup(fs_root, resolved_path)) return -EEXIST;
    vfs_node_t *directory = vfs_create(fs_root, resolved_path, FS_DIRECTORY);
    if (!directory) return -EACCES;
    directory->mode = arg3 & ~process_umask & 0777;
    return 0;
  }
  if (number == SYS_FCHMODAT) {
    int dirfd = (int)arg1;
    const char *path = (const char *)arg2;
    const syscall_at_mode_flags_t *request =
        (const syscall_at_mode_flags_t *)arg3;
    if (!request) return -EFAULT;
    if (request->flags != 0) return -EINVAL;
    char resolved_path[SYSCALL_PATH_LENGTH];
    int result = resolve_at_path(dirfd, path, resolved_path);
    if (result != 0) return result;
    vfs_node_t *node = vfs_lookup(fs_root, resolved_path);
    if (!node) return -ENOENT;
    node->mode = request->mode & 0777;
    return 0;
  }
  if (number == SYS_LSEEK) {
    int fd = (int)arg1;
    int32_t offset = (int32_t)arg2;
    int64_t base;
    if (fd >= 0 && fd < 3) {
      return -ESPIPE;
    }
    if (fd < 3 || fd >= SYSCALL_FD_COUNT || !descriptors[fd].used) {
      return -EBADF;
    }

    switch (arg3) {
    case SEEK_SET:
      base = 0;
      break;
    case SEEK_CUR:
      base = descriptors[fd].file->offset;
      break;
    case SEEK_END:
      base = descriptors[fd].file->node->length;
      break;
    default:
      return -EINVAL;
    }

    int64_t result = base + offset;
    if (result < 0 || result > INT32_MAX) {
      return result < 0 ? -EINVAL : -EOVERFLOW;
    }
    descriptors[fd].file->offset = (uint32_t)result;
    return (int32_t)result;
  }
  if (number == SYS_MKDIR) {
    char resolved_path[SYSCALL_PATH_LENGTH];
    if (!arg1 || !((const char *)arg1)[0]) {
      return -ENOENT;
    }
    if (syscall_resolve_path((const char *)arg1, resolved_path,
                          sizeof(resolved_path)) != 0) {
      return -ENAMETOOLONG;
    }
    if (vfs_lookup(fs_root, resolved_path)) {
      return -EEXIST;
    }
    vfs_node_t *directory = vfs_create(fs_root, resolved_path, FS_DIRECTORY);
    if (!directory) {
      return -EACCES;
    }
    directory->mode = arg2 & ~process_umask & 0777;
    return 0;
  }
  if (number == SYS_RMDIR) {
    char resolved_path[SYSCALL_PATH_LENGTH];
    if (!arg1 || !((const char *)arg1)[0]) {
      return -ENOENT;
    }
    if (syscall_resolve_path((const char *)arg1, resolved_path,
                          sizeof(resolved_path)) != 0) {
      return -ENAMETOOLONG;
    }
    vfs_node_t *directory = vfs_lookup(fs_root, resolved_path);
    if (!directory || !(directory->flags & FS_DIRECTORY)) {
      return -ENOENT;
    }
    int result = initrd_remove_directory(resolved_path);
    if (result == 0) {
      return 0;
    }
    if (result == -2) {
      return -ENOTEMPTY;
    }
    return -ENOENT;
  }
  if (number == SYS_UNLINK) {
    char resolved_path[SYSCALL_PATH_LENGTH];
    if (!arg1 || !((const char *)arg1)[0]) {
      return -ENOENT;
    }
    if (syscall_resolve_path((const char *)arg1, resolved_path,
                          sizeof(resolved_path)) != 0) {
      return -ENAMETOOLONG;
    }
    vfs_node_t *node = vfs_lookup(fs_root, resolved_path);
    if (!node) {
      return -ENOENT;
    }
    if (node->flags & FS_DIRECTORY) {
      return -EISDIR;
    }
    int result = initrd_remove_file(resolved_path);
    if (result == 0) {
      return 0;
    }
    return -ENOENT;
  }
  if (number == SYS_ACCESS) {
    char resolved_path[SYSCALL_PATH_LENGTH];
    if (arg2 & ~(R_OK | W_OK | X_OK)) {
      return -EINVAL;
    }
    if (!arg1 || !((const char *)arg1)[0]) {
      return -ENOENT;
    }
    if (syscall_resolve_path((const char *)arg1, resolved_path,
                          sizeof(resolved_path)) != 0) {
      return -ENAMETOOLONG;
    }
    vfs_node_t *node = vfs_lookup(fs_root, resolved_path);
    if (!node) {
      return -ENOENT;
    }
    if (arg2 == F_OK) {
      return 0;
    }
    uint32_t permissions = node->mode & 0777;
    if ((arg2 & R_OK) && !(permissions & S_IRUSR)) {
      return -EACCES;
    }
    if ((arg2 & W_OK) && !(permissions & S_IWUSR)) {
      return -EACCES;
    }
    if ((arg2 & X_OK) && !(permissions & S_IXUSR)) {
      return -EACCES;
    }
    return 0;
  }
  if (number == SYS_RENAME) {
    char old_path[SYSCALL_PATH_LENGTH];
    char new_path[SYSCALL_PATH_LENGTH];
    if (!arg1 || !((const char *)arg1)[0] || !arg2 || !((const char *)arg2)[0]) {
      return -ENOENT;
    }
    if (syscall_resolve_path((const char *)arg1, old_path, sizeof(old_path)) != 0 ||
        syscall_resolve_path((const char *)arg2, new_path, sizeof(new_path)) != 0) {
      return -ENAMETOOLONG;
    }
    if (!vfs_lookup(fs_root, old_path)) {
      return -ENOENT;
    }
    int result = initrd_move_file(old_path, new_path);
    if (result == 0) {
      return 0;
    }
    return -EACCES;
  }
  if (number == SYS_CHMOD) {
    char resolved_path[SYSCALL_PATH_LENGTH];
    if (!arg1 || !((const char *)arg1)[0]) {
      return -ENOENT;
    }
    if (syscall_resolve_path((const char *)arg1, resolved_path,
                          sizeof(resolved_path)) != 0) {
      return -ENAMETOOLONG;
    }
    vfs_node_t *node = vfs_lookup(fs_root, resolved_path);
    if (!node) {
      return -ENOENT;
    }
    node->mode = arg2 & 0777;
    return 0;
  }
  if (number == SYS_FCHMOD) {
    int fd = (int)arg1;
    if (fd < 3 || fd >= SYSCALL_FD_COUNT || !descriptors[fd].used) {
      return -EBADF;
    }
    descriptors[fd].file->node->mode = arg2 & 0777;
    return 0;
  }
  if (number == SYS_CHDIR) {
    char resolved_path[SYSCALL_PATH_LENGTH];
    if (!arg1 || !((const char *)arg1)[0]) {
      return -ENOENT;
    }
    if (syscall_resolve_path((const char *)arg1, resolved_path,
                          sizeof(resolved_path)) != 0) {
      return -ENAMETOOLONG;
    }
    vfs_node_t *directory = vfs_lookup(fs_root, resolved_path);
    if (!directory || !(directory->flags & FS_DIRECTORY)) {
      return -ENOTDIR;
    }
    if (!(directory->mode & S_IXUSR)) {
      return -EACCES;
    }
    if (syscall_set_current_directory(resolved_path) != 0) {
      return -ENAMETOOLONG;
    }
    return 0;
  }
  if (number == SYS_FCHDIR) {
    int fd = (int)arg1;
    if (fd < 3 || fd >= SYSCALL_FD_COUNT || !descriptors[fd].used) {
      return -EBADF;
    }
    syscall_open_file_t *file = descriptors[fd].file;
    if (!(file->node->flags & FS_DIRECTORY)) {
      return -ENOTDIR;
    }
    if (!(file->node->mode & S_IXUSR)) {
      return -EACCES;
    }
    if (syscall_set_current_directory(file->path) != 0) {
      return -ENAMETOOLONG;
    }
    return 0;
  }
  if (number == SYS_GETCWD) {
    char *buffer = (char *)arg1;
    uint32_t size = arg2;
    if (!buffer || size == 0) {
      return -EINVAL;
    }
    if (syscall_get_current_directory(buffer, size) != 0) {
      return -ERANGE;
    }
    return 0;
  }
  if (number == SYS_DUP) {
    int oldfd = (int)arg1;
    if (oldfd < 3 || oldfd >= SYSCALL_FD_COUNT || !descriptors[oldfd].used) {
      return -EBADF;
    }
    for (int fd = 3; fd < SYSCALL_FD_COUNT; fd++) {
      if (!descriptors[fd].used) {
        descriptors[fd] = descriptors[oldfd];
        descriptors[fd].flags = 0;
        descriptors[fd].file->references++;
        return fd;
      }
    }
    return -EMFILE;
  }
  if (number == SYS_DUP2) {
    int oldfd = (int)arg1;
    int newfd = (int)arg2;
    if (oldfd < 3 || oldfd >= SYSCALL_FD_COUNT || !descriptors[oldfd].used) {
      return -EBADF;
    }
    if (newfd < 3 || newfd >= SYSCALL_FD_COUNT) {
      return -EBADF;
    }
    if (oldfd == newfd) {
      return newfd;
    }
    if (descriptors[newfd].used) {
      descriptors[newfd].file->references--;
      descriptors[newfd].used = 0;
      descriptors[newfd].file = NULL;
    }
    descriptors[newfd] = descriptors[oldfd];
    descriptors[newfd].flags = 0;
    descriptors[newfd].file->references++;
    return newfd;
  }
  if (number == SYS_FCNTL) {
    int fd = (int)arg1;
    if (fd < 0 || fd >= SYSCALL_FD_COUNT ||
        (fd >= 3 && !descriptors[fd].used)) {
      return -EBADF;
    }
    if (fd < 3) {
      if (arg2 == F_GETFD) return standard_descriptor_flags[fd];
      if (arg2 == F_SETFD) {
        if (arg3 & ~FD_CLOEXEC) return -EINVAL;
        standard_descriptor_flags[fd] = (uint8_t)arg3;
        return 0;
      }
      if (arg2 == F_GETFL) {
        return fd == 0 ? O_RDONLY : O_WRONLY;
      }
      return -EINVAL;
    }
    syscall_fd_t *descriptor = &descriptors[fd];
    syscall_open_file_t *file = descriptor->file;
    if (arg2 == F_GETFD) {
      return descriptor->flags;
    }
    if (arg2 == F_SETFD) {
      if (arg3 & ~FD_CLOEXEC) {
        return -EINVAL;
      }
      descriptor->flags = (uint8_t)arg3;
      return 0;
    }
    if (arg2 == F_DUPFD || arg2 == F_DUPFD_CLOEXEC) {
      int minimum = (int)arg3;
      if (minimum < 0) {
        return -EINVAL;
      }
      if (minimum < 3) {
        minimum = 3;
      }
      for (int newfd = minimum; newfd < SYSCALL_FD_COUNT; newfd++) {
        if (!descriptors[newfd].used) {
          descriptors[newfd].file = file;
          descriptors[newfd].used = 1;
          descriptors[newfd].flags =
              (arg2 == F_DUPFD_CLOEXEC) ? FD_CLOEXEC : 0;
          file->references++;
          return newfd;
        }
      }
      return -EMFILE;
    }
    if (arg2 == F_GETFL) {
      uint32_t access_mode = file->readable
                                 ? (file->writable ? O_RDWR : O_RDONLY)
                                 : O_WRONLY;
      return (int32_t)(access_mode | (file->append ? O_APPEND : 0));
    }
    if (arg2 == F_SETFL) {
      if (arg3 & ~(O_ACCMODE | O_APPEND)) {
        return -EINVAL;
      }
      file->append = (arg3 & O_APPEND) != 0;
      return 0;
    }
    return -EINVAL;
  }
  if (number == SYS_FSYNC) {
    int fd = (int)arg1;
    if (fd < 3 || fd >= SYSCALL_FD_COUNT || !descriptors[fd].used ||
        !descriptors[fd].file->writable) {
      return -EBADF;
    }
    /* File data is already committed to the in-memory filesystem. */
    return 0;
  }
  if (number == SYS_GETKEY) {
    int key;
    while ((key = keyboard_read_key()) < 0) {
      __asm__ volatile("pause");
    }
    return key;
  }
  if (number == SYS_CLEAR) {
    clear_screen();
    return 0;
  }
  if (number == SYS_CURSOR) {
    display_set_console_cursor((uint8_t)arg1, (uint8_t)arg2);
    return 0;
  }
  if (number == SYS_UMASK) {
    uint32_t previous = process_umask;
    process_umask = arg1 & 0777;
    return (int32_t)previous;
  }
  if (number == SYS_CLOCK_GETTIME)
    return syscall_clock_gettime(arg1, (syscall_timespec_t *)arg2);
  if (number == SYS_NANOSLEEP)
    return syscall_nanosleep((const syscall_timespec_t *)arg1,
                             (syscall_timespec_t *)arg2);
  if (number == SYS_GETTIMEOFDAY)
    return syscall_gettimeofday((syscall_timeval_t *)arg1);
  if (number == SYS_FTRUNCATE) {
    int fd = (int)arg1;
    if (fd < 3 || fd >= SYSCALL_FD_COUNT || !descriptors[fd].used ||
        !descriptors[fd].file->writable) {
      return -EBADF;
    }
    if ((int32_t)arg2 < 0) {
      return -EINVAL;
    }
    if (descriptors[fd].file->node->flags & FS_DIRECTORY) {
      return -EISDIR;
    }
    if (vfs_truncate(descriptors[fd].file->node, arg2) != 0) {
      return -EFBIG;
    }
    if (descriptors[fd].file->offset > arg2) {
      descriptors[fd].file->offset = arg2;
    }
    return 0;
  }

  return -ENOSYS;
}
