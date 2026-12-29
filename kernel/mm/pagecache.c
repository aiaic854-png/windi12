// The page cache: file contents and file system data that are kept in memory, and the thread
// that writes changes to disk.
#include "dev.h"
#include "fs.h"
#include "mm.h"
#include "sched.h"

// ---- radix tree: page number -> page ----------------------------------------------------

#define BITS 6
#define SLOTS 64
struct rnode { void *slot[SLOTS]; int used; };

static void *radix_get(struct radix *r, u64 i)
{
	if (r->height < 11 && i >> BITS * r->height)
		return NULL;
	void *n = r->root;
	for (int h = r->height - 1; h >= 0 && n; h--)
		n = ((struct rnode *)n)->slot[i >> h * BITS & (SLOTS - 1)];
	return n;
}

static int radix_put(struct radix *r, u64 i, void *v)
{
	while (r->height < 11 && i >> BITS * r->height) {
		if (r->root) {
			struct rnode *n = kzalloc(sizeof *n);
			if (!n)
				return -ENOMEM;
			n->slot[0] = r->root;
			n->used = 1;
			r->root = n;
		}
		r->height++;
	}
	void **at = &r->root;
	struct rnode *up = NULL;
	for (int h = r->height - 1; h >= 0; h--) {
		if (!*at) {
			struct rnode *n = kzalloc(sizeof *n);
			if (!n)
				return -ENOMEM;
			*at = n;
			if (up)
				up->used++;
		}
		up = *at;
		at = &up->slot[i >> h * BITS & (SLOTS - 1)];
	}
	if (up && !*at)
		up->used++;
	*at = v;
	return 0;
}

static bool radix_del_in(void **at, int h, u64 i)          // true: the node went away
{
	if (h == 0) {
		*at = NULL;
		return true;
	}
	struct rnode *n = *at;
	if (!n)
		return false;
	void **s = &n->slot[i >> (h - 1) * BITS & (SLOTS - 1)];
	if (*s && radix_del_in(s, h - 1, i) && --n->used == 0) {
		kfree(n);
		*at = NULL;
		return true;
	}
	return false;
}

static void radix_del(struct radix *r, u64 i)
{
	if (radix_get(r, i))
		radix_del_in(&r->root, r->height, i);
	if (!r->root)
		r->height = 0;
}

// the first page at or after position i
static struct page *radix_next_in(void *n, int h, u64 i, u64 base)
{
	if (!n)
		return NULL;
	if (h == 0)
		return n;
	u64 span = 1ull << (h - 1) * BITS;
	u32 s = i > base ? (i - base) / span : 0;
	for (; s < SLOTS; s++) {
		struct page *p = radix_next_in(((struct rnode *)n)->slot[s], h - 1, i, base + s * span);
		if (p)
			return p;
	}
	return NULL;
}

static struct page *radix_next(struct radix *r, u64 i)
{
	if (r->height < 11 && i >> BITS * r->height)
		return NULL;
	return radix_next_in(r->root, r->height, i, 0);
}

// ---- pages of a file --------------------------------------------------------------------

static struct list lru = LIST_INIT(lru);                  // oldest first
static struct list dirty_maps = LIST_INIT(dirty_maps);
struct waitq pc_flush_wait = WAITQ_INIT(pc_flush_wait);
static struct waitq io_wait[32];                          // for a page to become free of I/O

static struct waitq *wait_of(struct page *p) { return &io_wait[(p - pages) & 31]; }

void mapping_init(struct mapping *m, struct inode *ino, const struct mapping_ops *ops)
{
	memset(m, 0, sizeof *m);
	m->inode = ino;
	m->ops = ops;
	list_init(&m->vmas);
	list_init(&m->dirty_node);
}

bool radix_has(struct mapping *m, u64 i) { return radix_get(&m->tree, i); }

struct page *pc_find(struct mapping *m, u64 i)
{
	struct page *p = radix_get(&m->tree, i);
	if (p) {
		p->refs++;
		p->flags |= PG_ACTIVE;
	}
	return p;
}

// adds an empty page; -EEXIST if somebody else was faster
static struct page *add_page(struct mapping *m, u64 i, u32 flags, int gfp)
{
	struct page *p = page_alloc(0, gfp);
	if (!p)
		return ERR_PTR(-ENOMEM);
	if (radix_get(&m->tree, i)) {                     // page_alloc may have slept
		page_put(p);
		return ERR_PTR(-EEXIST);
	}
	p->mapping = m;
	p->index = i;
	p->flags = flags;
	p->sectors = 0;
	if (radix_put(&m->tree, i, p)) {
		p->flags = 0;
		page_put(p);
		return ERR_PTR(-ENOMEM);
	}
	p->refs = 2;                                      // one for the tree, one for the caller
	m->pages++;
	mem.cached++;
	list_add_tail(&lru, &p->lru);
	return p;
}

static void drop_page(struct page *p)                     // the tree's reference
{
	struct mapping *m = p->mapping;
	radix_del(&m->tree, p->index);
	list_del(&p->lru);
	if (p->flags & PG_DIRTY) {
		m->dirty--;
		mem.dirty--;
	}
	p->flags &= ~(PG_DIRTY | PG_UPTODATE | PG_ACTIVE | PG_ERROR);
	p->mapping = NULL;
	m->pages--;
	mem.cached--;
	page_put(p);
}

void pc_dirty_range(struct page *p, u32 at, u32 len)
{
	struct mapping *m = p->mapping;
	if (len)
		p->sectors |= (2u << (at + len - 1) / 512) - (1u << at / 512);
	if (!m || !m->ops || p->flags & PG_DIRTY)     // files in memory are never "written back"
		return;
	p->flags |= PG_DIRTY;
	m->dirty++;
	mem.dirty++;
	if (list_empty(&m->dirty_node))
		list_add_tail(&dirty_maps, &m->dirty_node);
	if (mem.dirty > mem.total / 8)
		wake_up(&pc_flush_wait);
}

void pc_end_io(struct page *p, int status, bool write)
{
	if (write) {
		p->flags &= ~PG_WRITEBACK;
		if (p->mapping)
			p->mapping->writing--;
		if (status) {
			p->flags |= PG_ERROR;
			if (p->mapping)
				p->mapping->error = status;
		}
	} else {
		p->flags &= ~PG_LOCKED;
		p->flags |= status ? PG_ERROR : PG_UPTODATE;
	}
	wake_all(wait_of(p));
	page_put(p);
}

int pc_wait(struct page *p)
{
	wait_event(wait_of(p), !(p->flags & PG_LOCKED));
	return p->flags & PG_UPTODATE ? 0 : -EIO;
}

void pc_wait_write(struct page *p) { wait_event(wait_of(p), !(p->flags & PG_WRITEBACK)); }

struct page *pc_get(struct mapping *m, u64 i, bool fresh)
{
	for (;;) {
		struct page *p = pc_find(m, i);
		if (!p) {
			bool blank = fresh || !m->ops;
			p = add_page(m, i, blank ? PG_UPTODATE : PG_LOCKED, GFP_USER | (blank ? GFP_ZERO : 0));
			if (PTR_ERR(p) == -EEXIST)
				continue;
			if (IS_ERR(p) || blank)
				return p;
			p->refs++;                        // pc_end_io gives this one back
			current_thread()->maj_faults++;
			int e = m->ops->read(m, &p, 1);
			if (e)
				pc_end_io(p, e, false);
		} else if (p->flags & PG_ERROR && !(p->flags & (PG_LOCKED | PG_UPTODATE))) {
			p->flags = (p->flags & ~PG_ERROR) | PG_LOCKED;     // try again
			p->refs++;
			int e = m->ops->read(m, &p, 1);
			if (e)
				pc_end_io(p, e, false);
		}
		int e = pc_wait(p);
		if (p->mapping != m) {                    // cut off while we were waiting
			page_put(p);
			continue;
		}
		if (e) {
			page_put(p);
			return ERR_PTR(e);
		}
		return p;
	}
}

void pc_readahead(struct mapping *m, u64 i, int n, u64 limit)
{
	struct page *run[32];
	int k = 0;
	if (!m->ops || mem.free < 512)
		return;
	for (int j = 0; j < n && i + j < limit; j++) {
		struct page *p = radix_get(&m->tree, i + j) ? NULL : add_page(m, i + j, PG_LOCKED, GFP_USER);
		if (IS_ERR(p))
			p = NULL;
		if (p)
			run[k++] = p;                     // the caller's reference becomes pc_end_io's
		if (k && (!p || k == 32 || j == n - 1 || i + j + 1 == limit)) {
			int e = m->ops->read(m, run, k);
			for (int q = 0; e && q < k; q++)
				pc_end_io(run[q], e, false);
			k = 0;
		}
	}
}

// ---- writing back -----------------------------------------------------------------------

int mapping_sync(struct mapping *m, bool wait)
{
	struct page *run[32];
	int k = 0;
	if (!m->ops)
		return 0;
	// a writer that never stops must not keep us here for ever
	u64 budget = m->dirty + 64;
	for (u64 i = 0; m->dirty && budget;) {
		struct page *p = radix_next(&m->tree, i);
		if (!p)
			break;
		u64 at = p->index;
		if (p->flags & PG_DIRTY && !(p->flags & PG_LOCKED)) {
			if (p->flags & PG_WRITEBACK) {
				if (!wait) {
					i = at + 1;
					continue;
				}
				p->refs++;
				wait_event(wait_of(p), !(p->flags & PG_WRITEBACK));
				page_put(p);
				continue;
			}
			vm_clean_file(m, at);
			m->writing++;
			p->flags = (p->flags & ~(PG_DIRTY | PG_ERROR)) | PG_WRITEBACK;
			m->dirty--;
			mem.dirty--;
			p->refs++;
			run[k++] = p;
			budget--;
		}
		i = at + 1;
		struct page *next = k ? radix_get(&m->tree, i) : NULL;
		if (k && (k == 32 || !next || !(next->flags & PG_DIRTY) || next->flags & (PG_WRITEBACK | PG_LOCKED))) {
			int e = m->ops->write(m, run, k);
			for (int q = 0; e && q < k; q++)
				pc_end_io(run[q], e, true);
			k = 0;
		}
	}
	if (!m->dirty)
		list_del(&m->dirty_node);
	if (wait) {
		for (u64 i = 0;;) {
			struct page *p = radix_next(&m->tree, i);
			if (!p)
				break;
			i = p->index + 1;
			if (p->flags & PG_WRITEBACK) {
				p->refs++;
				wait_event(wait_of(p), !(p->flags & PG_WRITEBACK));
				page_put(p);
			}
		}
		int e = m->error;
		m->error = 0;
		return e;
	}
	return 0;
}

static void flusher(void *arg)
{
	(void)arg;
	for (;;) {
		wait_event_until(&pc_flush_wait, mem.dirty > mem.total / 8, now_ns() + 5 * NSEC);
		int n = 0;
		struct mapping *m;
		list_for(m, &dirty_maps, dirty_node)
			n++;
		while (n-- && !list_empty(&dirty_maps)) {
			m = list_first(&dirty_maps, struct mapping, dirty_node);
			list_del(&m->dirty_node);
			list_add_tail(&dirty_maps, &m->dirty_node);
			struct inode *ino = m->inode;
			if (ino)
				inode_get(ino);
			mapping_sync(m, false);
			if (ino)
				inode_put(ino);
		}
		super_writeback(false);
	}
}

static int sync_maps(bool disks)                         // contents of files, or of the caches of disks
{
	int err = 0, n = 0;
	struct mapping *m;
	list_for(m, &dirty_maps, dirty_node)
		n++;
	while (n-- && !list_empty(&dirty_maps)) {         // each one once: others may go on writing
		m = list_first(&dirty_maps, struct mapping, dirty_node);
		list_del(&m->dirty_node);
		list_add_tail(&dirty_maps, &m->dirty_node);
		if (S_ISBLK(m->inode->mode) != disks)
			continue;
		struct inode *ino = m->inode;
		inode_get(ino);
		int e = mapping_sync(m, true);
		err = err ? err : e;
		inode_put(ino);
	}
	return err;
}

int sync_everything(void)
{
	int e1 = sync_maps(false);
	super_writeback(true);                            // inodes: into the journal or the cache of the disk
	int e2 = sync_maps(true), e3 = blockdev_flush_all();
	return e1 ? e1 : e2 ? e2 : e3;
}

// ---- cutting files short ----------------------------------------------------------------

void mapping_truncate(struct mapping *m, u64 size)
{
	u64 first = DIV_UP(size, PAGE_SIZE);
	vm_unmap_file(m, first, ~0ull);
	for (;;) {
		struct page *p = radix_next(&m->tree, first);
		if (!p)
			break;
		if (p->flags & (PG_LOCKED | PG_WRITEBACK)) {
			p->refs++;
			wait_event(wait_of(p), !(p->flags & (PG_LOCKED | PG_WRITEBACK)));
			page_put(p);
			continue;
		}
		drop_page(p);
	}
	if (size & (PAGE_SIZE - 1)) {                     // the rest of the last page must read as zero later
		struct page *p = radix_get(&m->tree, size >> PAGE_SHIFT);
		if (p && p->flags & PG_UPTODATE)
			memset((u8 *)page_virt(p) + (size & (PAGE_SIZE - 1)), 0, PAGE_SIZE - (size & (PAGE_SIZE - 1)));
	}
}

void mapping_free(struct mapping *m)
{
	mapping_truncate(m, 0);
	list_del(&m->dirty_node);
}

// ---- giving memory back -----------------------------------------------------------------

static bool try_drop(struct page *p)
{
	if (p->refs != 1 || p->flags & (PG_DIRTY | PG_LOCKED | PG_WRITEBACK) || !p->mapping || !p->mapping->ops)
		return false;
	drop_page(p);
	return true;
}

u64 pc_reclaim(u64 want)
{
	static bool busy;
	u64 got = 0;
	if (busy)
		return 0;
	busy = true;
	for (int pass = 0; pass < 3 && got < want; pass++) {
		u64 n = mem.cached;
		while (n-- && got < want && !list_empty(&lru)) {
			struct page *p = list_first(&lru, struct page, lru);
			if (p->flags & PG_ACTIVE && pass < 2) {
				p->flags &= ~PG_ACTIVE;   // used since the last look: another round
			} else if (try_drop(p)) {
				got++;
				continue;
			}
			list_del(&p->lru);
			list_add_tail(&lru, &p->lru);
		}
		if (got < want && pass)
			vm_unmap_cold((want - got) * 4);  // pages of files that programs have mapped
		if (got < want)
			got += inode_shrink(64);
	}
	if (mem.dirty)
		wake_up(&pc_flush_wait);
	busy = false;
	return got;
}

void pc_init(void)
{
	for (int i = 0; i < 32; i++)
		waitq_init(&io_wait[i]);
	kthread("flusher", flusher, NULL);
}
