// Address spaces of programs: which ranges exist, and filling them page by page on demand.
#include "fs.h"
#include "mm.h"
#include "sched.h"

#define PTE_HELD 0x800ull                                 // has a page, but the program may not touch it (PROT_NONE)
#define HAS_PAGE(e) ((e) & (PTE_P | PTE_HELD))

static struct list all_mms = LIST_INIT(all_mms);
static struct page *zero_page;

// ---- list of ranges ---------------------------------------------------------------------

struct vma *vma_find(struct mm *mm, u64 a)
{
	struct vma *v = mm->hint;
	if (v && v->start <= a && a < v->end)
		return v;
	list_for(v, &mm->vmas, node) {
		if (a < v->end) {
			mm->hint = v;
			return v;
		}
	}
	return NULL;
}

static void vma_link(struct mm *mm, struct vma *v)
{
	struct vma *at;
	list_for(at, &mm->vmas, node)
		if (at->start >= v->end)
			break;
	list_add_tail(&at->node, &v->node);               // before "at", or at the end
	if (v->map)
		list_add(&v->map->vmas, &v->map_node);
	mm->total += (v->end - v->start) >> PAGE_SHIFT;
	mm->seq++;
}

static void vma_free(struct vma *v)
{
	struct mm *mm = v->mm;
	mm->total -= (v->end - v->start) >> PAGE_SHIFT;
	if (mm->hint == v)
		mm->hint = NULL;
	list_del(&v->node);
	if (v->map)
		list_del(&v->map_node);
	mm->seq++;
	struct file *f = v->file;
	kfree(v);
	if (f)
		file_put(f);
}

static bool vma_split(struct vma *v, u64 at)              // v keeps the lower part
{
	struct vma *n = kmalloc(sizeof *n);
	if (!n)
		return false;
	*n = *v;
	n->start = at;
	if (v->map || v->flags & VM_DEVICE)
		n->offset += at - v->start;
	v->end = at;
	if (n->file)
		file_get(n->file);
	list_add(&v->node, &n->node);
	if (n->map)
		list_add(&n->map->vmas, &n->map_node);
	v->mm->hint = NULL;
	v->mm->seq++;
	return true;
}

static bool can_join(struct vma *a, struct vma *b)
{
	return a->end == b->start && a->flags == b->flags && a->file == b->file && a->map == b->map &&
	       !(a->flags & (VM_DEVICE | VM_GROWSDOWN)) && (!a->map || a->offset + (a->end - a->start) == b->offset);
}

static void vma_join(struct mm *mm, struct vma *v)
{
	for (int side = 0; side < 2; side++) {
		if (v->node.next == &mm->vmas && !side)
			continue;
		if (v->node.prev == &mm->vmas && side)
			continue;
		struct vma *a = side ? list_entry(v->node.prev, struct vma, node) : v;
		struct vma *b = side ? v : list_entry(v->node.next, struct vma, node);
		if (!can_join(a, b))
			continue;
		u64 end = b->end;
		mm->total += (end - b->start) >> PAGE_SHIFT;
		vma_free(b);
		a->end = end;
		v = a;
	}
}

static u64 find_gap(struct mm *mm, u64 hint, u64 len)
{
	struct vma *v;
	if (hint && hint + len > hint && hint + len <= USER_TOP) {
		v = vma_find(mm, hint);
		if (!v || v->start >= hint + len)
			return hint;
	}
	u64 top = mm->mmap_top;
	for (struct list *n = mm->vmas.prev; n != &mm->vmas; n = n->prev) {
		v = list_entry(n, struct vma, node);
		if (v->start >= top)
			continue;
		if (v->end + len <= top)
			return top - len;
		top = v->start;
	}
	return top >= len + 64 * KB ? top - len : 0;
}

// ---- pages of a range -------------------------------------------------------------------

struct gather { struct mm *mm; struct page *pg[64]; int n; u64 from, to; };

static void gather_flush(struct gather *g)
{
	if (g->to)
		tlb_flush(g->mm, g->from, g->to);
	for (int i = 0; i < g->n; i++)
		page_put(g->pg[i]);
	g->n = 0;
	g->to = 0;
}

// takes the page out of the tables; it is freed once no processor remembers it
static void gather_pte(struct gather *g, u64 *e, u64 va)
{
	u64 old = *e;
	*e = 0;
	if (!g->to)
		g->from = va;
	g->from = MIN(g->from, va);
	g->to = MAX(g->to, va + PAGE_SIZE);
	if (!(old & PTE_SPECIAL)) {
		g->pg[g->n++] = phys_to_page(old & PTE_ADDR);
		g->mm->rss--;
	}
	if (g->n == 64)
		gather_flush(g);
}

static void zap(struct mm *mm, u64 from, u64 to, bool keep_shared)
{
	struct gather g = { .mm = mm };
	(void)keep_shared;
	for (u64 va = from; va < to;) {
		u64 *e = pte_walk(mm->cr3, va, false);
		if (!e) {
			va = ALIGN_DOWN(va, 2 * MB) + 2 * MB;
			continue;
		}
		do {
			if (HAS_PAGE(*e))
				gather_pte(&g, e, va);
			e++;
			va += PAGE_SIZE;
		} while (va < to && va & (2 * MB - 1));
	}
	gather_flush(&g);
}

int vm_unmap(struct mm *mm, u64 start, u64 len)
{
	u64 end = start + len;
	if (start & (PAGE_SIZE - 1) || !len || end < start || end > USER_TOP)
		return -EINVAL;
	end = ALIGN_UP(end, PAGE_SIZE);
	for (;;) {
		struct vma *v = vma_find(mm, start);
		if (!v || v->start >= end)
			return 0;
		if (v->start < start) {
			if (!vma_split(v, start))
				return -ENOMEM;
			continue;
		}
		if (v->end > end && !vma_split(v, end))
			return -ENOMEM;
		zap(mm, v->start, v->end, false);
		vma_free(v);
	}
}

i64 vm_map(struct mm *mm, u64 addr, u64 len, u32 flags, struct file *f, struct mapping *m, u64 off, bool fixed)
{
	len = ALIGN_UP(len, PAGE_SIZE);
	if (!len || len > USER_TOP)
		return -ENOMEM;
	struct proc *p = current_thread()->proc;
	if (p && p->mm == mm && (mm->total << PAGE_SHIFT) + len > p->limits[RLIMIT_AS].cur)
		return -ENOMEM;
	if (fixed) {
		if (addr & (PAGE_SIZE - 1) || addr + len < addr || addr + len > USER_TOP || addr < PAGE_SIZE)
			return -EINVAL;
		int e = vm_unmap(mm, addr, len);
		if (e)
			return e;
	} else {
		addr = find_gap(mm, ALIGN_UP(addr, PAGE_SIZE), len);
		if (!addr)
			return -ENOMEM;
	}
	struct vma *v = kzalloc(sizeof *v);
	if (!v)
		return -ENOMEM;
	v->mm = mm;
	v->start = addr;
	v->end = addr + len;
	v->flags = flags;
	v->file = f;
	v->map = m;
	v->offset = off;
	if (f)
		file_get(f);
	vma_link(mm, v);
	vma_join(mm, v);
	return addr;
}

static u64 pte_flags(u32 vf)
{
	return PTE_P | PTE_U | (vf & VM_EXEC || !cpu_features.nx ? 0 : PTE_NX);
}

int vm_protect(struct mm *mm, u64 start, u64 len, u32 prot)
{
	u64 end = start + ALIGN_UP(len, PAGE_SIZE);
	if (start & (PAGE_SIZE - 1) || end < start || end > USER_TOP)
		return -EINVAL;
	for (u64 at = start; at < end;) {
		struct vma *v = vma_find(mm, at);
		if (!v || v->start > at)
			return -ENOMEM;
		if (v->flags & VM_SHARED && prot & VM_WRITE && v->file && !(v->file->flags & 3))
			return -EACCES;
		if ((v->flags & 7) == prot) {
			at = v->end;
			continue;
		}
		if (v->start < at) {
			if (!vma_split(v, at))
				return -ENOMEM;
			continue;
		}
		if (v->end > end && !vma_split(v, end))
			return -ENOMEM;
		v->flags = (v->flags & ~7u) | prot;
		mm->seq++;
		for (u64 va = v->start; va < v->end; va += PAGE_SIZE) {
			u64 *e = pte_walk(mm->cr3, va, false);
			if (!e) {
				va = ALIGN_DOWN(va, 2 * MB) + 2 * MB - PAGE_SIZE;
				continue;
			}
			if (!HAS_PAGE(*e))
				continue;
			// writing is allowed again one page at a time, by the fault it causes
			u64 n = *e & ~(PTE_P | PTE_HELD | PTE_NX);
			if (!(prot & VM_WRITE))
				n &= ~PTE_W;
			*e = n | (prot & 7 ? PTE_P : PTE_HELD) | (prot & VM_EXEC || !cpu_features.nx ? 0 : PTE_NX);
		}
		tlb_flush(mm, v->start, v->end);
		at = v->end;
		vma_join(mm, v);
	}
	return 0;
}

int vm_forget(struct mm *mm, u64 start, u64 len)
{
	u64 end = start + ALIGN_UP(len, PAGE_SIZE);
	if (start & (PAGE_SIZE - 1) || end < start || end > USER_TOP)
		return -EINVAL;
	struct vma *v;
	list_for(v, &mm->vmas, node) {
		u64 a = MAX(start, v->start), b = MIN(end, v->end);
		if (a < b && !(v->flags & VM_DEVICE))
			zap(mm, a, b, true);
	}
	return 0;
}

i64 vm_remap(struct mm *mm, u64 old, u64 old_len, u64 new_len, int how, u64 new_addr)
{
	old_len = ALIGN_UP(old_len, PAGE_SIZE);
	new_len = ALIGN_UP(new_len, PAGE_SIZE);
	struct vma *v = vma_find(mm, old);
	if (old & (PAGE_SIZE - 1) || !new_len || !old_len || !v || v->start > old || v->end < old + old_len)
		return v && v->start <= old ? -EINVAL : -EFAULT;
	if (!(how & 2)) {
		if (new_len <= old_len) {
			int e = new_len < old_len ? vm_unmap(mm, old + new_len, old_len - new_len) : 0;
			return e ? e : (i64)old;
		}
		struct vma *next = v->node.next == &mm->vmas ? NULL : list_entry(v->node.next, struct vma, node);
		if (v->end == old + old_len && old + new_len <= (next ? next->start : USER_TOP)) {
			mm->total += (new_len - old_len) >> PAGE_SHIFT;
			v->end = old + new_len;
			mm->seq++;
			return old;
		}
		if (!(how & 1))
			return -ENOMEM;
		new_addr = 0;
	} else if (new_addr & (PAGE_SIZE - 1) || (new_addr < old + old_len && old < new_addr + new_len)) {
		return -EINVAL;
	}
	if (v->start < old) {
		if (!vma_split(v, old))
			return -ENOMEM;
		v = vma_find(mm, old);
	}
	if (v->end > old + old_len && !vma_split(v, old + old_len))
		return -ENOMEM;
	i64 to = vm_map(mm, new_addr, new_len, v->flags | VM_GROWSDOWN, v->file, v->map, v->offset, how & 2);
	if (to < 0)
		return to;                                // GROWSDOWN above only kept it from being joined
	struct vma *n = vma_find(mm, to);
	n->flags = v->flags;
	u64 move = MIN(old_len, new_len);
	for (u64 o = 0; o < move; o += PAGE_SIZE) {
		u64 *a = pte_walk(mm->cr3, old + o, false);
		if (!a || !HAS_PAGE(*a))
			continue;
		u64 *b = pte_walk(mm->cr3, to + o, true);
		if (!b)
			continue;                         // out of memory: the page is lost with the old range below
		*b = *a;
		*a = 0;
	}
	tlb_flush(mm, old, old + old_len);
	vm_unmap(mm, old, old_len);
	return to;
}

i64 vm_brk(struct mm *mm, u64 to)
{
	if (to < mm->brk_start)
		return mm->brk;
	u64 a = ALIGN_UP(mm->brk, PAGE_SIZE), b = ALIGN_UP(to, PAGE_SIZE);
	if (b < a) {
		vm_unmap(mm, b, a - b);
	} else if (b > a) {
		struct vma *v = vma_find(mm, a);
		if ((v && v->start < b + PAGE_SIZE) || b - mm->brk_start > cur_proc()->limits[RLIMIT_DATA].cur ||
		    vm_map(mm, a, b - a, VM_READ | VM_WRITE | VM_HEAP, NULL, NULL, 0, true) < 0)
			return mm->brk;
	}
	mm->brk = to;
	return to;
}

// ---- faults -----------------------------------------------------------------------------

static bool grow_stack(struct mm *mm, struct vma *v, u64 addr)
{
	struct proc *p = cur_proc();
	u64 to = ALIGN_DOWN(addr, PAGE_SIZE);
	u64 limit = p ? p->limits[RLIMIT_STACK].cur : 8 * MB;
	if (!(v->flags & VM_GROWSDOWN) || v->end - to > MIN(limit, 1 * GB))
		return false;
	if (v->node.prev != &mm->vmas && list_entry(v->node.prev, struct vma, node)->end + 256 * PAGE_SIZE > to)
		return false;                             // keep a gap to whatever is below
	mm->total += (v->start - to) >> PAGE_SHIFT;
	v->start = to;
	mm->seq++;
	return true;
}

static void set_pte(struct mm *mm, u64 *e, u64 va, u64 val)
{
	bool had = HAS_PAGE(*e);
	*e = val;
	if (had)
		tlb_flush(mm, va, va + PAGE_SIZE);
	else if (!(val & PTE_SPECIAL)) {
		mm->rss++;
		mm->peak = MAX(mm->peak, mm->rss);
	}
}

static int no_memory(int how)
{
	// a program that is being ended goes back to user mode and finds out there; the kernel
	// itself must not try again and again
	return current_thread()->pending_kill && how & FAULT_USER ? 0 : SIGBUS;
}

int vm_fault(struct mm *mm, u64 addr, int how, u64 rsp)
{
	bool write = how & FAULT_WRITE;
	u64 va = ALIGN_DOWN(addr, PAGE_SIZE);
	struct page *fresh = NULL;
	int result = 0;
	(void)rsp;
	current_thread()->min_faults++;
	for (;;) {
		struct vma *v = vma_find(mm, addr);
		if (!v || (addr < v->start && !grow_stack(mm, v, addr))) {
			result = SIGSEGV;
			break;
		}
		if (write ? !(v->flags & VM_WRITE) : how & FAULT_EXEC ? !(v->flags & VM_EXEC) : !(v->flags & 7)) {
			result = SIGSEGV;
			break;
		}
		u64 *e = pte_walk(mm->cr3, va, true), old = e ? *e : 0, fl = pte_flags(v->flags);
		if (!e) {
			result = no_memory(how);
			break;
		}
		if (HAS_PAGE(old) && !write) {            // only the rights had changed
			*e = (old & ~(PTE_HELD | PTE_NX)) | fl | PTE_A;
			invlpg(va);
			break;
		}
		if (old & PTE_SPECIAL || (HAS_PAGE(old) && old & PTE_W)) {
			*e = (old & ~(PTE_HELD | PTE_NX)) | fl | PTE_W | PTE_A | PTE_D;
			invlpg(va);
			break;
		}

		bool copy = false;                        // needs a private page made from "src" (or empty)
		struct page *src = NULL;
		if (v->flags & VM_DEVICE) {
			u64 cache = v->flags & VM_WC ? PTE_WC : PTE_UC;
			set_pte(mm, e, va, (v->offset + va - v->start) | fl | PTE_SPECIAL | cache | (v->flags & VM_WRITE ? PTE_W : 0));
			break;
		}
		if (HAS_PAGE(old) && !(v->flags & VM_SHARED)) {
			src = phys_to_page(old & PTE_ADDR);
			if (src->refs == 1 && src->flags & PG_ANON) {     // nobody else has it any more
				*e = (old & ~(PTE_HELD | PTE_NX | PTE_COW)) | fl | PTE_W | PTE_A | PTE_D;
				tlb_flush(mm, va, va + PAGE_SIZE);
				break;
			}
			copy = true;
		} else if (!v->map) {
			if (!write) {
				zero_page->refs++;
				set_pte(mm, e, va, page_to_phys(zero_page) | fl | PTE_COW | PTE_A);
				break;
			}
			copy = true;
		}
		if (copy) {
			if (!fresh) {
				u64 seq = mm->seq;
				fresh = page_alloc(0, GFP_USER);
				if (!fresh) {
					result = no_memory(how);
					break;
				}
				fresh->flags |= PG_ANON;
				mem.anon++;
				if (mm->seq != seq || *e != old)
					continue;         // things changed while we waited for memory
			}
			if (src && src != zero_page)
				memcpy(page_virt(fresh), page_virt(src), PAGE_SIZE);
			else
				memset(page_virt(fresh), 0, PAGE_SIZE);
			set_pte(mm, e, va, page_to_phys(fresh) | fl | PTE_W | PTE_A | PTE_D);
			fresh = NULL;
			if (src)
				page_put(src);
			break;
		}

		// contents of a file
		struct mapping *m = v->map;
		struct file *f = v->file;
		u64 idx = (va - v->start + v->offset) >> PAGE_SHIFT, seq = mm->seq;
		if (m->ops ? idx >= DIV_UP(m->inode->size, PAGE_SIZE) : m->inode->size && idx >= DIV_UP(m->inode->size, PAGE_SIZE)) {
			result = SIGBUS;
			break;
		}
		if (f)
			file_get(f);
		if (m->ops && !radix_has(m, idx))
			pc_readahead(m, idx & ~7ull, 16, DIV_UP(m->inode->size, PAGE_SIZE));
		struct page *pg = pc_get(m, idx, false);
		int err = IS_ERR(pg) ? PTR_ERR(pg) : 0;
		bool shared_write = write && v->flags & VM_SHARED;
		if (!err && shared_write && mm->seq == seq && m->ops && m->ops->make_room) {
			err = m->ops->make_room(m, idx << PAGE_SHIFT, MIN((idx + 1) << PAGE_SHIFT, m->inode->size));  // space on the disk, now rather than when it is too late
			if (err)
				page_put(pg);
		}
		if (!err && (mm->seq != seq || *e != old || pg->mapping != m)) {
			page_put(pg);
			if (f)
				file_put(f);
			continue;
		}
		if (!err && write && !shared_write && !fresh) {
			fresh = page_alloc(0, GFP_USER);
			if (fresh) {
				fresh->flags |= PG_ANON;
				mem.anon++;
			}
			page_put(pg);
			if (f)
				file_put(f);
			if (!fresh) {
				result = no_memory(how);
				break;
			}
			continue;                         // once more, now with a page in hand
		}
		if (f)
			file_put(f);
		if (err) {
			result = err == -ENOMEM ? no_memory(how) : SIGBUS;
			break;
		}
		if (shared_write) {
			pc_dirty(pg);
			if (HAS_PAGE(old))
				page_put(phys_to_page(old & PTE_ADDR));
			set_pte(mm, e, va, page_to_phys(pg) | fl | PTE_W | PTE_A | PTE_D);
		} else if (write) {
			memcpy(page_virt(fresh), page_virt(pg), PAGE_SIZE);
			set_pte(mm, e, va, page_to_phys(fresh) | fl | PTE_W | PTE_A | PTE_D);
			fresh = NULL;
			page_put(pg);
		} else {
			set_pte(mm, e, va, page_to_phys(pg) | fl | PTE_COW | PTE_A);
			// neighbours that are in memory already save a fault each
			for (int i = 1; i < 16; i++) {
				u64 nva = va + i * PAGE_SIZE;
				if (nva >= v->end || !(nva & (2 * MB - 1)))
					break;
				if (HAS_PAGE(e[i]))
					continue;
				struct page *q = pc_find(m, idx + i);
				if (!q)
					continue;
				if ((q->flags & (PG_UPTODATE | PG_LOCKED)) == PG_UPTODATE && idx + i < DIV_UP(m->inode->size, PAGE_SIZE))
					set_pte(mm, &e[i], nva, page_to_phys(q) | fl | PTE_COW);
				else
					page_put(q);
			}
		}
		break;
	}
	if (fresh)
		page_put(fresh);
	return result;
}

// ---- files that change underneath --------------------------------------------------------

static u64 *file_pte(struct vma *v, u64 index, u64 *va)
{
	u64 off = index << PAGE_SHIFT;
	if (off < v->offset || off - v->offset >= v->end - v->start)
		return NULL;
	*va = v->start + off - v->offset;
	return pte_walk(v->mm->cr3, *va, false);
}

void vm_unmap_file(struct mapping *m, u64 from, u64 to)
{
	struct vma *v;
	list_for(v, &m->vmas, map_node) {
		u64 first = v->offset >> PAGE_SHIFT, n = (v->end - v->start) >> PAGE_SHIFT;
		u64 a = MAX(from, first), b = MIN(to, first + n);
		if (a < b)
			zap(v->mm, v->start + ((a - first) << PAGE_SHIFT), v->start + ((b - first) << PAGE_SHIFT), false);
	}
}

void vm_clean_file(struct mapping *m, u64 index)
{
	struct vma *v;
	list_for(v, &m->vmas, map_node) {
		u64 va, *e = v->flags & VM_SHARED ? file_pte(v, index, &va) : NULL;
		if (e && *e & PTE_W) {
			*e &= ~(PTE_W | PTE_D);
			tlb_flush(v->mm, va, va + PAGE_SIZE);
		}
	}
}

u64 vm_unmap_cold(u64 want)
{
	u64 got = 0;
	int n = 0;
	struct mm *mm;
	list_for(mm, &all_mms, all)
		n++;
	while (n-- && got < want) {
		mm = list_first(&all_mms, struct mm, all);        // take turns
		list_del(&mm->all);
		list_add_tail(&all_mms, &mm->all);
		struct gather g = { .mm = mm };
		struct vma *v;
		list_for(v, &mm->vmas, node) {
			if (!v->map || !v->map->ops)
				continue;
			for (u64 va = v->start; va < v->end && got < want; va += PAGE_SIZE) {
				u64 *e = pte_walk(mm->cr3, va, false);
				if (!e) {
					va = ALIGN_DOWN(va, 2 * MB) + 2 * MB - PAGE_SIZE;
					continue;
				}
				if (!(*e & PTE_P) || *e & PTE_SPECIAL || phys_to_page(*e & PTE_ADDR)->flags & PG_ANON)
					continue;
				if (*e & PTE_A) {
					*e &= ~PTE_A;
				} else {
					gather_pte(&g, e, va);
					got++;
				}
			}
		}
		gather_flush(&g);
	}
	return got;
}

// ---- whole address spaces ---------------------------------------------------------------

struct mm *mm_new(void)
{
	struct mm *mm = kzalloc(sizeof *mm);
	if (!mm)
		return NULL;
	if (!zero_page)
		zero_page = page_alloc(0, GFP_ZERO);
	mm->cr3 = new_page_tables();
	if (!mm->cr3) {
		kfree(mm);
		return NULL;
	}
	mm->refs = 1;
	list_init(&mm->vmas);
	list_add_tail(&all_mms, &mm->all);
	return mm;
}

struct mm *mm_fork(struct mm *old)
{
	struct mm *mm = mm_new();
	if (!mm)
		return NULL;
	mm->brk_start = old->brk_start;
	mm->brk = old->brk;
	mm->mmap_top = old->mmap_top;
	mm->stack_top = old->stack_top;
	mm->arg_start = old->arg_start;
	mm->arg_end = old->arg_end;
	mm->env_start = old->env_start;
	mm->env_end = old->env_end;
	struct vma *v;
	list_for(v, &old->vmas, node) {
		struct vma *n = kmalloc(sizeof *n);
		if (!n)
			goto fail;
		*n = *v;
		n->mm = mm;
		if (n->file)
			file_get(n->file);
		list_add_tail(&mm->vmas, &n->node);
		if (n->map)
			list_add(&n->map->vmas, &n->map_node);
		mm->total += (n->end - n->start) >> PAGE_SHIFT;
		// Pages that still are what the file says, the child can take from the page cache when it
		// needs them. Its own changed copies it can't, even where writing is forbidden by now.
		bool from_file = v->map && v->map->ops;
		if (from_file && v->flags & VM_SHARED)
			continue;
		for (u64 va = v->start; va < v->end;) {
			u64 *a = pte_walk(old->cr3, va, false);
			if (!a) {
				va = ALIGN_DOWN(va, 2 * MB) + 2 * MB;
				continue;
			}
			u64 *b = NULL;
			do {
				u64 e = *a;
				if (HAS_PAGE(e) && !(from_file && !(phys_to_page(e & PTE_ADDR)->flags & PG_ANON))) {
					if (!b && !(b = pte_walk(mm->cr3, va, true)))
						goto fail;
					if (!(e & PTE_SPECIAL)) {
						if (!(v->flags & VM_SHARED)) {
							e = (e & ~PTE_W) | PTE_COW;
							*a = e;
						}
						page_get(phys_to_page(e & PTE_ADDR));
						mm->rss++;
					}
					*b = e & ~PTE_A;
				}
				a++;
				if (b)
					b++;
				va += PAGE_SIZE;
			} while (va < v->end && va & (2 * MB - 1));
		}
	}
	mm->peak = mm->rss;
	tlb_flush(old, 0, USER_TOP);                      // the parent has lost its right to write, too
	return mm;
fail:
	tlb_flush(old, 0, USER_TOP);
	mm_put(mm);
	return NULL;
}

void mm_put(struct mm *mm)
{
	if (--mm->refs)
		return;
	if (this_cpu()->mm == mm) {
		this_cpu()->mm = NULL;
		write_cr3(kernel_cr3);
	}
	while (!list_empty(&mm->vmas)) {
		struct vma *v = list_first(&mm->vmas, struct vma, node);
		zap(mm, v->start, v->end, false);
		vma_free(v);
	}
	list_del(&mm->all);
	free_page_tables(mm->cr3);
	kfree(mm);
}

int mm_write(struct mm *mm, u64 addr, const void *d, size_t n)
{
	const u8 *s = d;
	while (n) {
		u64 at = addr & (PAGE_SIZE - 1), part = MIN(n, PAGE_SIZE - at);
		u64 *e = pte_walk(mm->cr3, addr, false);
		if (!e || !(*e & PTE_W)) {
			if (vm_fault(mm, addr, FAULT_WRITE, addr))
				return -EFAULT;
			e = pte_walk(mm->cr3, addr, false);
			if (!e || !(*e & PTE_W))
				return -ENOMEM;
		}
		memcpy((u8 *)phys_to_virt(*e & PTE_ADDR) + at, s, part);
		addr += part;
		s += part;
		n -= part;
	}
	return 0;
}

// ---- when there is nothing left ---------------------------------------------------------

void oom_kill(void)
{
	struct proc *p, *worst = NULL;
	i64 most = 0;
	list_for(p, &all_procs, all) {
		if (p->zombie || !p->mm || p->pid == 1 || p->oom_adj <= -1000)
			continue;
		if (p->leader && p->leader->pending_kill)
			return;                           // one is on its way out already
		i64 score = p->mm->rss + p->oom_adj * (i64)(mem.total / 1000);
		if (score > most) {
			most = score;
			worst = p;
		}
	}
	if (!worst)
		return;
	kprintf("out of memory: ending %s[%d], which uses %lu MB\n", worst->comm, worst->pid,
	        worst->mm->rss >> 8);
	struct thread *t;
	list_for(t, &worst->threads, in_proc)
		t->pending_kill = true;
	send_signal(worst, SIGKILL, NULL);
}
