#include "paging.h"

#include "display.h"
#include "memory.h"
#include "memory_layout.h"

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
static uint32_t *current_page_directory;
static uintptr_t kernel_page_directory_physical;
static paging_address_space_t *active_address_space;

#define USER_DIRECTORY_INDEX (USER_APP_LOAD_BASE / PAGE_TABLE_SPAN)
#define USER_TABLE_INDEX(address) (((uint32_t)(address) >> 12) & 0x3FFu)
#define USER_REQUIRED_FLAGS (PAGING_PAGE_PRESENT | PAGING_PAGE_USER)

static int address_space_resolve_app_page(paging_address_space_t *space,
                                          uintptr_t address, int write);

static void copy_page(uint32_t *destination, const uint32_t *source) {
  for (uint32_t i = 0; i < PAGE_TABLE_ENTRIES; i++) {
    destination[i] = source[i];
  }
}

static uint32_t *address_space_table(paging_address_space_t *space) {
  if (!space || !space->user_table_frame) {
    return 0;
  }
  return (uint32_t *)space->user_table_frame;
}

static void zero_page(uint32_t *page) {
  for (uint32_t i = 0; i < PAGE_TABLE_ENTRIES; i++) {
    page[i] = 0;
  }
}

static uint32_t *page_table_for(uint32_t directory_index) {
  uint32_t entry = current_page_directory[directory_index];
  if (!(entry & PAGING_PAGE_PRESENT)) {
    return 0;
  }
  return (uint32_t *)(uintptr_t)(entry & PAGE_ADDRESS_MASK);
}

/*
 * Check every page rather than only the endpoints: a user range may cross
 * into an unmapped, supervisor-only, or read-only page in the middle.
 */
int paging_user_access_enabled(void) {
  return active_address_space != 0;
}

int paging_user_range_valid(uintptr_t address, size_t length, int write) {
  if (length == 0) {
    return 1;
  }
  if (!paging_active || !current_page_directory ||
      address == 0 || length - 1u > UINTPTR_MAX - address) {
    return 0;
  }

  uintptr_t last = address + length - 1u;
  uintptr_t page = address & ~(uintptr_t)(PAGE_SIZE - 1u);
  uintptr_t last_page = last & ~(uintptr_t)(PAGE_SIZE - 1u);

  for (;;) {
    uint32_t directory_index = (uint32_t)(page >> 22) & 0x3FFu;
    uint32_t table_index = (uint32_t)(page >> 12) & 0x3FFu;
    uint32_t directory_entry = current_page_directory[directory_index];
    if ((directory_entry & (PAGING_PAGE_PRESENT | PAGING_PAGE_USER)) !=
        (PAGING_PAGE_PRESENT | PAGING_PAGE_USER) ||
        (write && !(directory_entry & PAGING_PAGE_WRITABLE))) {
      return 0;
    }

    uint32_t *table =
        (uint32_t *)(uintptr_t)(directory_entry & PAGE_ADDRESS_MASK);
    uint32_t page_entry = table[table_index];
    if (!(page_entry & PAGING_PAGE_PRESENT) && active_address_space &&
        address_space_resolve_app_page(active_address_space, page, write)) {
      page_entry = table[table_index];
    }
    if ((page_entry & (PAGING_PAGE_PRESENT | PAGING_PAGE_USER)) !=
        (PAGING_PAGE_PRESENT | PAGING_PAGE_USER) ||
        (write && !(page_entry & PAGING_PAGE_WRITABLE))) {
      return 0;
    }

    if (page == last_page) {
      break;
    }
    page += PAGE_SIZE;
  }
  return 1;
}

int paging_copy_from_user(void *destination, uintptr_t source, size_t length) {
  if (length == 0) {
    return 0;
  }
  if (!destination || !paging_user_range_valid(source, length, 0)) {
    return -1;
  }

  uint8_t *out = (uint8_t *)destination;
  const volatile uint8_t *in = (const volatile uint8_t *)source;
  for (size_t i = 0; i < length; i++) {
    out[i] = in[i];
  }
  return 0;
}

int paging_copy_to_user(uintptr_t destination, const void *source,
                        size_t length) {
  if (length == 0) {
    return 0;
  }
  if (!source || !paging_user_range_valid(destination, length, 1)) {
    return -1;
  }

  volatile uint8_t *out = (volatile uint8_t *)destination;
  const uint8_t *in = (const uint8_t *)source;
  for (size_t i = 0; i < length; i++) {
    out[i] = in[i];
  }
  return 0;
}

int paging_copy_user_string(char *destination, uintptr_t source,
                            size_t capacity) {
  if (!destination || capacity == 0 ||
      capacity - 1u > UINTPTR_MAX - source) {
    return -1;
  }

  for (size_t i = 0; i < capacity; i++) {
    if (!paging_user_range_valid(source + i, 1, 0)) {
      return -1;
    }
    char value = *(const volatile char *)(source + i);
    destination[i] = value;
    if (value == '\0') {
      return 0;
    }
  }
  destination[capacity - 1u] = '\0';
  return -1;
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
  uint32_t directory_entry = current_page_directory[directory_index];
  uint32_t *table;

  if (!(directory_entry & PAGING_PAGE_PRESENT)) {
    uintptr_t table_frame = pmm_alloc_frame();
    if (table_frame == 0) {
      return -1;
    }
    table = (uint32_t *)table_frame;
    zero_page(table);
    current_page_directory[directory_index] =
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
    current_page_directory[directory_index] |= PAGING_PAGE_USER;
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
  kernel_page_directory_physical = directory_physical;
  current_page_directory = page_directory;
  active_address_space = 0;
  uint32_t cr0;
  __asm__ volatile("mov %0, %%cr3" : : "r"(directory_physical) : "memory");
  __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
  cr0 |= CR0_PAGING | CR0_WRITE_PROTECT;
  __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");

  paging_active = 1;
  return paging_is_enabled() ? 0 : -1;
}

int paging_address_space_create(paging_address_space_t *space) {
  if (!paging_active || active_address_space || !space ||
      !(page_directory[USER_DIRECTORY_INDEX] & PAGING_PAGE_PRESENT)) {
    return -1;
  }

  space->directory_frame = 0;
  space->user_table_frame = 0;
  space->readonly_end = USER_APP_LOAD_BASE;
  space->backing_data = 0;
  space->backing_length = 0;
  space->stack_commit_low = USER_APP_STACK_TOP;
  for (uint32_t i = 0; i < PAGING_APP_PAGE_COUNT; i++) {
    space->app_frames[i] = 0;
  }

  uintptr_t directory_frame = pmm_alloc_frame();
  if (!directory_frame) {
    return -1;
  }

  uintptr_t user_table_frame = pmm_alloc_frame();
  if (!user_table_frame) {
    pmm_free_frame(directory_frame);
    return -1;
  }

  uint32_t *directory = (uint32_t *)directory_frame;
  uint32_t *user_table = (uint32_t *)user_table_frame;
  uint32_t *kernel_user_table = page_table_for(USER_DIRECTORY_INDEX);
  if (!kernel_user_table) {
    pmm_free_frame(user_table_frame);
    pmm_free_frame(directory_frame);
    return -1;
  }

  copy_page(directory, page_directory);
  copy_page(user_table, kernel_user_table);

  /*
   * Give this address space a private copy of the 4-8 MiB page table.
   * Keep the rest of the kernel's identity mappings shared and supervisor
   * only. The application's 4-5 MiB window starts unmapped.
   */
  uintptr_t user_window_end = USER_APP_LOAD_BASE + USER_APP_MAX_SIZE;
  for (uintptr_t address = USER_APP_LOAD_BASE;
       address < user_window_end; address += PAGE_SIZE) {
    user_table[USER_TABLE_INDEX(address)] = 0;
  }

  /*
   * The stack occupies a separate high range in this same private table.
   * Clear its copied supervisor identity entries so user mode cannot access
   * those physical frames through the stack window.
   */
  for (uintptr_t address = USER_APP_STACK_GUARD_BASE;
       address < USER_APP_STACK_TOP; address += PAGE_SIZE) {
    user_table[USER_TABLE_INDEX(address)] = 0;
  }

  directory[USER_DIRECTORY_INDEX] =
      (uint32_t)user_table_frame | PAGING_PAGE_PRESENT |
      PAGING_PAGE_WRITABLE | PAGING_PAGE_USER;

  space->directory_frame = directory_frame;
  space->user_table_frame = user_table_frame;
  return 0;
}

int paging_address_space_activate(paging_address_space_t *space) {
  if (!paging_active || active_address_space || !space ||
      !space->directory_frame || !space->user_table_frame) {
    return -1;
  }

  uint32_t *directory = (uint32_t *)space->directory_frame;
  uint32_t entry = directory[USER_DIRECTORY_INDEX];
  if (!(entry & PAGING_PAGE_PRESENT) ||
      (entry & PAGE_ADDRESS_MASK) != space->user_table_frame ||
      !(entry & PAGING_PAGE_USER)) {
    return -1;
  }

  uint32_t interrupt_flags;
  __asm__ volatile("pushfl; popl %0; cli"
                   : "=r"(interrupt_flags) : : "memory");

  uint32_t directory_physical = (uint32_t)space->directory_frame;
  __asm__ volatile("mov %0, %%cr3" : : "r"(directory_physical) : "memory");
  current_page_directory = directory;
  active_address_space = space;

  __asm__ volatile("pushl %0; popfl"
                   : : "r"(interrupt_flags) : "memory", "cc");
  return 0;
}

int paging_address_space_deactivate(paging_address_space_t *space) {
  if (!paging_active || !active_address_space ||
      active_address_space != space) {
    return -1;
  }

  uint32_t interrupt_flags;
  __asm__ volatile("pushfl; popl %0; cli"
                   : "=r"(interrupt_flags) : : "memory");

  uint32_t directory_physical = (uint32_t)kernel_page_directory_physical;
  __asm__ volatile("mov %0, %%cr3" : : "r"(directory_physical) : "memory");
  current_page_directory = page_directory;
  active_address_space = 0;

  __asm__ volatile("pushl %0; popfl"
                   : : "r"(interrupt_flags) : "memory", "cc");
  return 0;
}

int paging_address_space_is_active(const paging_address_space_t *space) {
  return space && active_address_space == space;
}

void paging_address_space_destroy(paging_address_space_t *space) {
  if (!space) {
    return;
  }

  if (active_address_space == space) {
    (void)paging_address_space_deactivate(space);
  }

  /* Release every application frame owned by this address space. */
  for (uint32_t i = 0; i < PAGING_APP_PAGE_COUNT; i++) {
    if (space->app_frames[i]) {
      pmm_free_frame(space->app_frames[i]);
      space->app_frames[i] = 0;
    }
  }

  /* The dedicated stack frames are also owned and released here. */
  if (space->user_table_frame) {
    uint32_t *table = address_space_table(space);
    for (uintptr_t address = USER_APP_STACK_BASE;
         address < USER_APP_STACK_TOP; address += PAGE_SIZE) {
      uint32_t index = USER_TABLE_INDEX(address);
      uint32_t entry = table[index];
      if ((entry & (PAGING_PAGE_PRESENT | PAGING_PAGE_USER)) ==
          (PAGING_PAGE_PRESENT | PAGING_PAGE_USER)) {
        pmm_free_frame(entry & PAGE_ADDRESS_MASK);
        table[index] = 0;
      }
    }
    pmm_free_frame(space->user_table_frame);
  }
  if (space->directory_frame) {
    pmm_free_frame(space->directory_frame);
  }
  space->directory_frame = 0;
  space->user_table_frame = 0;
}

int paging_address_space_create_user_stack(paging_address_space_t *space,
                                           uintptr_t *stack_top) {
  if (!space || !space->directory_frame || !space->user_table_frame ||
      !stack_top) {
    return -1;
  }

  uint32_t *table = address_space_table(space);
  const uintptr_t page_count = USER_APP_STACK_INITIAL_SIZE / PAGE_SIZE;
  for (uintptr_t address = USER_APP_STACK_INITIAL_BASE;
       address < USER_APP_STACK_TOP; address += PAGE_SIZE) {
    if (table[USER_TABLE_INDEX(address)] & PAGING_PAGE_PRESENT) {
      return -1;
    }
  }

  uintptr_t mapped = 0;
  for (; mapped < page_count; mapped++) {
    uintptr_t address = USER_APP_STACK_INITIAL_BASE + mapped * PAGE_SIZE;
    uintptr_t frame = pmm_alloc_frame();
    if (!frame) break;
    zero_page((uint32_t *)frame);
    table[USER_TABLE_INDEX(address)] =
        (uint32_t)frame | USER_REQUIRED_FLAGS | PAGING_PAGE_WRITABLE;
  }

  if (mapped != page_count) {
    while (mapped > 0) {
      mapped--;
      uintptr_t address = USER_APP_STACK_INITIAL_BASE + mapped * PAGE_SIZE;
      uint32_t index = USER_TABLE_INDEX(address);
      uintptr_t frame = table[index] & PAGE_ADDRESS_MASK;
      table[index] = 0;
      pmm_free_frame(frame);
    }
    return -1;
  }

  space->stack_commit_low = USER_APP_STACK_INITIAL_BASE;
  *stack_top = USER_APP_STACK_TOP;
  return 0;
}

int paging_address_space_map(paging_address_space_t *space,
                             uintptr_t virtual_address,
                             uintptr_t physical_address, uint32_t flags) {
  if (!space || !space->directory_frame || !space->user_table_frame ||
      (virtual_address & (PAGE_SIZE - 1u)) != 0 ||
      (physical_address & (PAGE_SIZE - 1u)) != 0 ||
      (physical_address & ~(uintptr_t)PAGE_ADDRESS_MASK) != 0 ||
      virtual_address < USER_APP_LOAD_BASE ||
      virtual_address >= USER_APP_LOAD_BASE + USER_APP_MAX_SIZE ||
      (flags & USER_REQUIRED_FLAGS) != USER_REQUIRED_FLAGS ||
      (flags & ~PAGING_PAGE_FLAGS) != 0) {
    return -1;
  }

  uint32_t *table = address_space_table(space);
  uint32_t index = USER_TABLE_INDEX(virtual_address);
  if (table[index] & PAGING_PAGE_PRESENT) {
    return -1;
  }

  table[index] = (uint32_t)physical_address | flags;
  if (active_address_space == space) {
    __asm__ volatile("invlpg (%0)" : : "r"(virtual_address) : "memory");
  }
  return 0;
}

int paging_address_space_unmap(paging_address_space_t *space,
                               uintptr_t virtual_address) {
  if (!space || !space->directory_frame || !space->user_table_frame ||
      (virtual_address & (PAGE_SIZE - 1u)) != 0 ||
      virtual_address < USER_APP_LOAD_BASE ||
      virtual_address >= USER_APP_LOAD_BASE + USER_APP_MAX_SIZE) {
    return -1;
  }

  uint32_t *table = address_space_table(space);
  uint32_t index = USER_TABLE_INDEX(virtual_address);
  if (!(table[index] & PAGING_PAGE_PRESENT)) {
    return -1;
  }

  table[index] = 0;
  if (active_address_space == space) {
    __asm__ volatile("invlpg (%0)" : : "r"(virtual_address) : "memory");
  }

  uint32_t app_index =
      (uint32_t)((virtual_address - USER_APP_LOAD_BASE) / PAGE_SIZE);
  if (app_index < PAGING_APP_PAGE_COUNT && space->app_frames[app_index]) {
    pmm_free_frame(space->app_frames[app_index]);
    space->app_frames[app_index] = 0;
  }
  return 0;
}


int paging_address_space_set_readonly_end(paging_address_space_t *space,
                                          uintptr_t readonly_end) {
  if (!space || !space->directory_frame || active_address_space == space ||
      readonly_end < USER_APP_LOAD_BASE ||
      readonly_end > USER_APP_LOAD_BASE + USER_APP_MAX_SIZE ||
      (readonly_end & (PAGE_SIZE - 1u)) != 0) {
    return -1;
  }
  space->readonly_end = readonly_end;
  return 0;
}

int paging_address_space_set_backing(paging_address_space_t *space,
                                     const uint8_t *data, uint32_t length) {
  if (!space || !space->directory_frame || active_address_space == space ||
      !data || length == 0 || length > USER_APP_MAX_SIZE) {
    return -1;
  }
  space->backing_data = data;
  space->backing_length = length;
  return 0;
}

int paging_address_space_allocate_page(paging_address_space_t *space,
                                       uintptr_t virtual_address,
                                       uint32_t flags,
                                       uintptr_t *physical_address) {
  if (!space || !space->directory_frame || !space->user_table_frame ||
      virtual_address < USER_APP_LOAD_BASE ||
      virtual_address >= USER_APP_LOAD_BASE + USER_APP_MAX_SIZE ||
      (virtual_address & (PAGE_SIZE - 1u)) != 0 ||
      (flags & USER_REQUIRED_FLAGS) != USER_REQUIRED_FLAGS ||
      (flags & ~PAGING_PAGE_FLAGS) != 0) {
    return -1;
  }

  uint32_t app_index =
      (uint32_t)((virtual_address - USER_APP_LOAD_BASE) / PAGE_SIZE);
  if (app_index >= PAGING_APP_PAGE_COUNT || space->app_frames[app_index]) {
    return -1;
  }

  uintptr_t frame = pmm_alloc_frame();
  if (!frame) {
    return -1;
  }
  zero_page((uint32_t *)frame);
  if (paging_address_space_map(space, virtual_address, frame, flags) != 0) {
    pmm_free_frame(frame);
    return -1;
  }

  space->app_frames[app_index] = frame;
  if (physical_address) {
    *physical_address = frame;
  }
  return 0;
}


static int address_space_resolve_app_page(paging_address_space_t *space,
                                          uintptr_t address, int write) {
  if (!space || !paging_address_space_is_active(space) ||
      address < USER_APP_LOAD_BASE ||
      address >= USER_APP_LOAD_BASE + USER_APP_MAX_SIZE) {
    return 0;
  }

  uintptr_t page = address & ~(uintptr_t)(PAGE_SIZE - 1u);
  uint32_t flags = USER_REQUIRED_FLAGS;
  if (page >= space->readonly_end) {
    flags |= PAGING_PAGE_WRITABLE;
  } else if (write) {
    return 0;
  }

  uintptr_t physical = 0;
  if (paging_address_space_allocate_page(space, page, flags, &physical) != 0) {
    return 0;
  }

  /* File-backed text/data is copied only when its virtual page is touched. */
  uintptr_t offset = page - USER_APP_LOAD_BASE;
  if (space->backing_data && offset < space->backing_length) {
    uintptr_t remaining = (uintptr_t)space->backing_length - offset;
    uintptr_t bytes = remaining < PAGE_SIZE ? remaining : PAGE_SIZE;
    uint8_t *destination = (uint8_t *)physical;
    const uint8_t *source = space->backing_data + offset;
    for (uintptr_t i = 0; i < bytes; i++) {
      destination[i] = source[i];
    }
  }
  return 1;
}

int paging_address_space_resolve_fault(uint32_t error_code,
                                       uintptr_t user_stack_pointer) {
  uint32_t address;
  __asm__ volatile("mov %%cr2, %0" : "=r"(address));
  if ((error_code & 0x5u) != 0x4u || !active_address_space) return 0;

  if (address >= USER_APP_LOAD_BASE &&
      address < USER_APP_LOAD_BASE + USER_APP_MAX_SIZE) {
    return address_space_resolve_app_page(
        active_address_space, address, (error_code & 0x2u) != 0);
  }

  /* Grow only the adjacent page and only for a fault within 32 bytes of ESP. */
  uintptr_t fault = (uintptr_t)address;
  uintptr_t page = fault & ~(uintptr_t)(PAGE_SIZE - 1u);
  if (page < USER_APP_STACK_BASE || page >= USER_APP_STACK_TOP ||
      page + PAGE_SIZE != active_address_space->stack_commit_low ||
      (fault > user_stack_pointer
           ? fault - user_stack_pointer
           : user_stack_pointer - fault) > 32u) {
    return 0;
  }

  uintptr_t frame = pmm_alloc_frame();
  if (!frame) return 0;
  zero_page((uint32_t *)frame);
  uint32_t *table = address_space_table(active_address_space);
  uint32_t index = USER_TABLE_INDEX(page);
  if (table[index] & PAGING_PAGE_PRESENT) {
    pmm_free_frame(frame);
    return 0;
  }
  table[index] =
      (uint32_t)frame | USER_REQUIRED_FLAGS | PAGING_PAGE_WRITABLE;
  active_address_space->stack_commit_low = page;
  __asm__ volatile("invlpg (%0)" : : "r"(page) : "memory");
  return 1;
}

int paging_address_space_get_mapping(paging_address_space_t *space,
                                     uintptr_t virtual_address,
                                     uintptr_t *physical_address,
                                     uint32_t *flags) {
  int in_application =
      virtual_address >= USER_APP_LOAD_BASE &&
      virtual_address < USER_APP_LOAD_BASE + USER_APP_MAX_SIZE;
  int in_stack = virtual_address >= USER_APP_STACK_BASE &&
                 virtual_address < USER_APP_STACK_TOP;
  if (!space || !space->directory_frame || !space->user_table_frame ||
      (!in_application && !in_stack)) {
    return -1;
  }

  uint32_t *table = address_space_table(space);
  uint32_t index = USER_TABLE_INDEX(virtual_address);
  uint32_t entry = table[index];
  if (!(entry & PAGING_PAGE_PRESENT)) {
    return -1;
  }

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
