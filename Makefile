# Detect Operating System
ifeq ($(OS),Windows_NT)
    SHELL := cmd.exe
    MKDIR = if not exist $(call FIX_PATH,$(1)) mkdir $(call FIX_PATH,$(1))
    RM = if exist $(call FIX_PATH,$(1)) rmdir /s /q $(call FIX_PATH,$(1))
    I686_ELF_TOOLCHAIN ?= D:/Windows/i686-elf-15.2.0
    I686_ELF_BIN := $(I686_ELF_TOOLCHAIN)/bin
    I686_ELF_CC := $(wildcard $(I686_ELF_BIN)/i686-elf-gcc.exe)
    I686_ELF_OBJCOPY := $(wildcard $(I686_ELF_BIN)/i686-elf-objcopy.exe)
    ifneq ($(I686_ELF_CC),)
        CC := $(I686_ELF_CC)
    else
        CC := i686-elf-gcc
    endif
    ifneq ($(I686_ELF_OBJCOPY),)
        OBJCOPY := $(I686_ELF_OBJCOPY)
    else
        OBJCOPY := i686-elf-objcopy
    endif
    WIN_CFLAGS =
    WIN_LDFLAGS =
    NASM_FMT = elf32
    FIX_PATH = $(subst /,\,$(1))
    COPY = copy /y
    CONCAT = copy /b $(call FIX_PATH,$(1)) + $(call FIX_PATH,$(2)) $(call FIX_PATH,$(3))
    PAD_IMAGE = powershell -Command "$$f = [System.IO.File]::OpenWrite('$(1)'); $$f.SetLength(1474560); $$f.Close()"
    QEMU = qemu-system-i386
    QEMU_ISO_FLAGS = -cdrom $(call FIX_PATH,$(ISO)) -vga std -m 16M
    QEMU_NET_FLAGS = -nic user,model=e1000
    QEMU_AUDIO_FLAGS ?= -audiodev dsound,id=pcspk -machine pcspk-audiodev=pcspk
    ISO_COMMAND = powershell -ExecutionPolicy Bypass -File build_iso.ps1 -ImagePath "$(IMAGE)" -OutputPath "$(ISO)"
    INITRD_SOURCE = build_initrd.ps1
    INITRD_COMMAND = powershell -ExecutionPolicy Bypass -File build_initrd.ps1
    CLEAN_INITRD = if exist initrd.tar del /q initrd.tar
else
    SHELL := /bin/sh
    MKDIR = mkdir -p $(1)
    RM = rm -rf $(1)
    CC := gcc
    OBJCOPY := objcopy
    NASM_FMT = elf32
    FIX_PATH = $(1)
    COPY = cp
    CONCAT = cat $(1) $(2) > $(3)
    PAD_IMAGE = truncate -s 1474560 $(1)
    QEMU = qemu-system-i386
    QEMU_ISO_FLAGS = -cdrom $(ISO) -nographic
    QEMU_NET_FLAGS = -nic user,model=e1000
    QEMU_AUDIO_FLAGS ?= -audiodev pa,id=pcspk -machine pcspk-audiodev=pcspk
    INITRD_SOURCE = build_initrd.sh
    INITRD_COMMAND = bash build_initrd.sh
    CLEAN_INITRD = rm -f initrd.tar
endif

BUILD := build
DIST := dist

QEMU_DEBUG_FLAGS = -d int,guest_errors,cpu_reset -D $(call FIX_PATH,$(BUILD)/qemu.log) -debugcon file:$(call FIX_PATH,$(BUILD)/guest.log) -global isa-debugcon.iobase=0xe9 -no-reboot

BOOT_SRC := boot/boot.asm
KERNEL_ENTRY_SRC := boot/kernel.asm

BOOT_BIN := $(BUILD)/boot.bin
KERNEL_ENTRY_OBJ := $(BUILD)/kernel_entry.o
KERNEL_ELF := $(BUILD)/kernel.elf
KERNEL_BIN := $(BUILD)/kernel.bin
IMAGE := $(DIST)/mini-os.img
ISO := $(DIST)/mini-os.iso

# Discover C and ASM sources in kernel/ and subfolders
rwildcard = $(foreach d,$(wildcard $(1:=/*)),$(call rwildcard,$d,$2) $(filter $(subst *,%,$2),$d))

# Discover kernel C, ASM, and GAS files across subdirectories
C_SRCS     := $(wildcard kernel/*.c kernel/*/*.c kernel/*/*/*.c)
ASM_SRCS   := $(wildcard kernel/*.asm kernel/*/*.asm kernel/*/*/*.asm)
GAS_SRCS   := $(wildcard kernel/*.S kernel/*/*.S kernel/*/*/*.S)

# Generate object paths inside $(BUILD)/
C_OBJS     := $(patsubst kernel/%.c,$(BUILD)/%.c.o,$(C_SRCS))
ASM_OBJS   := $(patsubst kernel/%.asm,$(BUILD)/%.asm.o,$(ASM_SRCS))
GAS_OBJS   := $(patsubst kernel/%.S,$(BUILD)/%.S.o,$(GAS_SRCS))

# Combine all kernel objects
ALL_OBJS   := $(ASM_OBJS) $(GAS_OBJS) $(C_OBJS)
NASM := nasm
CFLAGS := -m32 -mno-mmx -mno-sse -mno-sse2 -ffreestanding -fno-pie -fno-pic -fno-stack-protector -c -O2 -Ikernel $(WIN_CFLAGS)

.PHONY: all clean run run-iso iso boot kernel libsys image test newlib-smoke busybox check-kernel-objects
.DEFAULT_GOAL := all

ifeq ($(OS),Windows_NT)
all:
	powershell -ExecutionPolicy Bypass -File tools/build-windows.ps1 -Target kernel
else
all: kernel
endif

$(BOOT_BIN): $(BOOT_SRC) | $(BUILD)
	$(NASM) -f bin $(BOOT_SRC) -o $(BOOT_BIN)

# Alias for manual 'make boot' calls
boot: $(BOOT_BIN)

$(BUILD):
	@$(call MKDIR,$(BUILD))

$(DIST):
	@$(call MKDIR,$(DIST))

# 2. Assemble Kernel Stage Entry
$(KERNEL_ENTRY_OBJ): $(KERNEL_ENTRY_SRC) | $(BUILD)
	$(NASM) -f $(NASM_FMT) $(KERNEL_ENTRY_SRC) -o $(KERNEL_ENTRY_OBJ)

# 3. Assemble all kernel/*.asm files
$(BUILD)/%.asm.o: kernel/%.asm | $(BUILD)
	@$(call MKDIR,$(dir $@))
	$(NASM) -f $(NASM_FMT) $< -o $@

# Make initrd_data.o depend on initrd.tar if applicable
$(BUILD)/fs/initrd_data.S.o: kernel/fs/initrd_data.S initrd.tar | $(BUILD)
	@$(call MKDIR,$(dir $@))
	$(CC) $(CFLAGS) $< -o $@

$(BUILD)/ring3-smoke: userland/Makefile userland/flat.ld userland/ring3_smoke.S | $(BUILD)
	$(MAKE) -C userland ring3-smoke

$(BUILD)/demo: userland/Makefile userland/flat.ld userland/demo.S | $(BUILD)
	$(MAKE) -C userland demo

$(BUILD)/edit: userland/Makefile userland/libsys/apps/editor.c \
                 userland/libsys/apps/editor.h \
                 userland/libsys/apps/editor_entry.c \
                 userland/libsys/apps/editor_start.S \
                 userland/libsys/apps/editor_syscall.S \
                 userland/flat.ld | $(BUILD)
	$(MAKE) -C userland edit

INITRD_OPTIONAL_APPS := $(wildcard $(BUILD)/newlib-smoke $(BUILD)/busybox)

initrd.tar: $(BUILD)/edit $(BUILD)/ring3-smoke $(BUILD)/demo $(INITRD_OPTIONAL_APPS) $(INITRD_SOURCE) music.cfg
	$(INITRD_COMMAND)

ifeq ($(OS),Windows_NT)
newlib-smoke:
	powershell -ExecutionPolicy Bypass -File tools/build-windows.ps1 -Target newlib-smoke
busybox:
	powershell -ExecutionPolicy Bypass -File tools/build-windows.ps1 -Target busybox
else
newlib-smoke:
	$(MAKE) -C userland newlib-smoke
	$(MAKE) -B initrd.tar
busybox:
	bash userland/ports/busybox/build.sh
	$(MAKE) -B initrd.tar
endif

# GCC GNU assembly (.S)
$(BUILD)/%.S.o: kernel/%.S | $(BUILD)
	@$(call MKDIR,$(dir $@))
	$(CC) $(CFLAGS) $< -o $@

# C source (.c)
$(BUILD)/%.c.o: kernel/%.c | $(BUILD)
	@$(call MKDIR,$(dir $@))
	$(CC) $(CFLAGS) $< -o $@

# Validate object uniqueness using make's parser, not a POSIX shell recipe.
# Windows uses cmd.exe as SHELL, so [ ... ] is not portable here.
ifneq ($(words $(ALL_OBJS)),$(words $(sort $(ALL_OBJS))))
$(error Error: duplicate kernel object paths in ALL_OBJS)
endif

check-kernel-objects:

# Explicitly place KERNEL_ENTRY_OBJ FIRST in the linker command line
kernel: check-kernel-objects $(KERNEL_ENTRY_OBJ) $(ALL_OBJS) | $(BUILD)
	$(CC) -m32 -nostdlib -no-pie $(WIN_LDFLAGS) -Wl,--build-id=none -Wl,-e,stage2_entry -Wl,-Map=$(BUILD)/linker.map -T linker.ld -o $(KERNEL_ELF) $(KERNEL_ENTRY_OBJ) $(ALL_OBJS)
	$(OBJCOPY) -O binary $(KERNEL_ELF) $(KERNEL_BIN)

libsys:
	$(MAKE) -C userland

ifeq ($(OS),Windows_NT)
test:
	@echo Syscall tests require a Linux 32-bit runtime.
	@exit /b 1
else
$(BUILD)/arch_context_test.o: kernel/arch_context.asm | $(BUILD)
	$(NASM) -f elf32 $< -o $@

$(BUILD)/syscall_test: tests/syscall_test.c tests/paging_test_stubs.c kernel/arch_context.asm $(BUILD)/arch_context_test.o \
                      kernel/sys/syscall.c kernel/process.c \
                      kernel/scheduler.c kernel/arch_context.c kernel/arch_context.h \
                      kernel/sys/syscall.h kernel/process.h \
                      kernel/scheduler.h kernel/fcntl.h kernel/errno.h \
                      kernel/memory_layout.h \
                      kernel/display.h kernel/fs/initrd.h kernel/fs/vfs.h \
                      kernel/keyboard.h kernel/memory.h kernel/shell.h \
                      kernel/rtc.h kernel/io.h kernel/paging.h \
                      kernel/sys/stat.h | $(BUILD)
	$(CC) -m32 -ffreestanding -fno-pie -fno-stack-protector -fno-builtin \
		-DSCHEDULER_TEST -nostdlib -static -O0 -Ikernel -Wl,-e,_start -o $@ \
		$(BUILD)/arch_context_test.o \
		kernel/sys/syscall.c kernel/process.c kernel/scheduler.c kernel/arch_context.c \
		tests/paging_test_stubs.c tests/syscall_test.c

test: $(BUILD)/syscall_test
	./$(BUILD)/syscall_test
endif

# Make image depend on the actual binary file
image: boot kernel | $(DIST)
	$(call CONCAT,$(BOOT_BIN),$(KERNEL_BIN),$(IMAGE))
	$(call PAD_IMAGE,$(IMAGE))

ifeq ($(OS),Windows_NT)
ifeq ($(WINDOWS_CROSS_BUILD),1)
iso: image | $(DIST)
	$(ISO_COMMAND)
else
iso:
	powershell -ExecutionPolicy Bypass -File tools/build-windows.ps1 -Target iso
endif
else
iso: image | $(DIST)
	@$(call MKDIR,$(BUILD)/iso_root)
	$(COPY) $(call FIX_PATH,$(IMAGE)) $(call FIX_PATH,$(BUILD)/iso_root/mini-os.img)
	xorriso -as mkisofs -b mini-os.img -o $(ISO) $(BUILD)/iso_root
endif

# Run floppy image directly
run: image
	$(QEMU) -fda $(IMAGE) $(QEMU_NET_FLAGS) $(QEMU_AUDIO_FLAGS) -nographic -serial stdio

# Run ISO image in CD-ROM mode
run-iso: iso
	$(QEMU) $(QEMU_ISO_FLAGS) $(QEMU_NET_FLAGS) $(QEMU_AUDIO_FLAGS) $(QEMU_DEBUG_FLAGS)

clean:
	$(call RM,$(BUILD))
	$(call RM,$(DIST))
	$(CLEAN_INITRD)
	$(MAKE) -C userland clean
