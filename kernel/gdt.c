#include "gdt.h"

#include "memory_layout.h"

typedef struct __attribute__((packed)) {
  uint16_t limit;
  uint32_t base;
} gdt_pointer_t;

typedef struct __attribute__((packed)) {
  uint32_t previous;
  uint32_t esp0;
  uint32_t ss0;
  uint32_t esp1;
  uint32_t ss1;
  uint32_t esp2;
  uint32_t ss2;
  uint32_t cr3;
  uint32_t eip;
  uint32_t eflags;
  uint32_t eax;
  uint32_t ecx;
  uint32_t edx;
  uint32_t ebx;
  uint32_t esp;
  uint32_t ebp;
  uint32_t esi;
  uint32_t edi;
  uint32_t es;
  uint32_t cs;
  uint32_t ss;
  uint32_t ds;
  uint32_t fs;
  uint32_t gs;
  uint32_t ldt;
  uint16_t trap;
  uint16_t iomap_base;
} tss32_t;

static uint64_t gdt[6] __attribute__((aligned(8)));
static tss32_t kernel_tss;
static gdt_pointer_t gdt_pointer;

extern void gdt_load(const gdt_pointer_t *pointer);

static void gdt_set_entry(uint32_t index, uint32_t base, uint32_t limit,
                          uint8_t access, uint8_t granularity) {
  gdt[index] = (uint64_t)(limit & 0xFFFFu) |
               ((uint64_t)(base & 0xFFFFu) << 16) |
               ((uint64_t)((base >> 16) & 0xFFu) << 32) |
               ((uint64_t)access << 40) |
               ((uint64_t)((granularity & 0xF0u) |
                           ((limit >> 16) & 0x0Fu)) << 48) |
               ((uint64_t)((base >> 24) & 0xFFu) << 56);
}

void gdt_set_kernel_stack(uintptr_t stack_top) {
  kernel_tss.esp0 = (uint32_t)stack_top;
  kernel_tss.ss0 = GDT_KERNEL_DATA_SELECTOR;
}

void gdt_init(void) {
  for (uint32_t i = 0; i < sizeof(kernel_tss); i++) {
    ((uint8_t *)&kernel_tss)[i] = 0;
  }

  /* Flat 4 GiB kernel and user segments; user selectors carry RPL 3. */
  gdt_set_entry(0, 0, 0, 0, 0);
  gdt_set_entry(1, 0, 0xFFFFFu, 0x9Au, 0xCFu);
  gdt_set_entry(2, 0, 0xFFFFFu, 0x92u, 0xCFu);
  gdt_set_entry(3, 0, 0xFFFFFu, 0xFAu, 0xCFu);
  gdt_set_entry(4, 0, 0xFFFFFu, 0xF2u, 0xCFu);

  gdt_set_kernel_stack(KERNEL_STACK_TOP);
  kernel_tss.iomap_base = sizeof(kernel_tss);
  gdt_set_entry(5, (uint32_t)(uintptr_t)&kernel_tss,
                sizeof(kernel_tss) - 1u, 0x89u, 0x00u);

  gdt_pointer.limit = sizeof(gdt) - 1u;
  gdt_pointer.base = (uint32_t)(uintptr_t)gdt;
  gdt_load(&gdt_pointer);

  uint16_t selector = GDT_TSS_SELECTOR;
  __asm__ volatile("ltr %0" : : "r"(selector) : "memory");
}
