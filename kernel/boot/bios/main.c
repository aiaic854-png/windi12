// BIOS side of the boot loader: disks through INT 13h, screen through VBE, memory map
// through INT 15h E820.
#include "../common/loader.h"

struct bregs { u32 eax, ebx, ecx, edx, esi, edi, ebp, ds, es, flags; };
void bios_call(int number, struct bregs *r);
void start_kernel(u32 cr3, u32 entry_low, u32 entry_high, u32 boot_info) NORETURN;
extern u32 boot_drive;

#define BOUNCE 0x60000u                       // 64 KB below 1 MB that the BIOS can reach
#define BOUNCE_SIZE 0x10000u

static struct boot_info info;
static u32 sector_size = 512;

static inline void outb(u16 p, u8 v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static inline u8 inb(u16 p) { u8 v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(p)); return v; }

static bool serial;
static void serial_init(void)
{
	outb(0x3f8 + 3, 0x80);
	outb(0x3f8, 1);
	outb(0x3f8 + 1, 0);
	outb(0x3f8 + 3, 3);
	outb(0x3f8 + 2, 7);
	outb(0x3f8 + 4, 3);
	outb(0x3f8 + 7, 0x5a);
	serial = inb(0x3f8 + 7) == 0x5a;
}

void fw_putc(char c)
{
	struct bregs r = { .eax = 0x0e00 | (u8)c, .ebx = 7 };
	bios_call(0x10, &r);
	if (serial) {
		for (int i = 0; i < 100000 && !(inb(0x3f8 + 5) & 0x20); i++)
			;
		outb(0x3f8, c);
	}
}

static u32 ticks(void) { return *(volatile u32 *)0x46c; }

int fw_getkey(int ms)
{
	u32 end = ticks() + ms / 55 + 1;
	for (;;) {
		struct bregs r = { .eax = 0x0100 };
		bios_call(0x16, &r);
		if (!(r.flags & 0x40)) {
			r = (struct bregs){ .eax = 0 };
			bios_call(0x16, &r);
			return r.eax & 0xff;
		}
		if (serial && inb(0x3f8 + 5) & 1)
			return inb(0x3f8);
		if ((i32)(ticks() - end) >= 0)
			return -1;
	}
}

void fw_halt(void)
{
	for (;;)
		__asm__ volatile("cli; hlt");
}

// ---- memory -----------------------------------------------------------------------------

static void add_region(u64 base, u64 len, u32 type)
{
	if (len && info.mem_count < ARRAY_LEN(info.mem))
		info.mem[info.mem_count++] = (struct boot_mem){ base, len, type, 0 };
}

static void read_memory_map(void)
{
	struct { u64 base, len; u32 type, attr; } PACKED *e = (void *)BOUNCE;
	struct bregs r = { 0 };
	do {
		e->attr = 1;
		r.eax = 0xe820;
		r.edx = 0x534d4150;
		r.ecx = 24;
		r.es = BOUNCE >> 4;
		r.edi = 0;
		bios_call(0x15, &r);
		if (r.flags & 1 || r.eax != 0x534d4150)
			break;
		if (e->attr & 1)
			add_region(e->base, e->len, e->type == 1 ? BOOT_MEM_USABLE : e->type == 3 ? BOOT_MEM_ACPI :
			                            e->type == 4 ? BOOT_MEM_NVS : BOOT_MEM_RESERVED);
	} while (r.ebx);
	if (!info.mem_count)
		fail("this BIOS does not say how much memory there is");
}

// takes memory from the top of the highest fitting piece below 4 GB
void *fw_alloc(u64 size, u64 align)
{
	u64 best = 0;
	int which = -1;
	size = ALIGN_UP(size, 4096ull);
	for (u32 i = 0; i < info.mem_count; i++) {
		struct boot_mem *m = &info.mem[i];
		if (m->type != BOOT_MEM_USABLE)
			continue;
		u64 lo = MAX(ALIGN_UP(m->base, 4096ull), 1 * MB), hi = MIN(m->base + m->len, 0xfffff000ull);
		if (hi <= lo || hi - lo < size)
			continue;
		u64 at = ALIGN_DOWN(hi - size, align);
		if (at >= lo && at > best) {
			best = at;
			which = i;
		}
	}
	if (which < 0)
		fail("there is not enough memory");
	struct boot_mem m = info.mem[which];
	info.mem[which].len = best - m.base;
	add_region(best, size, BOOT_MEM_LOADER);
	add_region(best + size, m.base + m.len - best - size, BOOT_MEM_USABLE);
	return (void *)(uintptr_t)best;
}

// ---- disk -------------------------------------------------------------------------------

struct dap { u8 size, zero; u16 count, off, seg; u64 lba; } PACKED;

static int read_sectors(u64 lba, u32 count)
{
	struct dap *d = (void *)0x7a00;           // free: the first stage was here
	for (int tries = 0; tries < 4; tries++) {
		*d = (struct dap){ 16, 0, count, 0, BOUNCE >> 4, lba };
		struct bregs r = { .eax = 0x4200, .edx = boot_drive & 0xff, .esi = 0x7a00 };
		bios_call(0x13, &r);
		if (!(r.flags & 1))
			return 0;
		r = (struct bregs){ .eax = 0, .edx = boot_drive & 0xff };
		bios_call(0x13, &r);
	}
	return -1;
}

static int bios_read(struct disk *d, u64 off, void *buf, u32 len)
{
	u8 *p = buf;
	u32 shift = sector_size == 2048 ? 11 : 9;
	(void)d;
	while (len) {
		u32 skip = off & (sector_size - 1);
		u32 part = MIN(len, BOUNCE_SIZE / 2 - skip);           // 32 KB: every BIOS can do that
		if (read_sectors(off >> shift, (skip + part + sector_size - 1) >> shift))
			return -1;
		memcpy(p, (u8 *)BOUNCE + skip, part);
		p += part;
		off += part;
		len -= part;
	}
	return 0;
}

static void find_sector_size(void)
{
	u16 *p = (void *)0x7a00;
	memset(p, 0, 32);
	p[0] = 30;
	struct bregs r = { .eax = 0x4800, .edx = boot_drive & 0xff, .esi = 0x7a00 };
	bios_call(0x13, &r);
	if (!(r.flags & 1) && p[12] == 2048)
		sector_size = 2048;
}

// ---- screen -----------------------------------------------------------------------------

struct vbe_mode {
	u16 attr; u8 win[2]; u16 gran, winsize, seg[2]; u32 winfunc; u16 pitch;
	u16 width, height; u8 cw, ch, planes, bpp, banks, model, bank_size, pages, res0;
	u8 rs, rp, gs, gp, bs, bp, xs, xp, direct;
	u32 fb, off; u16 offsize;
	u16 lin_pitch; u8 bpages, lpages, lrs, lrp, lgs, lgp, lbs, lbp, lxs, lxp;
} PACKED;

static void set_screen(void)
{
	u8 *vi = (void *)BOUNCE;
	struct vbe_mode *m = (void *)(BOUNCE + 0x400), best = { 0 };
	u32 want_w = 0, want_h = 0, best_score = 0, best_mode = 0;

	struct bregs r = { .eax = 0x4f15, .ebx = 1, .es = (BOUNCE + 0x800) >> 4 };   // what the monitor likes
	bios_call(0x10, &r);
	u8 *edid = (u8 *)BOUNCE + 0x800;
	if ((r.eax & 0xffff) == 0x4f && edid[1] == 0xff) {
		want_w = edid[54 + 2] | (edid[54 + 4] & 0xf0) << 4;
		want_h = edid[54 + 5] | (edid[54 + 7] & 0xf0) << 4;
	}
	memcpy(vi, "VBE2", 4);
	r = (struct bregs){ .eax = 0x4f00, .es = BOUNCE >> 4 };
	bios_call(0x10, &r);
	if ((r.eax & 0xffff) != 0x4f)
		return;
	u32 ptr = *(u32 *)(vi + 14);
	u16 *list = (u16 *)(((ptr >> 16) << 4) + (ptr & 0xffff));
	static u16 modes[256];                                 // the list may be inside the buffer
	int n = 0;
	while (n < 255 && list[n] != 0xffff) {
		modes[n] = list[n];
		n++;
	}
	for (int i = 0; i < n; i++) {
		r = (struct bregs){ .eax = 0x4f01, .ecx = modes[i], .es = (BOUNCE + 0x400) >> 4 };
		bios_call(0x10, &r);
		if ((r.eax & 0xffff) != 0x4f || (m->attr & 0x91) != 0x91 || m->model != 6 || m->bpp != 32 || !m->fb)
			continue;
		u32 score = m->width == want_w && m->height == want_h ? 100 :
		            m->width == 1280 && m->height == 800 ? 60 : m->width == 1280 && m->height == 720 ? 50 :
		            m->width == 1024 && m->height == 768 ? 40 : m->width <= 1920 && m->width >= 640 ? 10 : 1;
		if (score > best_score) {
			best_score = score;
			best_mode = modes[i];
			best = *m;
		}
	}
	if (!best_score)
		return;
	r = (struct bregs){ .eax = 0x4f02, .ebx = best_mode | 0x4000 };
	bios_call(0x10, &r);
	if ((r.eax & 0xffff) != 0x4f)
		return;
	bool v3 = *(u16 *)(vi + 4) >= 0x300 && best.lin_pitch;
	info.fb = (struct boot_fb){
		.addr = best.fb, .width = best.width, .height = best.height, .bpp = 32,
		.pitch = v3 ? best.lin_pitch : best.pitch,
		.red_pos = v3 ? best.lrp : best.rp, .red_size = v3 ? best.lrs : best.rs,
		.green_pos = v3 ? best.lgp : best.gp, .green_size = v3 ? best.lgs : best.gs,
		.blue_pos = v3 ? best.lbp : best.bp, .blue_size = v3 ? best.lbs : best.bs,
	};
}

static u64 find_rsdp(void)
{
	u32 ebda = *(u16 *)0x40e << 4;
	for (int pass = 0; pass < 2; pass++) {
		u32 from = pass ? 0xe0000 : ebda, to = pass ? 0x100000 : ebda + 1024;
		if (from < 0x80000)
			continue;
		for (u32 a = from; a < to; a += 16) {
			u8 sum = 0;
			if (memcmp((void *)a, "RSD PTR ", 8))
				continue;
			for (int i = 0; i < 20; i++)
				sum += ((u8 *)a)[i];
			if (!sum)
				return a;
		}
	}
	return 0;
}

static bool is_64bit(void)
{
	u32 a = 0x80000000, b, c, d;
	__asm__("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
	if (a < 0x80000001)
		return false;
	a = 0x80000001;
	__asm__("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
	return d & 1u << 29;
}

void bios_main(void)
{
	static struct disk disk = { .read = bios_read };
	static struct volume vol;

	serial_init();
	info.firmware = BOOT_FW_BIOS;
	if (!is_64bit())
		fail("this computer has a 32-bit processor");
	read_memory_map();
	find_sector_size();
	if (find_kernel_volume(&disk, &vol))
		fail("there is no /boot/windi.krn on this disk");
	u64 entry = load_kernel(&vol, &info);
	info.rsdp = find_rsdp();
	set_screen();
	u32 cr3 = make_page_tables(&info);
	struct boot_info *bi = fw_alloc(sizeof info, 4096);
	*bi = info;
	start_kernel(cr3, entry, entry >> 32, (uintptr_t)bi);
}
