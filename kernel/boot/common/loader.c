#include "loader.h"

void *memcpy(void *d, const void *s, size_t n)
{
	void *r = d;
	__asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
	return r;
}

void *memset(void *d, int c, size_t n)
{
	void *r = d;
	__asm__ volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
	return r;
}

int memcmp(const void *a, const void *b, size_t n)
{
	const u8 *x = a, *y = b;
	for (; n; n--, x++, y++)
		if (*x != *y)
			return *x - *y;
	return 0;
}

static size_t len(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static char low(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

void puts_(const char *s)
{
	for (; *s; s++) {
		if (*s == '\n')
			fw_putc('\r');
		fw_putc(*s);
	}
}

void putn(u64 v, int base)
{
	char b[24];
	int n = 0;
	// 32-bit code has no 64-bit division without a helper library, so do it bit by bit
	do {
		u32 rem = 0;
		u64 q = 0;
		for (int i = 63; i >= 0; i--) {
			rem = rem << 1 | (u32)(v >> i & 1);
			if (rem >= (u32)base) {
				rem -= base;
				q |= 1ull << i;
			}
		}
		b[n++] = "0123456789abcdef"[rem];
		v = q;
	} while (v);
	while (n)
		fw_putc(b[--n]);
}

void fail(const char *why)
{
	puts_("\nWindi cannot start: ");
	puts_(why);
	puts_("\n");
	fw_halt();
}

static int vread(struct volume *v, u64 off, void *buf, u32 n)
{
	return v->disk->read(v->disk, v->start + off, buf, n);
}

// ---- ISO 9660 ---------------------------------------------------------------------------

static u32 le32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

static int iso_open(struct volume *v)
{
	u8 b[2048];
	if (vread(v, 16 * 2048, b, sizeof b) || memcmp(b + 1, "CD001", 5) || b[0] != 1)
		return -1;
	v->type = VOL_ISO;
	v->root_lba = le32(b + 156 + 2);
	v->root_len = le32(b + 156 + 10);
	return 0;
}

static int iso_find(struct volume *v, const char *path, struct file *f)
{
	static u8 b[2048];
	u32 lba = v->root_lba, size = v->root_len;
	bool dir = true;
	while (*path == '/')
		path++;
	while (*path) {
		size_t n = 0;
		while (path[n] && path[n] != '/')
			n++;
		bool found = false;
		if (!dir)
			return -1;
		for (u32 at = 0; at < size && !found; at += 2048) {
			if (vread(v, (u64)(lba + at / 2048) * 2048, b, 2048))
				return -1;
			for (u32 p = 0; p + 33 < 2048 && b[p];) {
				u32 rl = b[p], nl = b[p + 32];
				if (rl < 34 || p + rl > 2048)
					break;
				const char *name = (char *)b + p + 33;
				while (nl > 2 && name[nl - 2] == ';')      // "WINDI.KRN;1"
					nl -= 2;
				if (nl && name[nl - 1] == '.')
					nl--;
				bool same = nl == n;
				for (size_t i = 0; same && i < n; i++)
					same = low(name[i]) == low(path[i]);
				if (same) {
					lba = le32(b + p + 2);
					size = le32(b + p + 10);
					dir = b[p + 25] & 2;
					found = true;
					break;
				}
				p += rl;
			}
		}
		if (!found)
			return -1;
		path += n;
		while (*path == '/')
			path++;
	}
	f->vol = v;
	f->lba = lba;
	f->size = size;
	return dir ? -1 : 0;
}

// ---- ext2 -------------------------------------------------------------------------------

static int ext2_open(struct volume *v)
{
	u8 b[1024];
	if (vread(v, 1024, b, sizeof b) || b[56] != 0x53 || b[57] != 0xef)
		return -1;
	if (le32(b + 96) & ~0x6u)                                  // more than "filetype" and "has a journal in use" is ext4
		return -1;
	v->type = VOL_EXT2;
	v->block_size = 1024u << le32(b + 24);
	v->first_data_block = le32(b + 20);
	v->inodes_per_group = le32(b + 40);
	v->inode_size = le32(b + 76) ? b[88] | b[89] << 8 : 128;
	memcpy(v->uuid, b + 104, 16);
	return v->block_size > 4096 ? -1 : 0;
}

static int ext2_inode(struct volume *v, u32 ino, struct file *f, u16 *mode)
{
	u8 b[128], g[32];
	u32 group = (ino - 1) / v->inodes_per_group, idx = (ino - 1) % v->inodes_per_group;
	if (vread(v, (u64)(v->first_data_block + 1) * v->block_size + group * 32, g, 32))
		return -1;
	if (vread(v, (u64)le32(g + 8) * v->block_size + (u64)idx * v->inode_size, b, 128))
		return -1;
	*mode = b[0] | b[1] << 8;
	f->vol = v;
	f->size = le32(b + 4) | (u64)((*mode & 0xf000) == 0x8000 ? le32(b + 108) : 0) << 32;
	for (int i = 0; i < 15; i++)
		f->block[i] = le32(b + 40 + i * 4);
	return 0;
}

// which disk block holds block n of the file; the last table read is kept, files are read in order
static int ext2_bmap(struct file *f, u32 n, u32 *out)
{
	static u32 tab[2][1024], tab_block[2];
	static struct volume *tab_vol;
	struct volume *v = f->vol;
	u32 per = v->block_size / 4, b;
	if (tab_vol != v) {
		tab_vol = v;
		tab_block[0] = tab_block[1] = 0;
	}
	if (n < 12) {
		*out = f->block[n];
		return 0;
	}
	n -= 12;
	if (n < per) {
		b = f->block[12];
	} else {
		n -= per;
		if (n >= per * per)
			return -1;                                 // 4 GB is plenty for a kernel
		b = f->block[13];
		if (b && tab_block[0] != b) {
			if (vread(v, (u64)b * v->block_size, tab[0], v->block_size))
				return -1;
			tab_block[0] = b;
		}
		b = b ? tab[0][n / per] : 0;
		n %= per;
	}
	if (b && tab_block[1] != b) {
		if (vread(v, (u64)b * v->block_size, tab[1], v->block_size))
			return -1;
		tab_block[1] = b;
	}
	*out = b ? tab[1][n] : 0;
	return 0;
}

static int ext2_find(struct volume *v, const char *path, struct file *f)
{
	static u8 b[4096];
	u16 mode;
	if (ext2_inode(v, 2, f, &mode))
		return -1;
	while (*path == '/')
		path++;
	while (*path) {
		size_t n = 0;
		while (path[n] && path[n] != '/')
			n++;
		if ((mode & 0xf000) != 0x4000)
			return -1;
		u32 ino = 0;
		for (u32 at = 0; at < f->size && !ino; at += v->block_size) {
			if (file_read(f, at, b, v->block_size))
				return -1;
			for (u32 p = 0; p + 8 <= v->block_size;) {
				u32 rl = b[p + 4] | b[p + 5] << 8;
				if (rl < 8 || p + rl > v->block_size)
					break;
				if (le32(b + p) && b[p + 6] == n && !memcmp(b + p + 8, path, n)) {
					ino = le32(b + p);
					break;
				}
				p += rl;
			}
		}
		if (!ino || ext2_inode(v, ino, f, &mode))
			return -1;
		path += n;
		while (*path == '/')
			path++;
	}
	return (mode & 0xf000) == 0x8000 ? 0 : -1;
}

// ---- files on either --------------------------------------------------------------------

int file_open(struct volume *v, const char *path, struct file *f)
{
	return v->type == VOL_ISO ? iso_find(v, path, f) : ext2_find(v, path, f);
}

int file_read(struct file *f, u64 off, void *buf, u32 n)
{
	struct volume *v = f->vol;
	u8 *p = buf;
	if (v->type == VOL_ISO)
		return vread(v, (u64)f->lba * 2048 + off, buf, n);
	u32 shift = v->block_size == 1024 ? 10 : v->block_size == 2048 ? 11 : 12;
	while (n) {
		// read neighbouring blocks in one go
		u32 first, at = off & (v->block_size - 1), run = MIN(n, v->block_size - at);
		if (ext2_bmap(f, off >> shift, &first))
			return -1;
		while (first && run < n && run < 512 * 1024) {
			u32 next;
			if (ext2_bmap(f, (off + run) >> shift, &next))
				return -1;
			if (next != first + ((at + run) >> shift))
				break;
			run += MIN(n - run, v->block_size);
		}
		if (!first)
			memset(p, 0, run);
		else if (vread(v, (u64)first * v->block_size + at, p, run))
			return -1;
		p += run;
		off += run;
		n -= run;
	}
	return 0;
}

// Looks at the whole disk (ISO) and at every GPT and MBR partition (ext2).
int find_kernel_volume(struct disk *d, struct volume *v)
{
	static u8 b[4096], e[128];
	struct file f;
	memset(v, 0, sizeof *v);
	v->disk = d;
	if (!iso_open(v) && !file_open(v, "/boot/windi.krn", &f))
		return 0;
	if (d->read(d, 0, b, 1024))
		return -1;
	if (!memcmp(b + 512, "EFI PART", 8)) {
		u64 tab = (le32(b + 512 + 72) | (u64)le32(b + 512 + 76) << 32) * 512;
		u32 count = MIN(le32(b + 512 + 80), 128u), size = le32(b + 512 + 84);
		for (u32 i = 0; i < count; i++) {
			if (d->read(d, tab + (u64)i * size, e, sizeof e))
				return -1;
			if (!le32(e) && !le32(e + 4))
				continue;
			memset(v, 0, sizeof *v);
			v->disk = d;
			v->start = (le32(e + 32) | (u64)le32(e + 36) << 32) * 512;
			if (!ext2_open(v) && !file_open(v, "/boot/windi.krn", &f))
				return 0;
		}
	} else if (b[510] == 0x55 && b[511] == 0xaa) {
		for (int i = 0; i < 4; i++) {
			if (!b[446 + i * 16 + 4])
				continue;
			memset(v, 0, sizeof *v);
			v->disk = d;
			v->start = (u64)le32(b + 446 + i * 16 + 8) * 512;
			if (!ext2_open(v) && !file_open(v, "/boot/windi.krn", &f))
				return 0;
		}
	}
	memset(v, 0, sizeof *v);                                   // ext2 without partitions
	v->disk = d;
	return !ext2_open(v) && !file_open(v, "/boot/windi.krn", &f) ? 0 : -1;
}

// ---- menu -------------------------------------------------------------------------------

static void append(char *d, const char *s, size_t max)
{
	size_t n = len(d);
	while (*s && n + 1 < max)
		d[n++] = *s++;
	d[n] = 0;
}

static void choose(struct boot_info *bi)
{
	puts_("Starting Windi. Press any key for more choices.");
	if (fw_getkey(1500) < 0) {
		puts_("\n");
		return;
	}
	puts_("\n\n  1  Start Windi\n"
	      "  2  Safe start (one processor, simplest drivers)\n"
	      "  3  Recovery shell (nothing on the disk is changed until you do it)\n\n"
	      "Choose 1, 2 or 3: ");
	for (;;) {
		int k = fw_getkey(60000);
		if (k == '1' || k < 0 || k == '\r')
			break;
		if (k == '2') {
			append(bi->cmdline, " safe", sizeof bi->cmdline);
			break;
		}
		if (k == '3') {
			append(bi->cmdline, " recovery", sizeof bi->cmdline);
			break;
		}
	}
	puts_("\n");
}

// ---- kernel -----------------------------------------------------------------------------

struct elf64 {
	u8 ident[16];
	u16 type, machine;
	u32 version;
	u64 entry, phoff, shoff;
	u32 flags;
	u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct phdr64 {
	u32 type, flags;
	u64 offset, vaddr, paddr, filesz, memsz, align;
};

static void read_all(struct file *f, u64 off, void *to, u64 n)
{
	u8 *p = to;
	while (n) {
		u32 part = n > 4 * MB ? 4 * MB : n;
		if (file_read(f, off, p, part))
			fail("the disk could not be read");
		off += part;
		p += part;
		n -= part;
		fw_putc('.');
	}
}

u64 load_kernel(struct volume *v, struct boot_info *bi)
{
	struct file f;
	struct elf64 eh;
	struct phdr64 ph[8];
	char *cfg = bi->cmdline;

	bi->magic = BOOT_MAGIC;
	bi->version = BOOT_VERSION;
	memcpy(bi->boot_uuid, v->uuid, 16);
	if (!file_open(v, "/boot/cmdline.txt", &f)) {
		u32 n = MIN(f.size, sizeof bi->cmdline - 1);
		if (file_read(&f, 0, cfg, n))
			fail("the disk could not be read");
		cfg[n] = 0;
		while (n && (cfg[n - 1] == '\n' || cfg[n - 1] == ' '))
			cfg[--n] = 0;
	}
	choose(bi);

	puts_("Loading");
	if (file_open(v, "/boot/windi.krn", &f) || file_read(&f, 0, &eh, sizeof eh))
		fail("/boot/windi.krn could not be read");
	if (memcmp(eh.ident, "\177ELF\2\1", 6) || eh.machine != 62 || eh.phnum > 8)
		fail("/boot/windi.krn is damaged");
	if (file_read(&f, eh.phoff, ph, eh.phnum * sizeof ph[0]))
		fail("/boot/windi.krn could not be read");
	u64 top = KERNEL_BASE;
	for (int i = 0; i < eh.phnum; i++)
		if (ph[i].type == 1 && ph[i].vaddr + ph[i].memsz > top)
			top = ph[i].vaddr + ph[i].memsz;
	bi->kernel_size = ALIGN_UP(top - KERNEL_BASE, 4096ull);
	u8 *mem = fw_alloc(bi->kernel_size, 2 * MB);
	memset(mem, 0, bi->kernel_size);
	bi->kernel_phys = (uintptr_t)mem;
	for (int i = 0; i < eh.phnum; i++)
		if (ph[i].type == 1)
			read_all(&f, ph[i].offset, mem + (u32)(ph[i].vaddr - KERNEL_BASE), ph[i].filesz);

	if (!file_open(v, "/boot/initrd.img", &f)) {               // an installed system has none
		u8 *rd = fw_alloc(ALIGN_UP(f.size, 4096ull), 4096);
		read_all(&f, 0, rd, f.size);
		bi->initrd_phys = (uintptr_t)rd;
		bi->initrd_size = f.size;
	}
	puts_("\n");
	return eh.entry;
}

// The first page tables: the lowest 4 GB at address 0 and at PHYS_BASE, and the kernel at
// KERNEL_BASE. The kernel replaces them with its own as soon as it knows the memory map.
u64 make_page_tables(struct boot_info *bi)
{
	u64 *t = fw_alloc(8 * 4096, 4096);
	memset(t, 0, 8 * 4096);
	u64 a = (uintptr_t)t;
	u64 *pml4 = t, *low = t + 512, *high = t + 1024, *pd = t + 1536, *kpd = t + 512 * 7;
	pml4[0] = (a + 4096) | 3;
	pml4[256] = (a + 4096) | 3;                                // PHYS_BASE
	pml4[511] = (a + 8192) | 3;
	for (u32 i = 0; i < 4; i++)
		low[i] = (a + 4096 * (3 + i)) | 3;
	for (u32 i = 0; i < 2048; i++)
		pd[i] = (u64)i << 21 | 0x83;
	high[510] = (a + 4096 * 7) | 3;                            // KERNEL_BASE
	for (u64 i = 0; i << 21 < bi->kernel_size; i++)
		kpd[i] = (bi->kernel_phys + (i << 21)) | 0x83;
	return a;
}
