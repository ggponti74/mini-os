#ifndef PAGING_H
#define PAGING_H

#include <stddef.h>
#include <stdint.h>

#define PAGING_PAGE_PRESENT  0x001u
#define PAGING_PAGE_WRITABLE 0x002u
#define PAGING_PAGE_USER     0x004u
#define PAGING_PAGE_FLAGS    0xFFFu
#define PAGING_APP_PAGE_COUNT 256u

/*
 * An inactive address space owns its page directory and a private page table
 * for the 4-8 MiB window. Application and dedicated stack mappings are
 * user-accessible; all other copied identity mappings remain supervisor-only.
 *
 * Initialize instances to {0}; the structure is caller-owned and can live
 * in a process descriptor without requiring a heap allocation here.
 */
typedef struct paging_address_space {
    uintptr_t directory_frame;
    uintptr_t user_table_frame;
    uintptr_t readonly_end;
    const uint8_t *backing_data;
    uint32_t backing_length;
    uintptr_t stack_commit_low;
    /* Physical application frames indexed by virtual page; zero means absent. */
    uintptr_t app_frames[PAGING_APP_PAGE_COUNT];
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
 * Validate and copy application memory in the currently active address space.
 * A zero-length range is valid. Non-empty ranges must consist entirely of
 * present user pages; destination ranges additionally require writable pages.
 * Copy routines return 0 on success and -1 for an invalid user range.
 */
int paging_user_access_enabled(void);
int paging_user_range_valid(uintptr_t address, size_t length, int write);
int paging_copy_from_user(void *destination, uintptr_t source, size_t length);
int paging_copy_to_user(uintptr_t destination, const void *source,
                        size_t length);
int paging_copy_user_string(char *destination, uintptr_t source,
                            size_t capacity);

/*
 * Construct/destroy an address space. Its application and dedicated stack
 * windows start unmapped; application mappings accept only user pages.
 * Explicitly supplied application frames remain caller-owned; frames created
 * by paging_address_space_allocate_page are owned and released by destroy.
 * The dedicated stack allocator owns its frames and destroy releases them.
 *
 * The kernel identity map is retained in every directory. Only the private
 * 4-8 MiB page table is copied, keeping kernel identity mappings supervisor-
 * only while allowing isolated application and stack pages.
 */
int paging_address_space_create(paging_address_space_t *space);
/* Activate one address space, or restore the kernel page directory. */
int paging_address_space_activate(paging_address_space_t *space);
int paging_address_space_deactivate(paging_address_space_t *space);
int paging_address_space_is_active(const paging_address_space_t *space);
void paging_address_space_destroy(paging_address_space_t *space);
/*
 * Allocate the initial 64 KiB of the bounded stack in the reserved high
 * window. Lower pages grow on demand; a guard page remains below the limit.
 * Returns the exclusive upper bound through stack_top. Stack frames are
 * owned by the address space and released by destroy.
 */
int paging_address_space_create_user_stack(paging_address_space_t *space,
                                           uintptr_t *stack_top);
int paging_address_space_set_readonly_end(paging_address_space_t *space,
                                          uintptr_t readonly_end);
int paging_address_space_set_backing(paging_address_space_t *space,
                                     const uint8_t *data, uint32_t length);
int paging_address_space_resolve_fault(uint32_t error_code,
                                       uintptr_t user_stack_pointer);
int paging_address_space_allocate_page(paging_address_space_t *space,
                                       uintptr_t virtual_address,
                                       uint32_t flags,
                                       uintptr_t *physical_address);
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
