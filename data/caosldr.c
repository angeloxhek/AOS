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

void* kernel_memset(void* ptr, uint8_t value, uint64_t n) {
    uint64_t pattern = (uint64_t)value;
    pattern |= pattern << 8;
    pattern |= pattern << 16;
    pattern |= pattern << 32;
    uint64_t* ptr_64 = (uint64_t*)ptr;
    uint64_t chunks = n / 8;
    uint64_t remainder = n % 8;
    while (chunks--) {
        *ptr_64++ = pattern;
    }
    uint8_t* ptr_8 = (uint8_t*)ptr_64;
    while (remainder--) {
        *ptr_8++ = value;
    }

    return ptr;
}

void kernel_memcpy(void* dest, const void* src, uint64_t n) {
	uint64_t n1 = n / 8, n2 = n % 8;
    uint64_t* d1 = dest;
    const uint64_t* s1 = src;
    while (n1--) *d1++ = *s1++;
	uint8_t* d2 = (uint8_t*)d1;
    const uint8_t* s2 = (const uint8_t*)s1;
	while (n2--) *d2++ = *s2++;
}

void kernel_to_upper(char* s) {
    while (*s) {
        if (*s >= 'a' && *s <= 'z') *s -= 32;
        s++;
    }
}

int kernel_strcmp(const char* s1, const char* s2) {
    while (*s1 && (*s1 == *s2)) { s1++; s2++; }
    return *(unsigned char*)s1 - *(unsigned char*)s2;
}

char *kernel_strcpy(char *dest, const char *src) {
    char *start = dest;
    while ((*dest++ = *src++));
    return start;
}

char *kernel_strncpy(char *dest, const char *src, uint64_t n) {
    char *start = dest;
    while (n > 0 && *src != '\0') {
        *dest++ = *src++;
        n--;
    }
    while (n > 0) {
        *dest++ = '\0';
        n--;
    }
    return start;
}


uint64_t kernel_strnlen(const char* s, uint64_t maxlen) {
    uint64_t len = 0;
    while (len < maxlen && s[len] != '\0') {
        len++;
    }
    return len;
}


// -------------------------
//    Hardware Callbacks
// -------------------------

void kernel_on_timer_tick(void) {
    ticks++;
    if (current_thread != 0) {
        schedule();
    }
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
        hal_inb(0x60);
    }
}

__attribute__((noreturn)) void kernel_handle_user_exception(uint64_t int_no, uint64_t instruction_pointer, uint64_t err_code, uint64_t fault_addr) {
    kunreach_safe("User exception without thread/owner", !current_thread || !current_thread->owner);

    char buf[32];
    kprint_error("Killing process: ");
    kprint_error(current_thread->owner->name);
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
    kunreach_safe("Dead user thread resumed after exception", 1);
	unreach();
}


// -------------------------
//           Heap
// -------------------------

int expand_heap(uint64_t size) {
    uint64_t needed_bytes = size + sizeof(malloc_header_t);
    uint64_t needed_pages = (needed_bytes + PAGE_SIZE - 1) / PAGE_SIZE;
	uint64_t start_limit = heap_current_limit;
    for (uint64_t i = 0; i < needed_pages; i++) {
        uint64_t phys = pmm_alloc_block();
        if (unlikely(!phys)) {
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
	if (unlikely(malloc_initialized != 0 && malloc_initialized != 1)) {
		kernel_error(0x5, malloc_initialized, 0, 0, 0);
		unreach();
	}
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
    header->is_free = 1;
    
    malloc_header_t* current = free_list_start;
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

	hal_map_page_in_space((uint64_t)new_proc->page_directory, PEB_VIRT_ADDR, new_proc->peb_phys_page, 0x5);

	void* kvirt = temp_map(new_proc->peb_phys_page);
	kernel_memset(kvirt, 0, 4096);

	aos_peb_t* peb = (aos_peb_t*)kvirt;
	peb->pid = new_proc->id;
	peb->pending_msgs = 0;
	get_time_info(&peb->startup_time);
	if (likely(name)) {
		kernel_strncpy(peb->process_name, name, 31);
		kernel_strncpy(new_proc->name, name, 31);
	}

	temp_unmap(kvirt);
	
	new_proc->next_shm_vaddr = 0x600000000000ULL;
	new_proc->ipc_queue_limit = 256;
	
	new_proc->id = next_pid++;
	new_proc->user.raw = current_thread->owner->user.raw;

    return new_proc;
}


// -------------------------
//      Driver Registry
// -------------------------

int64_t register_driver(driver_type_t type, const char* user_name, uint32_t perms, uint16_t* allowed_ports, process_t* process) {
    char name_buf[DRIVER_NAME_MAX];
    kernel_memset(name_buf, 0, DRIVER_NAME_MAX);
    if (user_name != 0) {
        return -1;
    }
    
    uint64_t irq = hal_irq_save();
    
    driver_info_t* cur = drivers_list_head;
    while (cur) {
        if (type != DT_NONE && type != DT_USER && cur->type == type) {
            hal_irq_restore(irq);
            return -2;
        }
        if (name_buf[0] != 0 && kernel_strcmp(cur->name, name_buf) == 0) {
            hal_irq_restore(irq);
            return -3;
        }
        cur = cur->next;
    }
    driver_info_t* new_driver = (driver_info_t*)kernel_malloc(sizeof(driver_info_t));
    if (!new_driver) {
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
        
        if (header->name[0] == '\0') break; 
        
        uint64_t file_size = octal_to_int(header->size);
        
        if (kernel_strcmp(header->name, name) == 0) {
            uint8_t* file_buf = (uint8_t*)kernel_malloc(file_size);
            if (!file_buf) return 0;
            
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
    while (unlikely(__sync_lock_test_and_set(lock, 1))) {
        hal_cpu_relax();
    }
}

void spinlock_release(spinlock_t* lock) {
    __sync_lock_release(lock);
}


// ------------------------
//         Other
// ------------------------

void reset_state() {
	kernel_memset(&state, 0, sizeof(st_flags_t));
	state.system_flags = CAN_REGISTER_KERNEL_DRIVERS | CAN_PRINT;
}


// ------------------------
//      MAIN THREADS
// ------------------------

void kernel_main(boot_info_t* boot_info) {
    reset_state();
    if (unlikely(!(boot_info->flags & BOOT_FLAG_VIDEO_PRESENT))) {
        hal_debug_print_early("VIDEO IS NOT SUPPORTED!");
        hal_halt();
		unreach();
    }
    font = &fontvgasys;
    video = &boot_info->video;
	disk = &boot_info->disk;
    _kclear();
    _kprint("AOSLDR, hello from kernel...\n");

    char buff[32];
    kernel_memset(buff, 0, 32);
    if (unlikely(boot_info->magic != BOOT_MAGIC)) {
		kernel_error(0x8, 0, boot_info->magic, BOOT_MAGIC, 0);
		unreach();
	}
    _kprint("Loader type: 0x");
    uint64_to_hex(boot_info->type, buff);
    _kprint(buff);
    _kprint("\n");
	_kprint("Loader version: ");
    uint64_to_dec(boot_info->version, buff);
    _kprint(buff);
    _kprint("\n");
	if (unlikely(boot_info->version != BOOT_VERSION)) kernel_error(0x8, 2, boot_info->version, BOOT_VERSION, 0);
    if (unlikely(boot_info->type == BOOT_TYPE_UNKNOWN)) kernel_error(0x8, 2, boot_info->type, 0, 0);

    hal_cpu_init();
    hal_syscall_init();

    uint64_t total_ram = hal_get_total_ram(boot_info);
    kernel_memset(buff, 0, 32);
    uint64_to_dec(total_ram / 1024 / 1024, buff);
    _kprint("Total RAM: ");
    _kprint(buff);
    _kprint(" MB\n");

    hal_vm_init();
    init_pmm(total_ram, hal_get_pmm_bitmap_addr());
    hal_pmm_init_regions(boot_info);
    _kprint("Memory is configured!\n");

    hal_interrupts_init();
    hal_timer_init(TIMER_FREQ);
    boot_time = hal_get_boot_time();

    init_scheduler();
    _kprint("Threads are set! We're safe\n");
    
	serial_init();
    thread_t* t = create_kernel_thread(idle_thread, THREAD_READY);
	
	if (unlikely(!t)) kernel_error(0x2, 0x1, (uint64_t)t, (uint64_t)idle_thread, (max_blocks - used_blocks) * 4096);
	idle_thread_ptr = t;
	kernel_process.main_thread = t;

	if (ready_queue == t) {
		ready_queue = t->next;
	}
	
	thread_t* prev = t;
	while (prev->next != t && prev->next != NULL) prev = prev->next;
	if (prev != t) prev->next = t->next;
	
	t->next = 0; 
	
	hal_enable_interrupts();

    kprint("Load drivers...\n");
    
	void* initrd_vaddr = (void*)boot_info->initrd_addr;
    elf_load_result_t* driver = (elf_load_result_t*)kernel_malloc(sizeof(elf_load_result_t));
    uint8_t* file_buf;
	uint64_t file_size;

     // --- AUTH Driver ---
    kprint("Auth driver..\n");
    file_buf = load_file_initrd(initrd_vaddr, "AUTHDRIVER.ELF", &file_size); 
    if (unlikely(!file_buf)) {
        kernel_error(0x4, DT_AUTH, 0, 0, 0);
		unreach();
    }
    
    kernel_memset(driver, 0, sizeof(elf_load_result_t));
    load_elf_raw("AUTHDRIVER.ELF", file_buf, file_size, driver); 
    kernel_free(file_buf);
    
    if (unlikely(driver->result != ELF_RESULT_OK)) goto load_elf_error;
    start_elf_process(driver, 0, 0);

    // --- VFS Driver ---
    kprint("VFS driver..\n");
    file_buf = load_file_initrd(initrd_vaddr, "VFSDRIVER.ELF", &file_size);
    if (!file_buf) {
        kernel_error(0x4, DT_VFS, 0, 0, 0);
		unreach();
    }
    
    kernel_memset(driver, 0, sizeof(elf_load_result_t));
    load_elf_raw("VFSDRIVER.ELF", file_buf, file_size, driver);
    kernel_free(file_buf);
    
    if (unlikely(driver->result != ELF_RESULT_OK)) goto load_elf_error;
    start_elf_process(driver, 0, 0);

    // --- INIT Driver ---
    kprint("Init driver..\n");
    file_buf = load_file_initrd(initrd_vaddr, "INITDRIVER.ELF", &file_size);
    if (!file_buf) {
        kernel_error(0x4, DT_INIT, 0, 0, 0);
		unreach();
    }
    
    kernel_memset(driver, 0, sizeof(elf_load_result_t));
    load_elf_raw("INITDRIVER.ELF", file_buf, file_size, driver);
    kernel_free(file_buf);
    
    if (unlikely(driver->result != ELF_RESULT_OK)) goto load_elf_error;
    start_elf_process(driver, 0, 0);
	
    kprint("Stage 2 completed!\n");
    
	hal_disable_interrupts();
    kill_thread(current_thread, 0);
    schedule();
	kunreach_safe("Bootstrap thread was killed but control was returned", 1);
load_elf_error:
	kernel_error(0x6, driver->result, driver->entry_point, 0, 0);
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
            if (z->stack_base && z->stack_base != (uint64_t)kernel_stack) {
                kernel_free((void*)z->stack_base);
            }
            if (z->owner && z->owner->main_thread == z && z->owner != &kernel_process) {
                hal_destroy_address_space(z->owner);
                kernel_free(z->owner);
            }
            kernel_free(z);
            z = next_z;
        }
        hal_idle_cpu();
    }
	unreach();
}