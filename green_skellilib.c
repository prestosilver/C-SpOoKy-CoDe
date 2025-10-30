#import "green_skellilib.h"

static void *skelli_memory;


// x64_sys_mmap.c
// Allocate a global heap using an x86_64 Linux syscall (mmap).
// Builds on amd64 syscall calling convention (rax=syscall_nr; rdi,rsi,rdx,r10,r8,r9 args).

#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#include <errno.h>
#include <unistd.h>   // for sysconf
#include <sys/mman.h> // for PROT_*, MAP_*
#include <stdio.h>    // for debugging prints if you want
#include <string.h>

// Global heap info
void *g_global_heap_base = NULL;
size_t g_global_heap_size = 0;

// Syscall numbers for x86_64 Linux (stable)
enum {
    SYS_MMAP = 9,   // mmap system call number on x86_64
    SYS_MUNMAP = 11,
    SYS_MREMAP = 25,
    SYS_BRK = 12
};

#define MREMAP_MAYMOVE 1

static inline long raw_sys_munmap(void *addr, size_t length) {
    register long rax __asm__("rax") = SYS_MUNMAP;
    register long rdi __asm__("rdi") = (long)addr;
    register long rsi __asm__("rsi") = (long)length;

    __asm__ volatile (
        "syscall\n\t"
        : "+r"(rax)
        : "r"(rdi), "r"(rsi)
        : "rcx", "r11", "memory"
    );

    return rax;
}


static inline long raw_sys_mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset) {
    register long rax __asm__("rax") = 9;            // SYS_mmap = 9
    register long rdi __asm__("rdi") = (long)addr;
    register long rsi __asm__("rsi") = (long)length;
    register long rdx __asm__("rdx") = (long)prot;
    register long r10 __asm__("r10") = (long)flags;
    register long r8  __asm__("r8")  = (long)fd;
    register long r9  __asm__("r9")  = (long)offset;

    __asm__ volatile (
        "syscall\n\t"
        : "+r"(rax)
        : "r"(rdi), "r"(rsi), "r"(rdx), "r"(r10), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory"
    );

    return rax;
}

// NEW: raw_sys_mremap
static inline long raw_sys_mremap(void *old_addr, size_t old_size, size_t new_size, int flags) {
    register long rax __asm__("rax") = SYS_MREMAP;
    register long rdi __asm__("rdi") = (long)old_addr;
    register long rsi __asm__("rsi") = (long)old_size;
    register long rdx __asm__("rdx") = (long)new_size;
    register long r10 __asm__("r10") = (long)flags;

    __asm__ volatile (
        "syscall\n\t"
        : "+r"(rax)
        : "r"(rdi), "r"(rsi), "r"(rdx), "r"(r10)
        : "rcx", "r11", "memory"
    );
    return rax;
}

// Helper: convert negative syscall return to errno, return NULL on failure, else pointer
static void *mmap_via_syscall(size_t size) {
    if (size == 0) {
        errno = EINVAL;
        return NULL;
    }

    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) page_size = 4096;
    // round up
    size_t aligned = (size + (page_size - 1)) & ~( (size_t)page_size - 1 );

    // Use anonymous private mapping, let kernel choose address (addr = NULL)
    void *addr = NULL;
    int prot = PROT_READ | PROT_WRITE;
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
    int fd = -1;
    off_t offset = 0;

    long r = raw_sys_mmap(addr, aligned, prot, flags, fd, offset);

    if (r < 0 && (r > -4096)) { // error (errno encoded as negative)
        errno = (int)(-r);
        return NULL;
    }

    // successful: r contains pointer
    void *mapped = (void *)(uintptr_t)r;
    return mapped;
}

// Public API: allocate global heap region and store it in g_global_heap_base/size.
// Returns base pointer on success, NULL on failure (errno set).
void *map_global_heap(size_t size) {
    if (g_global_heap_base != NULL) {
        // already mapped, do not re-map by default
        errno = EALREADY;
        return g_global_heap_base;
    }

    void *p = mmap_via_syscall(size);
    if (!p) return NULL;

    g_global_heap_base = p;
    g_global_heap_size = (size_t) ((size_t) ((size + (sysconf(_SC_PAGESIZE) - 1)) & ~( (size_t)sysconf(_SC_PAGESIZE) - 1 )));
    return g_global_heap_base;
}

// Optional: unmap global heap (via libc munmap wrapper to keep it short).
// You can also implement raw_sys_munmap similarly if you want pure-syscall unmap.
int unmap_global_heap(void) {
    if (!g_global_heap_base) {
        errno = EINVAL;
        return -1;
    }
    int res = munmap(g_global_heap_base, g_global_heap_size);
    if (res == 0) {
        g_global_heap_base = NULL;
        g_global_heap_size = 0;
        return 0;
    } else {
        return -1;
    }
}




/* Example usage:
#include <stdio.h>
int main(void) {
    void *h = map_global_heap(1024 * 1024); // 1 MiB
    if (!h) {
        perror("map_global_heap");
        return 1;
    }
    printf("Global heap mapped at %p size %zu\n", h, g_global_heap_size);

    // write into heap
    char *c = (char*)h;
    c[0] = 'H';
    c[1] = 'i';
    c[2] = '\0';
    printf("heap says: %s\n", c);

    unmap_global_heap();
    return 0;
}
*/

/* ------------------- allocator data structures (offset-based) ------------------- */

/*
 Layout inside mapped heap:
 [ block_header ][ payload ... ][ block_header ][ payload ... ] ...
 Where next is an offset (size_t) from heap_base (0 means NULL).
*/

typedef struct block_header {
    size_t size;       // payload size in bytes
    size_t next_off;   // offset from heap base to next block_header (0 == NULL)
    int free;          // 1 == free, 0 == used
    // padding to align header to sizeof(size_t)
} block_header;

static void *g_heap_base = NULL;      // mapping base (may change after mremap)
static size_t g_heap_size = 0;        // current mapping size in bytes
static size_t g_head_off = 0;         // offset to first block_header (0 == NULL)
static size_t g_page = 0;             // page size cached

/* header helpers */
static inline block_header *off_to_hdr(size_t off) {
    if (off == 0) return NULL;
    return (block_header *)((char *)g_heap_base + off);
}
static inline size_t hdr_to_off(block_header *h) {
    if (!h) return 0;
    return (size_t)((char *)h - (char *)g_heap_base);
}

/* minimal header size aligned */
static size_t header_sz_aligned(void) {
    size_t a = sizeof(block_header);
    size_t align = sizeof(size_t);
    return (a + (align - 1)) & ~(align - 1);
}

/* round up to page */
static size_t round_up_page(size_t n) {
    if (g_page == 0) g_page = (size_t)sysconf(_SC_PAGESIZE);
    size_t p = g_page ? g_page : 4096;
    return (n + p - 1) & ~(p - 1);
}

/* ------------------- heap management helpers ------------------- */

static int ensure_heap_initialized(size_t minsize) {
    if (g_heap_base) return 0;
    if (g_page == 0) g_page = (size_t)sysconf(_SC_PAGESIZE);
    size_t want = round_up_page(minsize > 0 ? minsize : (g_page * 4));
    long r = raw_sys_mmap(NULL, want, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (r < 0 && r > -4096) {
        errno = -r;
        return -1;
    }
    g_heap_base = (void *)(uintptr_t)r;
    g_heap_size = want;
    g_head_off = 0; // empty list
    return 0;
}

/* grow heap by at least add bytes; returns 0 on success, -1 on error (errno set) */
static int grow_heap(size_t add) {
    if (!g_heap_base) {
        if (ensure_heap_initialized(add) != 0) return -1;
        return 0;
    }
    size_t new_size = g_heap_size + round_up_page(add);
    void *old_base = g_heap_base;
    long r = raw_sys_mremap(old_base, g_heap_size, new_size, MREMAP_MAYMOVE);
    if (r < 0 && r > -4096) {
        errno = -r;
        return -1;
    }
    g_heap_base = (void *)(uintptr_t)r;
    g_heap_size = new_size;
    /* offsets in headers remain valid because they are relative to base */
    return 0;
}

/* shrink/destroy heap */
static int destroy_heap(void) {
    if (!g_heap_base) return 0;
    long r = raw_sys_munmap(g_heap_base, g_heap_size);
    if (r < 0 && r > -4096) {
        errno = -r;
        return -1;
    }
    g_heap_base = NULL;
    g_head_off = 0;
    g_heap_size = 0;
    return 0;
}

/* ------------------- free-list helpers (first-fit) ------------------- */

static block_header *find_fit(size_t size, block_header **prev_out) {
    size_t prev_off = 0;
    size_t cur_off = g_head_off;
    size_t hdr_sz = header_sz_aligned();

    while (cur_off != 0) {
        block_header *cur = off_to_hdr(cur_off);
        if (cur->free && cur->size >= size) {
            if (prev_out) *prev_out = off_to_hdr(prev_off);
            return cur;
        }
        prev_off = cur_off;
        cur_off = cur->next_off;
    }
    if (prev_out) *prev_out = off_to_hdr(prev_off);
    return NULL;
}

/* split a block if big enough: leave 'size' bytes, create new block for remainder */
static void try_split_block(block_header *blk, size_t size) {
    size_t hdr_sz = header_sz_aligned();
    if (!blk) return;
    if (blk->size < size) return;

    size_t remaining = blk->size - size;
    if (remaining <= hdr_sz + 8) { // too small to split meaningfully
        return;
    }

    // create new header after payload
    block_header *newh = (block_header *)((char *)blk + hdr_sz + size);
    newh->size = remaining - hdr_sz;
    newh->free = 1;
    newh->next_off = blk->next_off ? blk->next_off : 0;

    blk->size = size;
    blk->next_off = hdr_to_off(newh);
}

/* coalesce adjacent free blocks (single pass). We need to traverse and merge when possible. */
static void coalesce_free_list(void) {
    size_t cur_off = g_head_off;
    while (cur_off != 0) {
        block_header *cur = off_to_hdr(cur_off);
        size_t next_off = cur->next_off;
        if (next_off != 0) {
            block_header *next = off_to_hdr(next_off);
            // Are they adjacent in memory?
            char *end_cur = (char *)cur + header_sz_aligned() + cur->size;
            if ((void *)end_cur == (void *)next) {
                if (cur->free && next->free) {
                    // merge
                    cur->size += header_sz_aligned() + next->size;
                    cur->next_off = next->next_off;
                    continue; // check again at same cur
                }
            }
        }
        cur_off = cur->next_off;
    }
}

/* ------------------- public spooky allocator API ------------------- */

/* initialize with optional initial_size (0 chooses default) */
int init_skeleton_heap(size_t initial_size) {
    return ensure_heap_initialized(initial_size);
}

/* destroy mapping */
int destroy_skeleton_heap(void) {
    return destroy_heap();
}

/* summon_goo: malloc-like */
void *summon_goo(size_t size) {
    if (size == 0) return NULL;
    if (g_page == 0) g_page = (size_t)sysconf(_SC_PAGESIZE);
    size_t hdr_sz = header_sz_aligned();

    if (ensure_heap_initialized(size + hdr_sz) != 0) return NULL;

    // align requested payload to word
    size_t align = sizeof(size_t);
    size_t req = (size + (align - 1)) & ~(align - 1);

    block_header *prev = NULL;
    block_header *fit = find_fit(req, &prev);
    if (fit) {
        fit->free = 0;
        try_split_block(fit, req);
        return (void *)((char *)fit + hdr_sz);
    }

    // Need to append a new block at end of list. Find tail.
    size_t tail_off = g_head_off;
    block_header *tail = NULL;
    if (tail_off == 0) {
        // create first block at offset 0
        block_header *b = (block_header *)g_heap_base;
        b->size = req;
        b->free = 0;
        b->next_off = 0;
        g_head_off = hdr_to_off(b);
        return (void *)((char *)b + hdr_sz);
    } else {
        // traverse to tail
        while (tail_off != 0) {
            tail = off_to_hdr(tail_off);
            if (tail->next_off == 0) break;
            tail_off = tail->next_off;
        }
    }

    // compute position to place new block: end_of_last
    char *end_of_tail = (char *)tail + hdr_sz + tail->size;
    // Ensure there is room in mapping for new block header + payload
    size_t used = (size_t)((end_of_tail) - (char *)g_heap_base);
    size_t need_extra = hdr_sz + req;
    if (used + need_extra > g_heap_size) {
        if (grow_heap(need_extra) != 0) return NULL;
        // recompute pointers after possible remap: tail may remain valid because we keep offsets
        tail = off_to_hdr(tail_off);
        end_of_tail = (char *)tail + hdr_sz + tail->size;
    }

    block_header *nb = (block_header *)end_of_tail;
    nb->size = req;
    nb->free = 0;
    nb->next_off = 0;
    tail->next_off = hdr_to_off(nb);

    return (void *)((char *)nb + hdr_sz);
}

/* summon_bones: calloc-like */
void *summon_bones(size_t nmemb, size_t sz) {
    // check overflow
    if (nmemb && sz > (SIZE_MAX / nmemb)) return NULL;
    size_t total = nmemb * sz;
    void *p = summon_goo(total);
    if (!p) return NULL;
    memset(p, 0, total);
    return p;
}

/* dissolve_bones: free-like */
void dissolve_bones(void *ptr) {
    if (!ptr || !g_heap_base) return;
    size_t hdr_sz = header_sz_aligned();
    block_header *h = (block_header *)((char *)ptr - hdr_sz);

    // sanity: check h lies inside heap
    if ((char *)h < (char *)g_heap_base || (char *)h >= (char *)g_heap_base + g_heap_size) return;

    h->free = 1;
    // coalesce adjacent free blocks to avoid fragmentation
    coalesce_free_list();
}

/* reanimate_goo: realloc-like (returns new pointer or NULL with errno set) */
void *reanimate_goo(void *ptr, size_t new_size) {
    size_t hdr_sz = header_sz_aligned();
    if (ptr == NULL) {
        return summon_goo(new_size);
    }
    if (new_size == 0) {
        dissolve_bones(ptr);
        return NULL;
    }

    block_header *h = (block_header *)((char *)ptr - hdr_sz);
    if ((char *)h < (char *)g_heap_base || (char *)h >= (char *)g_heap_base + g_heap_size) {
        errno = EINVAL;
        return NULL;
    }

    // if shrinking enough, optionally split
    size_t align = sizeof(size_t);
    size_t req = (new_size + (align - 1)) & ~(align - 1);

    if (h->size >= req) {
        try_split_block(h, req);
        return ptr;
    }

    // Try to see if next block is free and has enough combined space to expand in-place
    if (h->next_off) {
        block_header *n = off_to_hdr(h->next_off);
        if (n && n->free) {
            size_t combined = h->size + hdr_sz + n->size;
            if (combined >= req) {
                // absorb next block (and maybe split remainder)
                h->size = combined;
                h->next_off = n->next_off;
                try_split_block(h, req);
                h->free = 0;
                return (void *)((char *)h + hdr_sz);
            }
        }
    }

    // Otherwise allocate new block, copy, free old
    void *newp = summon_goo(new_size);
    if (!newp) {
        // As a last resort, attempt to grow heap and then try again
        if (grow_heap(req + hdr_sz) == 0) {
            newp = summon_goo(new_size);
            if (!newp) {
                errno = ENOMEM;
                return NULL;
            }
        } else {
            errno = ENOMEM;
            return NULL;
        }
    }

    // copy old payload
    size_t copy_n = (h->size < req) ? h->size : req;
    memcpy(newp, ptr, copy_n);
    dissolve_bones(ptr);
    return newp;
}

/* ------------------- optional debugging helpers ------------------- */

#ifdef GREENSKULL_DEBUG
static void debug_dump_heap(void) {
    fprintf(stderr, "HEAP base=%p size=%zu head_off=%zu\n", g_heap_base, g_heap_size, g_head_off);
    size_t cur_off = g_head_off;
    size_t idx = 0;
    size_t hdr_sz = header_sz_aligned();
    while (cur_off) {
        block_header *b = off_to_hdr(cur_off);
        fprintf(stderr, "  block %zu off=%zu ptr=%p size=%zu free=%d next=%zu\n",
                idx, cur_off, b, b->size, b->free, b->next_off);
        cur_off = b->next_off;
        idx++;
    }
}
#endif

/* ------------------- small test main (only if compiled standalone) ------------------- */

#ifdef GREENSKULL_TEST
int main(void) {
    if (init_skeleton_heap(0) != 0) {
        perror("init heap");
        return 1;
    }

    char *a = (char *)summon_goo(32);
    strcpy(a, "hello greenskull");
    printf("a: %s\n", a);

    char *b = (char *)summon_goo(1000);
    strcpy(b, "this is b");
    printf("b: %s\n", b);

    b = (char *)reanimate_goo(b, 2000); // grow
    printf("b after grow: %s\n", b);

    dissolve_bones(a);
    char *c = (char *)summon_bones(10, 4); // zeroed
    printf("c[0]=%d\n", ((int *)c)[0]);

    destroy_skeleton_heap();
    return 0;
}
#endif

int green_main();

int skelli_main() {
    return green_main();
}

int main() {
    skelli_memory = map_global_heap(5);
    if (!skelli_memory) return 0;

    return skelli_main();
}
