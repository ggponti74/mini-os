#include "paging.h"

#include "display.h"
#include "memory.h"

#define PAGE_DIRECTORY_ENTRIES 1024u
#define PAGE_TABLE_ENTRIES 1024u
#define PAGE_TABLE_SPAN (PAGE_SIZE * PAGE_TABLE_ENTRIES)
#define INITIAL_IDENTITY_TABLES 4u
#define INITIAL_IDENTITY_SIZE (PAGE_TABLE_SPAN * INITIAL_IDENTITY_TABLES)
#define PAGE_ADDRESS_MASK 0xFFFFF000u
#define CR0_WRITE_PROTECT 0x00010000u
#define CR0_PAGING 0x80000000u

/*
 * These bootstrap tables live in the kernel image, so the PMM already
 * considers their frames reserved. Additional page tables come from PMM.
 */
static uint32_t page_directory[PAGE_DIRECTORY_ENTRIES]
    __attribute__((aligned(PAGE_SIZE)));
static uint32_t identity_page_tables[INITIAL_IDENTITY_TABLES]
                                    [PAGE_TABLE_ENTRIES]
    __attribute__((aligned(PAGE_SIZE)));

static int paging_active;

static void zero_page(uint32_t *page) {
  for (uint32_t i = 0; i < PAGE_TABLE_ENTRIES; i++) {
    page[i] = 0;
  }
}

static uint32_t *page_table_for(uint32_t directory_index) {
  uint32_t entry = page_directory[directory_index];
  if (!(entry & PAGING_PAGE_PRESENT)) {
    return 0;
  }
  return (uint32_t *)(uintptr_t)(entry & PAGE_ADDRESS_MASK);
}

int paging_map_page(uintptr_t virtual_address, uintptr_t physical_address,
                    uint32_t flags) {
  if ((virtual_address & (PAGE_SIZE - 1u)) != 0 ||
      (physical_address & (PAGE_SIZE - 1u)) != 0 ||
      (physical_address & ~(uintptr_t)PAGE_ADDRESS_MASK) != 0 ||
      !(flags & PAGING_PAGE_PRESENT) ||
      (flags & ~PAGING_PAGE_FLAGS) != 0) {
    return -1;
  }

  uint32_t directory_index =
      (uint32_t)(virtual_address >> 22) & 0x3FFu;
  uint32_t table_index = (uint32_t)(virtual_address >> 12) & 0x3FFu;
  uint32_t directory_entry = page_directory[directory_index];
  uint32_t *table;

  if (!(directory_entry & PAGING_PAGE_PRESENT)) {
    uintptr_t table_frame = pmm_alloc_frame();
    if (table_frame == 0) {
      return -1;
    }
    table = (uint32_t *)table_frame;
    zero_page(table);
    page_directory[directory_index] =
        (uint32_t)table_frame | PAGING_PAGE_PRESENT |
        PAGING_PAGE_WRITABLE;
  } else {
    table = (uint32_t *)(uintptr_t)(directory_entry & PAGE_ADDRESS_MASK);
  }

  if (table[table_index] & PAGING_PAGE_PRESENT) {
    return -1;
  }

  table[table_index] = (uint32_t)physical_address | flags;
  if (flags & PAGING_PAGE_USER) {
    page_directory[directory_index] |= PAGING_PAGE_USER;
  }

  if (paging_active) {
    __asm__ volatile("invlpg (%0)" : : "r"(virtual_address) : "memory");
  }
  return 0;
}

int paging_unmap_page(uintptr_t virtual_address) {
  if ((virtual_address & (PAGE_SIZE - 1u)) != 0) {
    return -1;
  }

  uint32_t directory_index =
      (uint32_t)(virtual_address >> 22) & 0x3FFu;
  uint32_t table_index = (uint32_t)(virtual_address >> 12) & 0x3FFu;
  uint32_t *table = page_table_for(directory_index);
  if (!table || !(table[table_index] & PAGING_PAGE_PRESENT)) {
    return -1;
  }

  table[table_index] = 0;
  if (paging_active) {
    __asm__ volatile("invlpg (%0)" : : "r"(virtual_address) : "memory");
  }
  return 0;
}

int paging_get_mapping(uintptr_t virtual_address, uintptr_t *physical_address,
                       uint32_t *flags) {
  uint32_t directory_index =
      (uint32_t)(virtual_address >> 22) & 0x3FFu;
  uint32_t table_index = (uint32_t)(virtual_address >> 12) & 0x3FFu;
  uint32_t *table = page_table_for(directory_index);
  if (!table || !(table[table_index] & PAGING_PAGE_PRESENT)) {
    return -1;
  }

  uint32_t entry = table[table_index];
  if (physical_address) {
    *physical_address =
        (uintptr_t)(entry & PAGE_ADDRESS_MASK) |
        (virtual_address & (PAGE_SIZE - 1u));
  }
  if (flags) {
    *flags = entry & PAGING_PAGE_FLAGS;
  }
  return 0;
}

int paging_is_enabled(void) {
  uint32_t cr0;
  __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
  return (cr0 & CR0_PAGING) != 0;
}

int paging_init(uintptr_t ram_size) {
  if (ram_size == 0 || ram_size > INITIAL_IDENTITY_SIZE ||
      (ram_size & (PAGE_SIZE - 1u)) != 0) {
    return -1;
  }

  for (uint32_t i = 0; i < PAGE_DIRECTORY_ENTRIES; i++) {
    page_directory[i] = 0;
  }
  for (uint32_t i = 0; i < INITIAL_IDENTITY_TABLES; i++) {
    zero_page(identity_page_tables[i]);
  }

  uint32_t page_count = (uint32_t)(ram_size / PAGE_SIZE);
  for (uint32_t page = 1; page < page_count; page++) {
    uint32_t directory_index = page / PAGE_TABLE_ENTRIES;
    uint32_t table_index = page % PAGE_TABLE_ENTRIES;
    identity_page_tables[directory_index][table_index] =
        (page * PAGE_SIZE) | PAGING_PAGE_PRESENT | PAGING_PAGE_WRITABLE;
  }

  uint32_t table_count =
      (page_count + PAGE_TABLE_ENTRIES - 1u) / PAGE_TABLE_ENTRIES;
  for (uint32_t i = 0; i < table_count; i++) {
    page_directory[i] =
        (uint32_t)(uintptr_t)identity_page_tables[i] |
        PAGING_PAGE_PRESENT | PAGING_PAGE_WRITABLE;
  }

  uint32_t directory_physical = (uint32_t)(uintptr_t)page_directory;
  uint32_t cr0;
  __asm__ volatile("mov %0, %%cr3" : : "r"(directory_physical) : "memory");
  __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
  cr0 |= CR0_PAGING | CR0_WRITE_PROTECT;
  __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");

  paging_active = 1;
  return paging_is_enabled() ? 0 : -1;
}

void page_fault_handler(uint32_t error_code) {
  uint32_t fault_address;
  __asm__ volatile("mov %%cr2, %0" : "=r"(fault_address));

  kprint_color("\nFATAL PAGE FAULT\nAddress: ", COLOR_DEFAULT);
  print_hex32(fault_address);
  kprint_color("\nError: ", COLOR_DEFAULT);
  print_hex32(error_code);
  kprint_color("\n", COLOR_DEFAULT);

  for (;;) {
    __asm__ volatile("cli; hlt");
  }
}
