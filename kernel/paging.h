#ifndef PAGING_H
#define PAGING_H

#include <stdint.h>

#define PAGING_PAGE_PRESENT  0x001u
#define PAGING_PAGE_WRITABLE 0x002u
#define PAGING_PAGE_USER     0x004u
#define PAGING_PAGE_FLAGS    0xFFFu

/*
 * Enable 32-bit non-PAE paging with a supervisor-only identity map of the
 * configured physical RAM. Page zero is deliberately left unmapped.
 */
int paging_init(uintptr_t ram_size);

/*
 * Map or unmap one 4 KiB page. Addresses must be page aligned. A new page
 * table is allocated from the PMM when the virtual address needs one.
 * Mapping flags use PAGING_PAGE_*; PRESENT is required by paging_map_page.
 */
int paging_map_page(uintptr_t virtual_address, uintptr_t physical_address,
                    uint32_t flags);
int paging_unmap_page(uintptr_t virtual_address);

/* Return the mapped physical address, including the page offset. */
int paging_get_mapping(uintptr_t virtual_address, uintptr_t *physical_address,
                       uint32_t *flags);
int paging_is_enabled(void);

/* Called by the x86 page-fault interrupt stub; does not return. */
void page_fault_handler(uint32_t error_code)
    __attribute__((noreturn));

#endif
