#include <kernel/internal.h>

// -------------------------
//       Shared Memory
// -------------------------

void shm_init() {
    shm_global_list = 0;
    next_shm_id = 1;
}

shm_object_t* shm_find_by_id(uint64_t id) {
    if (id == 0) return 0;

    shm_object_t* current = shm_global_list;
    while (current != 0) {
        if (current->id == id) {
            return current;
        }
        current = current->next;
    }
    return 0;
}

void shm_add(shm_object_t* obj) {
    obj->next = shm_global_list;
    shm_global_list = obj;
}

void shm_remove(shm_object_t* obj) {
    if (shm_global_list == obj) {
        shm_global_list = obj->next;
        return;
    }

    shm_object_t* current = shm_global_list;
    while (current != 0 && current->next != 0) {
        if (current->next == obj) {
            current->next = obj->next;
            return;
        }
        current = current->next;
    }
}

uint64_t shm_alloc(uint64_t size_bytes, uint64_t* out_vaddr) {
    if (size_bytes == 0 || !out_vaddr) return 0;

    uint64_t page_count = (size_bytes + 4095) / 4096;

    // (size_bytes + 4095) и page_count * sizeof(uint64_t) должны быть
    // вычислимы: иначе учёт страниц и таблица phys_pages разойдутся.
    if (size_bytes > UINT64_MAX - 4095 || page_count > UINT64_MAX / sizeof(uint64_t)) {
        return 0;
    }
    if (pmm_get_free_blocks() < 1024 + page_count) {
        return 0;
    }

    shm_object_t* obj = (shm_object_t*)kernel_malloc(sizeof(shm_object_t));
    if (!obj) return 0;
    kernel_memset(obj, 0, sizeof(shm_object_t));

    obj->id = next_shm_id++;
    obj->owner_pid = current_thread->owner->id;
    obj->page_count = page_count;
	obj->size = size_bytes;

    obj->phys_pages = (uint64_t*)kernel_malloc(page_count * sizeof(uint64_t));
    if (!obj->phys_pages) { kernel_free(obj); return 0; }

    uint64_t alloced_pages = 0;
    for (uint64_t i = 0; i < page_count; i++) {
        uint64_t phys = pmm_alloc_block();
        if (!phys) goto oom_cleanup;

        uint64_t* temp = (uint64_t*)temp_map(phys);
        kernel_memset(temp, 0, 4096);
        temp_unmap(temp);

        obj->phys_pages[i] = phys;
        alloced_pages++;
    }

    uint64_t my_vaddr = current_thread->owner->next_shm_vaddr;
    uint64_t mapped_pages = 0;
    for (; mapped_pages < page_count; mapped_pages++) {
        if (!hal_map_page_in_space((uint64_t)current_thread->owner->page_directory,
                                   my_vaddr + mapped_pages * PAGE_SIZE,
                                   obj->phys_pages[mapped_pages], 0x207)) {
            for (uint64_t j = 0; j < mapped_pages; j++) {
                hal_map_page_in_space((uint64_t)current_thread->owner->page_directory,
                                      my_vaddr + j * PAGE_SIZE, 0, 0);
            }
            goto oom_cleanup;
        }
    }
    current_thread->owner->next_shm_vaddr += page_count * PAGE_SIZE;
    obj->owner_vaddr = my_vaddr;
    hal_flush_tlb();

    *out_vaddr = my_vaddr;
    shm_add(obj);
    return obj->id;

oom_cleanup:
    for (uint64_t i = 0; i < alloced_pages; i++) { pmm_free_block(obj->phys_pages[i]); }
    kernel_free(obj->phys_pages);
    kernel_free(obj);
    return 0;
}

int shm_allow(uint64_t shm_id, apid_t target_pid) {
    shm_object_t* obj = shm_find_by_id(shm_id);
    if (!obj || obj->owner_pid != current_thread->owner->id) return SYS_RES_NO_PERM;

    shm_allow_node_t* node = (shm_allow_node_t*)kernel_malloc(sizeof(shm_allow_node_t));
    if (!node) return SYS_RES_KERNEL_ERR;

    node->pid = target_pid;
    node->next = obj->allow_list;
    obj->allow_list = node;

    return SYS_RES_OK;
}

uint64_t shm_map(uint64_t shm_id) {
    shm_object_t* obj = shm_find_by_id(shm_id);
    if (!obj) return 0;

    int has_access = (obj->owner_pid == current_thread->owner->id);
    shm_allow_node_t* an = obj->allow_list;
    while (an && !has_access) {
        if (an->pid == current_thread->owner->id) {
            has_access = 1; break;
        }
        an = an->next;
    }
    if (!has_access) return 0;

    uint64_t target_vaddr = current_thread->owner->next_shm_vaddr;

    // Узел учёта выделяем до изменения указателя: если malloc() не
    // удался, в адресном пространстве не останется «сиротых» страниц,
    // которые shm_free() уже не сможет снять.
    shm_map_node_t* mn = (shm_map_node_t*)kernel_malloc(sizeof(shm_map_node_t));
    if (!mn) return 0;

    uint64_t mapped_pages = 0;
    for (; mapped_pages < obj->page_count; mapped_pages++) {
        if (!hal_map_page_in_space((uint64_t)current_thread->owner->page_directory,
                                   target_vaddr + mapped_pages * PAGE_SIZE,
                                   obj->phys_pages[mapped_pages], 0x207)) {
            for (uint64_t j = 0; j < mapped_pages; j++) {
                hal_map_page_in_space((uint64_t)current_thread->owner->page_directory,
                                      target_vaddr + j * PAGE_SIZE, 0, 0);
            }
            kernel_free(mn);
            return 0;
        }
    }
    current_thread->owner->next_shm_vaddr += obj->page_count * PAGE_SIZE;
    hal_flush_tlb();

    mn->pid = current_thread->owner->id;
    mn->vaddr = target_vaddr;
    mn->next = obj->map_list;
    obj->map_list = mn;

    return target_vaddr;
}

int shm_free(uint64_t shm_id) {
    shm_object_t* obj = shm_find_by_id(shm_id);
    if (!obj) return -1;
    if (obj->owner_pid != current_thread->owner->id) return -2;

    shm_map_node_t* mn = obj->map_list;
    while (mn != NULL) {
        process_t* target_proc = get_process_by_id(mn->pid);

        if (target_proc && target_proc->page_directory) {
            for (uint64_t i = 0; i < obj->page_count; i++) {
                hal_map_page_in_space((uint64_t)target_proc->page_directory, mn->vaddr + (i * 4096), 0, 0);
            }
        }

        shm_map_node_t* to_free = mn;
        mn = mn->next;
        kernel_free(to_free);
    }

    for (uint64_t i = 0; i < obj->page_count; i++) {
        hal_map_page_in_space((uint64_t)current_thread->owner->page_directory, obj->owner_vaddr + (i * 4096), 0, 0);
    }

    hal_flush_tlb();

    for (uint64_t i = 0; i < obj->page_count; i++) {
        pmm_free_block(obj->phys_pages[i]);
    }

    shm_allow_node_t* an = obj->allow_list;
    while (an != NULL) {
        shm_allow_node_t* to_free = an;
        an = an->next;
        kernel_free(to_free);
    }

    kernel_free(obj->phys_pages);
    shm_remove(obj);
    kernel_free(obj);

    return 0;
}

void shm_cleanup_process(process_t* proc) {
    kassert(KGUARD_DETECT, "Shared-memory cleanup without process", !proc, proc);

    shm_object_t** obj_link = &shm_global_list;
    while (*obj_link) {
        shm_object_t* obj = *obj_link;
        int owns_object = obj->owner_pid == proc->id;

        if (owns_object) {
            shm_map_node_t* mn = obj->map_list;
            while (mn) {
                process_t* target = mn->pid == proc->id ? proc : get_process_by_id(mn->pid);
                if (target && target->page_directory) {
                    for (uint64_t i = 0; i < obj->page_count; i++) {
                        hal_map_page_in_space((uint64_t)target->page_directory,
                                              mn->vaddr + i * PAGE_SIZE, 0, 0);
                    }
                }
                shm_map_node_t* next = mn->next;
                kernel_free(mn);
                mn = next;
            }
            obj->map_list = 0;
            if (proc->page_directory) {
                for (uint64_t i = 0; i < obj->page_count; i++) {
                    hal_map_page_in_space((uint64_t)proc->page_directory,
                                          obj->owner_vaddr + i * PAGE_SIZE, 0, 0);
                }
            }
            for (uint64_t i = 0; i < obj->page_count; i++) {
                pmm_free_block(obj->phys_pages[i]);
            }

            shm_allow_node_t* an = obj->allow_list;
            while (an) {
                shm_allow_node_t* next = an->next;
                kernel_free(an);
                an = next;
            }
            kernel_free(obj->phys_pages);
            *obj_link = obj->next;
            kernel_free(obj);
            continue;
        }

        shm_map_node_t** map_link = &obj->map_list;
        while (*map_link) {
            shm_map_node_t* mn = *map_link;
            if (mn->pid == proc->id) {
                *map_link = mn->next;
                kernel_free(mn);
            } else {
                map_link = &mn->next;
            }
        }
        shm_allow_node_t** allow_link = &obj->allow_list;
        while (*allow_link) {
            shm_allow_node_t* an = *allow_link;
            if (an->pid == proc->id) {
                *allow_link = an->next;
                kernel_free(an);
            } else {
                allow_link = &an->next;
            }
        }
        obj_link = &obj->next;
    }
}

uint64_t shm_get_size(uint64_t shm_id) {
    shm_object_t* obj = shm_find_by_id(shm_id);
    if (!obj) return 0;

    int has_access = (obj->owner_pid == current_thread->owner->id);
    shm_allow_node_t* an = obj->allow_list;
    while (an && !has_access) {
        if (an->pid == current_thread->owner->id) {
            has_access = 1; 
            break;
        }
        an = an->next;
    }
    
    if (!has_access) return 0;

    return obj->size; 
}