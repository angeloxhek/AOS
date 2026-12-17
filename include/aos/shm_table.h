#ifndef AOS_SHM_TABLE_H
#define AOS_SHM_TABLE_H

#include <stdint.h>
#include <stddef.h>
#include <aos/types.h>
#include <aos/process.h>

#ifndef AOS_GET_PEB
#define AOS_GET_PEB() ((aos_peb_t*)PEB_VIRT_ADDR)
#endif

/* Shared with the kernel: 32-byte entry, 128 entries fit in one page. */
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

/*
 * SDK update required in aos_peb_t immediately after `auth_id_t user`:
 *   aos_shm_desc_t* shm_table;
 *   uint64_t shm_table_capacity;
 * The kernel writes these fields using this naturally aligned offset.
 */
static inline aos_shm_desc_t* aos_peb_find_shm(uint64_t shm_id) {
    if (!shm_id) return (aos_shm_desc_t*)0;
    const uint8_t* peb = (const uint8_t*)AOS_GET_PEB();
    const size_t ext = (offsetof(aos_peb_t, user) + sizeof(auth_id_t) + 7U) & ~(size_t)7U;
    aos_shm_desc_t* table = *(aos_shm_desc_t* const*)(peb + ext);
    uint64_t capacity = *(const uint64_t*)(peb + ext + sizeof(uint64_t));
    if (!table || capacity > 128) return (aos_shm_desc_t*)0;
    for (uint64_t i = 0; i < capacity; i++) {
        if (table[i].shm_id == shm_id) return &table[i];
    }
    return (aos_shm_desc_t*)0;
}

#endif
