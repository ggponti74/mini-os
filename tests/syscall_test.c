#include <stddef.h>
#include <stdint.h>

#include "arch_context.h"
#include "display.h"
#include "errno.h"
#include "fs/vfs.h"
#include "memory.h"
#include "memory_layout.h"
#include "process.h"
#include "scheduler.h"
#include "shell.h"
#include "sys/stat.h"
#include "sys/syscall.h"

static void test_check_failed(uint32_t line, const char *expression);

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      test_check_failed(__LINE__, #condition);                                 \
      failures++;                                                              \
    }                                                                          \
  } while (0)

_Static_assert(SYS_APP_SBRK == 26 && SYS_APP_SBRK != SYS_SBRK,
               "application heap syscall number");

_Static_assert(sizeof(struct stat) == 72 &&
                   offsetof(struct stat, st_size) == 16 &&
                   offsetof(struct stat, st_atim) == 20 &&
                   offsetof(struct stat, st_blksize) == 56 &&
                   offsetof(struct stat, st_blocks) == 60,
               "Newlib i686 stat ABI");

static int failures;

static void test_check_failed(uint32_t line, const char *expression) {
  char message[256];
  char digits[10];
  uint32_t length = 0;
  uint32_t digit_count = 0;

  const char prefix[] = "FAIL line ";
  for (uint32_t i = 0; i < sizeof(prefix) - 1; i++) {
    message[length++] = prefix[i];
  }
  do {
    digits[digit_count++] = (char)('0' + line % 10);
    line /= 10;
  } while (line != 0 && digit_count < sizeof(digits));
  while (digit_count != 0) {
    message[length++] = digits[--digit_count];
  }
  message[length++] = ':';
  message[length++] = ' ';
  while (*expression && length < sizeof(message) - 2) {
    message[length++] = *expression++;
  }
  message[length++] = '\n';

  uint32_t syscall_number = 4;
  __asm__ volatile("int $0x80"
                   : "+a"(syscall_number)
                   : "b"(1), "c"(message), "d"(length)
                   : "memory");
}
static uint8_t file_data[256];
static vfs_node_t file_node;
static vfs_node_t root_node;
static vfs_node_t directory_node;
static vfs_node_t created_node;
static vfs_node_t directory_nodes[8];
static uint32_t directory_count;
static int created_exists;
static uint8_t created_data[256];
static int keyboard_keys[8];
static uint32_t keyboard_key_count;
static uint32_t keyboard_key_index;
static uintptr_t heap_break = 0x1000;
static uint64_t test_timer_ticks;
static uint32_t test_rtc_epoch = 1791500000u;
static int test_rtc_error;

vfs_node_t *fs_root;

static int strings_equal(const char *left, const char *right) {
  while (*left && *right && *left == *right) {
    left++;
    right++;
  }
  return *left == *right;
}

static void reset_file(void) {
  shell_set_current_directory("");
  for (uint32_t i = 0; i < sizeof(file_data); i++) {
    file_data[i] = 0;
  }
  file_data[0] = 'a';
  file_data[1] = 'b';
  file_data[2] = 'c';
  file_node.name[0] = '\0';
  file_node.flags = FS_FILE;
  file_node.mode = 0600;
  file_node.length = 3;
  file_node.inode = 42;
  file_node.device_data = file_data;
}

static void test_standard_descriptor_fcntl(void) {
  /* Standard descriptors expose status flags but cannot be duplicated here. */
  CHECK(syscall_dispatch(SYS_FCNTL, 0, F_GETFL, 0) == O_RDONLY);
  CHECK(syscall_dispatch(SYS_FCNTL, 1, F_GETFL, 0) == O_WRONLY);
  CHECK(syscall_dispatch(SYS_FCNTL, 2, F_GETFL, 0) == O_WRONLY);

  CHECK(syscall_dispatch(SYS_FCNTL, 0, F_GETFD, 0) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, 1, F_SETFD, FD_CLOEXEC) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, 1, F_GETFD, 0) == FD_CLOEXEC);
  CHECK(syscall_dispatch(SYS_FCNTL, 1, F_SETFD, 0) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, 1, F_GETFD, 0) == 0);

  CHECK(syscall_dispatch(SYS_FCNTL, 2, F_SETFD, 2) == -EINVAL);
  CHECK(syscall_dispatch(SYS_FCNTL, 2, F_GETFD, 0) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, 0, F_SETFL, O_APPEND) == -EINVAL);
  CHECK(syscall_dispatch(SYS_FCNTL, 1, F_DUPFD, 3) == -EINVAL);
  CHECK(syscall_dispatch(SYS_FCNTL, 2, 999, 0) == -EINVAL);
  CHECK(syscall_dispatch(SYS_FCNTL, -1, F_GETFD, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_FCNTL, 8, F_GETFD, 0) == -EBADF);
}

static void test_open_read_seek_and_stat(void) {
  uint8_t buffer[8] = {0};
  struct stat status;
  CHECK(syscall_dispatch(SYS_FSTAT, 0, (uint32_t)&status, 0) == 0);
  CHECK(S_ISCHR(status.st_mode));
  CHECK(status.st_size == 0);
  CHECK(status.st_blksize == 512);
  CHECK(status.st_blocks == 0);
  CHECK(syscall_dispatch(SYS_FSTAT, 1, (uint32_t)&status, 0) == 0);
  CHECK(S_ISCHR(status.st_mode));
  CHECK(syscall_dispatch(SYS_STAT, (uint32_t)"file",
                         (uint32_t)&status, 0) == 0);
  CHECK(S_ISREG(status.st_mode) && status.st_ino == 42 &&
        status.st_size == 3);
  CHECK(syscall_dispatch(SYS_STAT, (uint32_t)"dir",
                         (uint32_t)&status, 0) == 0);
  CHECK(S_ISDIR(status.st_mode) && status.st_ino == 7);
  CHECK(syscall_dispatch(SYS_STAT, (uint32_t)"missing",
                         (uint32_t)&status, 0) == -ENOENT);
  CHECK(syscall_dispatch(SYS_STAT, (uint32_t)"dir", 0, 0) == -EFAULT);
  int fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0);

  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_READ, fd, (uint32_t)buffer, 2) == 2);
  CHECK(buffer[0] == 'a' && buffer[1] == 'b');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, (uint32_t)-1, SEEK_CUR) == 1);
  CHECK(syscall_dispatch(SYS_READ, fd, (uint32_t)buffer, sizeof(buffer)) == 2);
  CHECK(buffer[0] == 'b' && buffer[1] == 'c');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_END) == 3);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, 99) == -EINVAL);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 3);

  /* Failed negative seeks must leave the shared file offset unchanged. */
  CHECK(syscall_dispatch(SYS_LSEEK, fd, (uint32_t)-1, SEEK_SET) == -EINVAL);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, (uint32_t)-4, SEEK_CUR) == -EINVAL);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 3);

  /* Seeking beyond EOF is valid, and SEEK_END uses the current file size. */
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 2, SEEK_END) == 5);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, (uint32_t)-1, SEEK_END) == 2);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);

  /* Positive overflow is distinct from a negative resulting position. */
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0x7fffffff, SEEK_END) ==
        -EOVERFLOW);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);
  CHECK(syscall_dispatch(SYS_LSEEK, 7, 0, SEEK_SET) == -EBADF);
  CHECK(syscall_dispatch(SYS_FSTAT, fd, (uint32_t)&status, 0) == 0);
  CHECK(status.st_ino == 42);
  CHECK(status.st_size == 3);
  CHECK(status.st_blksize == 512);
  CHECK(status.st_blocks == 1);
  CHECK(S_ISREG(status.st_mode));
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_SET) == 0);
  int duplicate_fd = syscall_dispatch(SYS_DUP, fd, 0, 0);
  CHECK(duplicate_fd >= 3 && duplicate_fd != fd);
  CHECK(syscall_dispatch(SYS_READ, fd, (uint32_t)buffer, 1) == 1);
  CHECK(buffer[0] == 'a');
  CHECK(syscall_dispatch(SYS_READ, duplicate_fd, (uint32_t)buffer, 1) == 1);
  CHECK(buffer[0] == 'b');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);
  CHECK(syscall_dispatch(SYS_CLOSE, duplicate_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_SET) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_LSEEK, 1, 0, SEEK_SET) == -ESPIPE);
}

static void test_open_flags_and_errors(void) {
  int fd;
  uint8_t read_probe = 0;

  created_exists = 0;
  reset_file();
  file_node.mode = 0400;
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_WRONLY, 0) ==
        -EACCES);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0) == -EACCES);
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  reset_file();
  file_node.mode = 0200;
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0) ==
        -EACCES);
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_WRONLY, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  reset_file();
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_WRONLY | O_TRUNC, 0);
  CHECK(fd == 3);
  CHECK(file_node.length == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  reset_file();
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_WRONLY | O_APPEND, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_SET) == 0);
  CHECK(syscall_dispatch(SYS_WRITE, fd, (uint32_t)"x", 1) == 1);
  CHECK(file_node.length == 4 && file_data[3] == 'x');
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFL, 0) ==
        (O_WRONLY | O_APPEND));
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_SETFL,
                         O_RDWR | O_APPEND) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFL, 0) ==
        (O_WRONLY | O_APPEND));
  CHECK(syscall_dispatch(SYS_READ, fd, (uint32_t)&read_probe, 1) == -EBADF);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_SETFL, O_RDONLY) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFL, 0) == O_WRONLY);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_SET) == 0);
  CHECK(syscall_dispatch(SYS_WRITE, fd, (uint32_t)"y", 1) == 1);
  CHECK(file_data[0] == 'y' && file_node.length == 4);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_SETFL,
                         O_RDWR | O_APPEND) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFL, 0) ==
        (O_WRONLY | O_APPEND));
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFD, 0) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_SETFD, FD_CLOEXEC) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFD, 0) == FD_CLOEXEC);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_SETFD, 2) == -EINVAL);
  int minimum_dup = syscall_dispatch(SYS_FCNTL, fd, F_DUPFD, 5);
  CHECK(minimum_dup == 5);
  CHECK(syscall_dispatch(SYS_FCNTL, minimum_dup, F_GETFD, 0) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFD, 0) == FD_CLOEXEC);
  CHECK(syscall_dispatch(SYS_FCNTL, minimum_dup, F_SETFD, FD_CLOEXEC) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFD, 0) == FD_CLOEXEC);
  CHECK(syscall_dispatch(SYS_FCNTL, minimum_dup, F_SETFD, 0) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFD, 0) == FD_CLOEXEC);
  CHECK(syscall_dispatch(SYS_FCNTL, minimum_dup, F_SETFL, O_WRONLY) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFL, 0) == O_WRONLY);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_SETFL,
                         O_WRONLY | O_APPEND) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, minimum_dup, F_GETFL, 0) ==
        (O_WRONLY | O_APPEND));

  int cloexec_dup =
      syscall_dispatch(SYS_FCNTL, fd, F_DUPFD_CLOEXEC, 4);
  CHECK(cloexec_dup == 4);
  CHECK(syscall_dispatch(SYS_FCNTL, cloexec_dup, F_GETFD, 0) ==
        FD_CLOEXEC);
  CHECK(syscall_dispatch(SYS_FCNTL, cloexec_dup, F_SETFD, 0) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFD, 0) == FD_CLOEXEC);
  CHECK(syscall_dispatch(SYS_FCNTL, cloexec_dup, F_GETFL, 0) ==
        (O_WRONLY | O_APPEND));
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_DUPFD, (uint32_t)-1) == -EINVAL);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_DUPFD, 8) == -EMFILE);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_DUPFD_CLOEXEC,
                         (uint32_t)-1) == -EINVAL);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_DUPFD_CLOEXEC, 8) == -EMFILE);
  CHECK(syscall_dispatch(SYS_CLOSE, cloexec_dup, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, minimum_dup, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"created",
                        O_CREAT | O_EXCL | O_RDWR, 0640);
  CHECK(fd == 3);
  struct stat created_status;
  CHECK(syscall_dispatch(SYS_STAT, (uint32_t)"created",
                         (uint32_t)&created_status, 0) == 0);
  CHECK((created_status.st_mode & 0777) == 0640);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"created",
                         O_CREAT | O_EXCL | O_RDWR, 0) == -EEXIST);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"missing", O_RDONLY, 0) ==
        -ENOENT);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR | 0x8000, 0) ==
        -EINVAL);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_DIRECTORY, 0) ==
        -ENOTDIR);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"missing", O_DIRECTORY, 0) ==
        -ENOENT);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"missing",
                         O_DIRECTORY | O_CREAT | O_RDONLY, 0600) == -EINVAL);
  CHECK(vfs_lookup(fs_root, "missing") == NULL);
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"dir", O_DIRECTORY | O_RDONLY, 0);
  CHECK(fd == 3);
  vfs_dirent_t directory_entry;
  CHECK(syscall_dispatch(SYS_READDIR, fd, 0,
                         (uint32_t)&directory_entry) == 1);
  CHECK(strings_equal(directory_entry.name, "file"));
  CHECK(directory_entry.inode == 42 && directory_entry.type == FS_FILE);
  CHECK(syscall_dispatch(SYS_READDIR, fd, 1,
                         (uint32_t)&directory_entry) == 0);
  CHECK(syscall_dispatch(SYS_READDIR, fd, 0, 0) == -EFAULT);
  CHECK(syscall_dispatch(SYS_READDIR, 99, 0,
                         (uint32_t)&directory_entry) == -EBADF);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"dir", O_RDONLY, 0);
  CHECK(fd == 3);
  struct stat directory_status;
  CHECK(syscall_dispatch(SYS_FSTAT, fd, (uint32_t)&directory_status, 0) == 0);
  CHECK(S_ISDIR(directory_status.st_mode));
  CHECK(syscall_dispatch(SYS_READ, fd, (uint32_t)&read_probe, 1) == -EISDIR);
  CHECK(syscall_dispatch(SYS_WRITE, fd, (uint32_t)"x", 1) == -EBADF);
  CHECK(syscall_dispatch(SYS_FTRUNCATE, fd, 0, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"dir", O_WRONLY, 0) ==
        -EISDIR);
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR | O_TRUNC, 0);
  CHECK(fd == 3);
  CHECK(file_node.length == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  reset_file();
  CHECK(syscall_dispatch(SYS_FTRUNCATE, 2, 0, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_FTRUNCATE, 99, 0, 0) == -EBADF);
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_FTRUNCATE, fd, (uint32_t)-1, 0) == -EINVAL);
  CHECK(syscall_dispatch(SYS_FTRUNCATE, fd, 257, 0) == -EFBIG);
  CHECK(syscall_dispatch(SYS_FTRUNCATE, fd, 5, 0) == 0);
  CHECK(file_node.length == 5);
  CHECK(syscall_dispatch(SYS_FTRUNCATE, fd, 3, 0) == 0);
  CHECK(file_node.length == 3);
  CHECK(syscall_dispatch(SYS_FTRUNCATE, fd, 0, 0) == 0);
  CHECK(file_node.length == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_FTRUNCATE, fd, 0, 0) == -EBADF);
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_FTRUNCATE, fd, 0, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  CHECK(syscall_dispatch(SYS_MKDIR, (uint32_t)"newdir", 0750, 0) == 0);
  CHECK(vfs_lookup(fs_root, "newdir") != NULL);
  struct stat mkdir_status;
  CHECK(syscall_dispatch(SYS_STAT, (uint32_t)"newdir",
                         (uint32_t)&mkdir_status, 0) == 0);
  CHECK((mkdir_status.st_mode & 0777) == 0750);
  CHECK(syscall_dispatch(SYS_RMDIR, (uint32_t)"newdir", 0, 0) == 0);
  CHECK(vfs_lookup(fs_root, "newdir") == NULL);
  CHECK(syscall_dispatch(SYS_MKDIR, (uint32_t)"tmpdir", 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_UNLINK, (uint32_t)"tmpdir", 0, 0) == -EISDIR);
  CHECK(vfs_lookup(fs_root, "tmpdir") != NULL);
  CHECK(syscall_dispatch(SYS_RMDIR, (uint32_t)"tmpdir", 0, 0) == 0);

  CHECK(syscall_dispatch(SYS_ACCESS, (uint32_t)"file", F_OK, 0) == 0);
  CHECK(syscall_dispatch(SYS_ACCESS, (uint32_t)"file", R_OK | W_OK, 0) == 0);
  CHECK(syscall_dispatch(SYS_ACCESS, (uint32_t)"file", X_OK, 0) == -EACCES);
  CHECK(syscall_dispatch(SYS_ACCESS, (uint32_t)"file", 8, 0) == -EINVAL);
  CHECK(syscall_dispatch(SYS_ACCESS, (uint32_t)"missing", F_OK, 0) == -ENOENT);
  CHECK(syscall_dispatch(SYS_RENAME, (uint32_t)"file", (uint32_t)"renamed", 0) == 0);
  CHECK(vfs_lookup(fs_root, "renamed") != NULL);
  CHECK(vfs_lookup(fs_root, "file") == NULL);
  CHECK(syscall_dispatch(SYS_CHMOD, (uint32_t)"renamed", (uint32_t)0644, 0) == 0);
  struct stat chmod_status;
  CHECK(syscall_dispatch(SYS_STAT, (uint32_t)"renamed",
                         (uint32_t)&chmod_status, 0) == 0);
  CHECK((chmod_status.st_mode & 0777) == 0644);
  CHECK(syscall_dispatch(SYS_ACCESS, (uint32_t)"renamed", X_OK, 0) ==
        -EACCES);
  CHECK(syscall_dispatch(SYS_CHMOD, (uint32_t)"renamed", (uint32_t)0755, 0) ==
        0);
  CHECK(syscall_dispatch(SYS_ACCESS, (uint32_t)"renamed", X_OK, 0) == 0);
  CHECK(syscall_dispatch(SYS_FCHMOD, 2, (uint32_t)0600, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_FCHMOD, 99, (uint32_t)0600, 0) == -EBADF);
  int chmod_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"renamed", O_RDONLY, 0);
  CHECK(chmod_fd >= 3);
  CHECK(syscall_dispatch(SYS_FCHMOD, chmod_fd, (uint32_t)0600, 0) == 0);
  CHECK(syscall_dispatch(SYS_FSTAT, chmod_fd, (uint32_t)&chmod_status, 0) ==
        0);
  CHECK((chmod_status.st_mode & 0777) == 0600);
  CHECK(syscall_dispatch(SYS_CLOSE, chmod_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_FCHMOD, chmod_fd, (uint32_t)0644, 0) == -EBADF);
  int directory_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"dir",
                                       O_RDONLY, 0);
  CHECK(directory_fd == 3);
  directory_node.mode = 0600;
  CHECK(syscall_dispatch(SYS_CHDIR, (uint32_t)"dir", 0, 0) == -EACCES);
  CHECK(syscall_dispatch(SYS_FCHDIR, directory_fd, 0, 0) == -EACCES);
  directory_node.mode = 0700;
  CHECK(syscall_dispatch(SYS_CHDIR, (uint32_t)"dir", 0, 0) == 0);
  char cwd[32] = {0};
  CHECK(syscall_dispatch(SYS_GETCWD, (uint32_t)cwd, sizeof(cwd), 0) == 0);
  CHECK(strings_equal(cwd, "/dir"));
  CHECK(syscall_dispatch(SYS_FCHDIR, directory_fd, 0, 0) == 0);
  char fchdir_cwd[32] = {0};
  CHECK(syscall_dispatch(SYS_GETCWD, (uint32_t)fchdir_cwd,
                         sizeof(fchdir_cwd), 0) == 0);
  CHECK(strings_equal(fchdir_cwd, "/dir"));
  CHECK(syscall_dispatch(SYS_FCHDIR, 0, 0, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_FCHDIR, 7, 0, 0) == -EBADF);
  char short_cwd[2] = {0};
  CHECK(syscall_dispatch(SYS_GETCWD, (uint32_t)short_cwd,
                         sizeof(short_cwd), 0) == -ERANGE);
  CHECK(syscall_dispatch(SYS_CHDIR, (uint32_t)"/", 0, 0) == 0);
  int regular_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"renamed",
                                    O_RDONLY, 0);
  CHECK(regular_fd >= 3);
  CHECK(syscall_dispatch(SYS_FCHDIR, regular_fd, 0, 0) == -ENOTDIR);
  CHECK(syscall_dispatch(SYS_CLOSE, regular_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, directory_fd, 0, 0) == 0);

  int original_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"renamed", O_RDONLY, 0);
  CHECK(original_fd >= 3);
  int dup_fd = syscall_dispatch(SYS_DUP, original_fd, 0, 0);
  CHECK(dup_fd >= 3 && dup_fd != original_fd);
  CHECK(syscall_dispatch(SYS_FCNTL, dup_fd, F_GETFD, 0) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, original_fd, F_SETFD, FD_CLOEXEC) == 0);
  CHECK(syscall_dispatch(SYS_DUP2, original_fd, 4, 0) == 4);
  CHECK(syscall_dispatch(SYS_FCNTL, 4, F_GETFD, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, original_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_DUP2, dup_fd, 3, 0) == 3);
  CHECK(syscall_dispatch(SYS_CLOSE, dup_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, 3, 0, 0) == 0);
}


static void test_open_flag_validation_and_path_errors(void) {
  char long_path[129];
  for (uint32_t i = 0; i < sizeof(long_path) - 1; i++) {
    long_path[i] = 'x';
  }
  long_path[sizeof(long_path) - 1] = '\0';

  reset_file();
  CHECK(syscall_dispatch(SYS_OPEN, 0, O_RDONLY, 0) == -EFAULT);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"", O_RDONLY, 0) == -ENOENT);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)long_path, O_RDONLY, 0) ==
        -ENAMETOOLONG);

  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_ACCMODE, 0) ==
        -EINVAL);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY | O_TRUNC, 0) ==
        -EINVAL);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY | 0x8000, 0) ==
        -EINVAL);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"missing",
                         O_DIRECTORY | O_CREAT | O_RDONLY, 0600) == -EINVAL);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_DIRECTORY, 0) ==
        -ENOTDIR);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"missing", O_DIRECTORY, 0) ==
        -ENOENT);
  CHECK(file_node.length == 3 && file_data[0] == 'a' &&
        file_data[1] == 'b' && file_data[2] == 'c');
  CHECK(vfs_lookup(fs_root, "missing") == NULL);

  created_exists = 0;
  int fd = syscall_dispatch(SYS_OPEN, (uint32_t)"created",
                            O_CREAT | O_EXCL | O_RDWR, 0640);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_WRITE, fd, (uint32_t)"xyz", 3) == 3);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  struct stat status;
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"created",
                         O_CREAT | O_EXCL | O_RDWR, 0600) == -EEXIST);
  CHECK(syscall_dispatch(SYS_STAT, (uint32_t)"created",
                         (uint32_t)&status, 0) == 0);
  CHECK((status.st_mode & 0777) == 0640 && status.st_size == 3);
  CHECK(created_node.length == 3 && created_data[0] == 'x' &&
        created_data[1] == 'y' && created_data[2] == 'z');

  directory_node.flags = FS_DIRECTORY;
  directory_node.mode = 0700;
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"dir",
                        O_RDONLY | O_DIRECTORY, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"dir",
                         O_WRONLY | O_DIRECTORY, 0) == -EISDIR);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"dir",
                         O_WRONLY | O_TRUNC | O_DIRECTORY, 0) == -EISDIR);
  CHECK(syscall_dispatch(SYS_FSTAT, fd, (uint32_t)&status, 0) == 0);
  CHECK(S_ISDIR(status.st_mode) && status.st_size == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
}

static void test_open_cloexec(void) {
  reset_file();

  int fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file",
                            O_RDONLY | O_CLOEXEC, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFD, 0) == FD_CLOEXEC);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFL, 0) == O_RDONLY);

  int duplicate = syscall_dispatch(SYS_DUP, fd, 0, 0);
  CHECK(duplicate == 4);
  CHECK(syscall_dispatch(SYS_FCNTL, duplicate, F_GETFD, 0) == 0);

  CHECK(syscall_dispatch(SYS_CLOSE, duplicate, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFD, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  struct openat_request { uint32_t flags; uint32_t mode; } request;
  int directory_fd = syscall_dispatch(
      SYS_OPEN, (uint32_t)"dir", O_RDONLY | O_DIRECTORY, 0);
  CHECK(directory_fd == 3);
  request.flags = O_RDONLY | O_CLOEXEC;
  request.mode = 0;
  fd = syscall_dispatch(SYS_OPENAT, directory_fd, (uint32_t)"file",
                        (uint32_t)&request);
  CHECK(fd == 4);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFD, 0) == FD_CLOEXEC);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFL, 0) == O_RDONLY);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, directory_fd, 0, 0) == 0);
}

static void test_dup2_replacement_and_shared_state(void) {
  uint8_t byte = 0;

  reset_file();
  int source_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0);
  int target_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0);
  int target_alias = syscall_dispatch(SYS_DUP, target_fd, 0, 0);
  CHECK(source_fd == 3);
  CHECK(target_fd == 4);
  CHECK(target_alias == 5);

  CHECK(syscall_dispatch(SYS_LSEEK, source_fd, 1, SEEK_SET) == 1);
  CHECK(syscall_dispatch(SYS_LSEEK, target_fd, 2, SEEK_SET) == 2);
  CHECK(syscall_dispatch(SYS_FCNTL, target_fd, F_SETFD, FD_CLOEXEC) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, target_fd, F_GETFD, 0) == FD_CLOEXEC);

  CHECK(syscall_dispatch(SYS_DUP2, source_fd, target_fd, 0) == target_fd);
  CHECK(syscall_dispatch(SYS_FCNTL, target_fd, F_GETFD, 0) == 0);
  CHECK(syscall_dispatch(SYS_LSEEK, target_fd, 0, SEEK_CUR) == 1);

  /* Replacing one alias must leave the old open file alive through the other. */
  CHECK(syscall_dispatch(SYS_LSEEK, target_alias, 0, SEEK_CUR) == 2);
  CHECK(syscall_dispatch(SYS_READ, target_alias, (uint32_t)&byte, 1) == 1);
  CHECK(byte == 'c');
  CHECK(syscall_dispatch(SYS_LSEEK, target_alias, 0, SEEK_CUR) == 3);

  CHECK(syscall_dispatch(SYS_READ, target_fd, (uint32_t)&byte, 1) == 1);
  CHECK(byte == 'b');
  CHECK(syscall_dispatch(SYS_READ, source_fd, (uint32_t)&byte, 1) == 1);
  CHECK(byte == 'c');
  CHECK(syscall_dispatch(SYS_LSEEK, target_fd, 0, SEEK_CUR) == 3);

  CHECK(syscall_dispatch(SYS_FCNTL, target_fd, F_SETFD, FD_CLOEXEC) == 0);
  CHECK(syscall_dispatch(SYS_DUP2, target_fd, target_fd, 0) == target_fd);
  CHECK(syscall_dispatch(SYS_FCNTL, target_fd, F_GETFD, 0) == FD_CLOEXEC);
  CHECK(syscall_dispatch(SYS_LSEEK, target_fd, 0, SEEK_CUR) == 3);
  CHECK(syscall_dispatch(SYS_FCNTL, source_fd, F_SETFL, O_RDWR | O_APPEND) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, target_fd, F_GETFL, 0) ==
        (O_RDWR | O_APPEND));

  CHECK(syscall_dispatch(SYS_CLOSE, source_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_LSEEK, target_fd, 0, SEEK_SET) == 0);
  CHECK(syscall_dispatch(SYS_READ, target_fd, (uint32_t)&byte, 1) == 1);
  CHECK(byte == 'a');

  CHECK(syscall_dispatch(SYS_DUP2, 99, target_fd, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_DUP2, target_fd, 2, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_DUP2, target_fd, 8, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_CLOSE, target_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, target_alias, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_DUP2, target_fd, 3, 0) == -EBADF);
}

static void test_dup2_when_descriptor_table_is_full(void) {
  int descriptors[5];
  uint8_t byte = 0;

  reset_file();
  for (int i = 0; i < 5; i++) {
    descriptors[i] =
        syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0);
    CHECK(descriptors[i] == i + 3);
  }

  CHECK(syscall_dispatch(SYS_LSEEK, descriptors[0], 2, SEEK_SET) == 2);
  CHECK(syscall_dispatch(SYS_DUP2, descriptors[0], descriptors[4], 0) ==
        descriptors[4]);
  CHECK(syscall_dispatch(SYS_FCNTL, descriptors[4], F_GETFD, 0) == 0);
  CHECK(syscall_dispatch(SYS_LSEEK, descriptors[4], 0, SEEK_CUR) == 2);
  CHECK(syscall_dispatch(SYS_READ, descriptors[4], (uint32_t)&byte, 1) == 1);
  CHECK(byte == 'c');
  CHECK(syscall_dispatch(SYS_LSEEK, descriptors[0], 0, SEEK_CUR) == 3);

  for (int i = 0; i < 5; i++) {
    CHECK(syscall_dispatch(SYS_CLOSE, descriptors[i], 0, 0) == 0);
  }
}

static void test_directory_relative_syscalls(void) {
  struct openat_request { uint32_t flags; uint32_t mode; } open_request;
  struct fstatat_request { struct stat *status; uint32_t flags; } stat_request;
  struct stat status;

  open_request.flags = O_RDONLY;
  open_request.mode = 0;
  stat_request.status = &status;
  stat_request.flags = 0;

  int directory_fd = syscall_dispatch(
      SYS_OPEN, (uint32_t)"dir", O_RDONLY | O_DIRECTORY, 0);
  CHECK(directory_fd >= 3);

  int fd = syscall_dispatch(SYS_OPENAT, directory_fd,
                            (uint32_t)"file", (uint32_t)&open_request);
  CHECK(fd >= 3 && fd != directory_fd);
  CHECK(syscall_dispatch(SYS_FSTATAT, directory_fd, (uint32_t)"file",
                         (uint32_t)&stat_request) == 0);
  CHECK(S_ISREG(status.st_mode) && status.st_ino == 42);

  CHECK(syscall_dispatch(SYS_OPENAT, 7, (uint32_t)"file",
                         (uint32_t)&open_request) == -EBADF);
  CHECK(syscall_dispatch(SYS_FSTATAT, 7, (uint32_t)"file",
                         (uint32_t)&stat_request) == -EBADF);

  int regular_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0);
  CHECK(regular_fd >= 3);
  CHECK(syscall_dispatch(SYS_OPENAT, regular_fd, (uint32_t)"file",
                         (uint32_t)&open_request) == -ENOTDIR);
  CHECK(syscall_dispatch(SYS_FSTATAT, regular_fd, (uint32_t)"file",
                         (uint32_t)&stat_request) == -ENOTDIR);

  int absolute_fd = syscall_dispatch(SYS_OPENAT, 99, (uint32_t)"/file",
                                     (uint32_t)&open_request);
  CHECK(absolute_fd >= 3);
  CHECK(syscall_dispatch(SYS_FSTATAT, 99, (uint32_t)"/file",
                         (uint32_t)&stat_request) == 0);
  CHECK(S_ISREG(status.st_mode));

  int cwd_fd = syscall_dispatch(SYS_OPENAT, (uint32_t)AT_FDCWD,
                                (uint32_t)"file", (uint32_t)&open_request);
  CHECK(cwd_fd >= 3);

  stat_request.flags = 1;
  CHECK(syscall_dispatch(SYS_FSTATAT, directory_fd, (uint32_t)"file",
                         (uint32_t)&stat_request) == -EINVAL);
  stat_request.flags = 0;

  CHECK(syscall_dispatch(SYS_CLOSE, cwd_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, absolute_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, regular_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, directory_fd, 0, 0) == 0);
}



static void test_directory_relative_access_mkdir_chmod(void) {
  struct at_mode_flags_request { uint32_t mode; uint32_t flags; } request;
  struct stat status;
  struct fstatat_request { struct stat *status; uint32_t flags; } stat_request;
  int directory_fd = syscall_dispatch(
      SYS_OPEN, (uint32_t)"dir", O_RDONLY | O_DIRECTORY, 0);
  CHECK(directory_fd >= 3);
  int regular_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0);
  CHECK(regular_fd >= 3);

  request.mode = R_OK;
  request.flags = 0;
  CHECK(syscall_dispatch(SYS_FACCESSAT, directory_fd, (uint32_t)"file",
                         (uint32_t)&request) == 0);
  request.mode = X_OK;
  CHECK(syscall_dispatch(SYS_FACCESSAT, directory_fd, (uint32_t)"file",
                         (uint32_t)&request) == -EACCES);
  CHECK(syscall_dispatch(SYS_FACCESSAT, 99, (uint32_t)"file",
                         (uint32_t)&request) == -EBADF);
  CHECK(syscall_dispatch(SYS_FACCESSAT, regular_fd, (uint32_t)"file",
                         (uint32_t)&request) == -ENOTDIR);
  request.flags = 1;
  CHECK(syscall_dispatch(SYS_FACCESSAT, directory_fd, (uint32_t)"file",
                         (uint32_t)&request) == -EINVAL);

  request.mode = 0700;
  request.flags = 0;
  CHECK(syscall_dispatch(SYS_FCHMODAT, directory_fd, (uint32_t)"file",
                         (uint32_t)&request) == 0);
  request.mode = X_OK;
  CHECK(syscall_dispatch(SYS_FACCESSAT, directory_fd, (uint32_t)"file",
                         (uint32_t)&request) == 0);
  request.mode = 0600;
  request.flags = 1;
  CHECK(syscall_dispatch(SYS_FCHMODAT, directory_fd, (uint32_t)"file",
                         (uint32_t)&request) == -EINVAL);
  request.flags = 0;
  CHECK(syscall_dispatch(SYS_FCHMODAT, 99, (uint32_t)"file",
                         (uint32_t)&request) == -EBADF);
  CHECK(syscall_dispatch(SYS_FCHMODAT, regular_fd, (uint32_t)"file",
                         (uint32_t)&request) == -ENOTDIR);
  request.mode = 0600;
  CHECK(syscall_dispatch(SYS_FCHMODAT, directory_fd, (uint32_t)"file",
                         (uint32_t)&request) == 0);

  CHECK(syscall_dispatch(SYS_MKDIRAT, directory_fd, (uint32_t)"newdir",
                         0750) == 0);
  CHECK(vfs_lookup(fs_root, "dir/newdir") != NULL);
  CHECK(syscall_dispatch(SYS_MKDIRAT, directory_fd, (uint32_t)"newdir",
                         0750) == -EEXIST);
  CHECK(syscall_dispatch(SYS_MKDIRAT, 99, (uint32_t)"bad-dir", 0700) ==
        -EBADF);
  CHECK(syscall_dispatch(SYS_MKDIRAT, regular_fd, (uint32_t)"bad-dir", 0700) ==
        -ENOTDIR);
  stat_request.status = &status;
  stat_request.flags = 0;
  CHECK(syscall_dispatch(SYS_FSTATAT, directory_fd, (uint32_t)"newdir",
                         (uint32_t)&stat_request) == 0);
  CHECK(S_ISDIR(status.st_mode) && (status.st_mode & 0777) == 0750);
  CHECK(syscall_dispatch(SYS_RMDIR, (uint32_t)"dir/newdir", 0, 0) == 0);
  CHECK(vfs_lookup(fs_root, "dir/newdir") == NULL);

  CHECK(syscall_dispatch(SYS_CLOSE, regular_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, directory_fd, 0, 0) == 0);
}

static void test_directory_relative_unlink_rename(void) {
  struct renameat_request { int32_t newdirfd; const char *newpath; } request;
  int directory_fd;
  int regular_fd;

  reset_file();
  directory_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"dir",
                                  O_RDONLY | O_DIRECTORY, 0);
  CHECK(directory_fd >= 3);
  regular_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0);
  CHECK(regular_fd >= 3);

  CHECK(syscall_dispatch(SYS_UNLINKAT, 99, (uint32_t)"file", 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_UNLINKAT, regular_fd, (uint32_t)"file", 0) ==
        -ENOTDIR);
  CHECK(syscall_dispatch(SYS_UNLINKAT, directory_fd, (uint32_t)"file", 1) ==
        -EINVAL);

  request.newdirfd = directory_fd;
  request.newpath = "renamed";
  CHECK(syscall_dispatch(SYS_RENAMEAT, directory_fd, (uint32_t)"file",
                         (uint32_t)&request) == 0);
  CHECK(syscall_dispatch(SYS_UNLINKAT, directory_fd, (uint32_t)"renamed", 0) ==
        0);
  CHECK(syscall_dispatch(SYS_UNLINKAT, directory_fd, (uint32_t)"renamed", 0) ==
        -ENOENT);

  CHECK(syscall_dispatch(SYS_CLOSE, regular_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, directory_fd, 0, 0) == 0);
  file_node.name[0] = '\0';
  reset_file();
}

static void test_descriptor_table_exhaustion(void) {
  int descriptors[5];

  reset_file();
  for (int i = 0; i < 5; i++) {
    descriptors[i] =
        syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0);
    CHECK(descriptors[i] == i + 3);
  }

  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0) ==
        -EMFILE);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_WRONLY | O_TRUNC, 0) ==
        -EMFILE);
  CHECK(file_node.length == 3 && file_data[0] == 'a' &&
        file_data[1] == 'b' && file_data[2] == 'c');
  CHECK(syscall_dispatch(SYS_DUP, descriptors[0], 0, 0) == -EMFILE);
  CHECK(syscall_dispatch(SYS_FCNTL, descriptors[0], F_DUPFD, 3) == -EMFILE);
  CHECK(syscall_dispatch(SYS_FCNTL, descriptors[0], F_DUPFD_CLOEXEC, 3) ==
        -EMFILE);
  CHECK(syscall_dispatch(SYS_FCNTL, descriptors[0], F_GETFL, 0) == O_RDWR);

  CHECK(syscall_dispatch(SYS_CLOSE, descriptors[2], 0, 0) == 0);
  descriptors[2] =
      syscall_dispatch(SYS_OPEN, (uint32_t)"file",
                       O_WRONLY | O_TRUNC | O_APPEND, 0);
  CHECK(descriptors[2] == 5);
  CHECK(file_node.length == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, descriptors[2], 0, 0) == 0);
  descriptors[2] =
      syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0);
  CHECK(descriptors[2] == 5);
  CHECK(syscall_dispatch(SYS_FCNTL, descriptors[2], F_GETFL, 0) == O_RDONLY);

  for (int i = 0; i < 5; i++) {
    CHECK(syscall_dispatch(SYS_CLOSE, descriptors[i], 0, 0) == 0);
  }
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0) == 3);
  CHECK(syscall_dispatch(SYS_CLOSE, 3, 0, 0) == 0);
}

static void test_open_create_when_descriptor_table_is_full(void) {
  int descriptors[5];
  struct openat_request { uint32_t flags; uint32_t mode; } request;

  reset_file();
  created_exists = 0;
  for (int i = 0; i < 5; i++) {
    descriptors[i] =
        syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0);
    CHECK(descriptors[i] == i + 3);
  }

  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"created",
                         O_CREAT | O_WRONLY, 0600) == -EMFILE);
  CHECK(!created_exists);
  CHECK(vfs_lookup(fs_root, "created") == NULL);

  request.flags = O_CREAT | O_WRONLY;
  request.mode = 0600;
  CHECK(syscall_dispatch(SYS_OPENAT, AT_FDCWD, (uint32_t)"created",
                         (uint32_t)&request) == -EMFILE);
  CHECK(!created_exists);
  CHECK(vfs_lookup(fs_root, "created") == NULL);

  for (int i = 0; i < 5; i++) {
    CHECK(syscall_dispatch(SYS_CLOSE, descriptors[i], 0, 0) == 0);
  }

  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"created",
                         O_CREAT | O_WRONLY, 0600) == 3);
  CHECK(created_exists);
  CHECK(syscall_dispatch(SYS_CLOSE, 3, 0, 0) == 0);
}

static void test_sync_calls(void) {
  int fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_FSYNC, fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_FSYNC, fd, 1, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_FSYNC, fd, 0, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_FSYNC, 3, 0, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_FSYNC, 0, 0, 0) == -EBADF);
}

static void test_positional_io(void) {
  struct test_positional_io_request {
    int32_t offset;
    uint32_t count;
  } request;
  uint8_t buffer[4] = {0};
  int fd;

  reset_file();
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 2, SEEK_SET) == 2);
  request.offset = 0;
  request.count = 2;
  CHECK(syscall_dispatch(SYS_PREAD, fd, (uint32_t)buffer,
                         (uint32_t)&request) == 2);
  CHECK(buffer[0] == 'a' && buffer[1] == 'b');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);

  request.offset = 1;
  request.count = 2;
  CHECK(syscall_dispatch(SYS_PWRITE, fd, (uint32_t)"XY",
                         (uint32_t)&request) == 2);
  CHECK(file_data[0] == 'a' && file_data[1] == 'X' &&
        file_data[2] == 'Y');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);
  CHECK(syscall_dispatch(SYS_PREAD, fd, (uint32_t)buffer,
                         (uint32_t)&request) == 2);
  CHECK(buffer[0] == 'X' && buffer[1] == 'Y');

  request.offset = -1;
  CHECK(syscall_dispatch(SYS_PREAD, fd, (uint32_t)buffer,
                         (uint32_t)&request) == -EINVAL);
  request.offset = 0;
  request.count = 1;
  CHECK(syscall_dispatch(SYS_PREAD, 7, (uint32_t)buffer,
                         (uint32_t)&request) == -EBADF);
  CHECK(syscall_dispatch(SYS_PREAD, fd, (uint32_t)buffer, 0) == -EFAULT);
  CHECK(syscall_dispatch(SYS_PREAD, fd, 0,
                         (uint32_t)&request) == -EFAULT);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_PWRITE, fd, (uint32_t)"Z",
                         (uint32_t)&request) == -EBADF);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file",
                        O_RDWR | O_APPEND, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 2, SEEK_SET) == 2);
  request.offset = 0;
  request.count = 1;
  CHECK(syscall_dispatch(SYS_PWRITE, fd, (uint32_t)"Z",
                         (uint32_t)&request) == 1);
  CHECK(file_data[0] == 'Z');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);
  request.offset = 5;
  request.count = 1;
  CHECK(syscall_dispatch(SYS_PWRITE, fd, (uint32_t)"Q",
                         (uint32_t)&request) == 1);
  CHECK(file_node.length == 6 && file_data[3] == 0 &&
        file_data[4] == 0 && file_data[5] == 'Q');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
}

static void test_vector_io(void) {
  struct test_iovec { void *base; uint32_t length; } vectors[3];
  char first[4] = {0};
  char second[4] = {0};
  int fd;

  reset_file();
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0);
  CHECK(fd == 3);

  vectors[0].base = (void *)"DE";
  vectors[0].length = 2;
  vectors[1].base = (void *)"FG";
  vectors[1].length = 2;
  CHECK(syscall_dispatch(SYS_WRITEV, fd, (uint32_t)vectors, 2) == 4);
  CHECK(file_node.length == 4 && file_data[0] == 'D' &&
        file_data[1] == 'E' && file_data[2] == 'F' &&
        file_data[3] == 'G');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_SET) == 0);

  vectors[0].base = first;
  vectors[0].length = 2;
  vectors[1].base = second;
  vectors[1].length = 2;
  CHECK(syscall_dispatch(SYS_READV, fd, (uint32_t)vectors, 2) == 4);
  CHECK(first[0] == 'D' && first[1] == 'E' &&
        second[0] == 'F' && second[1] == 'G');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 4);

  /* EOF in a later vector returns the accumulated bytes and stops cleanly. */
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 2, SEEK_SET) == 2);
  vectors[0].base = first;
  vectors[0].length = 1;
  vectors[1].base = second;
  vectors[1].length = sizeof(second);
  second[0] = 'X';
  second[1] = 'Y';
  CHECK(syscall_dispatch(SYS_READV, fd, (uint32_t)vectors, 2) == 2);
  CHECK(first[0] == 'F' && second[0] == 'G' &&
        second[1] == 'Y');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 4);

  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_SET) == 0);
  vectors[0].base = first;
  vectors[0].length = 2;
  vectors[1].base = second;
  vectors[1].length = 4;
  second[2] = 'X';
  second[3] = 'Y';
  CHECK(syscall_dispatch(SYS_READV, fd, (uint32_t)vectors, 2) == 4);
  CHECK(second[0] == 'F' && second[1] == 'G' &&
        second[2] == 'X' && second[3] == 'Y');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 4);

  vectors[0].base = NULL;
  vectors[0].length = 0;
  CHECK(syscall_dispatch(SYS_READV, fd, (uint32_t)vectors, 1) == 0);
  CHECK(syscall_dispatch(SYS_WRITEV, fd, (uint32_t)vectors, 1) == 0);
  CHECK(file_node.length == 4);

  /* Zero-length entries between active vectors must be ignored. */
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_SET) == 0);
  vectors[0].base = first;
  vectors[0].length = 1;
  vectors[1].base = NULL;
  vectors[1].length = 0;
  vectors[2].base = second;
  vectors[2].length = 1;
  CHECK(syscall_dispatch(SYS_READV, fd, (uint32_t)vectors, 3) == 2);
  CHECK(first[0] == 'D' && second[0] == 'E');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);

  /* Validate every vector before transferring any data. */
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_SET) == 0);
  first[0] = 'X';
  vectors[0].base = first;
  vectors[0].length = 1;
  vectors[1].base = NULL;
  vectors[1].length = 1;
  vectors[2].base = second;
  vectors[2].length = 1;
  CHECK(syscall_dispatch(SYS_READV, fd, (uint32_t)vectors, 3) == -EFAULT);
  CHECK(first[0] == 'X');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 0);

  vectors[0].base = (void *)"Z";
  CHECK(syscall_dispatch(SYS_WRITEV, fd, (uint32_t)vectors, 3) == -EFAULT);
  CHECK(file_node.length == 4 && file_data[0] == 'D');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 0);

  vectors[0].base = NULL;
  vectors[0].length = 0;
  CHECK(syscall_dispatch(SYS_READV, 7, (uint32_t)vectors, 1) == -EBADF);
  CHECK(syscall_dispatch(SYS_WRITEV, 7, (uint32_t)vectors, 1) == -EBADF);
  CHECK(syscall_dispatch(SYS_READV, fd, 0, 1) == -EFAULT);
  CHECK(syscall_dispatch(SYS_WRITEV, fd, 0, 1) == -EFAULT);
  vectors[0].base = NULL;
  vectors[0].length = 1;
  CHECK(syscall_dispatch(SYS_READV, fd, (uint32_t)vectors, 1) == -EFAULT);
  vectors[0].length = 0;
  CHECK(syscall_dispatch(SYS_READV, fd, (uint32_t)vectors, 1) == 0);
  CHECK(syscall_dispatch(SYS_READV, 7, (uint32_t)vectors, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_WRITEV, 7, (uint32_t)vectors, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_READV, fd, (uint32_t)vectors, 17) == -EINVAL);
  CHECK(syscall_dispatch(SYS_WRITEV, fd, (uint32_t)vectors,
                         (uint32_t)-1) == -EINVAL);
  vectors[0].base = first;
  vectors[0].length = 0x7fffffff;
  vectors[1].base = second;
  vectors[1].length = 1;
  CHECK(syscall_dispatch(SYS_READV, fd, (uint32_t)vectors, 2) == -EINVAL);

  CHECK(syscall_dispatch(SYS_LSEEK, fd, 254, SEEK_SET) == 254);
  vectors[0].base = (void *)"X";
  vectors[0].length = 1;
  vectors[1].base = (void *)"YZ";
  vectors[1].length = 2;
  CHECK(syscall_dispatch(SYS_WRITEV, fd, (uint32_t)vectors, 2) == 2);
  CHECK(file_node.length == sizeof(file_data));
  CHECK(file_data[254] == 'X' && file_data[255] == 'Y');
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0);
  CHECK(fd == 3);
  vectors[0].base = first;
  vectors[0].length = 1;
  CHECK(syscall_dispatch(SYS_WRITEV, fd, (uint32_t)vectors, 1) == -EBADF);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_WRONLY, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_READV, fd, (uint32_t)vectors, 1) == -EBADF);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"dir", O_RDONLY, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_READV, fd, (uint32_t)vectors, 1) == -EISDIR);
  CHECK(syscall_dispatch(SYS_WRITEV, fd, (uint32_t)vectors, 1) == -EBADF);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
}

static void test_append_flag_shared_by_duplicates(void) {
  struct test_iovec { void *base; uint32_t length; } vectors[2];
  int fd;
  int duplicate;

  reset_file();
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_WRONLY, 0);
  CHECK(fd == 3);
  duplicate = syscall_dispatch(SYS_DUP, fd, 0, 0);
  CHECK(duplicate == 4);

  CHECK(syscall_dispatch(SYS_FCNTL, duplicate, F_SETFL,
                         O_WRONLY | O_APPEND) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_GETFL, 0) ==
        (O_WRONLY | O_APPEND));
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_SET) == 0);
  CHECK(syscall_dispatch(SYS_WRITE, fd, (uint32_t)"X", 1) == 1);
  CHECK(file_node.length == 4 && file_data[3] == 'X');
  CHECK(syscall_dispatch(SYS_LSEEK, duplicate, 0, SEEK_CUR) == 4);

  vectors[0].base = (void *)"Y";
  vectors[0].length = 1;
  vectors[1].base = (void *)"Z";
  vectors[1].length = 1;
  CHECK(syscall_dispatch(SYS_WRITEV, duplicate, (uint32_t)vectors, 2) == 2);
  CHECK(file_node.length == 6 && file_data[4] == 'Y' &&
        file_data[5] == 'Z');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 6);

  CHECK(syscall_dispatch(SYS_FCNTL, fd, F_SETFL, O_WRONLY) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, duplicate, F_GETFL, 0) == O_WRONLY);
  CHECK(syscall_dispatch(SYS_LSEEK, duplicate, 1, SEEK_SET) == 1);
  CHECK(syscall_dispatch(SYS_WRITE, duplicate, (uint32_t)"q", 1) == 1);
  CHECK(file_data[1] == 'q' && file_node.length == 6);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);

  CHECK(syscall_dispatch(SYS_FCNTL, duplicate, F_SETFL,
                         O_WRONLY | O_APPEND) == 0);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_SET) == 0);
  CHECK(syscall_dispatch(SYS_WRITE, fd, (uint32_t)"!", 1) == 1);
  CHECK(file_node.length == 7 && file_data[6] == '!');
  CHECK(syscall_dispatch(SYS_LSEEK, duplicate, 0, SEEK_CUR) == 7);

  CHECK(syscall_dispatch(SYS_CLOSE, duplicate, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
}

static void test_append_independent_open_files(void) {
  int append_fd;
  int ordinary_fd;

  reset_file();
  append_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file",
                               O_WRONLY | O_APPEND, 0);
  ordinary_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_WRONLY, 0);
  CHECK(append_fd == 3 && ordinary_fd == 4);
  CHECK(syscall_dispatch(SYS_FCNTL, append_fd, F_GETFL, 0) ==
        (O_WRONLY | O_APPEND));
  CHECK(syscall_dispatch(SYS_FCNTL, ordinary_fd, F_GETFL, 0) == O_WRONLY);

  CHECK(syscall_dispatch(SYS_LSEEK, append_fd, 0, SEEK_SET) == 0);
  CHECK(syscall_dispatch(SYS_LSEEK, ordinary_fd, 1, SEEK_SET) == 1);
  CHECK(syscall_dispatch(SYS_WRITE, append_fd, (uint32_t)"A", 1) == 1);
  CHECK(file_node.length == 4 && file_data[3] == 'A');
  CHECK(syscall_dispatch(SYS_LSEEK, append_fd, 0, SEEK_CUR) == 4);
  CHECK(syscall_dispatch(SYS_LSEEK, ordinary_fd, 0, SEEK_CUR) == 1);

  CHECK(syscall_dispatch(SYS_WRITE, ordinary_fd, (uint32_t)"B", 1) == 1);
  CHECK(file_data[1] == 'B' && file_node.length == 4);
  CHECK(syscall_dispatch(SYS_LSEEK, ordinary_fd, 0, SEEK_CUR) == 2);
  CHECK(syscall_dispatch(SYS_LSEEK, append_fd, 0, SEEK_CUR) == 4);
  CHECK(syscall_dispatch(SYS_FCNTL, ordinary_fd, F_SETFL,
                         O_WRONLY | O_APPEND) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, append_fd, F_GETFL, 0) ==
        (O_WRONLY | O_APPEND));

  CHECK(syscall_dispatch(SYS_CLOSE, ordinary_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, append_fd, 0, 0) == 0);
}

static void test_append_writev_at_capacity(void) {
  struct test_iovec { void *base; uint32_t length; } vectors[2];
  int fd;

  reset_file();
  file_node.length = sizeof(file_data) - 2;
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file",
                        O_WRONLY | O_APPEND, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_SET) == 0);

  vectors[0].base = (void *)"XY";
  vectors[0].length = 2;
  vectors[1].base = (void *)"Z12";
  vectors[1].length = 3;
  CHECK(syscall_dispatch(SYS_WRITEV, fd, (uint32_t)vectors, 2) == 2);
  CHECK(file_node.length == sizeof(file_data));
  CHECK(file_data[sizeof(file_data) - 2] == 'X' &&
        file_data[sizeof(file_data) - 1] == 'Y');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) ==
        (int32_t)sizeof(file_data));

  CHECK(syscall_dispatch(SYS_WRITE, fd, (uint32_t)"!", 1) == 0);
  CHECK(file_node.length == sizeof(file_data));
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) ==
        (int32_t)sizeof(file_data));
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
}

static void test_positional_vector_io(void) {
  struct test_iovec { void *base; uint32_t length; } vectors[3];
  struct test_positional_iovec_request {
    int32_t offset;
    uint32_t vector_count;
  } request;
  char first[4] = {0};
  char second[4] = {0};
  int fd;

  reset_file();
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0);
  CHECK(fd == 3);
  vectors[0].base = (void *)"AB";
  vectors[0].length = 2;
  vectors[1].base = (void *)"CD";
  vectors[1].length = 2;
  CHECK(syscall_dispatch(SYS_WRITEV, fd, (uint32_t)vectors, 2) == 4);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 2, SEEK_SET) == 2);

  vectors[0].base = first;
  vectors[0].length = 2;
  vectors[1].base = second;
  vectors[1].length = 2;
  request.offset = 0;
  request.vector_count = 2;
  CHECK(syscall_dispatch(SYS_PREADV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == 4);
  CHECK(first[0] == 'A' && first[1] == 'B' &&
        second[0] == 'C' && second[1] == 'D');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);

  vectors[0].base = (void *)"xy";
  vectors[0].length = 2;
  vectors[1].base = (void *)"z";
  vectors[1].length = 1;
  request.offset = 1;
  CHECK(syscall_dispatch(SYS_PWRITEV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == 3);
  CHECK(file_data[0] == 'A' && file_data[1] == 'x' &&
        file_data[2] == 'y' && file_data[3] == 'z');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);

  vectors[0].base = first;
  vectors[0].length = 4;
  vectors[1].base = second;
  vectors[1].length = 2;
  file_node.length = sizeof(file_data);
  request.offset = 254;
  first[0] = 'X';
  first[1] = 'Y';
  CHECK(syscall_dispatch(SYS_PREADV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == 2);
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);
  CHECK(first[2] == 0 && first[3] == 0 &&
        second[0] == 'C' && second[1] == 'D');

  /* EOF in a later positional vector returns the accumulated bytes. */
  vectors[0].base = first;
  vectors[0].length = 1;
  vectors[1].base = second;
  vectors[1].length = 4;
  first[0] = 'X';
  second[0] = 'Y';
  second[1] = 'Z';
  request.offset = 254;
  CHECK(syscall_dispatch(SYS_PREADV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == 2);
  CHECK(first[0] == 0 && second[0] == 0 && second[1] == 'Z');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);

  /* A boundary write may stop partway through the second vector. */
  vectors[0].base = (void *)"P";
  vectors[0].length = 1;
  vectors[1].base = (void *)"QR";
  vectors[1].length = 2;
  request.offset = 254;
  CHECK(syscall_dispatch(SYS_PWRITEV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == 2);
  CHECK(file_data[254] == 'P' && file_data[255] == 'Q');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);

  vectors[0].base = NULL;
  vectors[0].length = 0;
  request.vector_count = 1;
  CHECK(syscall_dispatch(SYS_PWRITEV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == 0);

  /* Positional vector operations also skip zero-length middle entries. */
  vectors[0].base = first;
  vectors[0].length = 1;
  vectors[1].base = NULL;
  vectors[1].length = 0;
  vectors[2].base = second;
  vectors[2].length = 1;
  request.offset = 0;
  request.vector_count = 3;
  CHECK(syscall_dispatch(SYS_PREADV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == 2);
  CHECK(first[0] == 'A' && second[0] == 'x');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);

  vectors[0].base = (void *)"M";
  vectors[2].base = (void *)"N";
  CHECK(syscall_dispatch(SYS_PWRITEV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == 2);
  CHECK(file_data[0] == 'M' && file_data[1] == 'N');
  CHECK(syscall_dispatch(SYS_LSEEK, fd, 0, SEEK_CUR) == 2);

  /* A bad later vector must prevent earlier vectors from being transferred. */
  first[0] = 'Q';
  vectors[0].base = first;
  vectors[1].length = 1;
  vectors[2].base = second;
  request.offset = 0;
  CHECK(syscall_dispatch(SYS_PREADV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == -EFAULT);
  CHECK(first[0] == 'Q');

  vectors[0].base = (void *)"R";
  CHECK(syscall_dispatch(SYS_PWRITEV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == -EFAULT);
  CHECK(file_data[0] == 'M');

  vectors[0].base = NULL;
  vectors[0].length = 0;
  request.vector_count = 1;
  request.offset = -1;
  CHECK(syscall_dispatch(SYS_PREADV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == -EINVAL);
  request.offset = 0;
  request.vector_count = 1;
  CHECK(syscall_dispatch(SYS_PREADV, 7, (uint32_t)vectors,
                         (uint32_t)&request) == -EBADF);
  CHECK(syscall_dispatch(SYS_PREADV, fd, 0,
                         (uint32_t)&request) == -EFAULT);
  CHECK(syscall_dispatch(SYS_PREADV, fd, (uint32_t)vectors, 0) == -EFAULT);
  vectors[0].base = NULL;
  vectors[0].length = 1;
  CHECK(syscall_dispatch(SYS_PREADV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == -EFAULT);
  vectors[0].length = 0;
  request.vector_count = 17;
  CHECK(syscall_dispatch(SYS_PREADV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == -EINVAL);
  request.vector_count = 1;
  vectors[0].base = first;
  vectors[0].length = 2;
  request.offset = INT32_MAX;
  CHECK(syscall_dispatch(SYS_PWRITEV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == -EINVAL);
  request.offset = 0;
  request.vector_count = 0;
  CHECK(syscall_dispatch(SYS_PREADV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == 0);
  CHECK(syscall_dispatch(SYS_PREADV, 7, (uint32_t)vectors,
                         (uint32_t)&request) == -EBADF);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0);
  CHECK(fd == 3);
  request.offset = 0;
  request.vector_count = 1;
  CHECK(syscall_dispatch(SYS_PWRITEV, fd, (uint32_t)vectors,
                         (uint32_t)&request) == -EBADF);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
}

static void test_standard_input_and_sbrk(void) {
  uint8_t buffer[8] = {0};
  uint8_t first[4] = {0};
  uint8_t second[4] = {0};
  struct test_iovec { void *base; uint32_t length; } vectors[2];

  keyboard_keys[0] = 'h';
  keyboard_keys[1] = 'i';
  keyboard_keys[2] = '\b';
  keyboard_keys[3] = 'e';
  keyboard_keys[4] = '\n';
  keyboard_key_count = 5;
  keyboard_key_index = 0;

  /* A malformed later vector must not consume any standard input. */
  vectors[0].base = first;
  vectors[0].length = 1;
  vectors[1].base = NULL;
  vectors[1].length = 1;
  CHECK(syscall_dispatch(SYS_READV, 0, (uint32_t)vectors, 2) == -EFAULT);
  CHECK(first[0] == 0 && keyboard_key_index == 0);

  /* Standard input is split across vectors, preserving line editing. */
  vectors[1].base = second;
  vectors[1].length = sizeof(second);
  CHECK(syscall_dispatch(SYS_READV, 0, (uint32_t)vectors, 2) == 3);
  CHECK(first[0] == 'h' && second[0] == 'e' && second[1] == '\n');

  vectors[0].base = NULL;
  vectors[0].length = 0;
  vectors[1].base = NULL;
  vectors[1].length = 0;
  CHECK(syscall_dispatch(SYS_READV, 0, (uint32_t)vectors, 2) == 0);
  CHECK(syscall_dispatch(SYS_WRITEV, 1, (uint32_t)vectors, 2) == 0);
  CHECK(syscall_dispatch(SYS_WRITEV, 2, (uint32_t)vectors, 2) == 0);
  CHECK(syscall_dispatch(SYS_READV, 1, (uint32_t)vectors, 0) == -EBADF);
  CHECK(syscall_dispatch(SYS_WRITEV, 0, (uint32_t)vectors, 0) == -EBADF);

  CHECK(syscall_dispatch(SYS_READ, 0, (uint32_t)buffer, 0) == 0);
  CHECK(syscall_dispatch(SYS_READ, 0, 0, 1) == -EFAULT);
  CHECK(syscall_dispatch(SYS_READ, 7, (uint32_t)buffer, 1) == -EBADF);
  CHECK(syscall_dispatch(SYS_WRITE, 7, (uint32_t)buffer, 1) == -EBADF);

  CHECK(syscall_dispatch(SYS_SBRK, 16, 0, 0) == 0x1000);
  CHECK(syscall_dispatch(SYS_SBRK, 0, 0, 0) == 0x1010);
  CHECK(syscall_dispatch(SYS_SBRK, 1, 0, 0) == -ENOMEM);
  CHECK(heap_break == 0x1010);
  CHECK(syscall_dispatch(0x7fffffff, 0, 0, 0) == -ENOSYS);
}

static void test_app_sbrk(void) {
  const uint32_t base = USER_APP_LOAD_BASE + 0x1000;
  const uint32_t next_base = USER_APP_LOAD_BASE + 0x2000;

  syscall_reset_app_heap();
  CHECK(syscall_dispatch(SYS_APP_SBRK, 0, USER_APP_LOAD_BASE - 1, USER_APP_HEAP_LIMIT) ==
        -EINVAL);
  CHECK(syscall_dispatch(SYS_APP_SBRK, 0, base, USER_APP_HEAP_LIMIT - 1) ==
        -EINVAL);
  CHECK(syscall_dispatch(SYS_APP_SBRK, 0, base, USER_APP_HEAP_LIMIT) ==
        (int32_t)base);
  CHECK(syscall_dispatch(SYS_APP_SBRK, 16, base, USER_APP_HEAP_LIMIT) ==
        (int32_t)base);
  CHECK(syscall_dispatch(SYS_APP_SBRK, 0, base, USER_APP_HEAP_LIMIT) ==
        (int32_t)(base + 16));
  CHECK(syscall_dispatch(SYS_APP_SBRK, -8, base, USER_APP_HEAP_LIMIT) ==
        (int32_t)(base + 16));
  CHECK(syscall_dispatch(SYS_APP_SBRK, 0, base, USER_APP_HEAP_LIMIT) ==
        (int32_t)(base + 8));
  CHECK(syscall_dispatch(SYS_APP_SBRK, -9, base, USER_APP_HEAP_LIMIT) ==
        -ENOMEM);
  CHECK(syscall_dispatch(SYS_APP_SBRK, 0x7fffffff, base,
                         USER_APP_HEAP_LIMIT) == -ENOMEM);
  CHECK(syscall_dispatch(SYS_APP_SBRK, 0, base, USER_APP_HEAP_LIMIT) ==
        (int32_t)(base + 8));
  CHECK(syscall_dispatch(SYS_APP_SBRK, 0, base + 1, USER_APP_HEAP_LIMIT) ==
        -EINVAL);
  CHECK(heap_break == 0x1010);

  syscall_reset_app_heap();
  CHECK(syscall_dispatch(SYS_APP_SBRK, 0, USER_APP_HEAP_LIMIT,
                         USER_APP_HEAP_LIMIT) ==
        (int32_t)USER_APP_HEAP_LIMIT);
  CHECK(syscall_dispatch(SYS_APP_SBRK, 1, USER_APP_HEAP_LIMIT,
                         USER_APP_HEAP_LIMIT) == -ENOMEM);
  syscall_reset_app_heap();
  CHECK(syscall_dispatch(SYS_APP_SBRK, 0, next_base,
                         USER_APP_HEAP_LIMIT) == (int32_t)next_base);
  syscall_reset_app_heap();
}

static void test_open_permission_failures_preserve_file(void) {
  struct stat status;
  int fd;

  reset_file();
  file_node.mode = 0400;
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_WRONLY, 0) ==
        -EACCES);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0) ==
        -EACCES);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file",
                         O_WRONLY | O_TRUNC, 0) == -EACCES);
  CHECK(file_node.length == 3 && file_data[0] == 'a' &&
        file_data[1] == 'b' && file_data[2] == 'c');

  file_node.mode = 0200;
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0) ==
        -EACCES);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0) ==
        -EACCES);
  CHECK(file_node.length == 3 && file_data[0] == 'a' &&
        file_data[1] == 'b' && file_data[2] == 'c');

  file_node.mode = 0000;
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0) ==
        -EACCES);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_WRONLY, 0) ==
        -EACCES);
  CHECK(syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0) ==
        -EACCES);

  file_node.mode = 0600;
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDWR, 0);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_FSTAT, fd, (uint32_t)&status, 0) == 0);
  CHECK((status.st_mode & 0777) == 0600);
  CHECK(file_node.length == 3 && file_data[0] == 'a' &&
        file_data[1] == 'b' && file_data[2] == 'c');
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
}

static void test_openat_create_existing_permissions(void) {
  struct openat_request { uint32_t flags; uint32_t mode; } request;
  struct stat status;
  int directory_fd;
  int fd;

  reset_file();
  directory_node.mode = 0700;
  directory_fd = syscall_dispatch(
      SYS_OPEN, (uint32_t)"dir", O_RDONLY | O_DIRECTORY, 0);
  CHECK(directory_fd == 3);

  file_node.mode = 0400;
  request.flags = O_CREAT | O_WRONLY;
  request.mode = 0777;
  CHECK(syscall_dispatch(SYS_OPENAT, directory_fd, (uint32_t)"file",
                         (uint32_t)&request) == -EACCES);
  CHECK(file_node.mode == 0400 && file_node.length == 3 &&
        file_data[0] == 'a');

  file_node.mode = 0200;
  request.flags = O_CREAT | O_RDONLY;
  CHECK(syscall_dispatch(SYS_OPENAT, directory_fd, (uint32_t)"file",
                         (uint32_t)&request) == -EACCES);
  CHECK(file_node.mode == 0200 && file_node.length == 3 &&
        file_data[0] == 'a');

  file_node.mode = 0600;
  request.flags = O_CREAT | O_RDWR | O_TRUNC;
  fd = syscall_dispatch(SYS_OPENAT, directory_fd, (uint32_t)"file",
                        (uint32_t)&request);
  CHECK(fd == 4);
  CHECK(file_node.mode == 0600 && file_node.length == 0);
  CHECK(syscall_dispatch(SYS_FSTAT, fd, (uint32_t)&status, 0) == 0);
  CHECK((status.st_mode & 0777) == 0600);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, directory_fd, 0, 0) == 0);
}

static void test_open_creation_umask(void) {
  struct stat status;

  reset_file();
  CHECK(syscall_dispatch(SYS_UMASK, 0022, 0, 0) == 0022);
  created_exists = 0;
  int fd = syscall_dispatch(SYS_OPEN, (uint32_t)"created",
                            O_CREAT | O_RDWR, 0666);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_FSTAT, fd, (uint32_t)&status, 0) == 0);
  CHECK((status.st_mode & 0777) == 0644);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);

  CHECK(syscall_dispatch(SYS_UMASK, 0077, 0, 0) == 0022);
  created_exists = 0;
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"created",
                        O_CREAT | O_RDWR, 0666);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_FSTAT, fd, (uint32_t)&status, 0) == 0);
  CHECK((status.st_mode & 0777) == 0600);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_UMASK, 0022, 0, 0) == 0077);

  /* O_CREAT on an existing file must not replace its permissions. */
  file_node.mode = 0640;
  fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file",
                        O_CREAT | O_RDONLY, 0777);
  CHECK(fd == 3);
  CHECK(syscall_dispatch(SYS_FSTAT, fd, (uint32_t)&status, 0) == 0);
  CHECK((status.st_mode & 0777) == 0640);
  CHECK(syscall_dispatch(SYS_CLOSE, fd, 0, 0) == 0);
}

static void test_process_identity(void) {
  CHECK(shell_set_current_directory("dir") == 0);
  process_t *process = process_create("process-test", 0);
  CHECK(process != 0);
  if (!process) return;
  CHECK(process->state == PROCESS_CREATED);
  CHECK(process->pid != 0);
  CHECK(process->parent_pid == 0);
  CHECK(strings_equal(process->name, "process-test"));
  CHECK(process_set_current(process) == 0);
  CHECK(process->state == PROCESS_RUNNING);
  CHECK(process_current() == process);
  CHECK(process_current_pid() == process->pid);
  CHECK(syscall_dispatch(SYS_GETPID, 0, 0, 0) == (int32_t)process->pid);
  CHECK(syscall_dispatch(SYS_UMASK, 0077, 0, 0) == 0022);
  CHECK(syscall_dispatch(SYS_UMASK, 0, 0, 0) == 0077);
  char process_cwd[128];
  CHECK(syscall_dispatch(SYS_GETCWD, (uint32_t)process_cwd,
                         sizeof(process_cwd), 0) == 0);
  CHECK(strings_equal(process_cwd, "/dir"));
  CHECK(syscall_dispatch(SYS_CHDIR, (uint32_t)"..", 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_GETCWD, (uint32_t)process_cwd,
                         sizeof(process_cwd), 0) == 0);
  CHECK(strings_equal(process_cwd, "/"));
  CHECK(syscall_dispatch(SYS_CHDIR, (uint32_t)"dir", 0, 0) == 0);
  int cwd_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file", O_RDONLY, 0);
  CHECK(cwd_fd == 3);
  CHECK(syscall_dispatch(SYS_CLOSE, cwd_fd, 0, 0) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, 1, F_SETFD, FD_CLOEXEC) == 0);
  CHECK(syscall_dispatch(SYS_FCNTL, 1, F_GETFD, 0) == FD_CLOEXEC);
  const uint32_t heap_base = USER_APP_LOAD_BASE + 0x1000;
  CHECK(syscall_dispatch(SYS_APP_SBRK, 0, heap_base,
                         USER_APP_HEAP_LIMIT) == (int32_t)heap_base);
  CHECK(syscall_dispatch(SYS_APP_SBRK, 8, heap_base,
                         USER_APP_HEAP_LIMIT) == (int32_t)heap_base);
  int process_fd = syscall_dispatch(SYS_OPEN, (uint32_t)"file",
                                    O_RDONLY, 0);
  CHECK(process_fd == 3);
  syscall_process_cleanup(process_slot_index(process));
  process_mark_exited(process, 23);
  CHECK(process->state == PROCESS_EXITED);
  CHECK(process->exit_status == 23);
  CHECK(process_current() == 0);
  CHECK(process_current_pid() == 0);
  uint32_t previous_pid = process->pid;
  process_release(process);
  CHECK(process->state == PROCESS_UNUSED);
  CHECK(syscall_dispatch(SYS_GETPID, 0, 0, 0) == 0);
  char kernel_cwd[128];
  CHECK(shell_get_current_directory(kernel_cwd, sizeof(kernel_cwd)) == 0);
  CHECK(strings_equal(kernel_cwd, "/dir"));
  CHECK(syscall_dispatch(SYS_UMASK, 0022, 0, 0) == 0022);
  CHECK(syscall_dispatch(SYS_FCNTL, 1, F_GETFD, 0) == 0);
  CHECK(syscall_dispatch(SYS_CLOSE, 3, 0, 0) == -EBADF);

  process = process_create("next-process", 0);
  CHECK(process != 0);
  if (process) {
    CHECK(process->pid > previous_pid);
    CHECK(process_set_current(process) == 0);
    CHECK(syscall_dispatch(SYS_GETCWD, (uint32_t)process_cwd,
                           sizeof(process_cwd), 0) == 0);
    CHECK(strings_equal(process_cwd, "/dir"));
    CHECK(syscall_dispatch(SYS_APP_SBRK, 0, heap_base,
                           USER_APP_HEAP_LIMIT) == (int32_t)heap_base);
    syscall_process_cleanup(process_slot_index(process));
    process_mark_exited(process, 0);
    process_release(process);
  }
  CHECK(shell_set_current_directory("") == 0);
}

static uint32_t *context_test_main_stack;
static uint32_t *context_test_alt_stack;
static volatile uint32_t context_test_stage;

static void test_context_entry(void *argument) {
  context_test_stage =
      (uintptr_t)argument == 0x87654321u ? 1u : 99u;
  arch_context_switch(&context_test_alt_stack, context_test_main_stack);
  context_test_stage = 2;
  arch_context_switch(&context_test_alt_stack, context_test_main_stack);
  context_test_stage = 3;
  for (;;) {
    __asm__ volatile("pause");
  }
}

static void test_arch_context_frame(void) {
  uint8_t stack[256] __attribute__((aligned(16)));
  uint32_t *saved = 0;
  void *argument = (void *)(uintptr_t)0x12345678u;
  uintptr_t bottom = (uintptr_t)stack;
  uintptr_t top = bottom + sizeof(stack);
  CHECK(arch_context_init(bottom, top, test_context_entry,
                          argument, &saved) == 0);
  CHECK(saved != 0);
  if (saved) {
    CHECK(((uintptr_t)saved & 0x0Fu) == 0);
    CHECK(saved[0] == 0 && saved[1] == 0 &&
          saved[2] == 0 && saved[3] == 0);
    CHECK(saved[4] == 0x2u);
    CHECK(saved[5] != 0);
    CHECK(saved[6] == (uint32_t)(uintptr_t)test_context_entry);
    CHECK(saved[7] == (uint32_t)(uintptr_t)argument);
    CHECK((uintptr_t)saved >= bottom);
    CHECK((uintptr_t)(saved + 8) <= top);
  }
  CHECK(arch_context_init(bottom, top, 0, argument, &saved) == -1);
  CHECK(arch_context_init(bottom, top, test_context_entry,
                          argument, 0) == -1);
  CHECK(arch_context_init(bottom, bottom + 8, test_context_entry,
                          argument, &saved) == -1);
  CHECK(arch_context_init(top, bottom, test_context_entry,
                          argument, &saved) == -1);
}

static char cooperative_task_trace[8];
static uint32_t cooperative_task_trace_length;

static void cooperative_task_a(void *argument) {
  (void)argument;
  cooperative_task_trace[cooperative_task_trace_length++] = 'A';
  CHECK(scheduler_yield() == 0);
  cooperative_task_trace[cooperative_task_trace_length++] = 'C';
}

static void cooperative_task_b(void *argument) {
  (void)argument;
  cooperative_task_trace[cooperative_task_trace_length++] = 'B';
  CHECK(scheduler_yield() == 0);
  cooperative_task_trace[cooperative_task_trace_length++] = 'D';
}


static process_t *blocking_task_a_process;
static char blocking_task_trace[8];
static uint32_t blocking_task_trace_length;

static void blocking_task_a(void *argument) {
  (void)argument;
  blocking_task_a_process = process_current();
  blocking_task_trace[blocking_task_trace_length++] = 'A';
  CHECK(scheduler_block_current() == 0);
  blocking_task_trace[blocking_task_trace_length++] = 'C';
}

static void blocking_task_b(void *argument) {
  (void)argument;
  blocking_task_trace[blocking_task_trace_length++] = 'B';
  CHECK(blocking_task_a_process != 0);
  CHECK(blocking_task_a_process->state == PROCESS_BLOCKED);
  CHECK(scheduler_wake(blocking_task_a_process) == 0);
  CHECK(scheduler_wake(blocking_task_a_process) == -1);
  blocking_task_trace[blocking_task_trace_length++] = 'D';
}

static char waitpid_trace[8];
static uint32_t waitpid_trace_length;
static int32_t waitpid_child_status;

static void waitpid_child_task(void *argument) {
  (void)argument;
  waitpid_trace[waitpid_trace_length++] = 'B';
  scheduler_exit(37);
}

static void waitpid_parent_task(void *argument) {
  (void)argument;
  waitpid_trace[waitpid_trace_length++] = 'A';
  int32_t child = scheduler_spawn("waitpid-child", waitpid_child_task, 0);
  CHECK(child > 0);
  CHECK(scheduler_waitpid((uint32_t)child, &waitpid_child_status) == child);
  waitpid_trace[waitpid_trace_length++] = 'C';
}

static void test_scheduler_waitpid(void) {
  scheduler_init();
  waitpid_trace_length = 0;
  waitpid_child_status = -1;
  CHECK(scheduler_spawn("waitpid-parent", waitpid_parent_task, 0) > 0);
  CHECK(scheduler_run() == 0);
  CHECK(waitpid_trace_length == 3);
  CHECK(waitpid_trace[0] == 'A');
  CHECK(waitpid_trace[1] == 'B');
  CHECK(waitpid_trace[2] == 'C');
  CHECK(waitpid_child_status == 37);
  CHECK(scheduler_ready_count() == 0);
  CHECK(process_current() == 0);
  scheduler_init();
}

static scheduler_mutex_t test_mutex;
static char mutex_trace[8];
static scheduler_condition_t test_condition;
static int condition_predicate;
static char condition_trace[16];
static uint32_t condition_trace_length;
static uint32_t mutex_trace_length;

static void mutex_task_a(void *argument) {
  (void)argument;
  CHECK(scheduler_mutex_lock(&test_mutex) == 0);
  mutex_trace[mutex_trace_length++] = 'A';
  CHECK(scheduler_yield() == 0);
  mutex_trace[mutex_trace_length++] = 'C';
  CHECK(scheduler_mutex_unlock(&test_mutex) == 0);
}

static void mutex_task_b(void *argument) {
  (void)argument;
  CHECK(scheduler_mutex_trylock(&test_mutex) == 1);
  mutex_trace[mutex_trace_length++] = 'B';
  CHECK(scheduler_mutex_lock(&test_mutex) == 0);
  mutex_trace[mutex_trace_length++] = 'D';
  CHECK(scheduler_mutex_unlock(&test_mutex) == 0);
}

static void mutex_task_c(void *argument) {
  (void)argument;
  CHECK(scheduler_mutex_lock(&test_mutex) == 0);
  mutex_trace[mutex_trace_length++] = 'E';
  CHECK(scheduler_mutex_unlock(&test_mutex) == 0);
}

static void test_scheduler_mutex(void) {
  scheduler_init();
  scheduler_mutex_init(&test_mutex);
  mutex_trace_length = 0;
  CHECK(scheduler_spawn("mutex-a", mutex_task_a, 0) > 0);
  CHECK(scheduler_spawn("mutex-b", mutex_task_b, 0) > 0);
  CHECK(scheduler_spawn("mutex-c", mutex_task_c, 0) > 0);
  CHECK(scheduler_run() == 0);
  CHECK(mutex_trace_length == 5);
  CHECK(mutex_trace[0] == 'A');
  CHECK(mutex_trace[1] == 'B');
  CHECK(mutex_trace[2] == 'C');
  CHECK(mutex_trace[3] == 'D');
  CHECK(mutex_trace[4] == 'E');
  CHECK(test_mutex.owner == 0);
  CHECK(test_mutex.waiter_count == 0);
  CHECK(scheduler_mutex_lock(0) == -1);
  scheduler_init();
}

static void condition_waiter_a(void *argument) {
  (void)argument;
  CHECK(scheduler_mutex_lock(&test_mutex) == 0);
  condition_trace[condition_trace_length++] = 'A';
  while (!condition_predicate) {
    CHECK(scheduler_condition_wait(&test_condition, &test_mutex) == 0);
  }
  CHECK(test_mutex.owner == process_current());
  condition_trace[condition_trace_length++] = 'D';
  CHECK(scheduler_mutex_unlock(&test_mutex) == 0);
}

static void condition_signaler(void *argument) {
  (void)argument;
  CHECK(scheduler_mutex_lock(&test_mutex) == 0);
  condition_trace[condition_trace_length++] = 'B';
  condition_predicate = 1;
  CHECK(scheduler_condition_signal(&test_condition) == 0);
  condition_trace[condition_trace_length++] = 'C';
  CHECK(scheduler_mutex_unlock(&test_mutex) == 0);
}

static void condition_broadcast_waiter_a(void *argument) {
  (void)argument;
  CHECK(scheduler_mutex_lock(&test_mutex) == 0);
  condition_trace[condition_trace_length++] = 'A';
  while (!condition_predicate) {
    CHECK(scheduler_condition_wait(&test_condition, &test_mutex) == 0);
  }
  condition_trace[condition_trace_length++] = 'D';
  CHECK(scheduler_mutex_unlock(&test_mutex) == 0);
}

static void condition_broadcast_waiter_b(void *argument) {
  (void)argument;
  CHECK(scheduler_mutex_lock(&test_mutex) == 0);
  condition_trace[condition_trace_length++] = 'B';
  while (!condition_predicate) {
    CHECK(scheduler_condition_wait(&test_condition, &test_mutex) == 0);
  }
  condition_trace[condition_trace_length++] = 'E';
  CHECK(scheduler_mutex_unlock(&test_mutex) == 0);
}

static void condition_broadcaster(void *argument) {
  (void)argument;
  CHECK(scheduler_mutex_lock(&test_mutex) == 0);
  condition_trace[condition_trace_length++] = 'C';
  condition_predicate = 1;
  CHECK(scheduler_condition_broadcast(&test_condition) == 0);
  CHECK(scheduler_mutex_unlock(&test_mutex) == 0);
}

static void test_scheduler_condition_variables(void) {
  scheduler_init();
  scheduler_mutex_init(&test_mutex);
  scheduler_condition_init(&test_condition);
  condition_predicate = 0;
  condition_trace_length = 0;
  CHECK(scheduler_spawn("cond-waiter", condition_waiter_a, 0) > 0);
  CHECK(scheduler_spawn("cond-signal", condition_signaler, 0) > 0);
  CHECK(scheduler_run() == 0);
  CHECK(condition_trace_length == 4);
  CHECK(condition_trace[0] == 'A');
  CHECK(condition_trace[1] == 'B');
  CHECK(condition_trace[2] == 'C');
  CHECK(condition_trace[3] == 'D');
  CHECK(test_condition.waiter_count == 0);
  CHECK(test_mutex.owner == 0);
  CHECK(scheduler_condition_wait(0, &test_mutex) == -1);
  CHECK(scheduler_condition_signal(0) == -1);

  scheduler_init();
  scheduler_mutex_init(&test_mutex);
  scheduler_condition_init(&test_condition);
  condition_predicate = 0;
  condition_trace_length = 0;
  CHECK(scheduler_spawn("cond-broadcast-a",
                        condition_broadcast_waiter_a, 0) > 0);
  CHECK(scheduler_spawn("cond-broadcast-b",
                        condition_broadcast_waiter_b, 0) > 0);
  CHECK(scheduler_spawn("cond-broadcast",
                        condition_broadcaster, 0) > 0);
  CHECK(scheduler_run() == 0);
  CHECK(condition_trace_length == 5);
  CHECK(condition_trace[0] == 'A');
  CHECK(condition_trace[1] == 'B');
  CHECK(condition_trace[2] == 'C');
  CHECK(condition_trace[3] == 'D');
  CHECK(condition_trace[4] == 'E');
  CHECK(test_condition.waiter_count == 0);
  CHECK(test_mutex.owner == 0);
  scheduler_init();
}

static scheduler_semaphore_t test_semaphore;
static char semaphore_trace[8];
static uint32_t semaphore_trace_length;

static void semaphore_waiter_a(void *argument) {
  (void)argument;
  semaphore_trace[semaphore_trace_length++] = 'A';
  CHECK(scheduler_semaphore_wait(&test_semaphore) == 0);
  semaphore_trace[semaphore_trace_length++] = 'D';
}

static void semaphore_waiter_b(void *argument) {
  (void)argument;
  semaphore_trace[semaphore_trace_length++] = 'B';
  CHECK(scheduler_semaphore_wait(&test_semaphore) == 0);
  semaphore_trace[semaphore_trace_length++] = 'E';
}

static void semaphore_poster(void *argument) {
  (void)argument;
  semaphore_trace[semaphore_trace_length++] = 'C';
  CHECK(scheduler_semaphore_post(&test_semaphore) == 0);
  CHECK(scheduler_semaphore_post(&test_semaphore) == 0);
}

static void semaphore_immediate_waiter(void *argument) {
  (void)argument;
  CHECK(scheduler_semaphore_wait(&test_semaphore) == 0);
  CHECK(scheduler_semaphore_wait(&test_semaphore) == 0);
  semaphore_trace[semaphore_trace_length++] = 'F';
}

static void test_scheduler_semaphore(void) {
  scheduler_init();
  scheduler_semaphore_init(&test_semaphore, 0);
  semaphore_trace_length = 0;
  CHECK(scheduler_spawn("sem-a", semaphore_waiter_a, 0) > 0);
  CHECK(scheduler_spawn("sem-b", semaphore_waiter_b, 0) > 0);
  CHECK(scheduler_spawn("sem-post", semaphore_poster, 0) > 0);
  CHECK(scheduler_run() == 0);
  CHECK(semaphore_trace_length == 5);
  CHECK(semaphore_trace[0] == 'A');
  CHECK(semaphore_trace[1] == 'B');
  CHECK(semaphore_trace[2] == 'C');
  CHECK(semaphore_trace[3] == 'D');
  CHECK(semaphore_trace[4] == 'E');
  CHECK(test_semaphore.waiter_count == 0);
  CHECK(test_semaphore.count == 0);

  scheduler_semaphore_init(&test_semaphore, 2);
  CHECK(scheduler_spawn("sem-immediate", semaphore_immediate_waiter, 0) > 0);
  CHECK(scheduler_run() == 0);
  CHECK(semaphore_trace[5] == 'F');
  CHECK(test_semaphore.count == 0);
  scheduler_semaphore_init(&test_semaphore, 0xFFFFFFFFu);
  CHECK(test_semaphore.count == 0xFFFFFFFFu);
  CHECK(scheduler_semaphore_post(&test_semaphore) == -1);
  CHECK(test_semaphore.count == 0xFFFFFFFFu);
  CHECK(scheduler_semaphore_wait(0) == -1);
  scheduler_init();
}

static char timed_sleep_trace[8];
static uint32_t timed_sleep_trace_length;

static void timed_sleep_task_a(void *argument) {
  (void)argument;
  timed_sleep_trace[timed_sleep_trace_length++] = 'A';
  CHECK(scheduler_sleep_current(3) == 0);
  timed_sleep_trace[timed_sleep_trace_length++] = 'C';
}

static void timed_sleep_task_b(void *argument) {
  (void)argument;
  timed_sleep_trace[timed_sleep_trace_length++] = 'B';
  test_timer_ticks++;
  scheduler_timer_tick();
  test_timer_ticks++;
  scheduler_timer_tick();
  CHECK(timed_sleep_trace_length == 2);
  test_timer_ticks++;
  scheduler_timer_tick();
  timed_sleep_trace[timed_sleep_trace_length++] = 'D';
}

static void test_scheduler_timed_sleep(void) {
  uint64_t saved_timer_ticks = test_timer_ticks;
  scheduler_init();
  timed_sleep_trace_length = 0;
  test_timer_ticks = 200;
  for (uint32_t i = 0; i < sizeof(timed_sleep_trace); i++) {
    timed_sleep_trace[i] = 0;
  }
  CHECK(scheduler_spawn("sleep-a", timed_sleep_task_a, 0) > 0);
  CHECK(scheduler_spawn("sleep-b", timed_sleep_task_b, 0) > 0);
  CHECK(scheduler_run() == 0);
  CHECK(timed_sleep_trace_length == 4);
  CHECK(timed_sleep_trace[0] == 'A');
  CHECK(timed_sleep_trace[1] == 'B');
  CHECK(timed_sleep_trace[2] == 'C');
  CHECK(timed_sleep_trace[3] == 'D');
  CHECK(scheduler_ready_count() == 0);
  CHECK(process_current() == 0);
  scheduler_init();
  test_timer_ticks = saved_timer_ticks;
}

static void test_scheduler_block_wakeup(void) {
  scheduler_init();
  blocking_task_trace_length = 0;
  for (uint32_t i = 0; i < sizeof(blocking_task_trace); i++) {
    blocking_task_trace[i] = 0;
  }
  int32_t pid_a = scheduler_spawn("blocking-a", blocking_task_a, 0);
  int32_t pid_b = scheduler_spawn("blocking-b", blocking_task_b, 0);
  CHECK(pid_a > 0 && pid_b > 0);
  blocking_task_a_process = 0;
  CHECK(scheduler_run() == 0);
  CHECK(blocking_task_trace_length == 4);
  CHECK(blocking_task_trace[0] == 'A');
  CHECK(blocking_task_trace[1] == 'B');
  CHECK(blocking_task_trace[2] == 'D');
  CHECK(blocking_task_trace[3] == 'C');
  CHECK(scheduler_ready_count() == 0);
  CHECK(process_current() == 0);
  scheduler_init();
}

static char preempt_task_trace[8];
static uint32_t preempt_task_trace_length;

static void preempt_task_a(void *argument) {
  (void)argument;
  preempt_task_trace[preempt_task_trace_length++] = 'A';
  scheduler_timer_tick();
  preempt_task_trace[preempt_task_trace_length++] = 'C';
  scheduler_timer_tick();
  preempt_task_trace[preempt_task_trace_length++] = 'E';
  scheduler_timer_tick();
}

static void preempt_task_b(void *argument) {
  (void)argument;
  preempt_task_trace[preempt_task_trace_length++] = 'B';
  scheduler_timer_tick();
  preempt_task_trace[preempt_task_trace_length++] = 'D';
  scheduler_timer_tick();
  preempt_task_trace[preempt_task_trace_length++] = 'F';
}

static void test_timer_preemptive_scheduler(void) {
  scheduler_init();
  preempt_task_trace_length = 0;
  for (uint32_t i = 0; i < sizeof(preempt_task_trace); i++) {
    preempt_task_trace[i] = 0;
  }

  CHECK(scheduler_spawn("preempt-a", preempt_task_a, 0) > 0);
  CHECK(scheduler_spawn("preempt-b", preempt_task_b, 0) > 0);
  CHECK(scheduler_run() == 0);
  CHECK(preempt_task_trace_length == 6);
  CHECK(preempt_task_trace[0] == 'A');
  CHECK(preempt_task_trace[1] == 'B');
  CHECK(preempt_task_trace[2] == 'C');
  CHECK(preempt_task_trace[3] == 'D');
  CHECK(preempt_task_trace[4] == 'E');
  CHECK(preempt_task_trace[5] == 'F');
  CHECK(scheduler_ready_count() == 0);
  CHECK(process_current() == 0);
  scheduler_init();
}

static void test_cooperative_scheduler_contexts(void) {
  scheduler_init();
  cooperative_task_trace_length = 0;
  for (uint32_t i = 0; i < sizeof(cooperative_task_trace); i++) {
    cooperative_task_trace[i] = 0;
  }

  int32_t first_pid = scheduler_spawn("cooperative-a",
                                     cooperative_task_a, 0);
  int32_t second_pid = scheduler_spawn("cooperative-b",
                                      cooperative_task_b, 0);
  CHECK(first_pid > 0);
  CHECK(second_pid > 0 && second_pid != first_pid);
  CHECK(scheduler_ready_count() == 2);
  CHECK(process_current() == 0);
  CHECK(scheduler_run() == 0);
  CHECK(cooperative_task_trace_length == 4);
  CHECK(cooperative_task_trace[0] == 'A');
  CHECK(cooperative_task_trace[1] == 'B');
  CHECK(cooperative_task_trace[2] == 'C');
  CHECK(cooperative_task_trace[3] == 'D');
  CHECK(scheduler_ready_count() == 0);
  CHECK(process_current() == 0);

  /* Completed task descriptors and stacks are reclaimed after switching
     back to the bootstrap continuation, never while still on their stacks. */
  int32_t next_pid = scheduler_spawn("cooperative-reuse",
                                     cooperative_task_a, 0);
  CHECK(next_pid > second_pid);
  CHECK(scheduler_run() == 0);
  CHECK(cooperative_task_trace_length == 6);
  CHECK(cooperative_task_trace[4] == 'A');
  CHECK(cooperative_task_trace[5] == 'C');
  scheduler_init();
}

static void test_scheduler_ready_queue(void) {
  scheduler_init();
  process_t *first = process_create("scheduler-first", 0);
  process_t *second = process_create("scheduler-second", 0);
  CHECK(first != 0 && second != 0);
  if (!first || !second) return;

  CHECK(scheduler_enqueue(first) == 0);
  CHECK(scheduler_enqueue(first) == -1);
  CHECK(scheduler_enqueue(second) == 0);
  CHECK(first->state == PROCESS_READY);
  CHECK(second->state == PROCESS_READY);
  uintptr_t first_stack_top = process_kernel_stack_top(first);
  uintptr_t second_stack_top = process_kernel_stack_top(second);
  CHECK(first_stack_top != 0 && second_stack_top != 0);
  CHECK((first_stack_top & 0x0Fu) == 0);
  CHECK((second_stack_top & 0x0Fu) == 0);
  CHECK(first_stack_top != second_stack_top);
  CHECK(first_stack_top - PROCESS_KERNEL_STACK_SIZE >=
        (uintptr_t)first->kernel_stack);
  CHECK(second_stack_top - PROCESS_KERNEL_STACK_SIZE >=
        (uintptr_t)second->kernel_stack);
  CHECK(scheduler_ready_count() == 2);

  CHECK(scheduler_pick_next() == first);
  CHECK(process_current() == first);
  CHECK(first->state == PROCESS_RUNNING);
  CHECK(scheduler_pick_next() == 0);
  CHECK(scheduler_requeue_current() == 0);
  CHECK(process_current() == 0);
  CHECK(first->state == PROCESS_READY);

  CHECK(scheduler_pick_next() == second);
  CHECK(scheduler_requeue_current() == 0);
  CHECK(scheduler_pick_next() == first);
  CHECK(scheduler_ready_count() == 1);
  process_release(second);
  CHECK(second->state == PROCESS_READY);
  CHECK(scheduler_remove(second) == 0);
  CHECK(scheduler_ready_count() == 0);

  process_mark_exited(first, 0);
  process_release(first);
  process_release(second);
  CHECK(first->state == PROCESS_UNUSED);
  CHECK(second->state == PROCESS_UNUSED);
  scheduler_init();
}

static int32_t test_main(void) {
  reset_file();
  root_node.flags = FS_DIRECTORY;
  root_node.mode = 0777;
  fs_root = &root_node;
  directory_node.flags = FS_DIRECTORY;
  directory_node.mode = 0700;
  directory_node.inode = 7;
  created_exists = 0;
  keyboard_key_count = 0;
  syscall_dispatch(SYS_UMASK, 0022, 0, 0);
  test_timer_ticks = 1234;

  test_process_identity();
  test_arch_context_frame();
  test_scheduler_ready_queue();
  test_cooperative_scheduler_contexts();
  test_timer_preemptive_scheduler();
  test_scheduler_block_wakeup();
  test_scheduler_timed_sleep();
  test_scheduler_waitpid();
  test_scheduler_semaphore();
  test_scheduler_mutex();
  test_scheduler_condition_variables();
  test_standard_descriptor_fcntl();
  test_descriptor_table_exhaustion();
  test_open_create_when_descriptor_table_is_full();
  test_open_read_seek_and_stat();
  test_open_cloexec();
  test_dup2_replacement_and_shared_state();
  test_dup2_when_descriptor_table_is_full();
  test_directory_relative_syscalls();
  test_directory_relative_unlink_rename();
  test_directory_relative_access_mkdir_chmod();
  test_sync_calls();
  test_positional_io();
  test_vector_io();
  test_append_flag_shared_by_duplicates();
  test_append_independent_open_files();
  test_append_writev_at_capacity();
  test_positional_vector_io();
  test_open_flags_and_errors();
  test_open_flag_validation_and_path_errors();
  test_open_permission_failures_preserve_file();
  test_openat_create_existing_permissions();
  test_open_creation_umask();
  CHECK(syscall_dispatch(SYS_UMASK, 0077, 0, 0) == 0022);
  CHECK(syscall_dispatch(SYS_MKDIR, (uint32_t)"masked-dir", 0777, 0) == 0);
  struct stat masked_status;
  CHECK(syscall_dispatch(SYS_STAT, (uint32_t)"masked-dir",
                         (uint32_t)&masked_status, 0) == 0);
  CHECK((masked_status.st_mode & 0777) == 0700);
  CHECK(syscall_dispatch(SYS_UMASK, 0022, 0, 0) == 0077);
  CHECK(syscall_dispatch(SYS_RMDIR, (uint32_t)"masked-dir", 0, 0) == 0);
  struct test_timespec { int32_t tv_sec; int32_t tv_nsec; }
      monotonic_time, request = {0, 1500001}, remaining = {-1, -1};
  CHECK(syscall_dispatch(SYS_CLOCK_GETTIME, CLOCK_MONOTONIC,
                         (uint32_t)&monotonic_time, 0) == 0);
  CHECK(monotonic_time.tv_sec == 1 && monotonic_time.tv_nsec == 234000000);
  CHECK(syscall_dispatch(SYS_CLOCK_GETTIME, CLOCK_REALTIME,
                         (uint32_t)&monotonic_time, 0) == 0);
  CHECK(monotonic_time.tv_sec == 1791500000 &&
        monotonic_time.tv_nsec == 0);
  struct test_timeval { int32_t tv_sec; int32_t tv_usec; } wall_time;
  CHECK(syscall_dispatch(SYS_GETTIMEOFDAY, (uint32_t)&wall_time, 0, 0) == 0);
  CHECK(wall_time.tv_sec == 1791500000 && wall_time.tv_usec == 0);
  CHECK(syscall_dispatch(SYS_GETTIMEOFDAY, 0, 0, 0) == -EFAULT);
  test_rtc_error = 1;
  CHECK(syscall_dispatch(SYS_CLOCK_GETTIME, CLOCK_REALTIME,
                         (uint32_t)&monotonic_time, 0) == -EIO);
  CHECK(syscall_dispatch(SYS_GETTIMEOFDAY, (uint32_t)&wall_time, 0, 0) == -EIO);
  test_rtc_error = 0;
  test_rtc_epoch = 0x80000000u;
  CHECK(syscall_dispatch(SYS_CLOCK_GETTIME, CLOCK_REALTIME,
                         (uint32_t)&monotonic_time, 0) == -EOVERFLOW);
  CHECK(syscall_dispatch(SYS_GETTIMEOFDAY, (uint32_t)&wall_time, 0, 0) == -EOVERFLOW);
  test_rtc_epoch = 1791500000u;
  CHECK(syscall_dispatch(SYS_CLOCK_GETTIME, 99,
                         (uint32_t)&monotonic_time, 0) == -EINVAL);
  CHECK(syscall_dispatch(SYS_CLOCK_GETTIME, CLOCK_MONOTONIC, 0, 0) == -EFAULT);
  CHECK(syscall_dispatch(SYS_NANOSLEEP, (uint32_t)&request,
                         (uint32_t)&remaining, 0) == 0);
  CHECK(test_timer_ticks == 1236);
  CHECK(remaining.tv_sec == 0 && remaining.tv_nsec == 0);
  request.tv_nsec = 1000000000;
  CHECK(syscall_dispatch(SYS_NANOSLEEP, (uint32_t)&request, 0, 0) == -EINVAL);
  request.tv_sec = -1; request.tv_nsec = 0;
  CHECK(syscall_dispatch(SYS_NANOSLEEP, (uint32_t)&request, 0, 0) == -EINVAL);
  CHECK(syscall_dispatch(SYS_NANOSLEEP, 0, 0, 0) == -EFAULT);
  test_standard_input_and_sbrk();
  test_app_sbrk();

  return failures;
}

void _start(void) {
  int result = test_main();
  __asm__ volatile("int $0x80" : : "a"(1), "b"(result) : "memory");
  __builtin_unreachable();
}

uint64_t hal_timer_get_ticks(void) { return test_timer_ticks; }
void hal_sleep(uint32_t milliseconds) { test_timer_ticks += milliseconds; }
int rtc_get_epoch(uint32_t *epoch) {
  if (!epoch || test_rtc_error) return -1;
  *epoch = test_rtc_epoch;
  return 0;
}

void kputchar_color(char character, uint8_t color) {
  (void)character;
  (void)color;
}

void clear_screen(void) {}

void display_set_console_cursor(uint8_t x, uint8_t y) {
  (void)x;
  (void)y;
}

int keyboard_read_key(void) {
  if (keyboard_key_index >= keyboard_key_count) {
    return -1;
  }
  return keyboard_keys[keyboard_key_index++];
}

void *ksbrk(ptrdiff_t increment) {
  if (increment == 16) {
    uintptr_t previous = heap_break;
    heap_break += (uintptr_t)increment;
    return (void *)previous;
  }
  if (increment == 0) {
    return (void *)heap_break;
  }
  return (void *)-1;
}

static char test_current_directory[128];

int shell_set_current_directory(const char *path) {
  uint32_t i = 0;
  if (!path) {
    return -1;
  }
  while (path[i]) {
    if (i + 1 >= sizeof(test_current_directory)) {
      return -1;
    }
    test_current_directory[i] = path[i];
    i++;
  }
  test_current_directory[i] = '\0';
  return 0;
}

int shell_get_current_directory(char *buffer, uint32_t size) {
  uint32_t length = 0;
  if (!buffer || size < 2) {
    return -1;
  }
  buffer[length++] = '/';
  for (uint32_t i = 0; test_current_directory[i]; i++) {
    if (length + 1 >= size) {
      return -1;
    }
    buffer[length++] = test_current_directory[i];
  }
  buffer[length] = '\0';
  return 0;
}

int shell_resolve_path(const char *path, char *resolved, uint32_t size) {
  if (!path || !resolved || size == 0) return -1;

  uint32_t length = 0;
  if (path[0] != '/') {
    while (test_current_directory[length]) {
      if (length + 1 >= size) return -1;
      resolved[length] = test_current_directory[length];
      length++;
    }
  }
  resolved[length] = '\0';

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
        resolved[length] = '\0';
      }
      continue;
    }

    uint32_t separator = length ? 1u : 0u;
    if (length + separator + component_length >= size) return -1;
    if (separator) resolved[length++] = '/';
    for (uint32_t i = 0; i < component_length; i++) {
      resolved[length++] = component[i];
    }
    resolved[length] = '\0';
  }
  return 0;
}

vfs_node_t *vfs_lookup(vfs_node_t *root, const char *path) {
  (void)root;
  if (!path) return NULL;
  if (!path[0]) return &root_node;
  if ((strings_equal(path, "dir/file") ||
       strings_equal(path, "/dir/file") ||
       strings_equal(path, "/file")) && file_node.flags != 0) {
    return &file_node;
  }
  if (strings_equal(path, file_node.name) && file_node.flags != 0) {
    return &file_node;
  }
  if (strings_equal(path, "file") && file_node.flags != 0 && file_node.name[0] == '\0') {
    return &file_node;
  }
  if (strings_equal(path, "dir") && directory_node.flags != 0) {
    return &directory_node;
  }
  if (strings_equal(path, "created") && created_exists) {
    return &created_node;
  }
  for (uint32_t i = 0; i < directory_count; i++) {
    if (directory_nodes[i].flags != 0 && strings_equal(path, directory_nodes[i].name)) {
      return &directory_nodes[i];
    }
  }
  return NULL;
}

vfs_node_t *vfs_create(vfs_node_t *parent, const char *name, uint32_t flags) {
  (void)parent;
  if (flags == FS_FILE) {
    if (!strings_equal(name, "created") || created_exists) {
      return NULL;
    }
    created_exists = 1;
    created_node.flags = FS_FILE;
    created_node.mode = 0600;
    created_node.length = 0;
    created_node.inode = 99;
    created_node.device_data = created_data;
    return &created_node;
  }
  if (flags == FS_DIRECTORY) {
    for (uint32_t i = 0; i < directory_count; i++) {
      if (directory_nodes[i].flags != 0 &&
          strings_equal(name, directory_nodes[i].name)) {
        return NULL;
      }
    }
    if (directory_count >= sizeof(directory_nodes) / sizeof(directory_nodes[0])) {
      return NULL;
    }
    vfs_node_t *node = &directory_nodes[directory_count++];
    for (size_t i = 0; i < sizeof(node->name); i++) {
      node->name[i] = 0;
    }
    for (size_t i = 0; name[i] != '\0' && i < sizeof(node->name) - 1; i++) {
      node->name[i] = name[i];
    }
    node->flags = FS_DIRECTORY;
    node->length = 0;
    node->inode = 200 + directory_count;
    node->device_data = NULL;
    return node;
  }
  return NULL;
}

int initrd_move_file(const char *old_name, const char *new_name) {
  if (!old_name || !new_name || !*new_name) {
    return -1;
  }
  if ((strings_equal(old_name, "file") ||
       strings_equal(old_name, "dir/file")) &&
      !strings_equal(new_name, "file")) {
    file_node.name[0] = '\0';
    size_t i = 0;
    for (; new_name[i] != '\0' && i < sizeof(file_node.name) - 1; i++) {
      file_node.name[i] = new_name[i];
    }
    file_node.name[i] = '\0';
    return 0;
  }
  return -1;
}

int initrd_remove_file(const char *filename) {
  if (!filename) {
    return -1;
  }
  if (strings_equal(filename, "file") ||
      strings_equal(filename, "dir/renamed")) {
    file_node.flags = 0;
    file_node.length = 0;
    file_node.inode = 0;
    return 0;
  }
  if (strings_equal(filename, "created") && created_exists) {
    created_node.flags = 0;
    created_node.length = 0;
    created_node.inode = 0;
    created_exists = 0;
    return 0;
  }
  return -1;
}

int initrd_remove_directory(const char *dirname) {
  if (!dirname) {
    return -1;
  }
  for (uint32_t i = 0; i < directory_count; i++) {
    if (directory_nodes[i].flags != 0 && strings_equal(dirname, directory_nodes[i].name)) {
      directory_nodes[i].flags = 0;
      directory_nodes[i].name[0] = '\0';
      directory_nodes[i].length = 0;
      directory_nodes[i].inode = 0;
      return 0;
    }
  }
  return -1;
}

int vfs_readdir(vfs_node_t *directory, uint32_t index,
                vfs_dirent_t *entry) {
  if (!directory || !entry || !(directory->flags & FS_DIRECTORY)) return -1;
  if (directory != &directory_node) return 0;
  if (index != 0) return 0;
  entry->name[0] = 'f'; entry->name[1] = 'i'; entry->name[2] = 'l';
  entry->name[3] = 'e'; entry->name[4] = '\0';
  entry->inode = 42;
  entry->type = FS_FILE;
  return 1;
}

uint32_t vfs_read(vfs_node_t *node, uint32_t offset, uint32_t size,
                  uint8_t *buffer) {
  if (offset >= node->length) {
    return 0;
  }
  if (size > node->length - offset) {
    size = node->length - offset;
  }
  uint8_t *data = node->device_data;
  for (uint32_t i = 0; i < size; i++) {
    buffer[i] = data[offset + i];
  }
  return size;
}

int vfs_truncate(vfs_node_t *node, uint32_t length) {
  if (!node || length > sizeof(file_data)) {
    return -1;
  }
  uint8_t *data = node->device_data;
  for (uint32_t i = node->length; i < length; i++) {
    data[i] = 0;
  }
  node->length = length;
  return 0;
}

uint32_t vfs_write(vfs_node_t *node, uint32_t offset, uint32_t size,
                   const uint8_t *buffer) {
  if (offset >= sizeof(file_data)) {
    return 0;
  }
  if (size > sizeof(file_data) - offset) {
    size = sizeof(file_data) - offset;
  }
  uint8_t *data = node->device_data;
  for (uint32_t i = node->length; i < offset; i++) {
    data[i] = 0;
  }
  for (uint32_t i = 0; i < size; i++) {
    data[offset + i] = buffer[i];
  }
  if (offset + size > node->length) {
    node->length = offset + size;
  }
  return size;
}
