#include <kernel/internal.h>

spinlock_t temp_lock = 0;
uint64_t temp_bitmap[TEMP_PAGES_COUNT / 64] = {0};

// -------------------------
//           VMM
// -------------------------

void* temp_map(uint64_t phys_addr) {
    kassert(KGUARD_DETECT, "Unaligned physical address in temp_map",
            (phys_addr & (PAGE_SIZE - 1)) != 0, phys_addr);
    uint64_t irq = hal_irq_save();
    spinlock_acquire(&temp_lock);

    int bit = -1;
    for (int i = 0; i < (TEMP_PAGES_COUNT / 64); i++) {
        if (temp_bitmap[i] != 0xFFFFFFFFFFFFFFFFULL) {
            int local_bit = __builtin_ctzll(~temp_bitmap[i]);
            temp_bitmap[i] |= (1ULL << local_bit);
            bit = i * 64 + local_bit;
            break;
        }
    }

    spinlock_release(&temp_lock);
    hal_irq_restore(irq);

    kassert(MEMORY_ERROR, "Out of temporary mapping slots", bit == -1, phys_addr, TEMP_PAGES_COUNT);

    uint64_t virt_addr = TEMP_PAGE_VIRT + (bit * 4096ULL);

    hal_map_page(virt_addr, phys_addr, 0x3);

    return (void*)virt_addr;
}

void temp_unmap(void* virt_ptr) {
    uint64_t virt_addr = (uint64_t)virt_ptr;
    kassert(KGUARD_DETECT, "Invalid temporary mapping release",
            !virt_ptr || virt_addr < TEMP_PAGE_VIRT ||
            virt_addr >= TEMP_PAGE_VIRT + (TEMP_PAGES_COUNT * PAGE_SIZE) ||
            ((virt_addr - TEMP_PAGE_VIRT) & (PAGE_SIZE - 1)) != 0,
            virt_ptr, TEMP_PAGE_VIRT, TEMP_PAGES_COUNT);

    int bit = (virt_addr - TEMP_PAGE_VIRT) / PAGE_SIZE;
    uint64_t irq = hal_irq_save();
    spinlock_acquire(&temp_lock);
    uint64_t mask = 1ULL << (bit % 64);
    kassert(KGUARD_DETECT, "Temporary mapping slot released twice",
            !(temp_bitmap[bit / 64] & mask), virt_ptr, bit);
    hal_unmap_page(virt_addr);
    temp_bitmap[bit / 64] &= ~mask;
    spinlock_release(&temp_lock);
    hal_irq_restore(irq);
}

void process_map_memory(process_t* proc, uint64_t virt, uint64_t size) {
    uint64_t old_space = hal_get_current_address_space();

    hal_set_current_address_space((uint64_t)proc->page_directory);

    uint64_t mapped_pages = 0;
    for (uint64_t i = 0; i < size; i += PAGE_SIZE) {
        uint64_t phys = pmm_alloc_block();
        if (!phys) {
            for (uint64_t j = 0; j < mapped_pages; j++) {
                uint64_t page_virt = virt + j * PAGE_SIZE;
                uint64_t allocated_phys = hal_get_phys((uint64_t)proc->page_directory, page_virt);
                hal_unmap_page(page_virt);
                if (allocated_phys) pmm_free_block(allocated_phys);
            }
            hal_set_current_address_space(old_space);
            return;
        }
        hal_map_page(virt + i, phys, 0x7);
        mapped_pages++;
    }

    hal_set_current_address_space(old_space);
}