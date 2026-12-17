#include <kernel/internal.h>

// --------------------------
//            PMM
// --------------------------

void mmap_set(uint64_t bit) {
    kassert(KGUARD_DETECT, "PMM bitmap set outside initialized range",
            !bitmap || bit >= max_blocks, bitmap, bit, max_blocks);
    bitmap[bit / 64] |= (1ULL << (bit % 64));
}

void mmap_unset(uint64_t bit) {
    kassert(KGUARD_DETECT, "PMM bitmap clear outside initialized range",
            !bitmap || bit >= max_blocks, bitmap, bit, max_blocks);
    bitmap[bit / 64] &= ~(1ULL << (bit % 64));
}

int mmap_test(uint64_t bit) {
    kassert(KGUARD_DETECT, "PMM bitmap test outside initialized range",
            !bitmap || bit >= max_blocks, bitmap, bit, max_blocks);
    return (bitmap[bit / 64] & (1ULL << (bit % 64))) != 0;
}

int64_t mmap_first_free() {
    uint64_t limit = (max_blocks + 63) / 64;
    for (uint64_t i = 0; i < limit; i++) {
        if (bitmap[i] != 0xFFFFFFFFFFFFFFFF) {
            int bit = __builtin_ctzll(~bitmap[i]);
            return i * 64 + bit;
        }
    }
    return -1;
}

void init_pmm(uint64_t mem_size, uint64_t bitmap_base) {
    max_blocks = mem_size / BLOCK_SIZE + (mem_size % BLOCK_SIZE != 0);
    used_blocks = max_blocks;
    bitmap = (uint64_t*)bitmap_base;
    bitmap_size = (max_blocks + 7) / 8;
    kernel_memset(bitmap, 0xFF, bitmap_size);
}

uint64_t pmm_alloc_block() {
    uint64_t irq = hal_irq_save();
    spinlock_acquire(&pmm_lock);
    if (max_blocks <= used_blocks) {
        spinlock_release(&pmm_lock);
        hal_irq_restore(irq);
        return 0;
    }
    int64_t frame = mmap_first_free();
    if (frame == -1) {
        spinlock_release(&pmm_lock);
        hal_irq_restore(irq);
        return 0;
    }
    mmap_set(frame);
    used_blocks++;
    uint64_t addr = (uint64_t)frame * BLOCK_SIZE;
    spinlock_release(&pmm_lock);
    hal_irq_restore(irq);
    return addr;
}

void pmm_free_block(uint64_t p_addr) {
	if (!p_addr) return;
    uint64_t irq = hal_irq_save();
    spinlock_acquire(&pmm_lock);
    uint64_t frame = p_addr / BLOCK_SIZE;
    // Защита от двойного освобождения и от случайных адресов: сброс
    // бита уже не занятого кадра даёт «освобождённую» память, которая
    // всё ещё используется, а декремент used_blocks портит учёт.
    if (frame >= max_blocks || !mmap_test(frame)) {
        spinlock_release(&pmm_lock);
        hal_irq_restore(irq);
        return;
    }
    kassert(KGUARD_DETECT, "PMM used-block counter underflow during frame free",
            used_blocks == 0, frame, used_blocks);
    mmap_unset(frame);
    used_blocks--;
    spinlock_release(&pmm_lock);
    hal_irq_restore(irq);
}

void pmm_init_region(uint64_t base, uint64_t size) {
    uint64_t align = base / BLOCK_SIZE;
    uint64_t blocks = size / BLOCK_SIZE;
    for (; blocks > 0; blocks--, align++) {
        if (mmap_test(align)) {
            kassert(KGUARD_DETECT, "PMM used-block counter underflow during region init",
                    used_blocks == 0, align, used_blocks);
            mmap_unset(align);
            used_blocks--;
        }
    }
}

void pmm_deinit_region(uint64_t base, uint64_t size) {
    uint64_t align = base / BLOCK_SIZE;
    uint64_t blocks = size / BLOCK_SIZE;
    for (; blocks > 0; blocks--, align++) {
        if (!mmap_test(align)) {
            kassert(KGUARD_DETECT, "PMM used-block counter overflow during region teardown",
                    used_blocks >= max_blocks, align, used_blocks, max_blocks);
            mmap_set(align);
            used_blocks++;
        }
    }
}

uint64_t pmm_get_free_blocks() {
    uint64_t irq = hal_irq_save();
    spinlock_acquire(&pmm_lock);
    uint64_t free_blocks = max_blocks - used_blocks;
    spinlock_release(&pmm_lock);
    hal_irq_restore(irq);
    return free_blocks;
}