#include <kernel/internal.h>

// -------------------------
//        Syscall
// -------------------------

int copy_string_from_user(const char* user_src, char* kernel_dest, int max_len) {
    if (!kernel_dest || max_len <= 0) return 0;
    if (!hal_is_valid_user_pointer(user_src)) return 0;
    int i;
    for (i = 0; i < max_len; i++) {
        if (i > 0 && ((uint64_t)(user_src + i) & 0xFFF) == 0) {
            if (!hal_is_valid_user_pointer(user_src + i)) return 0;
        }
        kernel_dest[i] = user_src[i];
        if (user_src[i] == 0) return i + 1;
    }
    kernel_dest[max_len - 1] = 0;
    return max_len;
}

void generic_syscall_handler(syscall_args_t* args) {
	kassert(KGUARD_DETECT, "Syscall without args/thread/owner",
			!args || !current_thread || !current_thread->owner,
			args,
			current_thread,
			current_thread ? current_thread->owner : 0,
			args ? args->syscall_nr : 0);
    uint64_t syscall_nr = args->syscall_nr;
    switch (syscall_nr) {
        case SYS_PRINT: {
            const char* user_msg = (const char*)args->arg1;
            char safe_buf[256];
            uint64_t offset = 0;
            
            if (!hal_is_valid_user_pointer(user_msg)) {
                args->ret = SYS_RES_INVALID;
                break;
            }

            while (1) {
                uint64_t i;
                for (i = 0; i < sizeof(safe_buf) - 1; i++) {
                    const char* curr_ptr = user_msg + offset + i;
                    
                    if (offset + i > 0 && ((uint64_t)curr_ptr & 0xFFF) == 0) {
                        if (!hal_is_valid_user_pointer(curr_ptr)) {
                            safe_buf[i] = '\0';
                            kprint(safe_buf);
                            goto print_done;
                        }
                    }
                    
                    char c = *curr_ptr;
                    if (c == '\0') {
                        safe_buf[i] = '\0';
                        kprint(safe_buf);
                        goto print_done;
                    }
                    safe_buf[i] = c;
                }
                
                safe_buf[i] = '\0';
                kprint(safe_buf);
                offset += i;
            }
            
        print_done:
            args->ret = SYS_RES_OK;
            break;
        }
        case SYS_EXIT: {
            int exit_code = (int)args->arg1;
            atid_t tid = (atid_t)args->arg2;
            thread_t* th;
            if (tid == 0) { th = current_thread; }
            else {
                th = get_thread_by_id(tid);
                if (th == 0) {
                    args->ret = SYS_RES_INVALID;
                    break;
                }
            }
            args->ret = kill_thread(th, exit_code);
            if (tid == 0) schedule();
            break;
        }
        case SYS_IPC_SEND: {
            uint64_t dest = args->arg1;
            message_t* user_msg = (message_t*)args->arg2;
            if (!hal_is_valid_user_pointer(user_msg) || 
                !hal_is_valid_user_pointer((uint8_t*)user_msg + sizeof(message_t) - 1)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
            args->ret = ipc_send(dest, user_msg);
            break;
        }
        case SYS_IPC_RECV: {
            message_t* user_msg_buffer = (message_t*)args->arg1;
            if (!hal_is_valid_user_pointer(user_msg_buffer) || 
                !hal_is_valid_user_pointer((uint8_t*)user_msg_buffer + sizeof(message_t) - 1)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
            args->ret = ipc_receive(user_msg_buffer);
            break;
        }
        case SYS_IPC_TRYRECV: {
            message_t* user_msg_buffer = (message_t*)args->arg1;
            if (!hal_is_valid_user_pointer(user_msg_buffer) || 
                !hal_is_valid_user_pointer((uint8_t*)user_msg_buffer + sizeof(message_t) - 1)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
            args->ret = ipc_try_receive(user_msg_buffer);
            break;
        }

        case SYS_GET_DRIVER_PID:
            args->ret = get_driver_pid((driver_type_t)args->arg1);
            break;

        case SYS_GET_DRIVER_PID_BY_NAME: {
            const char* name_ptr = (const char*)args->arg1;
            if (!hal_is_valid_user_pointer(name_ptr)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
            args->ret = get_driver_pid_by_name(name_ptr);
            break;
        }

        case SYS_GET_SYSTEM_INFO: {
            system_info_t* info = (system_info_t*)args->arg1;
            if (hal_is_valid_user_pointer(info)) {
                info->flags = state.system_flags;
                info->cpu_flags = state.cpu_flags;
                info->uptime = ticks;
                info->fs_base = current_thread->fs_base;
                info->gs_base = hal_get_user_tls_base();
                info->kernel_gs_base = hal_get_kernel_tls_base();
                args->ret = SYS_RES_OK;
            } else {
                args->ret = SYS_RES_INVALID;
            }
            break;
        }

        case SYS_SBRK: {
            uint64_t irq = hal_irq_save();
            int64_t increment = (int64_t)args->arg1;
            process_t* proc = current_thread->owner;
            uint64_t old_brk = proc->heap_limit;
            if (increment == 0) {
                args->ret = old_brk;
                hal_irq_restore(irq);
                break;
            }
            uint64_t new_brk = old_brk + increment;
            uint64_t old_page_limit = (old_brk + 4095) & ~4095ULL;
            uint64_t new_page_limit = (new_brk + 4095) & ~4095ULL;
            if (new_page_limit > old_page_limit) {
                uint64_t pages_needed = (new_page_limit - old_page_limit) / 4096;
                for (uint64_t i = 0; i < pages_needed; i++) {
                    uint64_t phys_addr = pmm_alloc_block();
                    if (!phys_addr) {
                        for (uint64_t j = 0; j < i; j++) {
                            uint64_t virt = old_page_limit + j * PAGE_SIZE;
                            uint64_t allocated_phys = hal_get_phys((uint64_t)proc->page_directory, virt);
                            hal_map_page_in_space((uint64_t)proc->page_directory, virt, 0, 0);
                            if (allocated_phys) pmm_free_block(allocated_phys);
                        }
                        args->ret = SYS_RES_KERNEL_ERR;
                        hal_irq_restore(irq);
                        return;
                    }
                    if (!hal_map_page_in_space((uint64_t)proc->page_directory,
                                               old_page_limit + i * PAGE_SIZE, phys_addr, 0x7)) {
                        pmm_free_block(phys_addr);
                        for (uint64_t j = 0; j < i; j++) {
                            uint64_t virt = old_page_limit + j * PAGE_SIZE;
                            uint64_t allocated_phys = hal_get_phys((uint64_t)proc->page_directory, virt);
                            hal_map_page_in_space((uint64_t)proc->page_directory, virt, 0, 0);
                            if (allocated_phys) pmm_free_block(allocated_phys);
                        }
                        args->ret = SYS_RES_KERNEL_ERR;
                        hal_irq_restore(irq);
                        return;
                    }
                    void* ptr = temp_map(phys_addr);
                    kernel_memset(ptr, 0, 4096);
                    temp_unmap(ptr);
                }
            }
            proc->heap_limit = new_brk;
            args->ret = old_brk;
            hal_irq_restore(irq);
            break;
        }

        case SYS_GET_PROC_INFO: {
            apid_t target_pid = (apid_t)args->arg1;
            proc_info_user_t* user_ptr = (proc_info_user_t*)args->arg2;

            if (!hal_is_valid_user_pointer(user_ptr)) {
                args->ret = SYS_RES_INVALID;
                break;
            }

            process_t* target_proc = 0;
            thread_t* t = ready_queue;
            if (t) {
                do {
                    if (t->owner->id == target_pid) {
                        target_proc = t->owner;
                        break;
                    }
                    t = t->next;
                } while (t != ready_queue);
            }

            if (!target_proc) {
                args->ret = SYS_RES_NOTFOUND;
                break;
            }

            proc_info_user_t info;
            kernel_memset(&info, 0, sizeof(proc_info_user_t));
            info.pid = target_proc->id;
            kernel_memcpy(info.name, target_proc->name, 32);
            info.heap_limit = target_proc->heap_limit;
            info.user.raw = target_proc->user.raw;

            kguard_if ("Main thread is null", !target_proc->main_thread, target_proc) {
                info.main_thread = 0;
            } else {
                info.main_thread = target_proc->main_thread->tid;
            }

            info.threads_count = 0;
            t = ready_queue;
            kguard_if ("Thread queue is empty", !t) {} else {
                do {
                    if (t->owner && t->owner->id == target_pid) {
                        info.threads_count++;
                    }
                    t = t->next;
                } while (t != ready_queue);
            }

            kernel_memcpy(user_ptr, &info, sizeof(proc_info_user_t));
            args->ret = SYS_RES_OK;
            break;
        }

        case SYS_GET_THREAD_INFO: {
            atid_t target_tid = (atid_t)args->arg1;
            thread_info_user_t* user_ptr = (thread_info_user_t*)args->arg2;

            if (!hal_is_valid_user_pointer(user_ptr)) {
                args->ret = SYS_RES_INVALID;
                break;
            }

            thread_t* target_thread = get_thread_by_id(target_tid);
            if (!target_thread) {
                thread_t* z = zombies_list;
                while (z) {
                    if (z->tid == target_tid) { target_thread = z; break; }
                    z = z->next_zombie;
                }
            }
            if (!target_thread) {
                args->ret = SYS_RES_NOTFOUND;
                break;
            }

            thread_info_user_t info;
            kernel_memset(&info, 0, sizeof(thread_info_user_t));
            info.tid = target_thread->tid;
            info.parent_pid = target_thread->owner->id;
            info.state = target_thread->state;
            info.waiting_for_msg = target_thread->waiting_for_msg;
            info.wake_up_time = target_thread->wake_up_time;

            kernel_memcpy(user_ptr, &info, sizeof(thread_info_user_t));
            args->ret = SYS_RES_OK;
            break;
        }

        case SYS_SHM_ALLOC: {
            uint64_t size = args->arg1;
            uint64_t* user_out_vaddr = (uint64_t*)args->arg2;

            uint64_t out_vaddr = 0;
            uint64_t shm_id = shm_alloc(size, &out_vaddr);

            if (shm_id != 0 && user_out_vaddr != 0 && hal_is_valid_user_pointer(user_out_vaddr)) {
                *user_out_vaddr = out_vaddr;
            }
            args->ret = shm_id;
            break;
        }

        case SYS_SHM_ALLOW:
            args->ret = shm_allow(args->arg1, (apid_t)args->arg2);
            break;

        case SYS_SHM_MAP:
            args->ret = shm_map(args->arg1);
            break;

        case SYS_SHM_FREE:
            args->ret = shm_free(args->arg1);
            break;

		case SYS_SHM_GET_SIZE:
            args->ret = shm_get_size(args->arg1);
            break;
        
        case SYS_YIELD:
            schedule();
            args->ret = SYS_RES_OK;
            break;
        
        case SYS_GET_PID_LIST: {
            apid_t* user_buffer = (apid_t*)args->arg1;
            uint64_t* max_elements = (uint64_t*)args->arg2;

            if (!hal_is_valid_user_pointer(user_buffer) || !hal_is_valid_user_pointer(max_elements)) {
                args->ret = SYS_RES_INVALID;
                break;
            }

            args->ret = get_proc_list(user_buffer, max_elements);
            break;
        }

        case SYS_GET_TID_LIST: {
            apid_t target_pid = (apid_t)args->arg1;
            atid_t* user_buffer = (atid_t*)args->arg2;
            uint64_t* max_elements = (uint64_t*)args->arg3;

            if (!hal_is_valid_user_pointer(user_buffer) || !hal_is_valid_user_pointer(max_elements)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
			
            args->ret = get_thread_list(target_pid, user_buffer, max_elements);
            break;
        }
        
        case SYS_GET_TIME_INFO: {
            time_info_t* info = (time_info_t*)args->arg1;
            if (!hal_is_valid_user_pointer(info)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
            get_time_info(info);
            args->ret = SYS_RES_OK;
            break;
        }
        
        case SYS_SPAWN: {
            spawn_args_t* user_sargs = (spawn_args_t*)args->arg1;
            apid_t* respid = (apid_t*)args->arg2;
            
            if (!hal_is_valid_user_pointer(user_sargs)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
            
            spawn_args_t kargs;
            kernel_memcpy(&kargs, user_sargs, sizeof(spawn_args_t));
            
            if (!hal_is_valid_user_pointer(kargs.name) || 
                !hal_is_valid_user_pointer(kargs.data) || 
                (kargs.info && !hal_is_valid_user_pointer(kargs.info))) {
                args->ret = SYS_RES_INVALID;
                break;
            }
            if (kargs.size == 0 || kargs.size > (uint64_t)0x40000000) {
                args->ret = SYS_RES_INVALID;
                break;
            }

            int valid = 1;
            for (uint64_t i = 0; i < kargs.size; i += 4096) {
                if (!hal_is_valid_user_pointer(kargs.data + i)) { valid = 0; break; }
            }
            if (!valid || !hal_is_valid_user_pointer(kargs.data + kargs.size - 1)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
			
            if (pmm_get_free_blocks() < 1024) {
                args->ret = SYS_RES_OOM;
                break;
            }
            uint64_t free_bytes = (pmm_get_free_blocks() - 1024) * 4096;
			
			if (kargs.size > free_bytes) {
                args->ret = SYS_RES_OOM;
                break;
            }

            uint8_t* k_data = (uint8_t*)kernel_malloc(kargs.size);
            if (!k_data) {
                args->ret = SYS_RES_KERNEL_ERR;
                break;
            }
            kernel_memcpy(k_data, kargs.data, kargs.size);
            
            char name[32];
            kernel_memset(name, 0, 32);
            for (int i = 0; i < 31; i++) {
                name[i] = kargs.name[i];
                if (name[i] == '\0') break;
            }
            
            elf_load_result_t elf;
            load_elf_raw(name, k_data, kargs.size, &elf);
            
            kernel_free(k_data);
            
            if (elf.result != ELF_RESULT_OK) {
                args->ret = SYS_RES_KERNEL_ERR;
                break;
            }
            if (start_elf_process(&elf, kargs.info, kargs.arg_val) != 0) {
                if (elf.driver_info) kernel_free(elf.driver_info);
                ipc_cleanup_process(elf.proc);
                shm_cleanup_process(elf.proc);
                hal_destroy_address_space(elf.proc);
                kernel_free(elf.proc);
                args->ret = SYS_RES_KERNEL_ERR;
                break;
            }
            args->ret = SYS_RES_OK;
            if (hal_is_valid_user_pointer(respid)) {
                *respid = elf.proc->id;
            }
            break;
        }
        
        case SYS_FORK: {
            process_t* parent = current_thread->owner;
            process_t* child = create_process(parent->name);
            if (!child) {
                args->ret = SYS_RES_KERNEL_ERR;
                break;
            }

            hal_copy_address_space(parent->page_directory, child->page_directory);
            // Copying the parent's user pages also copied its PEB/table backing.
            // Rebind these per-process metadata pages to the child's allocations.
            uint64_t copied_peb = hal_get_phys((uint64_t)child->page_directory, PEB_VIRT_ADDR);
            uint64_t copied_table = hal_get_phys((uint64_t)child->page_directory, 0x600000000000ULL);
            if (!hal_map_page_in_space((uint64_t)child->page_directory, PEB_VIRT_ADDR,
                                       child->peb_phys_page, 0x5) ||
                !hal_map_page_in_space((uint64_t)child->page_directory, 0x600000000000ULL,
                                       child->shm_table_phys_page, 0x5)) {
                shm_cleanup_process(child);
                hal_destroy_address_space(child);
                kernel_free(child);
                args->ret = SYS_RES_KERNEL_ERR;
                break;
            }
            if (copied_peb && copied_peb != child->peb_phys_page) pmm_free_block(copied_peb);
            if (copied_table && copied_table != child->shm_table_phys_page) pmm_free_block(copied_table);
            hal_flush_tlb();

            thread_t* child_thread = create_thread_core((uint64_t)child->page_directory, child, THREAD_BLOCKED);
            if (!child_thread) {
                hal_destroy_address_space(child);
                kernel_free(child);
                args->ret = SYS_RES_KERNEL_ERR;
                break;
            }
			
			child->main_thread = child_thread;
            
            // create_thread_core() не создаёт TLS/TCB: у ребёнка нет
            // fs_base, хотя page tables унаследованы и TLS-страница
            // процесса у него есть. Копируем дескриптор TCB.
            child_thread->fs_base = current_thread->fs_base;
            child_thread->tcb_phys_page = current_thread->tcb_phys_page;
            child_thread->tcb_page_offset = current_thread->tcb_page_offset;
            
            hal_prepare_fork_context(current_thread, child_thread);
            
            child_thread->state = THREAD_READY;
            
            args->ret = child->id;
            break;
        }
        
        case SYS_EXEC: {
            spawn_args_t* user_sargs = (spawn_args_t*)args->arg1;
            
            if (!hal_is_valid_user_pointer(user_sargs)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
            
            spawn_args_t kargs;
            kernel_memcpy(&kargs, user_sargs, sizeof(spawn_args_t));
            
            if (!hal_is_valid_user_pointer(kargs.name) || 
                !hal_is_valid_user_pointer(kargs.data) || 
                (kargs.info && !hal_is_valid_user_pointer(kargs.info))) {
                args->ret = SYS_RES_INVALID;
                break;
            }
            if (kargs.size == 0 || kargs.size > (uint64_t)0x40000000) {
                args->ret = SYS_RES_INVALID;
                break;
            }
			
			int valid = 1;
            for (uint64_t i = 0; i < kargs.size; i += 4096) {
                if (!hal_is_valid_user_pointer(kargs.data + i)) { valid = 0; break; }
            }
            if (!valid || !hal_is_valid_user_pointer(kargs.data + kargs.size - 1)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
			
            if (pmm_get_free_blocks() < 1024) {
                args->ret = SYS_RES_OOM;
                break;
            }
            uint64_t free_bytes = (pmm_get_free_blocks() - 1024) * 4096;
			
			if (kargs.size > free_bytes) {
                args->ret = SYS_RES_OOM;
                break;
            }
            
            uint8_t* k_data = (uint8_t*)kernel_malloc(kargs.size);
            if (!k_data) {
                args->ret = SYS_RES_KERNEL_ERR;
                break;
            }
            kernel_memcpy(k_data, kargs.data, kargs.size);
            
            process_t* proc = current_thread->owner;
            uint64_t replacement_peb = pmm_alloc_block();
            if (!replacement_peb) {
                kernel_free(k_data);
                args->ret = SYS_RES_KERNEL_ERR;
                break;
            }
            void* old_peb_virt = temp_map(proc->peb_phys_page);
            void* new_peb_virt = temp_map(replacement_peb);
            kernel_memcpy(new_peb_virt, old_peb_virt, PAGE_SIZE);
            temp_unmap(new_peb_virt);
            temp_unmap(old_peb_virt);
            proc->peb_phys_page = replacement_peb;

            shm_cleanup_process(proc);
            hal_destroy_address_space(proc);

            proc->page_directory = hal_create_address_space();
            if (!proc->page_directory) {
                kill_thread(current_thread, -1);
                schedule();
                kunreach_safe(KGUARD_DETECT, "Killed thread resumed after SYS_EXEC address-space failure");
            }
            if (!hal_map_page_in_space((uint64_t)proc->page_directory, PEB_VIRT_ADDR,
                                       proc->peb_phys_page, 0x5)) {
                kill_thread(current_thread, -1);
                schedule();
                kunreach_safe(KGUARD_DETECT, "Killed thread resumed after SYS_EXEC PEB mapping failure");
            }
            proc->next_shm_vaddr = 0x600000000000ULL;
            shm_table_process_init(proc);
            if (!proc->shm_table_phys_page) {
                kill_thread(current_thread, -1);
                schedule();
                kunreach_safe(KGUARD_DETECT, "Killed thread resumed after SYS_EXEC SHM table failure");
            }
            
            elf_load_result_t elf;
            load_elf_raw_proc(proc, k_data, kargs.size, &elf);

            kernel_free(k_data);
            if (elf.driver_info) {
                kernel_free(elf.driver_info);
                elf.driver_info = 0;
            }
            
            if (elf.result != ELF_RESULT_OK) {
                kill_thread(current_thread, -1);
                schedule();
                kunreach_safe(KGUARD_DETECT, "Killed thread resumed after SYS_EXEC ELF failure",
                              elf.result, current_thread, proc);
            }
            
            uint64_t info_addr = 0;
            if (kargs.info) {
                info_addr = (uint64_t)prepare_child_startup_info(proc, kargs.info);
            }
            
            uint64_t user_stack_virt = 0x0000700000000000;
            uint64_t stack_pages = 8;

            for (uint64_t i = 0; i < stack_pages; i++) {
                uint64_t phys_page = pmm_alloc_block();
                if (phys_page == 0) {
                    kill_thread(current_thread, -1);
                    schedule();
                    kunreach_safe(KGUARD_DETECT, "Killed thread resumed after SYS_EXEC stack OOM");
                }
                if (!hal_map_page_in_space((uint64_t)proc->page_directory,
                                           user_stack_virt - i * PAGE_SIZE, phys_page, 0x7)) {
                    pmm_free_block(phys_page);
                    kill_thread(current_thread, -1);
                    schedule();
                    kunreach_safe(KGUARD_DETECT, "Killed thread resumed after SYS_EXEC stack mapping failure");
                }
                void* ptr = temp_map(phys_page);
                kernel_memset(ptr, 0, 4096);
                temp_unmap(ptr);
            }
            uint64_t user_rsp = user_stack_virt + 4096;
            user_rsp = (user_rsp & ~0xFULL) - 8;
            
            hal_set_exec_context(args->arch_context, elf.entry_point, user_rsp, info_addr, kargs.arg_val);
            
            args->ret = SYS_RES_OK;
            hal_set_current_address_space((uint64_t)proc->page_directory);
            break;
        }
		
		case SYS_SLEEP: {
			sleep(args->arg1);
			args->ret = SYS_RES_OK;
			break;
		}
		
		case SYS_EDIT_SYSTEM_FLAGS: {
			uint32_t flags = (uint32_t)args->arg1;
			
			driver_info_t* drv = get_driver_by_pid(current_thread->owner->id);
			if (!drv) {
				args->ret = SYS_RES_INVALID;
                break;
			}
			
			if (!(drv->driver_perms & DRV_PERM_EDIT_SYSTEM_FLAGS)) {
				args->ret = SYS_RES_NO_PERM;
                break;
			}
			
			state.system_flags = flags;
			
			args->ret = SYS_RES_OK;
            break;
		}
		
		case SYS_MAP_PHYS: {
            uint64_t phys_addr = args->arg1;
            uint64_t size_bytes = args->arg2;
            uint64_t* out_vaddr = (uint64_t*)args->arg3;
            
            if (!hal_is_valid_user_pointer(out_vaddr)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
            
            driver_info_t* drv = get_driver_by_pid(current_thread->owner->id);
            if (!drv || !(drv->driver_perms & DRV_PERM_PHYS_MAP)) {
                args->ret = SYS_RES_NO_PERM;
                break;
            }
            
            uint64_t pages = (size_bytes + 4095) / 4096;
            uint64_t phys_aligned = phys_addr & ~4095ULL;
            
            uint64_t virt_addr = current_thread->owner->next_shm_vaddr;
            current_thread->owner->next_shm_vaddr += (pages * 4096);
            
            for (uint64_t i = 0; i < pages; i++) {
                hal_map_page_in_space((uint64_t)current_thread->owner->page_directory, 
                                      virt_addr + (i * 4096), 
                                      phys_aligned + (i * 4096), 
                                      0x207);
            }
            *out_vaddr = virt_addr;
            
            args->ret = SYS_RES_OK;
            break;
        }
		
		case SYS_GET_SPEC_INFO: {
            uint64_t info_id = args->arg1;
            void* out_buffer = (void*)args->arg2;
			uint64_t out_size = args->arg3;
            
            if (!hal_is_valid_user_pointer(out_buffer)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
			
			driver_info_t* drv = get_driver_by_pid(current_thread->owner->id);
			if (!drv) {
				args->ret = SYS_RES_NO_PERM;
                break;
			}
			
			if (!(drv->driver_perms & DRV_PERM_GET_SPEC_INFO)) {
				args->ret = SYS_RES_NO_PERM;
                break;
			}
            
            if (info_id == SPEC_INFO_VIDEO) {
				if (out_size < sizeof(sys_video_t)) {
					args->ret = SYS_RES_INVALID;
					break;
				}
                sys_video_t* uinfo = (sys_video_t*)out_buffer;
                
                uinfo->framebuffer_addr = video->framebuffer_addr;
                uinfo->width = video->width;
                uinfo->height = video->height;
                uinfo->pitch = video->pitch;
                uinfo->bpp = video->bpp;
                uinfo->red_mask_size = video->red_mask_size;
                uinfo->red_mask_shift = video->red_mask_shift;
                uinfo->green_mask_size = video->green_mask_size;
                uinfo->green_mask_shift = video->green_mask_shift;
                uinfo->blue_mask_size = video->blue_mask_size;
                uinfo->blue_mask_shift = video->blue_mask_shift;
                
                args->ret = SYS_RES_OK;
            }
			else if (info_id == SPEC_INFO_BOOT_DISK) {
				if (out_size < sizeof(sys_boot_disk_t)) {
					args->ret = SYS_RES_INVALID;
					break;
				}
				sys_boot_disk_t* uinfo = (sys_boot_disk_t*)out_buffer;
                
				uinfo->type = disk->type;
				uinfo->specific.mbr.part_lba = disk->specific.mbr.part_lba;
				uinfo->specific.mbr.drive_sign = disk->specific.mbr.drive_sign;
				kernel_memcpy(uinfo->specific.gpt.uuid, disk->specific.gpt.uuid, sizeof(disk->specific.gpt.uuid));
                
                args->ret = SYS_RES_OK;
			}
            else {
                args->ret = SYS_RES_NOTFOUND;
            }
            break;
        }

		case SYS_SET_PROCESS_AUTH: {
            apid_t target_pid = (apid_t)args->arg1;
            uint64_t new_auth_raw = args->arg2;
            
            process_t* caller = current_thread->owner;
            
            if (caller->id != get_driver_pid(DT_INIT) && 
                caller->id != get_driver_pid(DT_AUTH)) {
                args->ret = SYS_RES_NO_PERM;
                break;
            }
            
            if (target_pid == 0) target_pid = caller->id;
            
            process_t* target = get_process_by_id(target_pid);
            if (!target) {
                args->ret = SYS_RES_NOTFOUND;
                break;
            }
            
            uint64_t irq = hal_irq_save();
            
            target->user.raw = new_auth_raw;
			
			aos_peb_t* peb = (aos_peb_t*)temp_map(target->peb_phys_page);
			peb->user.raw = new_auth_raw;
			temp_unmap((void*)peb);
            
            hal_irq_restore(irq);
            
            args->ret = SYS_RES_OK;
            break;
        }
		case SYS_SET_IPC_LIMIT: {
            apid_t target_pid = (apid_t)args->arg1;
			uint64_t new_limit = args->arg2;
            
            if (new_limit > 1000000) {
                args->ret = SYS_RES_INVALID;
                break;
            }
			
			process_t* target = (target_pid == 0) ? (current_thread->owner) : (get_process_by_id(target_pid));
			if (!target) {
                args->ret = SYS_RES_NOTFOUND;
                break;
            }
            
            target->ipc_queue_limit = new_limit;
            args->ret = SYS_RES_OK;
            break;
        }
		case SYS_SET_THREAD_STATE: {
			atid_t tid = (atid_t)args->arg1;
			thread_state_t state = (thread_state_t)args->arg2;
            uint64_t irq = hal_irq_save();
			thread_t* th = get_thread_by_id(tid);
			if (!th) {
				args->ret = SYS_RES_NOTFOUND;
				break;
			}
			th->state = state;
			args->ret = SYS_RES_OK;
            hal_irq_restore(irq);
            break;
        }
		case SYS_SET_THREAD_PRIORITY: {
				atid_t target_tid = (atid_t)args->arg1;
				thread_prio_t new_prio = (thread_prio_t)args->arg2;
				
				if (new_prio >= THREAD_PRIO_LEVELS) {
					args->ret = SYS_RES_INVALID;
					break;
				}
				
				thread_t* target = (target_tid == 0) ? current_thread : get_thread_by_id(target_tid);
				if (!target) {
					args->ret = SYS_RES_NOTFOUND;
					break;
				}
				
				target->priority = new_prio;
				args->ret = SYS_RES_OK;
				break;
			}
		case SYS_SET_DRIVER_STATUS: {
			apid_t target_pid = (apid_t)args->arg1;
			driver_status_t status = (driver_status_t)args->arg2;

			if (target_pid != 0) {
				args->ret = SYS_RES_KERNEL_ERR;
				break;
			}
			driver_info_t* target = (target_pid == 0) ? get_driver_by_pid(current_thread->owner->id) : get_driver_by_pid(target_pid);
			if (!target) {
				args->ret = SYS_RES_NOTFOUND;
				break;
			}
			target->status = status;
			args->ret = SYS_RES_OK;
			break;
		}
		case SYS_IPC_REPLY: {
            message_t* in_msg = (message_t*)args->arg1;
            message_t* out_msg = (message_t*)args->arg2;
			if (!hal_is_valid_user_pointer(in_msg) || 
                !hal_is_valid_user_pointer((uint8_t*)in_msg + sizeof(message_t) - 1)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
            if (!hal_is_valid_user_pointer(out_msg) || 
                !hal_is_valid_user_pointer((uint8_t*)out_msg + sizeof(message_t) - 1)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
            args->ret = ipc_reply(in_msg, out_msg);
            break;
        }
		case SYS_IPC_REQUEUE: {
            message_t* msg = (message_t*)args->arg1;
			if (!hal_is_valid_user_pointer(msg) || 
                !hal_is_valid_user_pointer((uint8_t*)msg + sizeof(message_t) - 1)) {
                args->ret = SYS_RES_INVALID;
                break;
            }
            args->ret = ipc_requeue(msg);
            break;
        }
        default: {
            args->ret = SYS_RES_INVALID;
            break;
        }
    }
}