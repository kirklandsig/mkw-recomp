// Memory for Mali's shader compiler (Android). It works in blocks of about 4 KiB: 541 263 of them, 3.2 GB, for the
// game's largest vertex program (ddaec5eb..., 161 000 words; 26/12/2026, r44p1 on a Dimensity 8300). bionic's
// allocator holds 256 MiB of a size class, then the next classes', and then maps each block by itself: at 65 530
// mappings (vm.max_map_count) the process is aborted ("Scudo ERROR: internal map failure"). Here the driver library's
// own calls of malloc, free, calloc and realloc come through the four functions below, which take blocks of that size
// from one reservation and hand everything else to bionic. A block of ours is known by its address. The pages go back
// to the system after each program of that size (mali_arena_trim).
#ifdef __ANDROID__
#include <link.h>
#include <malloc.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "host.h"
#include "mali_arena.h"

#define SLOT 5120u
#define MIN_REQ 4000u
#define ARENA_SIZE (12ull << 30)
#define NSLOT (ARENA_SIZE / SLOT)
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *base, *cur, *end;
static uint32_t *spare, nspare;   // the free blocks' numbers, kept outside them: a free block's pages can go back
static uint64_t live, peak;

static int ours(const void *p) { return (const uint8_t *)p >= base && (const uint8_t *)p < end; }

static void *arena_malloc(size_t n) {
    if (n < MIN_REQ || n > SLOT) return malloc(n);
    pthread_mutex_lock(&lock);
    void *p = NULL;
    if (nspare) p = base + (uint64_t)spare[--nspare] * SLOT;
    else if (cur + SLOT <= end) p = cur, cur += SLOT;
    if (p && ++live > peak) peak = live;
    pthread_mutex_unlock(&lock);
    return p ? p : malloc(n);
}

static void arena_free(void *p) {
    if (!p) return;
    if (!ours(p)) {
        free(p);
        return;
    }
    pthread_mutex_lock(&lock);
    spare[nspare++] = (uint32_t)((uint64_t)((uint8_t *)p - base) / SLOT);
    live--;
    pthread_mutex_unlock(&lock);
}

// After a giant program: the pages no block in use touches go back to the system. The driver keeps a few thousand blocks
// for its pipelines, so waiting for none to be in use never came: a race after the largest compute program's build had
// 6.7 GB of the compiler's in swap (RG557, 27/12/2026).
void mali_arena_trim(void) {
    if (!base) return;
    pthread_mutex_lock(&lock);
    const uint32_t n = (uint32_t)((uint64_t)(cur - base) / SLOT);
    const uintptr_t pg = (uintptr_t)sysconf(_SC_PAGESIZE) - 1;
    uint8_t *is_free = calloc(n + 1u, 1);
    uint64_t back = 0;
    for (uint32_t i = 0; is_free && i < nspare; i++) is_free[spare[i]] = 1;
    for (uint32_t i = 0; is_free && i < n;) {
        uint32_t k = i;
        while (k < n && is_free[k]) k++;
        const uintptr_t a = ((uintptr_t)base + (uint64_t)i * SLOT + pg) & ~pg, b = ((uintptr_t)base + (uint64_t)k * SLOT) & ~pg;
        if (k > i && b > a && !madvise((void *)a, b - a, MADV_DONTNEED)) back += b - a;
        i = k + 1;
    }
    const uint64_t kept = live, most = peak;
    free(is_free);
    pthread_mutex_unlock(&lock);
    mallopt(M_PURGE, 0);
    rt_log("mali_arena: %.0f MB of the compiler's go back to the system, %.0f MB stay in use, %.0f MB at most", (double)back / 1e6,
           (double)(kept * SLOT) / 1e6, (double)(most * SLOT) / 1e6);
}

static void *arena_calloc(size_t a, size_t b) {
    size_t n;
    if (__builtin_mul_overflow(a, b, &n) || n < MIN_REQ || n > SLOT) return calloc(a, b);
    void *p = arena_malloc(n);
    return p ? memset(p, 0, n) : NULL;
}

static void *arena_realloc(void *o, size_t n) {
    if (!o) return arena_malloc(n);
    if (!ours(o)) return realloc(o, n);
    if (n && n <= SLOT) return o;
    void *p = n ? malloc(n) : NULL;
    if (p) memcpy(p, o, SLOT);
    if (p || !n) arena_free(o);
    return p;
}

// The driver's pointers to the four functions: its GOT, and tables of them in its data.
static int patch(struct dl_phdr_info *i, size_t size, void *arg) {
    (void)size;
    if (!i->dlpi_name || !strstr(i->dlpi_name, "libGLES_mali")) return 0;
    const struct { void *from, *to; } map[] = {{(void *)malloc, (void *)arena_malloc}, {(void *)free, (void *)arena_free},
                                               {(void *)calloc, (void *)arena_calloc}, {(void *)realloc, (void *)arena_realloc}};
    const uintptr_t pg = (uintptr_t)sysconf(_SC_PAGESIZE) - 1;
    uintptr_t ro0 = 0, ro1 = 0;
    for (int k = 0; k < i->dlpi_phnum; k++)
        if (i->dlpi_phdr[k].p_type == PT_GNU_RELRO) {
            ro0 = (i->dlpi_addr + i->dlpi_phdr[k].p_vaddr) & ~pg;
            ro1 = (i->dlpi_addr + i->dlpi_phdr[k].p_vaddr + i->dlpi_phdr[k].p_memsz + pg) & ~pg;
        }
    if (ro1 > ro0 && mprotect((void *)ro0, ro1 - ro0, PROT_READ | PROT_WRITE)) {
        rt_log("mali_arena: the driver's tables stay read-only: its compiler keeps the system's allocator");
        return 1;
    }
    for (int k = 0; k < i->dlpi_phnum; k++) {
        const ElfW(Phdr) *h = &i->dlpi_phdr[k];
        if (h->p_type != PT_LOAD || !(h->p_flags & PF_W)) continue;
        for (uintptr_t *w = (uintptr_t *)(i->dlpi_addr + h->p_vaddr), *e = (uintptr_t *)(i->dlpi_addr + h->p_vaddr + h->p_memsz); w < e; w++)
            for (int f = 0; f < 4; f++)
                if (*w == (uintptr_t)map[f].from) *w = (uintptr_t)map[f].to, ((int *)arg)[f]++;
    }
    if (ro1 > ro0) mprotect((void *)ro0, ro1 - ro0, PROT_READ);
    return 1;
}

void mali_arena_install(void) {
    if (base) return;
    void *p = mmap(NULL, ARENA_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) return;
    spare = mmap(NULL, NSLOT * sizeof *spare, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (spare == MAP_FAILED) return;
    base = cur = p, end = base + ARENA_SIZE / SLOT * SLOT;
    int n[4] = {0};
    dl_iterate_phdr(patch, n);
    rt_log("mali_arena: the driver's malloc %d, free %d, calloc %d, realloc %d go through a pool of %u byte blocks", n[0], n[1], n[2], n[3], SLOT);
}
#endif
