#ifndef AOSKERNEL
#define AOSKERNEL 0x01

#define STR_HELPER(x) #x
#define STR(x) STR_HELPER(x)

#include <stdint.h>
#include <stddef.h>

#include <kernel/bootparams.h>
#include <kernel/elf-min.h>
#include <kernel/hal.h>
#include <arch/hal_arch.h>

#include <aos/types.h>
#include <aos/syscalls.h>
#include <aos/ipc.h>
#include <aos/auth.h>
#include <aos/process.h>
#include <aos/driver.h>
#include <aos/sysinfo.h>

#define PAGE_SIZE      4096
#define BLOCK_SIZE     4096
#define TEMP_PAGE_VIRT 0xFFFFFFFFFFE00000
#define TEMP_PAGES_COUNT 256
#define KERNEL_STACK_SIZE 16384
#define TIMER_FREQ 1000
#define KERNEL_BASE    0xFFFFFFFF80000000

typedef struct {
    char name[100];
    char mode[8];
    char uid[8];
    char gid[8];
    char size[12];
    char mtime[12];
    char chksum[8];
    char typeflag;
    char linkname[100];
    char magic[6];
    char version[2];
    char uname[32];
    char gname[32];
    char devmajor[8];
    char devminor[8];
    char prefix[155];
    char padding[12];
} __attribute__((packed)) tar_header_t;

typedef struct st_flags {
	uint32_t system_flags; // KERNEL_GUARD, CAN_PRINT, KERNEL_PANIC
	uint16_t cpu_flags; // FSGSBASE
} st_flags_t;

typedef struct msg_node_t {
    message_t msg;
    struct msg_node_t* next;
} msg_node_t;

typedef struct thread_t thread_t;

typedef struct process_t {
	char              name[32];
    apid_t             id;
    uint64_t*         page_directory;
	uint64_t          tls_image_vaddr;
    uint64_t          tls_file_size;
    uint64_t          tls_mem_size;
    uint64_t          tls_align;
	uint64_t          heap_limit;
	uint64_t          next_shm_vaddr;
	uint64_t          peb_phys_page;
    uint64_t          shm_table_phys_page;
	auth_id_t         user;
    struct process_t* next;
	msg_node_t*       msg_queue_head;
    msg_node_t*       msg_queue_tail;
	thread_t* main_thread;
	uint64_t          ipc_queue_limit;
    uint64_t          active_threads;
    uint64_t          zombie_threads;
} process_t;

typedef struct thread_t {
	atid_t         tid;
	uint64_t         rsp;
    uint64_t         stack_base;
    uint64_t         cr3;
	uint64_t         fs_base;
	uint64_t         tcb_phys_page;
    uint64_t         tcb_page_offset;
	uint64_t         wake_up_time;
	struct thread_t* next;
	struct thread_t* next_zombie;
	process_t*       owner;
	thread_state_t   state;
	int              exit_code;
	int              waiting_for_msg;
	thread_prio_t    priority;
	uint8_t fpu_state[512] __attribute__((aligned(16)));
} __attribute__((aligned(16))) thread_t;

typedef volatile int spinlock_t;

#define ALLOWED_PORTS_MAX 8

typedef struct driver_info_t {
	process_t* process;
	apid_t pid;
	driver_type_t type;
	char name[DRIVER_NAME_MAX];
	uint32_t driver_perms;
    uint16_t allowed_ports[ALLOWED_PORTS_MAX];
	driver_status_t status;
	struct driver_info_t* next;
} driver_info_t;

typedef struct shm_allow_node {
    apid_t pid;
    struct shm_allow_node* next;
} shm_allow_node_t;

#define AOS_SHM_TABLE_CAPACITY 128

#ifndef AOS_SHM_DESC_DEFINED
#define AOS_SHM_DESC_DEFINED 1
typedef struct aos_shm_desc {
    uint64_t shm_id;
    uint64_t size;
    uint64_t vaddr;
    uint32_t flags;
    uint32_t active;
} aos_shm_desc_t;
#endif

typedef struct shm_map_node {
    apid_t pid;
    uint64_t vaddr;
    uint32_t table_index;
    struct shm_map_node* next;
} shm_map_node_t;

typedef struct shm_object {
    uint64_t  id;
    apid_t    owner_pid;
    uint64_t  owner_vaddr;
    uint64_t* phys_pages;
    uint64_t  page_count;
    uint64_t  size;
    uint32_t owner_table_index;
    uint32_t owner_dead;
    shm_allow_node_t* allow_list;
    shm_map_node_t*   map_list;
    struct shm_object* next;
} shm_object_t;

typedef struct malloc_header {
    size_t size;
    int is_free;
    struct malloc_header* next;
} __attribute__((aligned(16))) malloc_header_t;

#define KERNEL_MESSAGES_COUNT     9
#define NO_ERROR_DEBUG          0x0
#define STACK_SMASHING_DETECTED 0x1
#define STARTUP_ERROR           0x2
#define KGUARD_DETECT           0x3
#define INITRD_ERROR            0x4
#define MEMORY_ERROR            0x5
#define DRIVER_ERROR            0x6
#define ISR_ERROR               0x7
#define BOOT_INFO_INVALID       0x8
	

// -------------------------
//     Print Functions
// -------------------------

void kclear();
void kprint(const char* str);
void kprint_error(const char* str);


// ------------------------
//      uint to text
// ------------------------

void uint8_to_hex(uint32_t value, char* out_buffer);
void uint32_to_hex(uint32_t value, char* out_buffer);
void uint64_to_hex(uint64_t value, char* out_buffer);
void uint64_to_dec(uint64_t value, char* out_buffer);
uint64_t octal_to_int(const char* str);


// --------------------------
//        Data Utils
// --------------------------

void* kernel_memset(void* ptr, int value, size_t num);
void* kernel_memcpy(void* dest, const void* src, size_t n);
int kernel_strcmp(const char* s1, const char* s2);
size_t kernel_strlcpy(char* dest, const char* src, size_t size);


// --------------------------
//            PMM
// --------------------------

void mmap_set(uint64_t bit);
void mmap_unset(uint64_t bit);
int mmap_test(uint64_t bit);
int64_t mmap_first_free();
void init_pmm(uint64_t mem_size, uint64_t bitmap_base);
uint64_t pmm_alloc_block();
void pmm_free_block(uint64_t p_addr);
void pmm_init_region(uint64_t base, uint64_t size);
void pmm_deinit_region(uint64_t base, uint64_t size);
uint64_t pmm_get_free_blocks(void);


// -------------------------
//           GDT
// -------------------------

int is_valid_user_pointer(const void* ptr);
int copy_string_from_user(const char* user_src, char* kernel_dest, int max_len);
void generic_syscall_handler(syscall_args_t* regs);


// -------------------------
//           Heap
// -------------------------

int expand_heap(uint64_t size);
void* kernel_malloc(uint64_t size);
void kernel_free(void* ptr);


// -------------------------
//         Process
// -------------------------

void* temp_map(uint64_t phys_addr);
void temp_unmap(void* virt_ptr);
process_t* create_process(const char* name);
void process_map_memory(process_t* proc, uint64_t virt, uint64_t size);
int copy_string_from_user(const char* user_src, char* kernel_dest, int max_len);


// -------------------------
//        Scheduler
// -------------------------

void init_scheduler();
thread_t* create_thread_core(uint64_t cr3, process_t* owner, thread_state_t state);
thread_t* create_user_thread(uint64_t entry_point, uint64_t user_stack, uint64_t cr3_phys, process_t* proc, thread_state_t state, uint64_t arg1, uint64_t arg2);
thread_t* create_kernel_thread(void (*entry)(void), thread_state_t state);
int kill_thread(thread_t* target, int exit_code);
thread_t* get_thread_by_id(atid_t tid);
process_t* get_process_by_id(apid_t pid);
uint64_t get_thread_list(apid_t target_pid, atid_t* user_buffer, uint64_t* max_elements);
uint64_t get_proc_list(apid_t* user_buffer, uint64_t* max_elements);
void schedule(void);


// -------------------------
//      Driver Registry
// -------------------------

int64_t register_driver(driver_type_t type, const char* user_name, uint32_t perms, uint16_t* allowed_ports, process_t* process);
apid_t get_driver_pid(driver_type_t type);
driver_info_t* get_driver_by_pid(apid_t pid);
apid_t get_driver_pid_by_name(const char* name);


// -------------------------
//           ELF
// -------------------------

void load_elf_raw_proc(process_t* proc, uint8_t* raw_data, uint64_t file_size, elf_load_result_t* result);
void load_elf_raw(char* name, uint8_t* raw_data, uint64_t file_size, elf_load_result_t* result);
int start_elf_process(elf_load_result_t* res, startup_info_t* info, uint64_t arg2);
int startup_info_args_copy(startup_info_t* k_info, startup_info_t* child_info, void* kvirt, uint64_t child_virt_addr);
startup_info_t* prepare_child_startup_info(process_t* proc, startup_info_t* user_info_ptr);
startup_info_t* prepare_child_startup_info_kernel(process_t* proc, startup_info_t* k_info);


// -------------------------
//          InitRD
// -------------------------

uint8_t* load_file_initrd(void* initrd, const char* name, uint64_t* out_size);


// -------------------------
//         Spinlock
// -------------------------

void spinlock_acquire(spinlock_t* lock);
void spinlock_release(spinlock_t* lock);


// -------------------------
//          Timers
// -------------------------

void sleep(uint64_t ms);
void get_time_info(time_info_t* out);


// -------------------------
//    Hardware Callbacks
// -------------------------

void kernel_on_timer_tick(void);
void kernel_on_input_irq(int irq_number);
__attribute__((noreturn)) void kernel_handle_user_exception(uint64_t int_no, uint64_t instruction_pointer, uint64_t err_code, uint64_t fault_addr);


// -------------------------
//           IPC
// -------------------------

int64_t ipc_forward(apid_t dest_pid, message_t* user_msg);
int64_t ipc_requeue(message_t* user_msg);
int64_t ipc_send(apid_t dest_pid, message_t* msg);
int64_t ipc_try_receive(message_t* out_msg);
int64_t ipc_receive(message_t* out_msg);
void ipc_cleanup_process(process_t* proc);

// -------------------------
//       Shared Memory
// -------------------------

void shm_init();
extern uint64_t shm_dead_page_phys;
void shm_table_process_init(process_t* proc);
void shm_table_process_destroy(process_t* proc);
shm_object_t* shm_find_by_id(uint64_t id);
void shm_add(shm_object_t* obj);
void shm_remove(shm_object_t* obj);
uint64_t shm_alloc(uint64_t size_bytes, uint64_t* out_vaddr);
int shm_allow(uint64_t shm_id, apid_t target_pid);
uint64_t shm_map(uint64_t shm_id);
int shm_free(uint64_t shm_id);
void shm_cleanup_process(process_t* proc);
uint64_t shm_get_size(uint64_t shm_id);


// -------------------------
//           COM
// -------------------------

void serial_init();
int serial_is_transmit_empty();
void serial_putchar(char a);
void serial_print(const char* str);


// -------------------------
//          Debug
// -------------------------

__attribute__((noreturn)) void kernel_error_ex(uintptr_t code, const char* msg, uintptr_t arg1, uintptr_t arg2, uintptr_t arg3, uintptr_t arg4);
#define kernel_error(code, a1, a2, a3, a4) kernel_error_ex((uintptr_t)(code), 0, (uintptr_t)(a1), (uintptr_t)(a2), (uintptr_t)(a3), (uintptr_t)(a4))
#define _KUNREACH_GET_MACRO(_0, _1, _2, _3, _4, NAME, ...) NAME
#define _KUNREACH_IMPL(code, msg, expr, a1, a2, a3, a4) \
    do { \
        uintptr_t _kguard_val = (uintptr_t)(expr); \
        if (unlikely(_kguard_val)) { \
            kernel_error_ex((uintptr_t)(code), msg "; " #expr "; " __FILE__ ":" STR(__LINE__), \
                            (a1), (a2), (a3), (a4)); \
        } \
    } while (0)
#define _KUNREACH_0(code, msg, expr)                 _KUNREACH_IMPL(code, msg, expr, 0, 0, 0, 0)
#define _KUNREACH_1(code, msg, expr, a1)             _KUNREACH_IMPL(code, msg, expr, (uintptr_t)(a1), 0, 0, 0)
#define _KUNREACH_2(code, msg, expr, a1, a2)         _KUNREACH_IMPL(code, msg, expr, (uintptr_t)(a1), (uintptr_t)(a2), 0, 0)
#define _KUNREACH_3(code, msg, expr, a1, a2, a3)     _KUNREACH_IMPL(code, msg, expr, (uintptr_t)(a1), (uintptr_t)(a2), (uintptr_t)(a3), 0)
#define _KUNREACH_4(code, msg, expr, a1, a2, a3, a4) _KUNREACH_IMPL(code, msg, expr, (uintptr_t)(a1), (uintptr_t)(a2), (uintptr_t)(a3), (uintptr_t)(a4))
#define kassert(code, msg, ...) _KUNREACH_GET_MACRO(__VA_ARGS__, _KUNREACH_4, _KUNREACH_3, _KUNREACH_2, _KUNREACH_1, _KUNREACH_0)(code, msg, __VA_ARGS__)
#define kunreach_safe(code, msg, ...) \
    do { \
        kassert((code), msg, 1, ##__VA_ARGS__); \
        unreach(); \
    } while (0)
#define kguard_if(msg, cond, ...) \
    if (unlikely(cond)) \
        for (int _kguard_once = ({ kassert(KGUARD_DETECT, msg, state.system_flags & KERNEL_GUARD, ##__VA_ARGS__); 1; }); \
             _kguard_once; \
             _kguard_once = 0)

__attribute__((noreturn, used)) void __stack_chk_fail(void);
#ifdef DEBUG_MODE
__attribute__((used)) void debug_print_thread(thread_t* th);
__attribute__((used)) void debug_backtrace();
__attribute__((used)) void debug_print_stack_trace(uint64_t max_frames);
__attribute__((noreturn, used)) void debug_stop_kernel();
__attribute__((used)) void debug_dump_process_memory(process_t* proc, uint64_t start_vaddr, uint64_t size);
#endif


// ------------------------
//      MAIN THREADS
// ------------------------
void kernel_main(boot_info_t* boot_info);
__attribute__((noreturn)) void idle_thread();

#endif