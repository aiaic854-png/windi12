// Physical memory: a buddy allocator for whole pages and slabs for small objects.
#include "mm.h"
#include "sched.h"

#define ORDERS 11

struct page *pages;
u64 max_pfn;
struct mem_stats mem;
static struct list free_list[ORDERS];
static struct boot_info *map;

// ---- before there is an allocator --------------------------------------------------------

void early_init(struct boot_info *bi) { map = bi; }

void *early_alloc(size_t bytes)
{
	bytes = ALIGN_UP(bytes, PAGE_SIZE);
	struct boot_mem *best = NULL;
	for (u32 i = 0; i < map->mem_count; i++) {
		struct boot_mem *m = &map->mem[i];
		u64 lo = ALIGN_UP(MAX(m->base, 1 * MB), PAGE_SIZE), hi = ALIGN_DOWN(m->base + m->len, PAGE_SIZE);
		// the boot loader's page tables reach up to 4 GB
		if (m->type == BOOT_MEM_USABLE && hi > lo && hi <= 4 * GB && hi - lo >= bytes && (!best || m->base > best->base))
			best = m;
	}
	if (!best)
		panic("not enough memory to start");
	u64 a = ALIGN_DOWN(best->base + best->len, PAGE_SIZE) - bytes;
	best->len = a - best->base;
	return memset(phys_to_virt(a), 0, bytes);
}

// ---- whole pages ------------------------------------------------------------------------

static void free_block(u64 pfn, int order)
{
	while (order < ORDERS - 1) {
		u64 other = pfn ^ 1ull << order;
		if (other + (1ull << order) > max_pfn || !(pages[other].flags & PG_FREE) || pages[other].order != order)
			break;
		list_del(&pages[other].lru);
		pages[other].flags = 0;
		pfn &= ~(1ull << order);
		order++;
	}
	struct page *p = &pages[pfn];
	p->flags = PG_FREE;
	p->order = order;
	p->refs = 0;
	list_add(&free_list[order], &p->lru);
}

void pmm_add(u64 from, u64 to)
{
	u64 a = DIV_UP(MAX(from, 1 * MB), PAGE_SIZE), b = MIN(to >> PAGE_SHIFT, max_pfn);
	while (a < b) {
		int o = 0;
		while (o < ORDERS - 1 && !(a & 1ull << o) && a + (2ull << o) <= b)
			o++;
		free_block(a, o);
		mem.free += 1ull << o;
		mem.total += 1ull << o;
		a += 1ull << o;
	}
}

void pmm_init(struct boot_info *bi)
{
	for (int i = 0; i < ORDERS; i++)
		list_init(&free_list[i]);
	for (u32 i = 0; i < bi->mem_count; i++)
		if (bi->mem[i].type == BOOT_MEM_USABLE)
			pmm_add(bi->mem[i].base, bi->mem[i].base + bi->mem[i].len);
}

static struct page *take(int order)
{
	for (int o = order; o < ORDERS; o++) {
		if (list_empty(&free_list[o]))
			continue;
		struct page *p = list_first(&free_list[o], struct page, lru);
		ASSERT(p->flags == PG_FREE && p->order == o);
		list_del(&p->lru);
		while (o > order) {                       // give the upper half back
			o--;
			struct page *q = p + (1ull << o);
			q->flags = PG_FREE;
			q->order = o;
			list_add(&free_list[o], &q->lru);
		}
		mem.free -= 1ull << order;
		p->flags = 0;
		p->order = order;
		p->refs = 1;
		p->mapping = NULL;
		p->inuse = 0;
		return p;
	}
	return NULL;
}

// Only GFP_USER (pages for programs and files) may sleep. Everything else, kmalloc included,
// never does: so the kernel can allocate while it walks through a list without the list
// changing under its feet. In return it may use the last few megabytes.
struct page *page_alloc(int order, int gfp)
{
	struct thread *t = current_thread();
	bool may_wait = gfp & GFP_USER && t && t->proc && !t->in_irq;
	u64 reserve = gfp & GFP_NOWAIT ? 0 : gfp & GFP_USER ? MIN(mem.total / 32, 4096ull) : 64;
	for (int tries = 0;; tries++) {
		struct page *p = mem.free > reserve + (1ull << order) ? take(order) : NULL;
		if (p) {
			if (gfp & GFP_ZERO)
				memset(page_virt(p), 0, PAGE_SIZE << order);
			return p;
		}
		if (gfp & GFP_NOWAIT)
			return take(order);
		if (pc_reclaim((1ull << order) + 64) && tries < 16)
			continue;
		if (!may_wait || order > 3)
			return take(order);
		if (tries < 8 && mem.dirty) {             // wait for the disk to take something off our hands
			wake_up(&pc_flush_wait);
			sleep_ms(20);
			continue;
		}
		if (t->pending_kill)
			return take(order);
		if (tries >= 40)
			return NULL;
		oom_kill();
		sleep_ms(10);
	}
}

void page_free(struct page *p, int order)
{
	ASSERT(!(p->flags & (PG_FREE | PG_SLAB | PG_LOCKED | PG_WRITEBACK)));
	mem.free += 1ull << order;
	free_block(p - pages, order);
}

void page_put(struct page *p)
{
	ASSERT(p->refs > 0);
	if (--p->refs)
		return;
	if (p->flags & PG_ANON)
		mem.anon--;
	p->flags = 0;
	page_free(p, 0);
}

// ---- small objects ----------------------------------------------------------------------
// Each size has slabs: pages cut into equal pieces, with the free pieces chained together.

static const u16 sizes[] = { 16, 32, 64, 96, 128, 192, 256, 512, 1024, 2048 };
static struct slab_size { struct list partial; } slabs[ARRAY_LEN(sizes)];

#define FREE_MARK 0xf4eef4eef4eef4eeull

static struct page *new_slab(int c)
{
	int order = sizes[c] >= 1024 ? 1 : 0;
	struct page *p = page_alloc(order, 0);
	if (!p)
		return NULL;
	u64 at = (u64)page_virt(p), end = at + (PAGE_SIZE << order);
	p->index = 0;
	for (u64 o = at; o + sizes[c] <= end; o += sizes[c]) {
		((u64 *)o)[0] = p->index;
		((u64 *)o)[1] = FREE_MARK;
		p->index = o;
	}
	p->flags = PG_SLAB;
	p->mapping = (void *)(u64)c;
	p->inuse = 0;
	if (order)
		p[1].flags = PG_SLAB | PG_LARGE;          // second half: look one page back
	mem.slab += 1ull << order;
	list_add(&slabs[c].partial, &p->lru);
	return p;
}

void *kmalloc(size_t n)
{
	if (!slabs[0].partial.next)
		for (u32 i = 0; i < ARRAY_LEN(sizes); i++)
			list_init(&slabs[i].partial);
	if (n > 2048) {
		int o = 0;
		while (PAGE_SIZE << o < n)
			o++;
		if (o >= ORDERS)
			return NULL;
		struct page *p = page_alloc(o, 0);
		if (!p)
			return NULL;
		p->flags = PG_LARGE;
		p->order = o;
		mem.slab += 1ull << o;
		return page_virt(p);
	}
	int c = 0;
	while (sizes[c] < n)
		c++;
	struct page *p = list_empty(&slabs[c].partial) ? new_slab(c) : list_first(&slabs[c].partial, struct page, lru);
	if (!p)
		return NULL;
	u64 *o = (u64 *)p->index;
	if (o[1] != FREE_MARK)
		panic("kernel memory was used after it was freed (%u byte object at %p)", sizes[c], o);
	p->index = o[0];
	o[1] = 0;
	p->inuse++;
	if (!p->index)
		list_del(&p->lru);
	return o;
}

void *kzalloc(size_t n)
{
	void *p = kmalloc(n);
	return p ? memset(p, 0, n) : NULL;
}

void kfree(void *v)
{
	if (!v)
		return;
	struct page *p = phys_to_page(virt_to_phys(v));
	if (p->flags == PG_LARGE) {
		int o = p->order;
		p->flags = 0;
		p->refs = 0;
		mem.slab -= 1ull << o;
		page_free(p, o);
		return;
	}
	if (p->flags == (PG_SLAB | PG_LARGE))
		p--;
	if (p->flags != PG_SLAB)
		panic("kfree of something that was not allocated: %p", v);
	int c = (int)(u64)p->mapping;
	u64 *o = v;
	if (((u64)v - (u64)page_virt(p)) % sizes[c] || (o[1] == FREE_MARK))
		panic("kernel memory was freed twice: %p", v);
	memset(v, 0xf4, sizes[c]);
	o[1] = FREE_MARK;
	if (!p->index)
		list_add(&slabs[c].partial, &p->lru);
	o[0] = p->index;
	p->index = (u64)o;
	if (--p->inuse)
		return;
	int order = sizes[c] >= 1024 ? 1 : 0;
	// keep one empty slab, so allocating and freeing in turn stays fast
	if (p->lru.next == p->lru.prev)
		return;
	list_del(&p->lru);
	p->flags = 0;
	p->refs = 0;
	if (order)
		p[1].flags = 0;
	mem.slab -= 1ull << order;
	page_free(p, order);
}

char *kstrdup(const char *s)
{
	size_t n = strlen(s) + 1;
	char *d = kmalloc(n);
	return d ? memcpy(d, s, n) : NULL;
}
