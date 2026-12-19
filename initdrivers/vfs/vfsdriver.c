#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include <aos/types.h>
#include <aos/driver.h>
#include <aos/ipc.h>
#include <aos/vfs.h>
#include <aos/syscalls.h>
#include <aos/sysinfo.h>
#include <aos/process.h>

#include <vfs/fs_interface.h>
#include <vfs/disk_interface.h>
#include <vfs/part_interface.h>

AOS_DECLARE_DRIVER(DT_VFS, DRV_PERM_IO_PORTS | DRV_PERM_GET_SPEC_INFO, 0xFFFF);

sys_boot_disk_t boot_disk_info;

typedef enum {
    VFS_TYPE_DIR,
    VFS_TYPE_DEVICE_FILE,
    VFS_TYPE_MOUNT_POINT,
    VFS_TYPE_SYMLINK
} vfs_node_type_t;

typedef struct vfs_node {
    char name[64];
    vfs_node_type_t type;
	
	uint32_t uid;
    uint32_t gid;
    uint16_t mode;
    
    struct vfs_node* parent;
    struct vfs_node* children;
    struct vfs_node* next;

    union {
        struct {
            int (*read)(void* param, void* buf, uint64_t size, uint64_t offset);
            int (*write)(void* param, void* buf, uint64_t size, uint64_t offset);
            void* param;
        } dev_ops;

        struct {
            fs_driver_t* driver;
            fs_instance_t fs_inst;
			int is_virtual;
        } mount;

        char target_path[128];
    };
} vfs_node_t;

vfs_node_t* vfs_root = 0;

typedef struct {
    int id;
    apid_t owner_pid;
    int used;
	int is_invalidated;
    uint64_t offset;
    vfs_node_type_t type;
	vfs_node_t* mount_node;
	uint64_t inode_id;
	uint32_t flags;
	char name[64];
    union {
        struct {
            fs_driver_t* driver;
            fs_instance_t fs;
            fs_file_handle_t handle;
        } mounted_file;

        struct {
            int (*read)(void* param, void* buf, uint64_t size, uint64_t offset);
            int (*write)(void* param, void* buf, uint64_t size, uint64_t offset);
            void* param;
        } device_file;
    };
} vfs_file_t;

typedef struct vfs_lock_node {
    vfs_node_t* mount_node;
    uint64_t inode_id;
    int type; // VFS_LOCK_SH или VFS_LOCK_EX
    apid_t owner_pid;
    struct vfs_lock_node* next;
} vfs_lock_node_t;

static vfs_lock_node_t* active_locks_head = NULL;

int vfs_check_lock(vfs_node_t* mount_node, uint64_t inode_id, apid_t pid, int is_write) {
    if (!mount_node) return 0;

    vfs_lock_node_t* curr = active_locks_head;
    while (curr) {
        if (curr->mount_node == mount_node && curr->inode_id == inode_id) {
            if (curr->type == VFS_LOCK_EX) {
                if (curr->owner_pid != pid) return VFS_ERR_BUSY;
            } 
            else if (curr->type == VFS_LOCK_SH && is_write) {
                if (curr->owner_pid != pid) return VFS_ERR_BUSY;
            }
        }
        curr = curr->next;
    }
    return 0;
}

typedef struct vfs_proc_ctx {
    apid_t pid;
    vfs_file_t** fd_table;
    int fd_capacity;
    struct vfs_proc_ctx* next;
} vfs_proc_ctx_t;

static vfs_proc_ctx_t* proc_contexts = NULL;

static vfs_proc_ctx_t* find_proc_ctx(apid_t pid) {
    vfs_proc_ctx_t* curr = proc_contexts;
    while (curr) {
        if (curr->pid == pid) return curr;
        curr = curr->next;
    }
    return NULL;
}

static int proc_ctx_has_open_fds(vfs_proc_ctx_t* ctx) {
    for (int i = 0; i < ctx->fd_capacity; i++) {
        if (ctx->fd_table[i]) return 1;
    }
    return 0;
}

static void release_empty_proc_ctx(vfs_proc_ctx_t* ctx) {
    if (!ctx || proc_ctx_has_open_fds(ctx)) return;
    vfs_proc_ctx_t** link = &proc_contexts;
    while (*link && *link != ctx) link = &(*link)->next;
    if (*link == ctx) {
        *link = ctx->next;
        free(ctx->fd_table);
        free(ctx);
    }
}

vfs_proc_ctx_t* get_or_create_proc_ctx(apid_t pid) {
    vfs_proc_ctx_t* curr = proc_contexts;
    while (curr) {
        if (curr->pid == pid) return curr;
        curr = curr->next;
    }
    curr = calloc(1, sizeof(vfs_proc_ctx_t));
    if (!curr) return 0;
    curr->pid = pid;
    curr->fd_capacity = 16;
    curr->fd_table = calloc(curr->fd_capacity, sizeof(vfs_file_t*));
    if (!curr->fd_table) {
        free(curr);
        return 0;
    }
    curr->next = proc_contexts;
    proc_contexts = curr;
    return curr;
}

int vfs_alloc_fd(apid_t pid) {
    vfs_proc_ctx_t* ctx = get_or_create_proc_ctx(pid);
    if (!ctx) return -1;
    for (int i = 0; i < ctx->fd_capacity; i++) {
        if (!ctx->fd_table[i]) {
            ctx->fd_table[i] = calloc(1, sizeof(vfs_file_t));
            if (!ctx->fd_table[i]) {
                release_empty_proc_ctx(ctx);
                return -1;
            }
            ctx->fd_table[i]->id = i + 1;
            ctx->fd_table[i]->owner_pid = pid;
            return i + 1;
        }
    }
    int old_cap = ctx->fd_capacity;
    ctx->fd_capacity *= 2;
    vfs_file_t** new_table = (vfs_file_t**)realloc(ctx->fd_table, ctx->fd_capacity * sizeof(vfs_file_t*));
    if (!new_table) return -1;
    ctx->fd_table = new_table;
    memset(ctx->fd_table + old_cap, 0, old_cap * sizeof(vfs_file_t*));
    
    ctx->fd_table[old_cap] = calloc(1, sizeof(vfs_file_t));
    if (!ctx->fd_table[old_cap]) return -1;
    ctx->fd_table[old_cap]->id = old_cap + 1;
    ctx->fd_table[old_cap]->owner_pid = pid;
    return old_cap + 1;
}

vfs_file_t* vfs_get_file(int fd, apid_t pid) {
    if (fd < 1) return NULL;
    vfs_proc_ctx_t* ctx = find_proc_ctx(pid);
    if (!ctx || fd > ctx->fd_capacity) return NULL;
    return ctx->fd_table[fd - 1];
}

void vfs_free_fd(int fd, apid_t pid) {
    if (fd < 1) return;
    vfs_proc_ctx_t* ctx = find_proc_ctx(pid);
    if (!ctx) return;
    if (fd <= ctx->fd_capacity && ctx->fd_table[fd - 1]) {
        free(ctx->fd_table[fd - 1]);
        ctx->fd_table[fd - 1] = NULL;
        release_empty_proc_ctx(ctx);
    }
}

void vfs_invalidate_inode(vfs_node_t* mount_node, uint64_t inode_id) {
    vfs_proc_ctx_t* ctx = proc_contexts;
    while (ctx) {
        for (int i = 0; i < ctx->fd_capacity; i++) {
            vfs_file_t* f = ctx->fd_table[i];
            if (f && f->type == VFS_TYPE_MOUNT_POINT) {
                if (f->mount_node == mount_node && f->inode_id == inode_id) {
                    f->is_invalidated = 1;
                }
            }
        }
        ctx = ctx->next;
    }
}

typedef struct ipcfs_context {
	apid_t pid;
    char name[64];
    struct ipcfs_context* next;
} ipcfs_context_t;

ipcfs_context_t* ipcfs_registry = NULL;

extern disk_driver_t ide_disk_driver;
disk_driver_t* available_disks[] = {
	&ide_disk_driver,
	0
};

extern part_driver_t gpt_part_driver;
extern part_driver_t bsd_part_driver;
extern part_driver_t iso9660_part_driver; 
extern part_driver_t mbr_part_driver;
part_driver_t* available_parsers[] = {
	&gpt_part_driver,
	&bsd_part_driver,
	&iso9660_part_driver,
	&mbr_part_driver,
	0
};

extern fs_driver_t ipcfs_driver;
extern fs_driver_t procfs_driver;
extern fs_driver_t fat32_driver;
fs_driver_t* available_filesystems[] = {
	&fat32_driver,
	0
};

typedef struct vfs_part_ctx vfs_part_ctx_t;

typedef struct unmount_block_dev_node {
    block_dev_t* dev;
    vfs_node_t* p_node;
    vfs_part_ctx_t* ctx;
    char part_name[16];
    int is_bootable;
    struct unmount_block_dev_node* next;
} unmount_block_dev_node_t;

unmount_block_dev_node_t* unmounted_parts_head = NULL;

void add_unmounted_part(block_dev_t* dev, vfs_node_t* p_node, vfs_part_ctx_t* ctx, const char* part_name, int is_bootable) {
    unmount_block_dev_node_t* node = malloc(sizeof(unmount_block_dev_node_t));
    if (!node) return;

    node->dev = dev;
    node->p_node = p_node;
    node->ctx = ctx;
    
    strlcpy(node->part_name, part_name, sizeof(node->part_name)); 
    node->is_bootable = is_bootable;
    
    node->next = unmounted_parts_head;
    unmounted_parts_head = node;
}

void remove_unmounted_part(block_dev_t* dev) {
    unmount_block_dev_node_t* current = unmounted_parts_head;
    unmount_block_dev_node_t* previous = NULL;

    while (current != NULL) {
        if (current->dev == dev) {
            if (previous == NULL) {
                unmounted_parts_head = current->next;
            } else {
                previous->next = current->next;
            }
            
            free(current); 
            return;
        }
        
        previous = current;
        current = current->next;
    }
}

typedef struct block_dev_registry_node {
    block_dev_t* dev;
    struct block_dev_registry_node* next;
} block_dev_registry_node_t;

block_dev_registry_node_t* all_block_devices = NULL;

void register_block_device(block_dev_t* dev) {
    if (!dev) return;
    block_dev_registry_node_t* node = malloc(sizeof(block_dev_registry_node_t));
    if (!node) return;
    node->dev = dev;
    node->next = all_block_devices;
    all_block_devices = node;
}

int valid_block_device(block_dev_t* dev) {
    block_dev_registry_node_t* curr = all_block_devices;
    while (curr) {
        if (curr->dev == dev) return 1;
        curr = curr->next;
    }
    return 0;
}

int remove_block_device(block_dev_t* dev) {
    block_dev_registry_node_t* curr = all_block_devices;
	block_dev_registry_node_t* prev = NULL;
    while (curr) {
        if (curr->dev == dev) {
			if (prev == NULL) {
				all_block_devices = curr->next;
			} else {
				prev->next = curr->next;
			}
			free(curr);
			return 1;
		}
		prev = curr;
        curr = curr->next;
    }
    return 0;
}

int dev_read_raw(void* param, void* buf, uint64_t size, uint64_t offset) {
    block_dev_t* dev = (block_dev_t*)param;
    uint64_t lba = offset / dev->sector_size;
    uint64_t count = (size + dev->sector_size - 1) / dev->sector_size;
    return block_read(dev, lba, count, buf) == 0 ? (int)size : -1;
}

int dev_write_raw(void* param, void* buf, uint64_t size, uint64_t offset) {
    block_dev_t* dev = (block_dev_t*)param;
    uint64_t lba = offset / dev->sector_size;
    uint64_t count = (size + dev->sector_size - 1) / dev->sector_size;
    return block_write(dev, lba, count, buf) == 0 ? (int)size : -1;
}

int dev_read_uptime(void* param, void* buf, uint64_t size, uint64_t offset) {
	UNUSED(param);
    system_info_t info;
    get_sysinfo(&info);

    char text[32];
    snprintf(text, sizeof(text), "%d\n", (int)info.uptime);

    uint64_t len = strlen(text);
    if (offset >= len) return 0;
    if (offset + size > len) size = len - offset;
    memcpy(buf, text + offset, size);
    return (int)size;
}

int dev_read_flags(void* param, void* buf, uint64_t size, uint64_t offset) {
	UNUSED(param);
    system_info_t info;
    get_sysinfo(&info);

    char text[32];
    snprintf(text, sizeof(text), "%d\n", (int)info.flags);
    
    uint64_t len = strlen(text);
    if (offset >= len) return 0;
    if (offset + size > len) size = len - offset;
    memcpy(buf, text + offset, size);
    return (int)size;
}

int dev_read_zero(void* param, void* buf, uint64_t size, uint64_t offset) {
	UNUSED(param); UNUSED(offset);
    memset(buf, 0, size);
    return (int)size;
}

int dev_read_null(void* param, void* buf, uint64_t size, uint64_t offset) {
	UNUSED(param); UNUSED(offset);
	UNUSED(buf); UNUSED(size);
    return 0;
}

int dev_write_null(void* param, void* buf, uint64_t size, uint64_t offset) {
	UNUSED(param); UNUSED(offset);
	UNUSED(buf);
    return (int)size;
}

static uint64_t rand_seed = 123456789;

int dev_read_urandom(void* param, void* buf, uint64_t size, uint64_t offset) {
	UNUSED(param); UNUSED(offset);
    uint8_t* b = (uint8_t*)buf;
    
    if (rand_seed == 123456789) {
        system_info_t info;
        if (get_sysinfo(&info) == 0) {
            rand_seed ^= info.uptime;
        }
    }

    for (uint64_t i = 0; i < size; i++) {
        rand_seed = rand_seed * 6364136223846793005ULL + 1442695040888963407ULL;
        b[i] = (uint8_t)(rand_seed >> 56);
    }
    return (int)size;
}

int dev_write_ctl(void* param, void* buf, uint64_t size, uint64_t offset) {
	UNUSED(offset);
    block_dev_t* dev = (block_dev_t*)param;
    char cmd[32];
    strncpy(cmd, (char*)buf, size < 31 ? size : 31);
    cmd[size < 31 ? size : 31] = '\0';

    if (strcmp(cmd, "eject") == 0) {
        // syscall(SYS_EJECT_DISK, dev->disk_id...);
        printf("VFS: Ejecting disk %d\n", dev->disk_id);
    }
    return (int)size;
}

vfs_node_t* find_child(vfs_node_t* parent, const char* name) {
    if (!parent || !name) return 0;
    
    vfs_node_t* child = parent->children;
    while (child) {
        if (strcmp(child->name, name) == 0) {
            return child;
        }
        child = child->next;
    }
    return 0;
}

vfs_node_t* vfs_mkdir(vfs_node_t* parent, const char* name, uint32_t uid, uint32_t gid, uint16_t mode) {
    if (!parent || !name) return 0;
    
    vfs_node_t* existing = find_child(parent, name);
    if (existing) {
        if (existing->type == VFS_TYPE_DIR) return existing;
        return 0; 
    }

    vfs_node_t* node = calloc(1, sizeof(vfs_node_t));
    if (!node || node == parent) return 0;
    strlcpy(node->name, name, sizeof(node->name));
    node->type = VFS_TYPE_DIR;
    node->parent = parent;
    
    node->uid = uid;
    node->gid = gid;
    node->mode = mode;
    
    node->next = parent->children;
    parent->children = node;
    return node;
}

void vfs_mkdev(vfs_node_t* parent, const char* name, uint32_t uid, uint32_t gid, uint16_t mode, void* read_func, void* write_func, void* param) {
    if (!name) return;
    vfs_node_t* node = vfs_mkdir(parent, name, uid, gid, mode);
    if (!node) return;
    node->type = VFS_TYPE_DEVICE_FILE;
    node->dev_ops.read = read_func;
    node->dev_ops.write = write_func;
    node->dev_ops.param = param;
}

void vfs_symlink(vfs_node_t* parent, const char* name, const char* target, uint32_t uid, uint32_t gid, uint16_t mode) {
    if (!name || !target) return;
    
    if (find_child(parent, name)) return; 

    vfs_node_t* node = calloc(1, sizeof(vfs_node_t));
    if (!node) return;
    strlcpy(node->name, name, sizeof(node->name));
    node->type = VFS_TYPE_SYMLINK;
    node->parent = parent;
    strlcpy(node->target_path, target, sizeof(node->target_path));
    
    node->uid = uid;
    node->gid = gid;
    node->mode = mode;
    
    node->next = parent->children;
    parent->children = node;
}

typedef struct vfs_part_ctx {
    vfs_node_t* disk_node;
    char disk_name[32];
    int* global_part_id;
    vfs_node_t* mnt_id_node;
    vfs_node_t* mnt_node;
} vfs_part_ctx_t;

void vfs_link_mounted_fs(vfs_node_t* p_node, fs_driver_t* fs_drv, fs_instance_t fs_inst, 
                         const char* disk_name, const char* part_name, vfs_node_t* mnt_id_node, vfs_node_t* mnt_node, int is_bootable) {
    vfs_node_t* fs_node = vfs_mkdir(p_node, "fs", 1, 0, 0755);
    if (!fs_node) return;
    fs_node->type = VFS_TYPE_MOUNT_POINT;
    fs_node->mount.driver = fs_drv;
    fs_node->mount.fs_inst = fs_inst;
	fs_node->mount.is_virtual = 0;
    
    char target[64];
    snprintf(target, sizeof(target), "/hw/%s/%s/fs", disk_name, part_name);
    vfs_symlink(mnt_id_node, part_name, target, 1, 0, 0777); // /mnt/id/v0
    
    char label[12] = "NO_NAME";
    if (fs_drv->get_label) fs_drv->get_label(fs_inst, label);
    if (strcmp(label, "NO_NAME") != 0) vfs_symlink(mnt_node, label, target, 1, 0, 0777); // /mnt/DISK_C
    
    if (is_bootable) vfs_symlink(vfs_root, "boot", target, 1, 0, 0777); // /boot
}


void vfs_on_partition_found(block_dev_t* raw_disk, uint8_t part_id, uint64_t start_lba, uint64_t size_sectors, int is_bootable, void* context) {
    UNUSED(part_id);
	vfs_part_ctx_t* ctx = (vfs_part_ctx_t*)context;
    
    char part_name[16];
    sprintf(part_name, "v%d", *ctx->global_part_id);
    
    vfs_node_t* p_node = vfs_mkdir(ctx->disk_node, part_name, 1, 0, 0755);
    
    block_dev_t* part_dev = malloc(sizeof(block_dev_t));
    if (!part_dev) return;
    memcpy(part_dev, raw_disk, sizeof(block_dev_t));
    part_dev->partition_offset_lba = start_lba;
    part_dev->size_sectors = size_sectors;
	
	register_block_device(part_dev);
    
    vfs_mkdev(p_node, "raw", 1, 0, 0600, dev_read_raw, dev_write_raw, part_dev);

    fs_driver_t* fs_drv = NULL;
    fs_instance_t fs_inst = NULL;

    for (int i = 0; available_filesystems[i] != 0; i++) {
        fs_drv = available_filesystems[i];
        fs_inst = fs_drv->mount(part_dev, 0);
        if (fs_inst) break;
    }
	
    if (!fs_inst) {
        for (ipcfs_context_t* efs = ipcfs_registry; efs != NULL; efs = efs->next) {
            fs_drv = &ipcfs_driver;
            fs_inst = fs_drv->mount(part_dev, (fs_context_t)efs);
            if (fs_inst) break;
        }
    }
	
    if (fs_inst) {
        vfs_link_mounted_fs(p_node, fs_drv, fs_inst, ctx->disk_name, part_name, ctx->mnt_id_node, ctx->mnt_node, is_bootable);
    } else {
		add_unmounted_part(part_dev, p_node, ctx, part_name, is_bootable);
    }

    (*ctx->global_part_id)++;
}

void vfs_init_tree() {
    vfs_root = calloc(1, sizeof(vfs_node_t));
    if (!vfs_root) return;
    vfs_root->type = VFS_TYPE_DIR;
	vfs_root->uid = 1;
    vfs_root->gid = 0;
    vfs_root->mode = 0755;

    vfs_node_t* hw   = vfs_mkdir(vfs_root, "hw", 1, 0, 0755);
    if (hw) {
        vfs_mkdev(hw, "null", 1, 0, 0666, dev_read_null, dev_write_null, 0);
        vfs_mkdev(hw, "zero", 1, 0, 0666, dev_read_zero, dev_write_null, 0);
        vfs_mkdev(hw, "urandom", 1, 0, 0666, dev_read_urandom, dev_write_null, 0);
    }

    vfs_node_t* sys  = vfs_mkdir(vfs_root, "sys", 1, 0, 0755);
    vfs_node_t* tasks = vfs_mkdir(vfs_root, "tasks", 1, 0, 0755);
    if (tasks) {
        tasks->type = VFS_TYPE_MOUNT_POINT;
        tasks->mount.driver = &procfs_driver;
        tasks->mount.fs_inst = procfs_driver.mount(0, 0);
	tasks->mount.is_virtual = 1;
    }
    
    vfs_node_t* mnt  = vfs_mkdir(vfs_root, "mnt", 1, 0, 0755);
    vfs_node_t* mnt_id = mnt ? vfs_mkdir(mnt, "id", 1, 0, 0755) : 0;
    
    if (sys) {
        vfs_node_t* sysstat  = vfs_mkdir(sys, "stat", 1, 0, 0755);
        if (sysstat) {
            vfs_mkdev(sysstat, "uptime", 1, 0, 0444, dev_read_uptime, 0, 0);
            vfs_mkdev(sysstat, "flags", 1, 0, 0444, dev_read_flags, 0, 0);
        }
    }
    
    int global_disk_id = 0;
    int global_part_id = 0;
	
	part_boot_desc_t boot_dsk;
	boot_dsk.type = boot_disk_info.type;
	boot_dsk.specific.mbr.drive_sign = boot_disk_info.specific.mbr.drive_sign;
	boot_dsk.specific.mbr.part_lba = boot_disk_info.specific.mbr.part_lba;
	memcpy(boot_dsk.specific.gpt.guid, boot_disk_info.specific.gpt.uuid, sizeof(boot_dsk.specific.gpt.guid));

    if (!hw) return;
    for (int d = 0; available_disks[d] != 0; d++) {
        disk_driver_t* disk_drv = available_disks[d];
        int count = disk_drv->init();
        
        for (int i = 0; i < count; i++) {
            uint64_t total_sec;
            uint32_t sec_size;
            disk_instance_t d_inst = disk_drv->get_disk(i, &total_sec, &sec_size);
            if (!d_inst) continue;

            char disk_name[32];
            sprintf(disk_name, "%s%d", disk_drv->name, i); // "ide0", "ide1"
            vfs_node_t* d_node = vfs_mkdir(hw, disk_name, 1, 0, 0755);
            if (!d_node) continue;
            
            block_dev_t* raw_disk = malloc(sizeof(block_dev_t));
            if (!raw_disk) continue;
            memset(raw_disk, 0, sizeof(block_dev_t));
            raw_disk->driver = disk_drv;
            raw_disk->disk_inst = d_inst;
            raw_disk->disk_id = global_disk_id++;
            raw_disk->partition_offset_lba = 0;
            raw_disk->size_sectors = total_sec;
            raw_disk->sector_size = sec_size;
			
			register_block_device(raw_disk);
            
            vfs_mkdev(d_node, "raw", 1, 0, 0600, dev_read_raw, dev_write_raw, raw_disk);

            vfs_part_ctx_t ctx = {
                .disk_node = d_node,
                .global_part_id = &global_part_id,
                .mnt_id_node = mnt_id,
                .mnt_node = mnt
            };
            strcpy(ctx.disk_name, disk_name);

            int parsed = 0;
            for (int p = 0; available_parsers[p] != 0; p++) {
                if (available_parsers[p]->parse(raw_disk, &boot_dsk, vfs_on_partition_found, &ctx)) {
                    parsed = 1;
                    break;
                }
            }
            
            if (!parsed) {
                vfs_on_partition_found(raw_disk, 0, 0, total_sec, 0, &ctx);
            }
        }
    }
}

typedef struct {
    vfs_node_t* node;
    char* fs_path;
    int error;
} vfs_path_result_t;

void vfs_resolve_from(vfs_node_t* start_node, const char* path, vfs_path_result_t* out) {
    out->node = 0;
    out->fs_path = 0;
    out->error = VFS_ERR_NOTFOUND;

    if (!path || !out) return;

    vfs_node_t* current;
    
    char* path_copy = strdup(path);
    if (!path_copy) return;
    char* cursor;
	if (path[0] == '/') {
        current = vfs_root;
        cursor = path_copy + 1;
    } else {
        if (!start_node) {
            free(path_copy);
            return;
        }
        current = start_node;
        cursor = path_copy;
    }
    
    while (1) {
        if (current->type == VFS_TYPE_MOUNT_POINT) {
            
            out->node = current;
            if (*cursor == 0) {
                out->fs_path = strdup("/");
            } else {
                out->fs_path = strdup(cursor);
            }
            out->error = 0;
            free(path_copy);
            return;
        }

        if (*cursor == 0) {
            out->node = current;
            out->error = 0;
            free(path_copy);
            return;
        }

        char* next_slash = strchr(cursor, '/');
        if (next_slash) {
            *next_slash = 0;
        }

        char* token = cursor;

        if (strcmp(token, ".") == 0 || strcmp(token, "") == 0) {
            goto advance_cursor;
        }
        if (strcmp(token, "..") == 0) {
            if (current->parent) {
                current = current->parent;
            }
            goto advance_cursor;
        }

        vfs_node_t* next_node = 0;
        vfs_node_t* child = current->children;
        while (child) {
            if (strcmp(child->name, token) == 0) {
                next_node = child;
                break;
            }
            child = child->next;
        }

        if (!next_node) {
            out->error = VFS_ERR_NOTFOUND;
            free(path_copy);
            return;
        }

        if (next_node->type == VFS_TYPE_SYMLINK) {
            
            static int recursion_depth = 0;
            if (recursion_depth > 8) {
                out->error = VFS_ERR_SYMLINKLOOP;
                free(path_copy);
                return;
            }

            char* remainder = next_slash ? (next_slash + 1) : "";
            
            int new_len = strlen(next_node->target_path) + 1 + strlen(remainder) + 1;
            char* new_full_path = malloc(new_len);
			if (!new_full_path) {
				out->error = VFS_ERR_UNKNOWN;
				free(path_copy);
				return;
			}
			memset(new_full_path, 0, new_len);            
            strlcpy(new_full_path, next_node->target_path, new_len);
            if (*remainder) {
                strlcat(new_full_path, "/", new_len);
                strlcat(new_full_path, remainder, new_len);
            }

            recursion_depth++;
            vfs_resolve_from(current, new_full_path, out);
            recursion_depth--;

            free(new_full_path);
            free(path_copy);
            return;
        }

        current = next_node;
        
    advance_cursor:
        if (next_slash) {
            cursor = next_slash + 1;
        } else {
            out->node = current;
            out->error = 0;
            free(path_copy);
            return;
        }
    }
}

void vfs_resolve(const char* path, vfs_path_result_t* out) {
    vfs_resolve_from(vfs_root, path, out);
}

int vfs_check_access(apid_t pid, uint32_t file_uid, uint32_t file_gid, uint16_t file_mode, uint32_t req_flags) {
    proc_info_user_t pinfo;
    if (get_proc_info(pid, &pinfo) != SYS_RES_OK) {
        return 0;
    }

    if (pinfo.user.user.uid <= 2) { //kernel=1, localroot=2
        return 1;
    }

    int has_access = 0;

    if (pinfo.user.user.uid == file_uid) {
        if ((req_flags & VFS_FREAD)  && (file_mode & 0400)) has_access = 1;
        if ((req_flags & VFS_FWRITE) && (file_mode & 0200)) has_access = 1;
    }
    else if (pinfo.user.user.gid == file_gid) {
        if ((req_flags & VFS_FREAD)  && (file_mode & 0040)) has_access = 1;
        if ((req_flags & VFS_FWRITE) && (file_mode & 0020)) has_access = 1;
    }
    else {
        if ((req_flags & VFS_FREAD)  && (file_mode & 0004)) has_access = 1;
        if ((req_flags & VFS_FWRITE) && (file_mode & 0002)) has_access = 1;
    }
    
    return has_access;
}

void handle_vfs_request(message_t* in) {
    message_t out;
    memset(&out, 0, sizeof(message_t));
    out.type = MSG_TYPE_VFS;
    out.subtype = MSG_SUBTYPE_RESPONSE;

    switch (in->param1) {
        case VFS_CMD_OPEN:
        case VFS_CMD_OPENAT: {
			uint32_t flags = in->param2;
            int dir_fd = (in->param1 == VFS_CMD_OPENAT) ? (int)in->param3 : -1;
            char* path = (char*)in->data;

            if (!path || path[0] == '\0') {
                out.param1 = VFS_ERR_UNKNOWN;
                break;
            }

            vfs_path_result_t res;
            vfs_node_t* start_node = vfs_root;

            if (in->param1 == VFS_CMD_OPENAT && path[0] != '/') {
                vfs_file_t* parent_f = vfs_get_file(dir_fd, in->sender_pid);
                if (parent_f) {
                    if (parent_f->type == VFS_TYPE_DIR) {
                        start_node = parent_f->mount_node;
                    } else if (parent_f->type == VFS_TYPE_MOUNT_POINT) {
                        int new_fd = vfs_alloc_fd(in->sender_pid);
                        if (new_fd < 0) {
                            out.param1 = VFS_ERR_UNKNOWN; break;
                        }
                        vfs_file_t* new_f = vfs_get_file(new_fd, in->sender_pid);
                        new_f->type = VFS_TYPE_MOUNT_POINT;
                        new_f->mounted_file.driver = parent_f->mounted_file.driver;
                        new_f->mounted_file.fs = parent_f->mounted_file.fs;

                        if (new_f->mounted_file.driver->openat) {
                            new_f->mounted_file.handle = new_f->mounted_file.driver->openat(
                                new_f->mounted_file.fs,
                                parent_f->mounted_file.handle,
                                path,
                                flags
                            );
                        }

                        if (new_f->mounted_file.handle) {
							new_f->mount_node = parent_f->mount_node;
                            new_f->flags = flags;
                            if (new_f->mounted_file.driver->stat) {
                                fs_stat_t file_stat;
                                if (new_f->mounted_file.driver->stat(new_f->mounted_file.fs, new_f->mounted_file.handle, &file_stat) == 0) {
                                    new_f->inode_id = file_stat.inode_id;
									if (flags & VFS_FAPPEND) {
										new_f->offset = file_stat.size_bytes;
									}
                                }
								if (!vfs_check_access(in->sender_pid, file_stat.uid, file_stat.gid, file_stat.mode, flags)) {
									new_f->mounted_file.driver->close(new_f->mounted_file.fs, new_f->mounted_file.handle);
									vfs_free_fd(new_fd, in->sender_pid);
									out.param1 = VFS_ERR_PERM;
									break;
								}
                            }
                            out.param1 = VFS_ERR_OK;
                            out.param2 = new_fd;
                        } else {
                            vfs_free_fd(new_fd, in->sender_pid);
                            out.param1 = VFS_ERR_NOTFOUND;
                        }
                        break;
                    }
                }
            }

            vfs_resolve_from(start_node, path, &res);

            if (res.error != 0) {
                out.param1 = res.error;
                break;
            }

            int new_fd = vfs_alloc_fd(in->sender_pid);
            if (new_fd < 0) {
                out.param1 = VFS_ERR_UNKNOWN;
                if (res.fs_path) free(res.fs_path);
                break;
            }

            vfs_file_t* f = vfs_get_file(new_fd, in->sender_pid);
            f->offset = 0;
			f->flags = flags;

			const char* fname = strrchr(path, '/');
			if (fname) fname++;
			else fname = path;
			strlcpy(f->name, fname, sizeof(f->name));

            if (res.node->type == VFS_TYPE_MOUNT_POINT) {
                f->type = VFS_TYPE_MOUNT_POINT;
                f->mounted_file.driver = res.node->mount.driver;
                f->mounted_file.fs = res.node->mount.fs_inst;
                f->mount_node = res.node;
                
                char* p = (res.fs_path && *res.fs_path) ? res.fs_path : "/";
                
                if (f->mounted_file.driver && f->mounted_file.driver->open) {
                    f->mounted_file.handle = f->mounted_file.driver->open(f->mounted_file.fs, p, flags);
                    
                    if (f->mounted_file.handle && f->mounted_file.driver->stat) {
                        fs_stat_t file_stat;
                        if (f->mounted_file.driver->stat(f->mounted_file.fs, f->mounted_file.handle, &file_stat) == 0) {
                            
                            if (!vfs_check_access(in->sender_pid, file_stat.uid, file_stat.gid, file_stat.mode, flags)) {
                                f->mounted_file.driver->close(f->mounted_file.fs, f->mounted_file.handle);
                                vfs_free_fd(new_fd, in->sender_pid);
                                out.param1 = VFS_ERR_PERM;
                                break;
                            }

                            f->inode_id = file_stat.inode_id;
                            if (flags & VFS_FAPPEND) {
                                f->offset = file_stat.size_bytes;
                            }
                        }
                    }
                }
                
                if (!f->mounted_file.handle) {
                    vfs_free_fd(new_fd, in->sender_pid);
                    out.param1 = VFS_ERR_NOTFOUND;
                } else {
                    out.param1 = VFS_ERR_OK;
                    out.param2 = new_fd;
                }
            } 
            else if (res.node->type == VFS_TYPE_DEVICE_FILE) {
                if (!vfs_check_access(in->sender_pid, res.node->uid, res.node->gid, res.node->mode, flags)) {
                    vfs_free_fd(new_fd, in->sender_pid);
                    out.param1 = VFS_ERR_PERM;
                    break;
                }
                f->type = VFS_TYPE_DEVICE_FILE;
                f->device_file.read = res.node->dev_ops.read;
                f->device_file.write = res.node->dev_ops.write;
                f->device_file.param = res.node->dev_ops.param;
                f->mount_node = res.node;
                out.param1 = VFS_ERR_OK;
                out.param2 = new_fd;
            }
            else if (res.node->type == VFS_TYPE_DIR) {
                if (!vfs_check_access(in->sender_pid, res.node->uid, res.node->gid, res.node->mode, flags)) {
                    vfs_free_fd(new_fd, in->sender_pid);
                    out.param1 = VFS_ERR_PERM;
                    break;
                }
                f->type = VFS_TYPE_DIR;
                f->mount_node = res.node;
                out.param1 = VFS_ERR_OK;
                out.param2 = new_fd;
            }
            else {
                vfs_free_fd(new_fd, in->sender_pid);
                out.param1 = VFS_ERR_NOTFOUND;
            }

            if (res.fs_path) free(res.fs_path);
            break;
        }

        case VFS_CMD_READ: {
			out.subtype = MSG_SUBTYPE_PONG;
            int fd = in->param2;
            uint64_t size = in->param3;
            uint64_t shm_id = *(uint64_t*)(in->data);
            
            vfs_file_t* f = vfs_get_file(fd, in->sender_pid);
            if (!f) { out.param1 = VFS_ERR_PERM; break; }
			if (f->is_invalidated) { out.param1 = VFS_ERR_NOTFOUND; break; }
            if (f->type == VFS_TYPE_DIR) { out.param1 = VFS_ERR_ISDIR; break; }
			if (!(f->flags & VFS_FREAD)) { out.param1 = VFS_ERR_PERM; break; }
			
            void* buf = shm_map(shm_id);
            aos_shm_desc_t* info = shm_get_info(shm_id);
            if (!buf || !info || !info->active || info->size == 0) {
                if (buf) shm_free(shm_id);
                out.param1 = VFS_ERR_UNKNOWN;
                break;
            }
            if (size > info->size) size = info->size;
            
            memset(buf, 0, size);
            int bytes = -1;

            if (f->type == VFS_TYPE_MOUNT_POINT) {
				if (vfs_check_lock(f->mount_node, f->inode_id, in->sender_pid, 0) == VFS_ERR_BUSY) {
                    shm_free(shm_id);
					out.param1 = VFS_ERR_BUSY;
					break;
				}
                if (f->mounted_file.driver && f->mounted_file.driver->read) {
                    bytes = f->mounted_file.driver->read(f->mounted_file.fs, f->mounted_file.handle, buf, size, f->offset);
                }
            } else if (f->type == VFS_TYPE_DEVICE_FILE && f->device_file.read) {
                bytes = f->device_file.read(f->device_file.param, buf, size, f->offset);
            }

            shm_free(shm_id);

            if (bytes >= 0) {
                f->offset += bytes;
                out.param1 = VFS_ERR_OK;
                out.param2 = bytes;
            } else {
                out.param1 = VFS_ERR_UNKNOWN;
            }
            break;
        }
        
        case VFS_CMD_WRITE: {
			out.subtype = MSG_SUBTYPE_PONG;
            int fd = in->param2;
            uint64_t size = in->param3;
            uint64_t shm_id = *(uint64_t*)(in->data);
            
            vfs_file_t* f = vfs_get_file(fd, in->sender_pid);
            if (!f) { out.param1 = VFS_ERR_PERM; break; }
			if (f->is_invalidated) { out.param1 = VFS_ERR_NOTFOUND; break; }
            if (f->type == VFS_TYPE_DIR) { out.param1 = VFS_ERR_ISDIR; break; }
			if (!(f->flags & VFS_FWRITE)) { out.param1 = VFS_ERR_PERM; break; }
			
            void* buf = shm_map(shm_id);
            aos_shm_desc_t* info = shm_get_info(shm_id);
            if (!buf || !info || !info->active || info->size == 0) {
                if (buf) shm_free(shm_id);
                out.param1 = VFS_ERR_UNKNOWN;
                break;
            }
            if (size > info->size) size = info->size;

            int bytes = -1;

            if (f->type == VFS_TYPE_MOUNT_POINT) {
				if (vfs_check_lock(f->mount_node, f->inode_id, in->sender_pid, 1) == VFS_ERR_BUSY) {
                    shm_free(shm_id);
					out.param1 = VFS_ERR_BUSY;
					break;
				}
                if (f->mounted_file.driver && f->mounted_file.driver->write) {
                    bytes = f->mounted_file.driver->write(f->mounted_file.fs, f->mounted_file.handle, buf, size, f->offset);
                }
            } else if (f->type == VFS_TYPE_DEVICE_FILE && f->device_file.write) {
                bytes = f->device_file.write(f->device_file.param, buf, size, f->offset);
            }

            shm_free(shm_id);

            if (bytes >= 0) {
                f->offset += bytes;
                out.param1 = VFS_ERR_OK;
                out.param2 = bytes;
            } else {
                out.param1 = VFS_ERR_UNKNOWN;
            }
            break;
        }
        
        case VFS_CMD_LIST: {
			out.subtype = MSG_SUBTYPE_PONG;
            int fd = in->param2;
            int max_entries = in->param3;
            uint64_t shm_id = *(uint64_t*)(in->data);
            
            if (max_entries <= 0 || max_entries > 128) max_entries = 32;
            
            vfs_file_t* f = vfs_get_file(fd, in->sender_pid);
            if (!f) { out.param1 = VFS_ERR_PERM; break; }
			if (!(f->flags & VFS_FREAD)) { out.param1 = VFS_ERR_PERM; break; }
			
            vfs_dirent_t* dirent_array = (vfs_dirent_t*)shm_map(shm_id);
            aos_shm_desc_t* info = shm_get_info(shm_id);
            if (!dirent_array || !info || !info->active || info->size == 0) {
                if (dirent_array) shm_free(shm_id);
                out.param1 = VFS_ERR_UNKNOWN;
                break;
            }
            if (info->size < (uint64_t)max_entries * sizeof(vfs_dirent_t)) {
                max_entries = info->size / sizeof(vfs_dirent_t);
            }
            if (max_entries <= 0) {
                shm_free(shm_id);
                out.param1 = VFS_ERR_UNKNOWN;
                break;
            }
            
            memset(dirent_array, 0, sizeof(vfs_dirent_t) * max_entries);
            int entries_read = 0;

            if (f->type == VFS_TYPE_DIR) {
                while (entries_read < max_entries && f->offset != (uint64_t)-1) {
                    vfs_node_t* child = (f->offset == 0) ? f->mount_node->children : (vfs_node_t*)f->offset;
                    
                    if (child) {
                        if (child == f->mount_node || strcmp(child->name, f->mount_node->name) == 0){
                            printf("VFS: GRAPH LOOP DETECTED!\n");
                            break; 
                        }
                        
                        strlcpy(dirent_array[entries_read].name, child->name, 64);
                        dirent_array[entries_read].size = 0;
                        
                        if (child->type == VFS_TYPE_DIR || child->type == VFS_TYPE_MOUNT_POINT) {
                            dirent_array[entries_read].type = VFS_FILE_TYPE_DIR;
                        } else if (child->type == VFS_TYPE_SYMLINK) {
                            dirent_array[entries_read].type = VFS_FILE_TYPE_SYMLINK;
                        } else if (child->type == VFS_TYPE_DEVICE_FILE) {
                            dirent_array[entries_read].type = VFS_FILE_TYPE_DEVICE;
                        } else {
                            dirent_array[entries_read].type = VFS_FILE_TYPE_REGULAR;
                        }
                        
                        f->offset = (child->next != 0) ? (uint64_t)child->next : (uint64_t)-1;
                        entries_read++;
                    } else {
                        f->offset = (uint64_t)-1;
                    }
                }
            } 
            else if (f->type == VFS_TYPE_MOUNT_POINT) {
                if (f->mounted_file.driver->readdir) {
                    
                    fs_dirent_t* fs_array = malloc(sizeof(fs_dirent_t) * max_entries);
                    if (!fs_array) {
                        shm_free(shm_id);
                        out.param1 = VFS_ERR_UNKNOWN;
                        break;
                    }
                    memset(fs_array, 0, sizeof(fs_dirent_t) * max_entries);

                    int fs_entries_read = f->mounted_file.driver->readdir(
                        f->mounted_file.fs, 
                        f->mounted_file.handle, 
                        &f->offset,
                        fs_array,
                        max_entries
                    );

                    if (fs_entries_read > 0) {
                        for (int i = 0; i < fs_entries_read; i++) {
                            strlcpy(dirent_array[i].name, fs_array[i].name, 64);
                            dirent_array[i].size = fs_array[i].size;
                            
                            dirent_array[i].type = fs_array[i].type;
							
							if (f->mount_node && f->mount_node->mount.is_virtual) {
                                dirent_array[i].is_virtual = 1; 
                            }
                        }
                    }

                    entries_read = fs_entries_read;
                    free(fs_array);
                }
            }

            shm_free(shm_id);

            if (entries_read >= 0) {
                out.param1 = VFS_ERR_OK;
                out.param2 = entries_read;
            } else {
                out.param1 = VFS_ERR_UNKNOWN;
            }
            break;
        }
        
        case VFS_CMD_CLOSE: {
            int fd = in->param2;
            vfs_file_t* f = vfs_get_file(fd, in->sender_pid);
            if (f) {
                if (f->type == VFS_TYPE_MOUNT_POINT && f->mounted_file.driver && f->mounted_file.driver->close) {
					vfs_lock_node_t* curr = active_locks_head;
                    vfs_lock_node_t* prev = NULL;
                    while (curr) {
                        if (curr->owner_pid == in->sender_pid &&
                            curr->mount_node == f->mount_node &&
                            curr->inode_id == f->inode_id) 
                        {
                            vfs_lock_node_t* to_free = curr;
                            if (prev) prev->next = curr->next;
                            else active_locks_head = curr->next;
                            curr = curr->next;
                            free(to_free);
                        } else {
                            prev = curr;
                            curr = curr->next;
                        }
                    }
                    f->mounted_file.driver->close(f->mounted_file.fs, f->mounted_file.handle);
                }
                vfs_free_fd(fd, in->sender_pid);
                out.param1 = VFS_ERR_OK;
            } else {
                out.param1 = VFS_ERR_PERM;
            }
            break;
        }
		
		case VFS_CMD_FLOCK: {
            int fd = in->param2;
            vfs_lock_type_t lock_type = in->param3;
            
            vfs_file_t* f = vfs_get_file(fd, in->sender_pid);
            if (!f) { out.param1 = VFS_ERR_PERM; break; }
            if (f->type != VFS_TYPE_MOUNT_POINT) { out.param1 = VFS_ERR_OK; break; }

            vfs_lock_node_t* my_lock = NULL;
            vfs_lock_node_t* my_lock_prev = NULL;
            
            vfs_lock_node_t* curr = active_locks_head;
            vfs_lock_node_t* prev = NULL;
            
            int conflict = 0;

            while (curr) {
                if (curr->mount_node == f->mount_node && curr->inode_id == f->inode_id) {
                    if (curr->owner_pid == in->sender_pid) {
                        my_lock = curr;
                        my_lock_prev = prev;
                    } else {
                        if (lock_type == VFS_LOCK_EX || curr->type == VFS_LOCK_EX) {
                            conflict = 1;
                        }
                    }
                }
                prev = curr;
                curr = curr->next;
            }

            if (lock_type == VFS_LOCK_UN) { 
                if (my_lock) {
                    if (my_lock_prev) my_lock_prev->next = my_lock->next;
                    else active_locks_head = my_lock->next;
                    free(my_lock);
                }
                out.param1 = VFS_ERR_OK;
            } 
            else { 
                if (conflict) {
                    out.param1 = VFS_ERR_BUSY;
                } else {
                    if (my_lock) {
                        my_lock->type = lock_type; 
                    } else {
                        vfs_lock_node_t* new_lock = malloc(sizeof(vfs_lock_node_t));
                        if (!new_lock) {
                            out.param1 = VFS_ERR_UNKNOWN;
                            break;
                        }
                        new_lock->type = lock_type;
                        new_lock->owner_pid = in->sender_pid;
                        new_lock->mount_node = f->mount_node;
                        new_lock->inode_id = f->inode_id;
                        
                        new_lock->next = active_locks_head;
                        active_locks_head = new_lock;
                    }
                    out.param1 = VFS_ERR_OK;
                }
            }
            break;
        }
		
		case VFS_CMD_SEEK: {
            int fd = in->param2;
            vfs_seek_t whence = in->param3;
            int64_t offset = *(int64_t*)(in->data);

            vfs_file_t* f = vfs_get_file(fd, in->sender_pid);
            if (!f) { out.param1 = VFS_ERR_PERM; break; }
            if (f->type == VFS_TYPE_DIR) { out.param1 = VFS_ERR_ISDIR; break; }

            int64_t new_offset = f->offset;

            if (whence == VFS_SEEK_SET) {
                new_offset = offset;
            } 
            else if (whence == VFS_SEEK_CUR) {
                new_offset += offset;
            } 
            else if (whence == VFS_SEEK_END) {
                uint64_t file_size = 0;
                if (f->type == VFS_TYPE_MOUNT_POINT && f->mounted_file.driver->stat) {
                    fs_stat_t st;
                    if (f->mounted_file.driver->stat(f->mounted_file.fs, f->mounted_file.handle, &st) == 0) {
                        file_size = st.size_bytes;
                    }
                }
                new_offset = file_size + offset;
            }

            if (new_offset < 0) {
                out.param1 = VFS_ERR_UNKNOWN;
            } else {
                f->offset = new_offset;
                out.param1 = VFS_ERR_OK;
                *(int64_t*)(out.data) = f->offset; 
            }
            break;
        }

		case VFS_CMD_STAT: {
			int fd = in->param2;
			uint64_t shm_id = *(uint64_t*)(in->data);
			
			vfs_file_t* f = vfs_get_file(fd, in->sender_pid);
			if (!f) { out.param1 = VFS_ERR_PERM; break; }
			if (!(f->flags & VFS_FREAD)) { out.param1 = VFS_ERR_PERM; break; }
			
            vfs_stat_info_t* user_stat = (vfs_stat_info_t*)shm_map(shm_id);
            aos_shm_desc_t* info = shm_get_info(shm_id);
            if (!user_stat || !info || !info->active || info->size < sizeof(vfs_stat_info_t)) {
                if (user_stat) shm_free(shm_id);
                out.param1 = VFS_ERR_UNKNOWN;
                break;
            }
			
			fs_stat_t native_stat;
			if (f->type == VFS_TYPE_MOUNT_POINT && f->mounted_file.driver->stat) {
				if (f->mounted_file.driver->stat(f->mounted_file.fs, f->mounted_file.handle, &native_stat) == 0) {
					user_stat->inode_id = native_stat.inode_id;
					user_stat->size_bytes = native_stat.size_bytes;
					user_stat->attributes = native_stat.attributes;
					if (f->mount_node && f->mount_node->mount.is_virtual) {
						user_stat->attributes |= 0x80000000;
					}
					strlcpy(user_stat->name, f->name, 256); 
					out.param1 = VFS_ERR_OK;
				} else {
					out.param1 = VFS_ERR_UNKNOWN;
				}
			} else {
				out.param1 = VFS_ERR_UNKNOWN;
			}

			shm_free(shm_id);
			break;
		}
		
		case VFS_CMD_REGISTER_FS: {
			ipcfs_context_t* node = malloc(sizeof(ipcfs_context_t));
			if (!node) {
				out.param1 = VFS_ERR_UNKNOWN;
				break;
			}
			memset(node, 0, sizeof(ipcfs_context_t));
			node->pid = in->sender_pid;
			strlcpy(node->name, (char*)in->data, 64);
			node->next = ipcfs_registry;
			ipcfs_registry = node;
			
			printf("VFS: Registered external FS '%s' from PID %d\n", node->name, node->pid);
			
			unmount_block_dev_node_t* curr = unmounted_parts_head;
			while (curr) {
				fs_instance_t fs_inst = ipcfs_driver.mount(0, (fs_context_t)node);
				if (fs_inst) {
					vfs_link_mounted_fs(curr->p_node, &ipcfs_driver, fs_inst, 
                                curr->ctx->disk_name, curr->part_name, 
                                curr->ctx->mnt_id_node, curr->ctx->mnt_node, curr->is_bootable);

					unmount_block_dev_node_t* to_remove = curr;
					curr = curr->next;
					remove_unmounted_part(to_remove->dev); 
					continue;
				}
				curr = curr->next;
			}
			out.param1 = VFS_ERR_OK;
			out.param2 = (uint64_t)node;
			break;
		}
		
		case VFS_CMD_MOUNT_FS: {
			ipcfs_context_t* context = (ipcfs_context_t*)in->param2;
			
			int is_valid_context = 0;
			ipcfs_context_t* curr_ctx = ipcfs_registry;
			while (curr_ctx) {
				if (curr_ctx == context) {
					is_valid_context = 1;
					break;
				}
				curr_ctx = curr_ctx->next;
			}
			
			if (!is_valid_context) {
				out.param1 = VFS_ERR_NOTFOUND;
				break;
			}
	
			char path[64];
			strlcpy(path, (char*)in->data, 64);
			path[63] = '\0';

			int len = strlen(path);
			if (len > 1 && path[len - 1] == '/') {
				path[len - 1] = '\0';
			}

			char* last_slash = strrchr(path, '/');
			char* base_name;
			char* dir_name;

			if (last_slash) {
				base_name = last_slash + 1;
				
				if (last_slash == path) {
					dir_name = path;
				} else {
					*last_slash = '\0'; 
					dir_name = path;
				}
			} else {
				base_name = path;
				dir_name = ".";
			}

			vfs_path_result_t res;
			vfs_resolve(dir_name, &res);
			if (res.error != 0) {
				out.param1 = res.error;
				break;
			}

			if (!res.node || *base_name == '\0') {
				out.param1 = VFS_ERR_NOTFOUND;
				break;
			}
			
			if (res.node->type != VFS_TYPE_DIR) {
				out.param1 = VFS_ERR_NOTFOUND;
				break;
			}
			
			fs_instance_t inst = ipcfs_driver.mount(0, (fs_context_t)context);
			if (!inst) {
				out.param1 = VFS_ERR_UNKNOWN;
				break;
			}
			
			vfs_node_t* fs_node = vfs_mkdir(res.node, base_name, 1, 0, 0755);
			fs_node->type = VFS_TYPE_MOUNT_POINT;
			fs_node->mount.driver = &ipcfs_driver;
			fs_node->mount.fs_inst = inst;
			fs_node->mount.is_virtual = 1;

			if (in->subtype == MSG_SUBTYPE_QUERY) {
				out.param1 = VFS_ERR_OK;
				out.param2 = (uint64_t)inst;
				ipc_reply(in, &out);
			}
			break;
		}
		
		case VFS_CMD_UMOUNT_FS: {
			fs_instance_t inst = (fs_instance_t)in->param2;
			
			if (!inst) {
				out.param1 = VFS_ERR_UNKNOWN;
				break;
			}
			
			ipcfs_driver.umount(inst);
			out.param1 = VFS_ERR_OK;
			break;
		}
		
		case VFS_CMD_BLOCK_READ: {
            block_dev_t* dev = (block_dev_t*)in->param2;
            uint64_t lba = in->param3;
            uint64_t shm_id = *(uint64_t*)(in->data);
			uint64_t count = *(uint64_t*)(in->data + sizeof(uint64_t));
            
            if (!valid_block_device(dev)) {
                out.param1 = VFS_ERR_NOTFOUND;
                break;
            }
            // Один сектор устройства — 512 байт, а буфер шм-для-раздела
            // может оказаться меньше: иначе block_read()/block_write()
            // перепишут память за выделенной областью.
            void* buf = shm_map(shm_id);
            aos_shm_desc_t* shm_desc = shm_get_info(shm_id);
            if (!buf || count > UINT64_MAX / 512 || !shm_desc || !shm_desc->active ||
                count * 512 > shm_desc->size) {
                if (buf) shm_free(shm_id);
                out.param1 = VFS_ERR_UNKNOWN;
                break;
            }
            
            if (block_read(dev, lba, count, buf) == 0) {
                out.param1 = VFS_ERR_OK;
            } else {
                out.param1 = VFS_ERR_UNKNOWN;
            }
            
            shm_free(shm_id);
            break;
        }
		
		case VFS_CMD_BLOCK_WRITE: {
            block_dev_t* dev = (block_dev_t*)in->param2;
            uint64_t lba = in->param3;
            uint64_t shm_id = *(uint64_t*)(in->data);
			uint64_t count = *(uint64_t*)(in->data + sizeof(uint64_t));
            
            if (!valid_block_device(dev)) {
                out.param1 = VFS_ERR_NOTFOUND;
                break;
            }
            void* buf = shm_map(shm_id);
            aos_shm_desc_t* shm_desc = shm_get_info(shm_id);
            if (!buf || count > UINT64_MAX / 512 || !shm_desc || !shm_desc->active ||
                count * 512 > shm_desc->size) {
                if (buf) shm_free(shm_id);
                out.param1 = VFS_ERR_UNKNOWN;
                break;
            }
            
            if (block_write(dev, lba, count, buf) == 0) {
                out.param1 = VFS_ERR_OK;
            } else {
                out.param1 = VFS_ERR_UNKNOWN;
            }
            
            shm_free(shm_id);
            break;
        }
		
		case VFS_CMD_UNLINKAT: {
            int dir_fd = in->param2;
            char* name = (char*)in->data;
            
            if (!name || name[0] == '\0' || strchr(name, '/')) {
                out.param1 = VFS_ERR_UNKNOWN;
                break;
            }

            vfs_file_t* parent_f = vfs_get_file(dir_fd, in->sender_pid);
            if (!parent_f || parent_f->type != VFS_TYPE_MOUNT_POINT) {
                out.param1 = VFS_ERR_PERM; 
                break;
            }

            if (!vfs_check_access(in->sender_pid, parent_f->mount_node->uid, parent_f->mount_node->gid, parent_f->mount_node->mode, VFS_FWRITE)) {
                out.param1 = VFS_ERR_PERM;
                break;
            }

            if (parent_f->mounted_file.driver && parent_f->mounted_file.driver->unlinkat) {
                uint64_t deleted_inode = 0;
                int err = parent_f->mounted_file.driver->unlinkat(
                    parent_f->mounted_file.fs, 
                    parent_f->mounted_file.handle, 
                    name,
                    &deleted_inode
                );
                
                if (err == 0) {
                    vfs_invalidate_inode(parent_f->mount_node, deleted_inode);
                    out.param1 = VFS_ERR_OK;
                } else {
                    out.param1 = VFS_ERR_UNKNOWN;
                }
            } else {
                out.param1 = VFS_ERR_UNKNOWN;
            }
            break;
        }
        
        default: {
            out.param1 = VFS_ERR_NOCOMM;
            break;
        }
    }
	
	if (out.param1 != VFS_ERR_OK && (int)out.param1 != VFS_ERR_NOCOMM) {
        printf("VFS: CMD %d failed for PID %d (code=%d)\n", 
               (int)in->param1, (int)in->sender_pid, (int)out.param1);
    }
	
    ipc_reply(in, &out);
}

int driver_main(void* reserved1, void* reserved2) {
	UNUSED(reserved1); UNUSED(reserved2);
	int res = sysget_spec_info(SPEC_INFO_BOOT_DISK, &boot_disk_info, sizeof(sys_boot_disk_t));
	if(res != SYS_RES_OK) {
		printf("VFS: Boot disk is invalid (code=%d)!\n", res);
	}
	
    vfs_init_tree();
    printf("VFS: Tree initialized.\n");
	
	set_thread_priority(0, THREAD_PRIO_REALTIME);

	message_t msg;
    while (1) {
        ipc_recv_ex(0, MSG_TYPE_VFS, MSG_SUBTYPE_NONE, 0, MSG_FLAG_NEW_ID, &msg);
		handle_vfs_request(&msg);
    }
}