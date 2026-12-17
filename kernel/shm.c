#include <kernel/internal.h>

// -------------------------
//       Shared Memory
// -------------------------

uint64_t shm_dead_page_phys;
_Static_assert(sizeof(aos_shm_desc_t) == 32, "SHM descriptor ABI must remain 32 bytes");

static void shm_unmap_entry(process_t* proc, uint64_t vaddr, uint64_t pages);

static uint64_t shm_peb_extension_offset(void) {
    uint64_t offset = offsetof(aos_peb_t, user) + sizeof(auth_id_t);
    return (offset + 7) & ~7ULL;
}

static void peb_write_table_pointer(process_t* proc) {
    kassert(KGUARD_DETECT, "Invalid process SHM table backing page",
            !proc || !proc->peb_phys_page || !proc->shm_table_phys_page, proc,
            proc ? proc->peb_phys_page : 0,
            proc ? proc->shm_table_phys_page : 0);
    uint8_t* peb_page = (uint8_t*)temp_map(proc->peb_phys_page);
    uint64_t* extension = (uint64_t*)(peb_page + shm_peb_extension_offset());
    extension[0] = 0x600000000000ULL; // process SHM table virtual address
    extension[1] = AOS_SHM_TABLE_CAPACITY;
    temp_unmap(peb_page);
}

static int shm_table_set(process_t* proc, uint32_t index, uint64_t id,
                         uint64_t size, uint64_t vaddr, uint32_t flags,
                         uint32_t active) {
    if (!proc || !proc->shm_table_phys_page) return 0;
    kassert(KGUARD_DETECT, "SHM table index out of bounds",
            index >= AOS_SHM_TABLE_CAPACITY, proc, index, AOS_SHM_TABLE_CAPACITY);
    if (index >= AOS_SHM_TABLE_CAPACITY) return 0;
    aos_shm_desc_t* table = (aos_shm_desc_t*)temp_map(proc->shm_table_phys_page);
    table[index].shm_id = id;
    table[index].size = size;
    table[index].vaddr = vaddr;
    table[index].flags = flags;
    table[index].active = active;
    temp_unmap(table);
    return 1;
}

static int shm_table_slot(process_t* proc) {
    if (!proc || !proc->shm_table_phys_page) return -1;
    aos_shm_desc_t* table = (aos_shm_desc_t*)temp_map(proc->shm_table_phys_page);
    int free_slot = -1;
    for (uint32_t i = 0; i < AOS_SHM_TABLE_CAPACITY; i++) {
        if (!table[i].active && table[i].shm_id == 0 && free_slot < 0) free_slot = (int)i;
    }
    temp_unmap(table);
    return free_slot;
}

void shm_table_process_init(process_t* proc) {
    if (!proc || !proc->page_directory || !proc->peb_phys_page) return;
    proc->shm_table_phys_page = pmm_alloc_block();
    if (!proc->shm_table_phys_page) return;
    kassert(KGUARD_DETECT, "Could not allocate SHM table physical page", !proc->shm_table_phys_page, proc);
    void* table = temp_map(proc->shm_table_phys_page);
    kernel_memset(table, 0, PAGE_SIZE);
    temp_unmap(table);
    const uint64_t table_vaddr = 0x600000000000ULL;
    if (!hal_map_page_in_space((uint64_t)proc->page_directory, table_vaddr,
                               proc->shm_table_phys_page, 0x5)) {
        pmm_free_block(proc->shm_table_phys_page);
        proc->shm_table_phys_page = 0;
        return;
    }
    proc->next_shm_vaddr = table_vaddr + PAGE_SIZE;
    peb_write_table_pointer(proc);
}

void shm_table_process_destroy(process_t* proc) {
    if (!proc || !proc->shm_table_phys_page) return;
    if (proc->page_directory) {
        hal_map_page_in_space((uint64_t)proc->page_directory, 0x600000000000ULL, 0, 0);
    }
    pmm_free_block(proc->shm_table_phys_page);
    proc->shm_table_phys_page = 0;
}

void shm_init() {
    shm_global_list = 0;
    next_shm_id = 1;
    shm_dead_page_phys = pmm_alloc_block();
    kassert(MEMORY_ERROR, "Failed to allocate shared-memory dead page",
            !shm_dead_page_phys, shm_dead_page_phys);
    void* dead = temp_map(shm_dead_page_phys);
    kernel_memset(dead, 0, PAGE_SIZE);
    temp_unmap(dead);
}

shm_object_t* shm_find_by_id(uint64_t id) {
    if (id == 0) return 0;
    shm_object_t* current = shm_global_list;
    while (current != 0) {
        if (current->id == id) return current;
        current = current->next;
    }
    return 0;
}

void shm_add(shm_object_t* obj) { obj->next = shm_global_list; shm_global_list = obj; }

void shm_remove(shm_object_t* obj) {
    if (shm_global_list == obj) { shm_global_list = obj->next; return; }
    shm_object_t* current = shm_global_list;
    while (current && current->next) {
        if (current->next == obj) { current->next = obj->next; return; }
        current = current->next;
    }
}

uint64_t shm_alloc(uint64_t size_bytes, uint64_t* out_vaddr) {
    if (!current_thread || !current_thread->owner || size_bytes == 0 || !out_vaddr) return 0;
    if (size_bytes > UINT64_MAX - (PAGE_SIZE - 1)) return 0;
    uint64_t page_count = (size_bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    if (page_count > UINT64_MAX / sizeof(uint64_t)) return 0;
    if (pmm_get_free_blocks() < 1024 + page_count) return 0;
    shm_object_t* obj = (shm_object_t*)kernel_malloc(sizeof(shm_object_t));
    if (!obj) return 0;
    kernel_memset(obj, 0, sizeof(shm_object_t));
    obj->phys_pages = (uint64_t*)kernel_malloc(page_count * sizeof(uint64_t));
    if (!obj->phys_pages) { kernel_free(obj); return 0; }
    obj->id = next_shm_id++;
    obj->owner_pid = current_thread->owner->id;
    obj->page_count = page_count;
    obj->size = size_bytes;
    uint64_t allocated = 0;
    for (; allocated < page_count; allocated++) {
        uint64_t phys = pmm_alloc_block();
        if (!phys) goto alloc_fail;
        obj->phys_pages[allocated] = phys;
        void* page = temp_map(phys);
        kernel_memset(page, 0, PAGE_SIZE);
        temp_unmap(page);
    }
    process_t* owner = current_thread->owner;
    int slot = shm_table_slot(owner);
    if (slot < 0) goto alloc_fail;
    uint64_t vaddr = owner->next_shm_vaddr;
    uint64_t mapped = 0;
    for (; mapped < page_count; mapped++) {
        if (!hal_map_page_in_space((uint64_t)owner->page_directory, vaddr + mapped * PAGE_SIZE,
                                   obj->phys_pages[mapped], 0x207)) break;
    }
    if (mapped != page_count) {
        while (mapped) hal_map_page_in_space((uint64_t)owner->page_directory, vaddr + --mapped * PAGE_SIZE, 0, 0);
        goto alloc_fail;
    }
    obj->owner_vaddr = vaddr;
    obj->owner_table_index = (uint32_t)slot;
    if (!shm_table_set(owner, obj->owner_table_index, obj->id, size_bytes, vaddr, 1, 1)) {
        shm_unmap_entry(owner, vaddr, page_count);
        goto alloc_fail;
    }
    owner->next_shm_vaddr += page_count * PAGE_SIZE;
    *out_vaddr = vaddr;
    hal_flush_tlb();
    shm_add(obj);
    return obj->id;
alloc_fail:
    while (allocated) pmm_free_block(obj->phys_pages[--allocated]);
    kernel_free(obj->phys_pages);
    kernel_free(obj);
    return 0;
}

int shm_allow(uint64_t shm_id, apid_t target_pid) {
    shm_object_t* obj = shm_find_by_id(shm_id);
    if (!obj || obj->owner_pid != current_thread->owner->id || obj->owner_dead) return SYS_RES_NO_PERM;
    shm_allow_node_t* node = (shm_allow_node_t*)kernel_malloc(sizeof(shm_allow_node_t));
    if (!node) return SYS_RES_KERNEL_ERR;
    node->pid = target_pid;
    node->next = obj->allow_list;
    obj->allow_list = node;
    return SYS_RES_OK;
}

uint64_t shm_map(uint64_t shm_id) {
    shm_object_t* obj = shm_find_by_id(shm_id);
    if (!obj || obj->owner_dead || !current_thread || !current_thread->owner) return 0;
    process_t* proc = current_thread->owner;
    int allowed = obj->owner_pid == proc->id;
    for (shm_allow_node_t* an = obj->allow_list; an && !allowed; an = an->next) allowed = an->pid == proc->id;
    if (!allowed) return 0;
    int slot = shm_table_slot(proc);
    if (slot < 0) return 0;
    shm_map_node_t* mn = (shm_map_node_t*)kernel_malloc(sizeof(shm_map_node_t));
    if (!mn) return 0;
    uint64_t vaddr = proc->next_shm_vaddr;
    uint64_t mapped = 0;
    for (; mapped < obj->page_count; mapped++) {
        if (!hal_map_page_in_space((uint64_t)proc->page_directory, vaddr + mapped * PAGE_SIZE,
                                   obj->phys_pages[mapped], 0x207)) break;
    }
    if (mapped != obj->page_count) {
        while (mapped) hal_map_page_in_space((uint64_t)proc->page_directory, vaddr + --mapped * PAGE_SIZE, 0, 0);
        kernel_free(mn);
        return 0;
    }
    mn->pid = proc->id;
    mn->vaddr = vaddr;
    mn->table_index = (uint32_t)slot;
    if (!shm_table_set(proc, mn->table_index, obj->id, obj->size, vaddr, 1, 1)) {
        shm_unmap_entry(proc, vaddr, obj->page_count);
        kernel_free(mn);
        return 0;
    }
    proc->next_shm_vaddr += obj->page_count * PAGE_SIZE;
    mn->next = obj->map_list;
    obj->map_list = mn;
    hal_flush_tlb();
    return vaddr;
}

static void shm_unmap_entry(process_t* proc, uint64_t vaddr, uint64_t pages) {
    if (!proc || !proc->page_directory) return;
    for (uint64_t i = 0; i < pages; i++) hal_map_page_in_space((uint64_t)proc->page_directory, vaddr + i * PAGE_SIZE, 0, 0);
}

int shm_free(uint64_t shm_id) {
    shm_object_t* obj = shm_find_by_id(shm_id);
    if (!obj) return -1;
    process_t* caller = current_thread->owner;
    if (obj->owner_pid != caller->id && !obj->owner_dead) return -2;
    if (obj->owner_dead) {
        shm_map_node_t** link = &obj->map_list;
        while (*link) {
            shm_map_node_t* mn = *link;
            if (mn->pid == caller->id) {
                shm_unmap_entry(caller, mn->vaddr, obj->page_count);
                shm_table_set(caller, mn->table_index, 0, 0, 0, 0, 0);
                *link = mn->next;
                kernel_free(mn);
                hal_flush_tlb();
                if (!obj->map_list) { shm_remove(obj); kernel_free(obj); }
                return 0;
            }
            link = &mn->next;
        }
        return -2;
    }
    shm_map_node_t* mn = obj->map_list;
    while (mn) {
        process_t* target = get_process_by_id(mn->pid);
        if (target) {
            shm_unmap_entry(target, mn->vaddr, obj->page_count);
            shm_table_set(target, mn->table_index, 0, 0, 0, 0, 0);
        }
        shm_map_node_t* next = mn->next;
        kernel_free(mn);
        mn = next;
    }
    shm_unmap_entry(caller, obj->owner_vaddr, obj->page_count);
    shm_table_set(caller, obj->owner_table_index, 0, 0, 0, 0, 0);
    hal_flush_tlb();
    for (uint64_t i = 0; i < obj->page_count; i++) pmm_free_block(obj->phys_pages[i]);
    shm_allow_node_t* an = obj->allow_list;
    while (an) { shm_allow_node_t* next = an->next; kernel_free(an); an = next; }
    kernel_free(obj->phys_pages);
    shm_remove(obj);
    kernel_free(obj);
    return 0;
}

void shm_cleanup_process(process_t* proc) {
    kassert(KGUARD_DETECT, "Shared-memory cleanup without process", !proc, proc);
    shm_object_t** link = &shm_global_list;
    while (*link) {
        shm_object_t* obj = *link;
        if (obj->owner_pid == proc->id) {
            shm_table_set(proc, obj->owner_table_index, 0, 0, 0, 0, 0);
            shm_unmap_entry(proc, obj->owner_vaddr, obj->page_count);
            shm_map_node_t** mn_link = &obj->map_list;
            while (*mn_link) {
                shm_map_node_t* mn = *mn_link;
                process_t* target = mn->pid == proc->id ? proc : get_process_by_id(mn->pid);
                if (target && target->page_directory) {
                    if (mn->pid == proc->id) {
                        shm_unmap_entry(target, mn->vaddr, obj->page_count);
                        shm_table_set(target, mn->table_index, 0, 0, 0, 0, 0);
                        *mn_link = mn->next;
                        kernel_free(mn);
                        continue;
                    }
                    for (uint64_t i = 0; i < obj->page_count; i++) {
                        kassert(KGUARD_DETECT, "SHM dead-page backing frame is invalid",
                                !shm_dead_page_phys, obj->id, i);
                        int remapped = hal_map_page_in_space((uint64_t)target->page_directory,
                                                             mn->vaddr + i * PAGE_SIZE,
                                                             shm_dead_page_phys, 0x7);
                        kassert(KGUARD_DETECT, "Could not replace dead owner's SHM mapping",
                                !remapped, obj->id, target->id, mn->vaddr, i);
                    }
                    shm_table_set(target, mn->table_index, obj->id, obj->size, mn->vaddr, 1, 0);
                }
                mn_link = &mn->next;
            }
            hal_flush_tlb();
            for (uint64_t i = 0; i < obj->page_count; i++) pmm_free_block(obj->phys_pages[i]);
            obj->owner_dead = 1;
            obj->owner_pid = 0;
            obj->owner_vaddr = 0;
            shm_allow_node_t* an = obj->allow_list;
            while (an) { shm_allow_node_t* next = an->next; kernel_free(an); an = next; }
            obj->allow_list = 0;
            kernel_free(obj->phys_pages);
            obj->phys_pages = 0;
            if (!obj->map_list) { *link = obj->next; kernel_free(obj); continue; }
            link = &obj->next;
            continue;
        }
        shm_map_node_t** mn_link = &obj->map_list;
        while (*mn_link) {
            shm_map_node_t* mn = *mn_link;
            if (mn->pid == proc->id) {
                shm_unmap_entry(proc, mn->vaddr, obj->page_count);
                shm_table_set(proc, mn->table_index, 0, 0, 0, 0, 0);
                *mn_link = mn->next;
                kernel_free(mn);
            } else mn_link = &mn->next;
        }
        shm_allow_node_t** an_link = &obj->allow_list;
        while (*an_link) {
            shm_allow_node_t* an = *an_link;
            if (an->pid == proc->id) { *an_link = an->next; kernel_free(an); }
            else an_link = &an->next;
        }
        link = &obj->next;
    }
    shm_table_process_destroy(proc);
}

uint64_t shm_get_size(uint64_t shm_id) {
    shm_object_t* obj = shm_find_by_id(shm_id);
    if (!obj || obj->owner_dead) return 0;
    int allowed = obj->owner_pid == current_thread->owner->id;
    for (shm_allow_node_t* an = obj->allow_list; an && !allowed; an = an->next) allowed = an->pid == current_thread->owner->id;
    return allowed ? obj->size : 0;
}
