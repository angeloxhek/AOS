#include <kernel/internal.h>
#include <kernel/fonts.h>

extern uint32_t boot_ver;

const uint8_t (*font)[256][16];

int cursor_x = 0;
int cursor_y = 0;
uint32_t bg_color = 0x00000000;
boot_video_t* video;
boot_disk_t* disk;
st_flags_t state;

const char* const kernel_messages[] = {
	"NO_ERROR_DEBUG",
	"STACK_SMASHING_DETECTED",
	"STARTUP_ERROR",
	"KGUARD_DETECT",
	"INITRD_ERROR",
	"MEMORY_ERROR",
	"DRIVER_ERROR",
	"ISR_ERROR",
	"BOOT_INFO_INVALID"
};

uint64_t* bitmap = 0;
uint64_t max_blocks = 0;
uint64_t used_blocks = 0;
uint64_t bitmap_size = 0;

malloc_header_t* free_list_start = (malloc_header_t*)HAL_HEAP_START;
uint64_t heap_current_limit = HAL_HEAP_START;
int malloc_initialized = 0;

__attribute__((aligned(16)))
uint8_t kernel_stack[16384];

process_t kernel_process;
thread_t* current_thread;
thread_t* ready_queue;
atid_t thread_count = 0;
thread_t* zombies_list = 0;
thread_t* idle_thread_ptr = 0;

spinlock_t kprint_lock = 0;
spinlock_t heap_lock = 0;
spinlock_t pmm_lock = 0;
volatile uint64_t ticks = 0;
uint64_t boot_time = 0;

driver_info_t* drivers_list_head;
apid_t input_driver_pid = 0;

shm_object_t* shm_global_list = 0;
uint64_t next_shm_id = 1;

uint64_t kprng_p = 0;
uint64_t kprng_g = 0;
uint64_t kprng_w = 0;
uint64_t kprng_x = 0;
spinlock_t kprng_lock = 0;


// --------------------------
//       Time Utils
// --------------------------

uint8_t bcd_to_bin(uint8_t bcd) {
    return (bcd & 0x0F) + ((bcd >> 4) * 10);
}

uint64_t rtc_to_unix(uint8_t sec, uint8_t min, uint8_t hour, 
                     uint8_t day, uint8_t month, uint8_t year) {
    int y = 2000 + year;
    if (y < 1970) y += 100;
    
    int leap;
    int years = y - 1970;
    int days;
    
    leap = (years + 2) / 4;
    if (y % 400 == 0 || (y % 4 == 0 && y % 100 != 0)) {
        leap--;
    }
    
    static const int month_days[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    int md = 0;
    for (int i = 0; i < month - 1; i++) {
        md += month_days[i];
    }
    
    days = years * 365 + leap + md + day - 1;
    if (month > 2 && (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0))) {
        days++;
    }
    
    return (uint64_t)days * 86400 + hour * 3600 + min * 60 + sec;
}


// --------------------------
//        Data Utils
// --------------------------

void* kernel_memset(void* ptr, int value, size_t n) {
	if (unlikely(n == 0)) return ptr;
	kguard_if ("Null pointer in kernel_memset", !ptr, ptr, value, n) return ptr;
    uint8_t* p8 = (uint8_t*)ptr;
    uint8_t byte_val = (uint8_t)value;
    if (n < sizeof(uintptr_t) * 2) {
        while (n--) *p8++ = byte_val;
        return ptr;
    }
    while (((uintptr_t)p8 & (sizeof(uintptr_t) - 1)) != 0) {
        *p8++ = byte_val;
        n--;
    }
    uintptr_t pattern = byte_val;
    pattern |= pattern << 8;
#if UINTPTR_MAX >= 0xFFFFFFFFU
    pattern |= pattern << 16;
#endif
#if UINTPTR_MAX >= 0xFFFFFFFFFFFFFFFFULL
    pattern |= pattern << 32;
#endif
    aligned_word_t* p_word = (aligned_word_t*)p8;
    size_t words = n / sizeof(uintptr_t);
    size_t unrolled = words >> 3;
    while (unrolled--) {
        p_word[0] = pattern; p_word[1] = pattern;
        p_word[2] = pattern; p_word[3] = pattern;
        p_word[4] = pattern; p_word[5] = pattern;
        p_word[6] = pattern; p_word[7] = pattern;
        p_word += 8;
    }
    size_t rem_words = words & 7;
    while (rem_words--) *p_word++ = pattern;
    p8 = (uint8_t*)p_word;
    size_t rem_bytes = n & (sizeof(uintptr_t) - 1);
    while (rem_bytes--) *p8++ = byte_val;
    return ptr;
}

void* kernel_memcpy(void* dest, const void* src, size_t n) {
	if (unlikely(n == 0)) return dest;
	kguard_if ("Null pointer in kernel_memcpy", !dest || !src, dest, src, n) return dest;
    uint8_t* d8 = (uint8_t*)dest;
    const uint8_t* s8 = (const uint8_t*)src;
    if (n < sizeof(uintptr_t) * 2) {
        while (n--) *d8++ = *s8++;
        return dest;
    }
    while (((uintptr_t)d8 & (sizeof(uintptr_t) - 1)) != 0) {
        *d8++ = *s8++;
        n--;
    }
#if FAST_UNALIGNED_ACCESS
    aligned_word_t* d_word = (aligned_word_t*)d8;
    const unaligned_word_t* s_word = (const unaligned_word_t*)s8;
    size_t words = n / sizeof(uintptr_t);
    size_t unrolled = words >> 3;
    while (unrolled--) {
        d_word[0] = s_word[0]; d_word[1] = s_word[1];
        d_word[2] = s_word[2]; d_word[3] = s_word[3];
        d_word[4] = s_word[4]; d_word[5] = s_word[5];
        d_word[6] = s_word[6]; d_word[7] = s_word[7];
        d_word += 8; s_word += 8;
    }
    size_t rem_words = words & 7;
    while (rem_words--) *d_word++ = *s_word++;
    d8 = (uint8_t*)d_word;
    s8 = (const uint8_t*)s_word;
    n &= (sizeof(uintptr_t) - 1);
#else
    if (((uintptr_t)s8 & (sizeof(uintptr_t) - 1)) == 0) {
        aligned_word_t* d_word = (aligned_word_t*)d8;
        const aligned_word_t* s_word = (const aligned_word_t*)s8;
        size_t words = n / sizeof(uintptr_t);
        size_t unrolled = words >> 3;
        while (unrolled--) {
            d_word[0] = s_word[0]; d_word[1] = s_word[1];
            d_word[2] = s_word[2]; d_word[3] = s_word[3];
            d_word[4] = s_word[4]; d_word[5] = s_word[5];
            d_word[6] = s_word[6]; d_word[7] = s_word[7];
            d_word += 8; s_word += 8;
        }
        size_t rem_words = words & 7;
        while (rem_words--) *d_word++ = *s_word++;
        d8 = (uint8_t*)d_word;
        s8 = (const uint8_t*)s_word;
        n &= (sizeof(uintptr_t) - 1);
    } else {
        size_t unrolled_bytes = n >> 3;
        while (unrolled_bytes--) {
            d8[0] = s8[0]; d8[1] = s8[1]; d8[2] = s8[2]; d8[3] = s8[3];
            d8[4] = s8[4]; d8[5] = s8[5]; d8[6] = s8[6]; d8[7] = s8[7];
            d8 += 8; s8 += 8;
        }
        n &= 7;
    }
#endif
    while (n--) *d8++ = *s8++;
    return dest;
}

int kernel_strcmp(const char* s1, const char* s2) {
    if (unlikely(s1 == s2)) return 0;
	kguard_if ("Null pointer in kernel_strcmp", !s1 || !s2, s1, s2) return !s1 ? -1 : 1;
    const uint8_t* a8 = (const uint8_t*)s1;
    const uint8_t* b8 = (const uint8_t*)s2;
    while (((uintptr_t)a8 & (sizeof(uintptr_t) - 1)) != 0) {
        if (*a8 != *b8 || *a8 == '\0') return (int)*a8 - (int)*b8;
        a8++; b8++;
    }
#if FAST_UNALIGNED_ACCESS
    while (SAFE_WORD_READ(b8)) {
        uintptr_t w1 = *(const aligned_word_t*)a8;
        uintptr_t w2 = *(const unaligned_word_t*)b8;
        if (w1 != w2 || HAS_ZERO_BYTE(w1)) break;
        a8 += sizeof(uintptr_t);
        b8 += sizeof(uintptr_t);
    }
#else
    if (((uintptr_t)b8 & (sizeof(uintptr_t) - 1)) == 0) {
        const aligned_word_t* a_word = (const aligned_word_t*)a8;
        const aligned_word_t* b_word = (const aligned_word_t*)b8;
        while (1) {
            uintptr_t w1 = *a_word;
            uintptr_t w2 = *b_word;
            if (w1 != w2 || HAS_ZERO_BYTE(w1)) break;
            a_word++; b_word++;
        }
        a8 = (const uint8_t*)a_word;
        b8 = (const uint8_t*)b_word;
    }
#endif
    while (*a8 && (*a8 == *b8)) { a8++; b8++; }
    return (int)*a8 - (int)*b8;
}

static inline size_t kernel_strnlen(const char* s, size_t maxlen) {
    if (unlikely(maxlen == 0)) return 0;
	kguard_if ("Null pointer in kernel_strnlen", !s, s, maxlen) return 0;
    const uint8_t* p8 = (const uint8_t*)s;
    size_t rem = maxlen;
    while (rem > 0 && ((uintptr_t)p8 & (sizeof(uintptr_t) - 1)) != 0) {
        if (*p8 == '\0') return (size_t)((const char*)p8 - s);
        p8++; rem--;
    }
    const aligned_word_t* p_word = (const aligned_word_t*)p8;
    const size_t word_size = sizeof(uintptr_t);
    const size_t block_size = word_size * 4;
    while (rem >= block_size) {
        if (HAS_ZERO_BYTE(p_word[0])) break;
        if (HAS_ZERO_BYTE(p_word[1])) { p_word += 1; rem -= word_size; break; }
        if (HAS_ZERO_BYTE(p_word[2])) { p_word += 2; rem -= word_size * 2; break; }
        if (HAS_ZERO_BYTE(p_word[3])) { p_word += 3; rem -= word_size * 3; break; }
        p_word += 4;
        rem -= block_size;
    }
    while (rem >= word_size) {
        if (HAS_ZERO_BYTE(*p_word)) break;
        p_word++;
        rem -= word_size;
    }
    p8 = (const uint8_t*)p_word;
    while (rem > 0) {
        if (*p8 == '\0') return (size_t)((const char*)p8 - s);
        p8++; rem--;
    }
    return maxlen;
}

size_t kernel_strlcpy(char* dest, const char* src, size_t size) {
	kguard_if ("Null src in kernel_strlcpy", !src, dest, src, size) {
        if (size > 0 && dest) {
            dest[0] = '\0';
        }
        return 0;
    }
    kguard_if ("Null dest with non-zero size in kernel_strlcpy", !dest && size > 0, dest, src, size) {
        return 0;
    }
    size_t src_len = kernel_strnlen(src, SIZE_MAX);
    if (size != 0) {
        size_t copy_len = (src_len >= size) ? (size - 1) : src_len;
        if (copy_len > 0) kernel_memcpy(dest, src, copy_len);
        dest[copy_len] = '\0';
    }
    return src_len;
}

// -------------------------
//    Hardware Callbacks
// -------------------------

void kernel_on_timer_tick(void) {
    ticks++;
    kassert(KGUARD_DETECT, "Current thread is null", current_thread == 0);
	schedule();
}

void kernel_on_input_irq(int irq_number) {
    if (input_driver_pid == 0) input_driver_pid = get_driver_pid(DT_INPUT);
    if (input_driver_pid == 0) {
        hal_inb(0x60);
        return;
    }
	message_t msg;
	kernel_memset(&msg, 0, sizeof(message_t));
	msg.type = MSG_TYPE_HARDWARE; 
	msg.subtype = MSG_SUBTYPE_SEND;
	msg.param1 = HW_EVT_IRQ;
	msg.param2 = irq_number;
	msg.sender_pid = 0;
	if (ipc_forward(input_driver_pid, &msg) != SYS_RES_OK) {
		input_driver_pid = 0;
        hal_inb(0x60);
    }
}

__attribute__((noreturn)) void kernel_handle_user_exception(uint64_t int_no, uint64_t instruction_pointer, uint64_t err_code, uint64_t fault_addr) {
    kassert(KGUARD_DETECT, "User exception without thread/owner",
              !current_thread || !current_thread->owner,
              current_thread,
              current_thread ? current_thread->owner : 0,
              int_no,
              instruction_pointer);

    char buf[32];
    kprint_error("Killing process: ");
    kernel_strlcpy(buf, current_thread->owner->name, 32);
	kprint_error(buf);
    kprint_error(" (PID: ");
    uint64_to_dec(current_thread->owner->id, buf);
    kprint_error(buf);
    kprint_error(") exc=");
    uint64_to_dec(int_no, buf);
    kprint_error(buf);
    kprint_error(" err=0x");
    uint64_to_hex(err_code, buf);
    kprint_error(buf);
    kprint_error(" IP=0x");
    uint64_to_hex(instruction_pointer, buf);
    kprint_error(buf);
    if (int_no == 14) {
        kprint_error(" CR2=0x");
        uint64_to_hex(fault_addr, buf);
        kprint_error(buf);
    }
    kprint_error("\n");

    kill_thread(current_thread, -((int)int_no));
    schedule();
    kunreach_safe(KGUARD_DETECT, "Dead user thread resumed after exception");
}


// -------------------------
//           Heap
// -------------------------

int expand_heap(uint64_t size) {
    if (size > UINT64_MAX - sizeof(malloc_header_t) - (PAGE_SIZE - 1)) return 0;
    uint64_t needed_bytes = size + sizeof(malloc_header_t);
    uint64_t needed_pages = (needed_bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t start_limit = heap_current_limit;
    for (uint64_t i = 0; i < needed_pages; i++) {
        uint64_t phys = pmm_alloc_block();
        if (unlikely(!phys)) {
            uint64_t address_space = hal_get_current_address_space();
            for (uint64_t j = 0; j < i; j++) {
                uint64_t virt = start_limit + j * PAGE_SIZE;
                uint64_t allocated_phys = hal_get_phys(address_space, virt);
                hal_unmap_page(virt);
                if (allocated_phys) pmm_free_block(allocated_phys);
            }
            heap_current_limit = start_limit;
            return 0;
        }
        hal_map_page(heap_current_limit, phys, 0x3);
        heap_current_limit += PAGE_SIZE;
    }
    return 1;
}

void* kernel_malloc(uint64_t size) {
    if (unlikely(size == 0)) return 0;
    if (unlikely(size > UINT64_MAX - 15)) return 0;
	kassert(MEMORY_ERROR, "Heap init flag corrupted", (malloc_initialized != 0 && malloc_initialized != 1), malloc_initialized);
    size = (size + 15) & ~15;
    uint64_t irq = hal_irq_save();
    spinlock_acquire(&heap_lock);
    if (unlikely(!malloc_initialized)) {
        if (unlikely(!expand_heap(size))) {
            spinlock_release(&heap_lock);
            hal_irq_restore(irq);
            return 0;
        }
        free_list_start->size = (heap_current_limit - HAL_HEAP_START) - sizeof(malloc_header_t);
        free_list_start->is_free = 1;
        free_list_start->next = 0;
        malloc_initialized = 1;
    }
restart_search:
    malloc_header_t* current = free_list_start;
    malloc_header_t* last = 0;
    while (current) {
        if (current->is_free && current->size >= size) {
            if (current->size > size + sizeof(malloc_header_t) + 16) {
                malloc_header_t* next_block = (malloc_header_t*)((uint8_t*)current + sizeof(malloc_header_t) + size);
                next_block->size = current->size - size - sizeof(malloc_header_t);
                next_block->is_free = 1;
                next_block->next = current->next;

                current->size = size;
                current->next = next_block;
            }
            current->is_free = 0;
            spinlock_release(&heap_lock);
            hal_irq_restore(irq);
            return (void*)((uint8_t*)current + sizeof(malloc_header_t));
        }
        last = current;
        current = current->next;
    }
	uint64_t old_limit = heap_current_limit;
    if (expand_heap(size)) {
        if (!last) last = free_list_start;
        while(last->next) last = last->next;
        malloc_header_t* new_block = (malloc_header_t*)old_limit;
        if ((uint64_t)new_block >= heap_current_limit) {
            spinlock_release(&heap_lock);
            hal_irq_restore(irq);
            return 0;
        }
        new_block->size = (heap_current_limit - old_limit) - sizeof(malloc_header_t);
        new_block->is_free = 1;
        new_block->next = 0;
        last->next = new_block;
        goto restart_search;
    }

    spinlock_release(&heap_lock);
    hal_irq_restore(irq);
    return 0;
}

void kernel_free(void* ptr) {
    if (unlikely(!ptr)) return;
    uint64_t irq = hal_irq_save();
    spinlock_acquire(&heap_lock);
    
    malloc_header_t* header = (malloc_header_t*)((uint8_t*)ptr - sizeof(malloc_header_t));
    malloc_header_t* current = free_list_start;
    uint64_t max_headers = malloc_initialized && heap_current_limit >= HAL_HEAP_START + sizeof(malloc_header_t)
        ? (heap_current_limit - HAL_HEAP_START) / sizeof(malloc_header_t) + 1 : 0;
    uint64_t steps = 0;
    while (current && current != header && steps < max_headers) {
        kassert(MEMORY_ERROR, "Corrupt kernel heap free-list node",
                (uint64_t)current < HAL_HEAP_START ||
                (uint64_t)current > heap_current_limit - sizeof(malloc_header_t) ||
                current->size > heap_current_limit - (uint64_t)current - sizeof(malloc_header_t),
                current, current->size, heap_current_limit, steps);
        current = current->next;
        steps++;
    }
    kassert(MEMORY_ERROR, "Free pointer is not an allocated heap block",
            !malloc_initialized || !current || current != header || current->is_free ||
            (uint64_t)current < HAL_HEAP_START ||
            (uint64_t)current > heap_current_limit - sizeof(malloc_header_t) ||
            current->size > heap_current_limit - (uint64_t)current - sizeof(malloc_header_t),
            ptr, current, heap_current_limit, malloc_initialized);
    current->is_free = 1;

    current = free_list_start;
    while (current) {
        while (current->is_free && current->next && current->next->is_free &&
               ((uint8_t*)current + sizeof(malloc_header_t) + current->size == (uint8_t*)current->next)) {
            
            current->size += current->next->size + sizeof(malloc_header_t);
            current->next = current->next->next;
        }
        current = current->next;
    }
    
    spinlock_release(&heap_lock);
    hal_irq_restore(irq);
}


// -------------------------
//         Process
// -------------------------

process_t* create_process(const char* name) {
	static apid_t next_pid = 1;
	
    process_t* new_proc = (process_t*)kernel_malloc(sizeof(process_t));
    if (unlikely(!new_proc)) return 0;
    kernel_memset(new_proc, 0, sizeof(process_t));
    new_proc->id = next_pid++;
    
    new_proc->page_directory = hal_create_address_space();
    if (unlikely(!new_proc->page_directory)) {
        kernel_free(new_proc);
        return 0;
    }
	
	new_proc->peb_phys_page = pmm_alloc_block();
	if (unlikely(!new_proc->peb_phys_page)) {
		hal_destroy_address_space(new_proc);
		kernel_free(new_proc);
		return 0;
	}

    if (!hal_map_page_in_space((uint64_t)new_proc->page_directory, PEB_VIRT_ADDR,
                               new_proc->peb_phys_page, 0x5)) {
        pmm_free_block(new_proc->peb_phys_page);
        hal_destroy_address_space(new_proc);
        kernel_free(new_proc);
        return 0;
    }

	void* kvirt = temp_map(new_proc->peb_phys_page);
	kernel_memset(kvirt, 0, 4096);

	aos_peb_t* peb = (aos_peb_t*)kvirt;
	peb->pid = new_proc->id;
	peb->pending_msgs = 0;
	peb->user.raw = current_thread->owner->user.raw;
	get_time_info(&peb->startup_time);
	if (likely(name)) {
		kernel_strlcpy(peb->process_name, name, 32);
		kernel_strlcpy(new_proc->name, name, 32);
	}

	temp_unmap(kvirt);
	
	new_proc->next_shm_vaddr = 0x600000000000ULL;
    shm_table_process_init(new_proc);
    if (!new_proc->shm_table_phys_page) {
        hal_map_page_in_space((uint64_t)new_proc->page_directory, PEB_VIRT_ADDR, 0, 0);
        pmm_free_block(new_proc->peb_phys_page);
        hal_destroy_address_space(new_proc);
        kernel_free(new_proc);
        return 0;
    }
	new_proc->ipc_queue_limit = 256;
	
	new_proc->user.raw = current_thread->owner->user.raw;

    return new_proc;
}


// -------------------------
//      Driver Registry
// -------------------------

int64_t register_driver(driver_type_t type, const char* user_name, uint32_t perms, uint16_t* allowed_ports, process_t* process) {
    char name_buf[DRIVER_NAME_MAX];
    kernel_memset(name_buf, 0, DRIVER_NAME_MAX);
    if (unlikely(user_name != 0)) {
        return -1;
    }
    
    uint64_t irq = hal_irq_save();
    
    driver_info_t* cur = drivers_list_head;
    while (cur) {
        if (unlikely(type != DT_NONE && type != DT_USER && cur->type == type)) {
            hal_irq_restore(irq);
            return -2;
        }
        if (unlikely(name_buf[0] != 0 && kernel_strcmp(cur->name, name_buf) == 0)) {
            hal_irq_restore(irq);
            return -3;
        }
        cur = cur->next;
    }
    driver_info_t* new_driver = (driver_info_t*)kernel_malloc(sizeof(driver_info_t));
    if (unlikely(!new_driver)) {
        hal_irq_restore(irq);
        return -4;
    }
	if (!process) {
		new_driver->process = current_thread->owner;
		new_driver->pid = current_thread->owner->id;
	} else {
		new_driver->process = process;
		new_driver->pid = process->id;
	}
    new_driver->type = type;
    kernel_memcpy(new_driver->name, name_buf, DRIVER_NAME_MAX);
	new_driver->driver_perms = perms;
	kernel_memcpy(new_driver->allowed_ports, allowed_ports, ALLOWED_PORTS_MAX*sizeof(uint16_t));
    new_driver->status = DRV_STAT_CREATED;
    new_driver->next = drivers_list_head;
    drivers_list_head = new_driver;
    
    hal_irq_restore(irq);
    return 0;
}

apid_t get_driver_pid(driver_type_t type) {
    driver_info_t* cur = drivers_list_head;
    while (cur) {
        if (cur->type == type) {
            return cur->pid;
        }
        cur = cur->next;
    }
    return 0;
}

driver_info_t* get_driver_by_pid(apid_t pid) {
    driver_info_t* cur = drivers_list_head;
    while (cur) {
        if (cur->pid == pid) {
            return cur;
        }
        cur = cur->next;
    }
    return 0;
}

apid_t get_driver_pid_by_name(const char* name) {
    driver_info_t* cur = drivers_list_head;
    while (cur) {
        if (kernel_strcmp(cur->name, name) == 0) {
            return cur->pid;
        }
        cur = cur->next;
    }
    return 0;
}


// -------------------------
//          InitRD
// -------------------------

uint8_t* load_file_initrd(void* initrd, const char* name, uint64_t* out_size) {
    uint8_t* ptr = (uint8_t*)initrd;
    
    while (1) {
        tar_header_t* header = (tar_header_t*)ptr;
        
        if (unlikely(header->name[0] == '\0')) break; 
        
        uint64_t file_size = octal_to_int(header->size);
        
        if (kernel_strcmp(header->name, name) == 0) {
            uint8_t* file_buf = (uint8_t*)kernel_malloc(file_size);
            if (unlikely(!file_buf)) return 0;
            
            kernel_memcpy(file_buf, ptr + 512, file_size);
			if (out_size) *out_size = file_size;
            return file_buf;
        }
        
        uint64_t offset = 512 + ((file_size + 511) & ~511);
        ptr += offset;
    }
    
    return 0;
}


// -------------------------
//         Spinlock
// -------------------------

void spinlock_acquire(spinlock_t* lock) {
	kassert(KGUARD_DETECT, "spinlock_acquire with null lock", !lock, lock);
    while (unlikely(__sync_lock_test_and_set(lock, 1))) {
        hal_cpu_relax();
    }
}

void spinlock_release(spinlock_t* lock) {
	kassert(KGUARD_DETECT, "spinlock_release with null lock", !lock, lock);
    __sync_lock_release(lock);
}


// ------------------------
//         Other
// ------------------------

void reset_state() {
	kernel_memset(&state, 0, sizeof(st_flags_t));
	state.system_flags = CAN_PRINT | KERNEL_GUARD;
}


// ------------------------
//      MAIN THREADS
// ------------------------

void kernel_main(boot_info_t* boot_info) {
    reset_state();
	serial_init();
	if (unlikely(!boot_info)) {
        hal_debug_print_early("AOSLDR: BOOT INFO IS NULL!");
        hal_halt();
        unreach();
    }
    if (unlikely(!(boot_info->flags & BOOT_FLAG_VIDEO_PRESENT) || !boot_info->video.framebuffer_addr || !boot_info->video.framebuffer_addr_virt /*needed?*/)) {
        hal_debug_print_early("AOSLDR: VIDEO IS NOT SUPPORTED!");
        hal_halt();
		unreach();
    }
    font = &fontvgasys;
    video = &boot_info->video;
	disk = &boot_info->disk;
    kclear();
    kprint("AOSLDR, hello from kernel...\n");

	kassert(BOOT_INFO_INVALID, "Boot magic is invalid. Maybe loader corrupted", boot_info->magic != BOOT_MAGIC, 0, boot_info->magic, BOOT_MAGIC, 0);
	kassert(BOOT_INFO_INVALID, "Loader version isn't supported", boot_info->version != BOOT_VERSION, 1, boot_info->version, BOOT_VERSION, 0);
	kassert(BOOT_INFO_INVALID, "Initrd corrupted", !boot_info->initrd_addr || boot_info->initrd_size <= 512, 3, boot_info->initrd_addr, boot_info->initrd_size, 0);

    char buff[32];
    kernel_memset(buff, 0, 32);
    kprint("Loader type: 0x");
    uint64_to_hex(boot_info->type, buff);
    kprint(buff);
    kprint("\n");
	kprint("Loader version: ");
    uint64_to_dec(boot_info->version, buff);
    kprint(buff);
    kprint("\n");
    
    hal_cpu_init();
    hal_syscall_init();

    uint64_t total_ram = hal_get_total_ram(boot_info);
    kernel_memset(buff, 0, 32);
    uint64_to_dec(total_ram / 1024 / 1024, buff);
    kprint("Total RAM: ");
    kprint(buff);
    kprint(" MB\n");

    hal_vm_init();
    // PMM bitmap indices are physical frame numbers, so its span must use
    // the highest physical address, not the sum of usable RAM regions.
    init_pmm(hal_get_pmm_address_limit(boot_info), hal_get_pmm_bitmap_addr());
    hal_pmm_init_regions(boot_info);
    shm_init();
    kprint("Memory is configured!\n");

    hal_interrupts_init();
    hal_timer_init(TIMER_FREQ);
    boot_time = hal_get_boot_time();

    init_scheduler();
    kprint("Threads are set! We're safe\n");
    
    thread_t* t = create_kernel_thread(idle_thread, THREAD_READY);
	
	kassert(STARTUP_ERROR, "Unable to create idle_thread", !t, 0x1, (uint64_t)t, (uint64_t)idle_thread, (max_blocks - used_blocks) * 4096);
	
	kernel_process.main_thread = t;

	if (ready_queue == t) ready_queue = t->next;
	
	thread_t* prev = t;
	while (prev->next != t && prev->next != NULL) prev = prev->next;
	if (prev != t) prev->next = t->next;
	
	t->next = t;
	
	idle_thread_ptr = t;
	
	hal_enable_interrupts();

    kprint("Load drivers...\n");
    
	void* initrd_vaddr = (void*)boot_info->initrd_addr;
    elf_load_result_t* driver = (elf_load_result_t*)kernel_malloc(sizeof(elf_load_result_t));
    if (!driver) kernel_error(MEMORY_ERROR, 0, 0, 0, 0);
    uint8_t* file_buf;
	uint64_t file_size;
	driver_type_t dt;

    // --- AUTH Driver ---
    kprint("Auth driver..\n");
	dt = DT_AUTH;
    file_buf = load_file_initrd(initrd_vaddr, "AUTHDRIVER.ELF", &file_size); 
    if (unlikely(!file_buf)) goto load_file_initrd_error;
    
    kernel_memset(driver, 0, sizeof(elf_load_result_t));
    load_elf_raw("AUTHDRIVER.ELF", file_buf, file_size, driver); 
    kernel_free(file_buf);
    
    if (unlikely(driver->result != ELF_RESULT_OK)) goto load_elf_error;
    if (start_elf_process(driver, 0, 0) != 0) goto load_elf_error;

    // --- VFS Driver ---
    kprint("VFS driver..\n");
	dt = DT_VFS;
    file_buf = load_file_initrd(initrd_vaddr, "VFSDRIVER.ELF", &file_size);
    if (!file_buf) goto load_file_initrd_error;
    
    kernel_memset(driver, 0, sizeof(elf_load_result_t));
    load_elf_raw("VFSDRIVER.ELF", file_buf, file_size, driver);
    kernel_free(file_buf);
    
    if (unlikely(driver->result != ELF_RESULT_OK)) goto load_elf_error;
    if (start_elf_process(driver, 0, 0) != 0) goto load_elf_error;

    // --- INIT Driver ---
    kprint("Init driver..\n");
	dt = DT_INIT;
    file_buf = load_file_initrd(initrd_vaddr, "INITDRIVER.ELF", &file_size);
    if (!file_buf) goto load_file_initrd_error;
    
    kernel_memset(driver, 0, sizeof(elf_load_result_t));
    load_elf_raw("INITDRIVER.ELF", file_buf, file_size, driver);
    kernel_free(file_buf);
    
    if (unlikely(driver->result != ELF_RESULT_OK)) goto load_elf_error;
    if (start_elf_process(driver, 0, 0) != 0) goto load_elf_error;

	kprint("Stage 2 completed!\n");
    kernel_free(driver);
    
	hal_disable_interrupts();
    kill_thread(current_thread, 0);
    schedule();
	kunreach_safe(KGUARD_DETECT, "Bootstrap thread was killed but control was returned");
load_elf_error:
	kernel_error(DRIVER_ERROR, dt, driver->result, driver->entry_point, 0);
	unreach();
load_file_initrd_error:
	kernel_error(INITRD_ERROR, dt, initrd_vaddr, file_buf, file_size);
	unreach();
}

__attribute__((noreturn)) void idle_thread() {
    while(1) {
		uint64_t irq = hal_irq_save();
        thread_t* z = zombies_list;
        zombies_list = 0;
        hal_irq_restore(irq);

        while (z) {
            thread_t* next_z = z->next_zombie;
            if (likely(z->stack_base && z->stack_base != (uint64_t)kernel_stack)) {
                kernel_free((void*)z->stack_base);
            }
            process_t* owner = z->owner;
            if (owner) {
                kassert(KGUARD_DETECT, "Zombie thread missing process reference",
                        owner->zombie_threads == 0, z, owner, owner->id);
                owner->zombie_threads--;
                if (owner != &kernel_process && owner->active_threads == 0 &&
                    owner->zombie_threads == 0) {
                    ipc_cleanup_process(owner);
                    shm_cleanup_process(owner);
                    driver_info_t** driver_link = &drivers_list_head;
                    while (*driver_link) {
                        driver_info_t* driver = *driver_link;
                        if (driver->process == owner) {
                            *driver_link = driver->next;
                            kernel_free(driver);
                        } else {
                            driver_link = &driver->next;
                        }
                    }
                    hal_destroy_address_space(owner);
                    kernel_free(owner);
                }
            }
            kernel_free(z);
            z = next_z;
        }
        hal_idle_cpu();
    }
	unreach();
}