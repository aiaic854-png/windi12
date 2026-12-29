// Page tables, the kernel's own part of the address space, and mapping device registers.
#include "arch.h"
#include "mm.h"

static u64 kernel_pml4[512] ALIGNED(4096);
u64 kernel_cr3;
static u64 kernel_phys;
static bool early = true;
static u64 vnext = VMALLOC_BASE;

void early_init(struct boot_info *bi);

u64 virt_to_phys(const void *v)
{
	u64 a = (u64)v;
	if (a >= KERNEL_BASE)
		return a - KERNEL_BASE + kernel_phys;
	ASSERT(a >= PHYS_BASE && a < VMALLOC_BASE);
	return a - PHYS_BASE;
}

static u64 *new_table(void)
{
	if (early)
		return early_alloc(PAGE_SIZE);
	struct page *p = page_alloc(0, GFP_ZERO);
	if (!p)
		return NULL;
	mem.tables++;
	return page_virt(p);
}

// the entry at a level (1 = 4 KB, 2 = 2 MB, 3 = 1 GB)
static u64 *walk(u64 cr3, u64 va, int level, bool create)
{
	u64 *t = phys_to_virt(cr3 & PTE_ADDR);
	for (int l = 4; l > level; l--) {
		u64 *e = &t[va >> (12 + 9 * (l - 1)) & 511];
		if (!(*e & PTE_P)) {
			u64 *n = create ? new_table() : NULL;
			if (!n)
				return NULL;
			*e = virt_to_phys(n) | PTE_P | PTE_W | (va < USER_TOP ? PTE_U : 0);
		} else if (*e & PTE_PS) {
			return NULL;
		}
		t = phys_to_virt(*e & PTE_ADDR);
	}
	return &t[va >> (12 + 9 * (level - 1)) & 511];
}

u64 *pte_walk(u64 cr3, u64 va, bool create) { return walk(cr3, va, 1, create); }

static void map_range(u64 va, u64 pa, u64 len, u64 flags)
{
	while (len) {
		int level = 1;
		if (!((va | pa) & (GB - 1)) && len >= GB && cpu_features.gb_pages)
			level = 3;
		else if (!((va | pa) & (2 * MB - 1)) && len >= 2 * MB)
			level = 2;
		u64 size = PAGE_SIZE << 9 * (level - 1);
		u64 *e = walk(kernel_cr3, va, level, true);
		if (e)
			*e = pa | flags | (level > 1 ? PTE_PS : 0);
		va += size;
		pa += size;
		len -= MIN(len, size);
	}
}

void paging_init(struct boot_info *bi)
{
	extern u8 __text_end[], __rodata_end[], __kernel_end[];
	early_init(bi);
	kernel_phys = bi->kernel_phys;
	kernel_cr3 = virt_to_phys(kernel_pml4);
	u64 nx = cpu_features.nx ? PTE_NX : 0, rw = PTE_P | PTE_W | PTE_G | nx, top = 0;

	for (u32 i = 0; i < bi->mem_count; i++) {
		struct boot_mem *m = &bi->mem[i];
		if (m->type == BOOT_MEM_RESERVED)
			continue;
		u64 a = ALIGN_DOWN(m->base, PAGE_SIZE), b = ALIGN_UP(m->base + m->len, PAGE_SIZE);
		map_range(PHYS_BASE + a, a, b - a, rw);
		if (m->type == BOOT_MEM_USABLE || m->type == BOOT_MEM_LOADER)
			top = MAX(top, b);
	}
	map_range(PHYS_BASE, 0, 1 * MB, rw);                                    // BIOS data and the start-up code page
	u64 text = (u64)__text_end - KERNEL_BASE, ro = (u64)__rodata_end - KERNEL_BASE, all = (u64)__kernel_end - KERNEL_BASE;
	// small pages here, so each part can have its own rights
	for (u64 a = 0; a < all; a += PAGE_SIZE)
		*walk(kernel_cr3, KERNEL_BASE + a, 1, true) = (kernel_phys + a) | (a < text ? PTE_P | PTE_G : a < ro ? PTE_P | PTE_G | nx : rw);
	walk(kernel_cr3, VMALLOC_BASE, 3, true);                                // every address space shares this one
	max_pfn = top >> PAGE_SHIFT;
	pages = early_alloc(max_pfn * sizeof *pages);
	write_cr3(kernel_cr3);
	early = false;
	pmm_init(bi);
}

// ---- kernel stacks and device registers --------------------------------------------------

struct vfree { struct vfree *next; u64 va; };
static struct vfree *stack_cache;                         // stacks are used again and again

void *vmap_pages(size_t bytes)
{
	bytes = ALIGN_UP(bytes, PAGE_SIZE);
	if (stack_cache && bytes == KSTACK_SIZE) {
		struct vfree *f = stack_cache;
		void *v = (void *)f->va;
		stack_cache = f->next;
		kfree(f);
		return v;
	}
	u64 va = vnext + PAGE_SIZE;                       // running over the end hits the empty page
	vnext = va + bytes;
	for (u64 o = 0; o < bytes; o += PAGE_SIZE) {
		struct page *p = page_alloc(0, GFP_ZERO);
		u64 *e = p ? pte_walk(kernel_cr3, va + o, true) : NULL;
		if (!e)
			return NULL;
		*e = page_to_phys(p) | PTE_P | PTE_W | PTE_G | (cpu_features.nx ? PTE_NX : 0);
		mem.stacks++;
	}
	return (void *)va;
}

void vunmap_pages(void *p, size_t bytes)
{
	struct vfree *f = bytes == KSTACK_SIZE ? kmalloc(sizeof *f) : NULL;
	if (f) {
		f->va = (u64)p;
		f->next = stack_cache;
		stack_cache = f;
	}
}

void *ioremap(u64 phys, size_t bytes, u64 cache)
{
	u64 skip = phys & (PAGE_SIZE - 1), len = ALIGN_UP(bytes + skip, PAGE_SIZE);
	u64 va = vnext + PAGE_SIZE;
	if (len >= 2 * MB)
		va = ALIGN_UP(va, 2 * MB) + ((phys - skip) & (2 * MB - 1));
	vnext = va + len;
	map_range(va, phys - skip, len, PTE_P | PTE_W | PTE_G | cache | (cpu_features.nx ? PTE_NX : 0));
	return (void *)(va + skip);
}

// ---- tables of programs -----------------------------------------------------------------

u64 new_page_tables(void)
{
	u64 *t = new_table();
	if (!t)
		return 0;
	memcpy(t + 256, kernel_pml4 + 256, 2048);
	return virt_to_phys(t);
}

static void free_level(u64 table, int level)
{
	u64 *t = phys_to_virt(table);
	for (int i = 0; level > 1 && i < (level == 4 ? 256 : 512); i++)
		if (t[i] & PTE_P)
			free_level(t[i] & PTE_ADDR, level - 1);
	mem.tables--;
	page_put(phys_to_page(table));
}

void free_page_tables(u64 cr3) { free_level(cr3, 4); }
