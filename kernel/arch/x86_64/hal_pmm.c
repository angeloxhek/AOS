#include <arch/hal_arch.h>

extern uint64_t pmm_alloc_block(void);
extern void pmm_free_block(uint64_t p_addr);
extern void* temp_map(uint64_t phys);
extern void temp_unmap(void* virt);
extern void* kernel_memcpy(void* dest, const void* src, size_t n);
extern void* kernel_memset(void* ptr, int value, size_t n);
extern void kernel_error_ex(uint64_t code, const char* msg, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4);
extern thread_t* current_thread;

#define GET_PHYS_ADDR(entry) ((entry) & 0x000FFFFFFFFFF000)

static void copy_data_page(uint64_t src_phys, uint64_t dst_phys) {
    void* src = temp_map(src_phys);
    void* dst = temp_map(dst_phys);
    kernel_memcpy(dst, src, 4096);
    temp_unmap(src);
    temp_unmap(dst);
}

static void copy_table_recursive(uint64_t* src_table, uint64_t* dst_table, int level, uint64_t* dst_pml4) {
    for (int i = 0; i < 512; i++) {
        if (!(src_table[i] & 0x1)) continue;

        uint64_t flags = src_table[i] & (0xFFFULL | (1ULL << 63));

        if (level == 2 && (src_table[i] & (1ULL << 7))) {
            // 1 ГБ-страница не может быть разобрана как таблица страниц;
            // копирование такой страницы требует выделения 1 ГБ непрерывной
            // памяти, поэтому оставляем запись не заданной.
            continue;
        }

        if (level > 0) {
            uint64_t phys_next = pmm_alloc_block();
            if (unlikely(!phys_next)) {
				kernel_error_ex(0x5, "PMM OOM copying page table", level, i, 0, 0);
				continue;
			}
            uint64_t* src_next = (uint64_t*)temp_map(GET_PHYS_ADDR(src_table[i]));
            uint64_t* dst_next = (uint64_t*)temp_map(phys_next);
            // Новая таблица должна начинаться с нулей: PMM возвращает
            // память с произвольным содержимым.
            kernel_memset(dst_next, 0, 4096);
            dst_table[i] = phys_next | flags;
            
            copy_table_recursive(src_next, dst_next, level - 1, dst_pml4);
            
            temp_unmap(src_next);
            temp_unmap(dst_next);
        } else {
            uint64_t src_data_phys = GET_PHYS_ADDR(src_table[i]);
            
            if (flags & PAGE_SHARED) {
                dst_table[i] = src_data_phys | flags;
            } else {
                uint64_t dst_data_phys = pmm_alloc_block();
				if (unlikely(!dst_data_phys)) {
					kernel_error_ex(0x5, "PMM OOM copying data page", src_data_phys, 0, 0, 0);
					continue;
				}
                dst_table[i] = dst_data_phys | flags;
                copy_data_page(src_data_phys, dst_data_phys);
            }
        }
    }
}

void hal_copy_address_space(uint64_t* src_pml4_phys, uint64_t* dst_pml4_phys) {
    uint64_t* src_pml4_virt = (uint64_t*)temp_map((uint64_t)src_pml4_phys);
    uint64_t* dst_pml4_virt = (uint64_t*)temp_map((uint64_t)dst_pml4_phys);

    for (int i = 0; i < 256; i++) {
        if (!(src_pml4_virt[i] & 0x1)) continue;

        uint64_t pdpt_phys = pmm_alloc_block();
		if (unlikely(!pdpt_phys)) {
			kernel_error_ex(0x5, "PMM OOM copying PDPT", i, 0, 0, 0);
		}
        uint64_t flags = src_pml4_virt[i] & 0xFFF;
        dst_pml4_virt[i] = pdpt_phys | flags;

        uint64_t* src_pdpt = (uint64_t*)temp_map(GET_PHYS_ADDR(src_pml4_virt[i]));
        uint64_t* dst_pdpt = (uint64_t*)temp_map(pdpt_phys);

        copy_table_recursive(src_pdpt, dst_pdpt, 2, (uint64_t*)dst_pml4_phys);

        temp_unmap(src_pdpt);
        temp_unmap(dst_pdpt);
    }

    temp_unmap(src_pml4_virt);
    temp_unmap(dst_pml4_virt);
}

static void destroy_pt(uint64_t pt_phys) {
    uint64_t* pt_virt = (uint64_t*)temp_map(pt_phys);
    for (int i = 0; i < 512; i++) {
        if (pt_virt[i] & 0x1) {
            if (!(pt_virt[i] & PAGE_SHARED)) {
                uint64_t page_phys = GET_PHYS_ADDR(pt_virt[i]);
                pmm_free_block(page_phys);
            }
        }
    }
    temp_unmap(pt_virt);
    pmm_free_block(pt_phys);
}

static void destroy_pd(uint64_t pd_phys) {
    uint64_t* pd_virt = (uint64_t*)temp_map(pd_phys);
    for (int i = 0; i < 512; i++) {
        if (pd_virt[i] & 0x1) {
            if (!(pd_virt[i] & (1 << 7))) {
                destroy_pt(GET_PHYS_ADDR(pd_virt[i]));
            } else {
                pmm_free_block(GET_PHYS_ADDR(pd_virt[i]));
            }
        }
    }
    temp_unmap(pd_virt);
    pmm_free_block(pd_phys);
}

static void destroy_pdpt(uint64_t pdpt_phys) {
    uint64_t* pdpt_virt = (uint64_t*)temp_map(pdpt_phys);
    for (int i = 0; i < 512; i++) {
        if (pdpt_virt[i] & 0x1) {
            if (pdpt_virt[i] & (1ULL << 7)) {
                // 1 ГБ-страница: освобождаем саму страницу, а не её содержимое.
                pmm_free_block(GET_PHYS_ADDR(pdpt_virt[i]));
            } else {
                destroy_pd(GET_PHYS_ADDR(pdpt_virt[i]));
            }
        }
    }
    temp_unmap(pdpt_virt);
    pmm_free_block(pdpt_phys);
}

void hal_destroy_address_space(process_t* proc) {
    uint64_t* pml4_virt = (uint64_t*)temp_map((uint64_t)proc->page_directory);
    
    for (int i = 0; i < 256; i++) {
        if (pml4_virt[i] & 0x1) {
            destroy_pdpt(GET_PHYS_ADDR(pml4_virt[i]));
            pml4_virt[i] = 0;
        }
    }
    temp_unmap(pml4_virt);
    
    proc->heap_limit = 0;

    // Если мы разрушаем AS текущего потока, сначала переключаемся на
    // kernel PML4, иначе освобождение текущего PML4 оставит CR3 указывать
    // на освобождённую память.
    if (current_thread && current_thread->owner == proc) {
        hal_set_current_address_space(PHYS_PML4);
    }
    pmm_free_block((uint64_t)proc->page_directory);
}

uint64_t hal_get_total_ram(boot_info_t* boot_info) {
    if (unlikely(boot_info->mmap.desc_size == 0)) {
        kernel_error_ex(0x8, "Invalid mmap desc_size == 0", 0, 0, 0, 0);
    }

    uint8_t* mmap_buffer = (uint8_t*)boot_info->mmap.map_addr;
    uint64_t mmap_end = (uint64_t)mmap_buffer + boot_info->mmap.map_size;
    uint64_t total_ram = 0;

    while ((uint64_t)mmap_buffer < mmap_end) {
        if (boot_info->type == BOOT_TYPE_MBR) {
            e820_entry_t* entry = (e820_entry_t*)mmap_buffer;
            if (entry->type == E820_RAM) {
                total_ram += entry->length;
            }
        } else if (boot_info->type == BOOT_TYPE_UEFI) {
            uefi_entry_t* entry = (uefi_entry_t*)mmap_buffer;
            if (entry->type == UEFI_CONVENTIONAL) {
                total_ram += entry->page_count * 4096;
            }
        }
        mmap_buffer += boot_info->mmap.desc_size;
    }
    return total_ram;
}

uint64_t hal_get_pmm_bitmap_addr(void) {
    return KERNEL_BASE + 0x800000;
}

void hal_pmm_init_regions(boot_info_t* boot_info) {
    kernel_memset(bitmap, 0xFF, bitmap_size);
    used_blocks = max_blocks;

    uint8_t* mmap_buffer = (uint8_t*)(boot_info->mmap.map_addr + 0xFFFF800000000000ULL);
    uint64_t mmap_end = (uint64_t)mmap_buffer + boot_info->mmap.map_size;
    uint32_t desc_size = boot_info->mmap.desc_size;

    while ((uint64_t)mmap_buffer < mmap_end) {
        uint64_t base_addr = 0;
        uint64_t region_size = 0;
        int is_available = 0;

        if (boot_info->type == BOOT_TYPE_MBR) {
            e820_entry_t* entry = (e820_entry_t*)mmap_buffer;
            base_addr = entry->base;
            region_size = entry->length;
            if (entry->type == E820_RAM) {
                is_available = 1;
            }
        } 
        else if (boot_info->type == BOOT_TYPE_UEFI) {
            uefi_entry_t* entry = (uefi_entry_t*)mmap_buffer;
            base_addr = entry->phys_start;
            region_size = entry->page_count * 4096;
            if (entry->type == UEFI_CONVENTIONAL) {
                is_available = 1;
            }
        }

        if (is_available && region_size > 0) {
            if (base_addr < 0x800000) {
                if (region_size <= (0x800000 - base_addr)) {
                    goto next_descriptor;
                }
                region_size -= (0x800000 - base_addr);
                base_addr = 0x800000;
            }

            if (base_addr < boot_info->initrd_addr + boot_info->initrd_size && 
                base_addr + region_size > boot_info->initrd_addr) {
                if (base_addr < boot_info->initrd_addr) {
                    region_size = boot_info->initrd_addr - base_addr;
                } else {
                    uint64_t initrd_end = boot_info->initrd_addr + boot_info->initrd_size;
                    region_size = (base_addr + region_size) - initrd_end;
                    base_addr = initrd_end;
                }
            }

            if (region_size >= BLOCK_SIZE) {
                pmm_init_region(base_addr, region_size);
            }
        }

    next_descriptor:
        mmap_buffer += desc_size;
    }
	
	uint64_t bitmap_phys_addr = hal_get_pmm_bitmap_addr() - KERNEL_BASE;
    uint64_t bitmap_phys_size = (bitmap_size + 4095) & ~4095ULL;
    
    pmm_deinit_region(bitmap_phys_addr, bitmap_phys_size);
}