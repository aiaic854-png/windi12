// Memory: physical pages, address spaces of programs, and the page cache.
#pragma once
#include "arch.h"

struct inode;
struct file;

// ---- physical pages ---------------------------------------------------------------------
struct page {
	u32 refs;                             // 0 = free
	u32 flags;
	struct list lru;                      // free list, list of the page cache, or list of a slab
	struct mapping *mapping;              // page cache: which file; slab: which size
	u64 index;                            // page cache: position in the file; slab: first free object
	u32 inuse;                            // slab: objects handed out
	u8 order;
	u8 sectors;                           // cache of a disk: which 512 byte pieces have changed
};
enum {
	PG_FREE = 1, PG_SLAB = 2, PG_LARGE = 4,
	PG_UPTODATE = 8, PG_DIRTY = 16, PG_LOCKED = 32, PG_ACTIVE = 64, PG_ERROR = 128, PG_WRITEBACK = 256, PG_ANON = 512,
};
enum { GFP_ZERO = 1, GFP_NOWAIT = 2, GFP_USER = 4 };

extern struct page *pages;
extern u64 max_pfn;
static inline struct page *phys_to_page(u64 p) { return &pages[p >> PAGE_SHIFT]; }
static inline u64 page_to_phys(const struct page *p) { return (u64)(p - pages) << PAGE_SHIFT; }
static inline void *page_virt(const struct page *p) { return phys_to_virt(page_to_phys(p)); }

void *early_alloc(size_t bytes);              // before pmm_init only
void pmm_init(struct boot_info *bi);
void pmm_add(u64 from, u64 to);               // hand over memory that is no longer needed
struct page *page_alloc(int order, int gfp);  // NULL when there is none
void page_free(struct page *p, int order);
static inline void page_get(struct page *p) { p->refs++; }
void page_put(struct page *p);
struct mem_stats { u64 total, free, cached, dirty, slab, anon, tables, stacks; };
extern struct mem_stats mem;                  // in pages

// ---- page cache -------------------------------------------------------------------------
struct mapping;
struct mapping_ops {
	int (*read)(struct mapping *m, struct page **pg, int n);        // starts reading n neighbouring pages
	int (*write)(struct mapping *m, struct page **pg, int n);       // starts writing them
	void (*begin)(struct mapping *m);                               // the next changes belong together
	void (*end)(struct mapping *m);
	int (*make_room)(struct mapping *m, u64 from, u64 to);          // these bytes are about to be written, maybe to a hole
};
struct radix { void *root; int height; };
struct mapping {
	struct inode *inode;
	const struct mapping_ops *ops;        // NULL: lives in memory only (tmpfs)
	struct radix tree;
	u64 pages, dirty, writing;
	struct list vmas;                     // programs that have it mapped
	struct list dirty_node;               // on the list of files with something to write
	int error;                            // a write failed; reported by the next fsync
};
void mapping_init(struct mapping *m, struct inode *ino, const struct mapping_ops *ops);
struct page *pc_find(struct mapping *m, u64 index);                     // in memory already? (+1 reference)
struct page *pc_get(struct mapping *m, u64 index, bool fresh);          // read it if needed; ERR_PTR on error
bool radix_has(struct mapping *m, u64 index);
void pc_readahead(struct mapping *m, u64 index, int n, u64 limit);
void pc_dirty_range(struct page *p, u32 at, u32 len);
static inline void pc_dirty(struct page *p) { pc_dirty_range(p, 0, PAGE_SIZE); }
void pc_end_io(struct page *p, int status, bool write);                 // called by drivers, also from interrupts
int pc_wait(struct page *p);
void pc_wait_write(struct page *p);
int mapping_sync(struct mapping *m, bool wait);
void mapping_truncate(struct mapping *m, u64 size);
void mapping_free(struct mapping *m);
u64 pc_reclaim(u64 want);
void pc_init(void);
int sync_everything(void);
extern struct waitq pc_flush_wait;

// ---- address spaces ---------------------------------------------------------------------
enum { VM_READ = 1, VM_WRITE = 2, VM_EXEC = 4, VM_SHARED = 8, VM_GROWSDOWN = 16, VM_DEVICE = 32, VM_WC = 64, VM_STACK = 128, VM_HEAP = 256 };
struct vma {
	struct list node;
	struct mm *mm;
	u64 start, end;
	u32 flags;
	struct file *file;                    // NULL = anonymous
	struct mapping *map;                  // file contents (also for shared anonymous memory)
	u64 offset;                           // of "start" in the file; device memory: physical address
	struct list map_node;
};
struct mm {
	u64 cr3;
	int refs;
	struct list vmas;                     // sorted by address
	struct vma *hint;
	u64 seq;                              // goes up with every change of the list
	u64 brk_start, brk, mmap_top, stack_top;
	u64 arg_start, arg_end, env_start, env_end;
	u64 rss, peak, total;                 // pages
	struct list all;
};
enum { FAULT_WRITE = 1, FAULT_EXEC = 2, FAULT_USER = 4 };

struct mm *mm_new(void);
struct mm *mm_fork(struct mm *old);
void mm_put(struct mm *mm);
int vm_fault(struct mm *mm, u64 addr, int how, u64 rsp);                // 0 or a signal number
struct vma *vma_find(struct mm *mm, u64 addr);                          // the one that contains addr, or the next one
i64 vm_map(struct mm *mm, u64 addr, u64 len, u32 flags, struct file *f, struct mapping *map, u64 off, bool fixed);
int vm_unmap(struct mm *mm, u64 start, u64 len);
int vm_protect(struct mm *mm, u64 start, u64 len, u32 prot);
i64 vm_remap(struct mm *mm, u64 old, u64 old_len, u64 new_len, int how, u64 new_addr);
i64 vm_brk(struct mm *mm, u64 to);
int vm_forget(struct mm *mm, u64 start, u64 len);                       // MADV_DONTNEED
void vm_unmap_file(struct mapping *m, u64 from_page, u64 to_page);
void vm_clean_file(struct mapping *m, u64 index);                       // make the next write to it noticeable
u64 vm_unmap_cold(u64 want);
int mm_write(struct mm *mm, u64 addr, const void *d, size_t n);         // into a program that is not running yet
void oom_kill(void);
