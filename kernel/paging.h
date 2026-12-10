#ifndef PAGING_H
#define PAGING_H

#include <stdint.h>

#define PAGING_PAGE_PRESENT  0x001u
#define PAGING_PAGE_WRITABLE 0x002u
#define PAGING_PAGE_USER     0x004u
#define PAGING_PAGE_FLAGS    0xFFFu

/*
 * An inactive address space owns its page directory and one private page
 * table covering USER_APP_LOAD_BASE..USER_APP_LOAD_BASE+USER_APP_MAX_SIZE.
 * Kernel page tables are shared and remain supervisor-only.
 *
 * Initialize instances to {0}; the structure is caller-owned and can live
 * in a process descriptor without requiring a heap allocation here.
 */
typedef struct paging_address_space {
    uintptr_t directory_frame;
    uintptr_t user_table_frame;
} paging_address_space_t;

/*
 * Enable 32-bit non-PAE paging with a supervisor-only identity map of the
 * configured physical RAM. Page zero is deliberately left unmapped.
 */
int paging_init(uintptr_t ram_size);

/*
 * Map or unmap one page in the active kernel address space. Addresses must
 * be page aligned. A new page table is allocated from the PMM when needed.
 */
int paging_map_page(uintptr_t virtual_address, uintptr_t physical_address,
                    uint32_t flags);
int paging_unmap_page(uintptr_t virtual_address);

/* Return the mapped physical address, including the page offset. */
int paging_get_mapping(uintptr_t virtual_address, uintptr_t *physical_address,
                       uint32_t *flags);
int paging_is_enabled(void);

/*
 * Construct/destroy an inactive address space. The application window starts
 * unmapped and accepts only user-accessible mappings. Mapped physical frames
 * remain caller-owned and are not freed by destroy/unmap.
 *
 * Address-space activation is deliberately not exposed yet: the current
 * kernel identity map overlaps this window, so switching safely requires a
 * separate kernel mapping strategy first.
 */
int paging_address_space_create(paging_address_space_t *space);
void paging_address_space_destroy(paging_address_space_t *space);
int paging_address_space_map(paging_address_space_t *space,
                             uintptr_t virtual_address,
                             uintptr_t physical_address, uint32_t flags);
int paging_address_space_unmap(paging_address_space_t *space,
                               uintptr_t virtual_address);
int paging_address_space_get_mapping(paging_address_space_t *space,
                                     uintptr_t virtual_address,
                                     uintptr_t *physical_address,
                                     uint32_t *flags);

/* Called by the x86 page-fault interrupt stub; does not return. */
void page_fault_handler(uint32_t error_code)
    __attribute__((noreturn));

#endif
