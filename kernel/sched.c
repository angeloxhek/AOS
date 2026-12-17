#include <kernel/internal.h>

#define CLDIFF_H_NOFORCEINLINE
#define CLDIFF_H_NOAVX
#include <cldiff.h>

// -------------------------
//        Scheduler
// -------------------------

void init_scheduler() {
#define _(x) x+=(x*x|5)
	uint64_t tsc = hal_get_random_seed();
    kprng_p = tsc ^ (uint64_t)(&kernel_process);
	_(tsc);
    kprng_g = (boot_time ^ tsc) + kprng_p;
	_(tsc);
    kprng_w = (uint64_t)(&kernel_process) + (tsc * (kprng_p + kprng_g));
	_(tsc);
    kprng_x = ((tsc >> 32) | 1ULL) + ((kprng_g ^ kprng_w) * kprng_g);
#undef _
	
    kernel_memset(&kernel_process, 0, sizeof(process_t));
    kernel_process.id = 0;
	kernel_process.user.user.uid = 1;
	kernel_process.user.user.gid = 0;
    kernel_memcpy(kernel_process.name, "KERNEL", 6);
    kernel_process.page_directory = (uint64_t*)hal_get_current_address_space();
    kernel_process.ipc_queue_limit = 256;
    
    thread_t* kthread = (thread_t*)kernel_malloc(sizeof(thread_t));
    if (unlikely(!kthread)) kernel_error(0x5, 0, 0, 0, 0);
    kernel_memset(kthread, 0, sizeof(thread_t));
    kthread->stack_base = (uint64_t)kernel_stack;
    
    hal_init_current_thread(kthread);
    
    kthread->state = 1;
    kthread->owner = &kernel_process;
    kernel_process.active_threads = 1;
    kthread->next = kthread;
    kthread->tid = thread_count;
    thread_count++;
    current_thread = kthread;
    ready_queue = kthread;
}

thread_t* create_thread_core(uint64_t root_phys, process_t* owner, thread_state_t state) {
    thread_t* t = (thread_t*)kernel_malloc(sizeof(thread_t));
    if (unlikely(!t)) return 0;
    kernel_memset(t, 0, sizeof(thread_t));
    
    void* stack = kernel_malloc(KERNEL_STACK_SIZE);
    if (unlikely(!stack)) {
        kernel_free(t);
        return 0;
    }
    kernel_memset(stack, 0, KERNEL_STACK_SIZE);
    t->stack_base = (uint64_t)stack;
    
    t->rsp = (uint64_t)stack + KERNEL_STACK_SIZE; 
    t->cr3 = root_phys;
    
    t->state = state;
    t->tid = thread_count;
    thread_count++;
    t->owner = owner;
    if (owner) owner->active_threads++;
	t->priority = THREAD_PRIO_NORMAL;
    
    if (ready_queue == 0) {
        ready_queue = t;
        t->next = t;
    } else {
        t->next = ready_queue->next;
        ready_queue->next = t;
    }
    return t;
}

static void discard_unstarted_thread(thread_t* t) {
    uint64_t irq = hal_irq_save();
    if (ready_queue == t && t->next == t) {
        ready_queue = 0;
    } else if (ready_queue) {
        thread_t* prev = ready_queue;
        while (prev->next != t && prev->next != ready_queue) prev = prev->next;
        if (prev->next == t) {
            prev->next = t->next;
            if (ready_queue == t) ready_queue = t->next;
        }
    }
    kassert(KGUARD_DETECT, "Discarding thread with invalid owner count",
            !t->owner || t->owner->active_threads == 0,
            t, t->owner, t->owner ? t->owner->active_threads : 0);
    t->owner->active_threads--;
    if (t->stack_base && t->stack_base != (uint64_t)kernel_stack) {
        kernel_free((void*)t->stack_base);
    }
    kernel_free(t);
    hal_irq_restore(irq);
}

thread_t* create_user_thread(uint64_t entry_point, uint64_t user_stack, uint64_t cr3_phys, process_t* proc, thread_state_t state, uint64_t arg1, uint64_t arg2) {
    if (!proc || !proc->page_directory || proc->tls_mem_size > UINT64_MAX - 0x30 - (PAGE_SIZE - 1)) return 0;
    uint64_t irq = hal_irq_save();
    thread_t* t = create_thread_core(cr3_phys, proc, state);
	
	if (unlikely(!t)) {
		hal_irq_restore(irq);
		return 0;
	}

    uint64_t tcb_size = 0x30;
    uint64_t total_tls_size = proc->tls_mem_size + tcb_size;

    uint64_t alloc_pages = (total_tls_size + 4096 - 1) / 4096;
    uint64_t tls_virt = HAL_USER_TLS_BASE;

    uint64_t mapped_tls_pages = 0;
    for (; mapped_tls_pages < alloc_pages; mapped_tls_pages++) {
        uint64_t phys = pmm_alloc_block();
        if (!phys) {
            for (uint64_t j = 0; j < mapped_tls_pages; j++) {
                uint64_t virt = tls_virt + j * PAGE_SIZE;
                uint64_t allocated_phys = hal_get_phys(cr3_phys, virt);
                hal_map_page_in_space(cr3_phys, virt, 0, 0);
                if (allocated_phys) pmm_free_block(allocated_phys);
            }
            discard_unstarted_thread(t);
            hal_irq_restore(irq);
            return 0;
        }
        if (!hal_map_page_in_space(cr3_phys, tls_virt + mapped_tls_pages * PAGE_SIZE,
                                   phys, 0x7)) {
            pmm_free_block(phys);
            for (uint64_t j = 0; j < mapped_tls_pages; j++) {
                uint64_t virt = tls_virt + j * PAGE_SIZE;
                uint64_t allocated_phys = hal_get_phys(cr3_phys, virt);
                hal_map_page_in_space(cr3_phys, virt, 0, 0);
                if (allocated_phys) pmm_free_block(allocated_phys);
            }
            discard_unstarted_thread(t);
            hal_irq_restore(irq);
            return 0;
        }
    }

    uint64_t old_space = hal_get_current_address_space();
    hal_set_current_address_space(cr3_phys);

    if (proc->tls_mem_size > 0) {
        kernel_memcpy((void*)tls_virt, (void*)proc->tls_image_vaddr, proc->tls_file_size);
        kernel_memset((void*)(tls_virt + proc->tls_file_size), 0, proc->tls_mem_size - proc->tls_file_size);
    }

    uint64_t fs_base = tls_virt + proc->tls_mem_size;
    aos_tcb_t* tcb = (aos_tcb_t*)fs_base;

    tcb->tcb_self     = (void*)fs_base;
    tcb->tid          = t->tid;
    tcb->pid          = t->owner->id;
	spinlock_acquire(&kprng_lock);
    tcb->stack_canary = cldiffv3_fast(&kprng_p, &kprng_g, &kprng_w, &kprng_x);
	tcb->prng_p       = (kprng_p ^ kprng_w) + (kprng_g ^ kprng_x);
	tcb->prng_w       = (kprng_w - ~kprng_x) ^ (~kprng_p - kprng_g);
	tcb->prng_g       = (~tcb->stack_canary * (tcb->tid + tcb->pid)) + ((~tcb->prng_p) & (~tcb->prng_w));
	tcb->prng_x       = (~(tcb->prng_p + tcb->prng_w + tcb->prng_g)) + ((kprng_x ^ fs_base) * (kprng_x ^ (uint64_t)t->stack_base) | 0x05050505);
	spinlock_release(&kprng_lock);

    hal_set_current_address_space(old_space);
    
    t->fs_base = fs_base;
	uint64_t tcb_virt_page = fs_base & ~4095ULL;
    t->tcb_page_offset     = fs_base & 4095ULL;
    t->tcb_phys_page = hal_get_phys(cr3_phys, tcb_virt_page);

    hal_setup_user_thread(t, entry_point, user_stack, arg1, arg2);
    
    hal_irq_restore(irq);
	return t;
}

thread_t* create_kernel_thread(void (*entry)(void), thread_state_t state) {
    uint64_t irq = hal_irq_save();
    thread_t* t = create_thread_core(hal_get_current_address_space(), &kernel_process, state);
	
	if (unlikely(!t)) {
		hal_irq_restore(irq);
		return 0;
	}
    
    hal_setup_kernel_thread(t, (uint64_t)entry);
    
    hal_irq_restore(irq);
	return t;
}

void schedule() {
    kassert(KGUARD_DETECT, "Scheduler core state is incomplete",
            !current_thread || !ready_queue || !idle_thread_ptr,
            current_thread, ready_queue, idle_thread_ptr);
	uint64_t irq = hal_irq_save();
    if (ready_queue) {
        thread_t* t = ready_queue;
        do {
            if (t->state == THREAD_BLOCKED && t->wake_up_time > 0) {
                if (ticks >= t->wake_up_time) {
                    t->state = THREAD_READY;
                    t->wake_up_time = 0;
                }
            }
            t = t->next;
        } while (t != ready_queue);
    }

    thread_t* prev = current_thread;
    thread_t* next = 0;

    if (ready_queue) {
        thread_t* start_node = ready_queue;
        
        if (prev && prev->state != THREAD_ZOMBIE && prev != idle_thread_ptr) {
            if (prev->next != 0) {
                start_node = prev->next;
            }
        }

        for (thread_prio_t current_prio = 0; current_prio < THREAD_PRIO_LEVELS; current_prio++) {
            thread_t* temp = start_node;
            
            do {
                if ((temp->state == THREAD_READY || temp->state == THREAD_RUNNING) && 
                    temp->priority == current_prio) {
                    next = temp;
                    break;
                }
                temp = temp->next;
            } while (temp != start_node);

            if (next) break;
        }
    }

    if (!next) {
        next = idle_thread_ptr;
    }
    kassert(KGUARD_DETECT, "Scheduler selected a thread outside the ready set",
            !next || !next->owner || !next->next,
            next, next ? next->owner : 0, next ? next->next : 0);

    if (next == prev) {
		hal_irq_restore(irq);
        return;
    }
    
    current_thread = next;
    
    if (prev->state == THREAD_RUNNING) {
        prev->state = THREAD_READY;
    }
    next->state = THREAD_RUNNING;
    
    hal_switch_task(prev, next);
	hal_irq_restore(irq);
}

int kill_thread(thread_t* target, int exit_code) {
    if (!target) return SYS_RES_INVALID;
    if (target->tid == 1) return SYS_RES_NO_PERM;
    if (target->state == THREAD_ZOMBIE) return SYS_RES_INVALID;
    uint64_t irq = hal_irq_save();

    kassert(KGUARD_DETECT, "Thread/process lifecycle counters are inconsistent",
            !target->owner || target->owner->active_threads == 0,
            target, target->owner, target->owner ? target->owner->active_threads : 0);
    target->owner->active_threads--;
    target->owner->zombie_threads++;
    if (target->owner->main_thread == target) target->owner->main_thread = 0;
    target->state = THREAD_ZOMBIE;
    target->exit_code = exit_code;

    if (target->next == target) {
        if (ready_queue == target) ready_queue = 0;
    } else {
        thread_t* prev = target;
        while (prev->next != target) {
            prev = prev->next;
        }
        prev->next = target->next;
        if (ready_queue == target) {
            ready_queue = target->next;
        }
    }
	
	target->next = 0; 
    target->next_zombie = zombies_list;
    zombies_list = target;
    
    hal_irq_restore(irq);
    return SYS_RES_OK;
}

thread_t* get_thread_by_id(atid_t tid) {
    thread_t* t = ready_queue;
    if (!t) return 0;
    do {
        if (t->tid == tid) return t;
        t = t->next;
    } while (t != ready_queue);
    return 0;
}

process_t* get_process_by_id(apid_t pid) {
    thread_t* t = ready_queue;
    if (!t) return 0;
    do {
        if (t->owner && t->owner->id == pid) return t->owner;
        t = t->next;
    } while (t != ready_queue);
    return 0;
}

uint64_t get_thread_list(apid_t target_pid, atid_t* user_buffer, uint64_t* max_elements) {
	if (!user_buffer || !max_elements) return 0;
	uint64_t count = 0;
	uint64_t mx = *max_elements;
	thread_t* t = ready_queue;
	*max_elements = 0;
	if (t) {
		do {
			if (count < mx && (target_pid == 0 || t->owner->id == target_pid)) {
				user_buffer[count++] = t->tid;
			}
			t = t->next;
			(*max_elements)++;
		} while (t != ready_queue);
	}
	return count;
}

uint64_t get_proc_list(apid_t* user_buffer, uint64_t* max_elements) {
	if (!user_buffer || !max_elements) return 0;
	uint64_t count = 0;
	thread_t* t = ready_queue;
	uint64_t mx = *max_elements;
	*max_elements = 0;
	if (t) {
		do {
			apid_t pid = t->owner->id;
			int is_duplicate = 0;
			for (uint64_t i = 0; i < count; i++) {
				if (user_buffer[i] == pid) {
					is_duplicate = 1;
					break;
				}
			}
			if (!is_duplicate && count < mx) {
				user_buffer[count++] = pid;
			}
			t = t->next;
			(*max_elements)++;
		} while (t != ready_queue);
	}
	return count;
}

void sleep(uint64_t ms) {
    uint64_t ticks_to_wait = ms / 10;
    if (ticks_to_wait == 0 && ms > 0) ticks_to_wait = 1;

    uint64_t irq = hal_irq_save();
    current_thread->wake_up_time = ticks + ticks_to_wait;
    current_thread->state = THREAD_BLOCKED;

    schedule();
    hal_irq_restore(irq);
}

void get_time_info(time_info_t* out) {
	if (unlikely(!out)) return;
	out->uptime = ticks;
	out->boot_time = boot_time;
	out->frequency = TIMER_FREQ;
}