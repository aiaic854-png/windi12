// UEFI side of the boot loader. Only the parts of the UEFI interface that are used here are
// described; see the UEFI specification for the rest.
#include "../common/loader.h"

typedef u64 efi_status;
typedef void *efi_handle;
struct efi_guid { u32 a; u16 b, c; u8 d[8]; };
struct efi_text_out { void *reset; efi_status (*output)(struct efi_text_out *, const u16 *); };
struct efi_key { u16 scan, ch; };
struct efi_text_in { void *reset; efi_status (*read_key)(struct efi_text_in *, struct efi_key *); };
struct efi_mem { u32 type, pad; u64 phys, virt, pages, attr; };
struct efi_boot {
	u8 hdr[24];
	void *raise_tpl, *restore_tpl;
	efi_status (*alloc_pages)(int how, int type, u64 pages, u64 *addr);
	void *free_pages;
	efi_status (*get_memory_map)(u64 *size, void *map, u64 *key, u64 *entry, u32 *version);
	void *alloc_pool, *free_pool, *create_event, *set_timer, *wait_event, *signal_event, *close_event, *check_event;
	void *install_protocol, *reinstall_protocol, *uninstall_protocol;
	efi_status (*handle_protocol)(efi_handle, const struct efi_guid *, void **);
	void *reserved, *register_notify;
	efi_status (*locate_handle)(int how, const struct efi_guid *, void *key, u64 *size, efi_handle *);
	void *locate_device_path, *install_table, *load_image, *start_image, *exit, *unload_image;
	efi_status (*exit_boot_services)(efi_handle, u64 key);
	void *get_count;
	efi_status (*stall)(u64 us);
	efi_status (*set_watchdog)(u64 seconds, u64 code, u64 size, void *data);
	void *connect, *disconnect, *open_protocol, *close_protocol, *open_info, *protocols_per_handle, *locate_buffer;
	efi_status (*locate_protocol)(const struct efi_guid *, void *key, void **);
};
struct efi_table { struct efi_guid guid; void *table; };
struct efi_system {
	u8 hdr[24];
	void *vendor;
	u32 revision, pad;
	efi_handle in_handle;
	struct efi_text_in *in;
	efi_handle out_handle;
	struct efi_text_out *out;
	efi_handle err_handle;
	void *err, *runtime;
	struct efi_boot *boot;
	u64 table_count;
	struct efi_table *tables;
};
struct efi_media { u32 id; u8 removable, present, partition, read_only, cache, pad[3]; u32 block_size, align; u64 last; };
struct efi_block { u64 revision; struct efi_media *media; void *reset; efi_status (*read)(struct efi_block *, u32 id, u64 lba, u64 size, void *); };
struct efi_gop_info { u32 version, width, height, format, mask[4], stride; };
struct efi_gop_mode { u32 count, current; struct efi_gop_info *info; u64 info_size, fb, fb_size; };
struct efi_gop {
	efi_status (*query)(struct efi_gop *, u32 mode, u64 *size, struct efi_gop_info **);
	efi_status (*set)(struct efi_gop *, u32 mode);
	void *blt;
	struct efi_gop_mode *mode;
};
struct efi_loaded_image { u32 revision, pad; efi_handle parent; void *system; efi_handle device; };

static const struct efi_guid
	block_guid = { 0x964e5b21, 0x6459, 0x11d2, { 0x8e, 0x39, 0, 0xa0, 0xc9, 0x69, 0x72, 0x3b } },
	gop_guid = { 0x9042a9de, 0x23dc, 0x4a38, { 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a } },
	image_guid = { 0x5b1b31a1, 0x9562, 0x11d2, { 0x8e, 0x3f, 0, 0xa0, 0xc9, 0x69, 0x72, 0x3b } },
	path_guid = { 0x09576e91, 0x6d3f, 0x11d2, { 0x8e, 0x39, 0, 0xa0, 0xc9, 0x69, 0x72, 0x3b } },
	acpi2_guid = { 0x8868e871, 0xe4f1, 0x11d3, { 0xbc, 0x22, 0, 0x80, 0xc7, 0x3c, 0x88, 0x81 } },
	acpi1_guid = { 0xeb9d2d30, 0x2d88, 0x11d3, { 0x9a, 0x16, 0, 0x90, 0x27, 0x3f, 0xc1, 0x4d } };

#define BOUNCE_SIZE (1 * MB)

static struct efi_system *sys;
static struct boot_info info;
static u8 *bounce;

void fw_putc(char c)
{
	u16 s[2] = { (u8)c, 0 };
	sys->out->output(sys->out, s);
}

int fw_getkey(int ms)
{
	for (; ms > 0; ms -= 10) {
		struct efi_key k;
		if (!sys->in->read_key(sys->in, &k))
			return k.ch ? k.ch : 1;
		sys->boot->stall(10000);
	}
	return -1;
}

void fw_halt(void)
{
	for (;;)
		sys->boot->stall(1000000);
}

void *fw_alloc(u64 size, u64 align)
{
	u64 a = 0xffffffff, pages = DIV_UP(size, 4096) + (align > 4096 ? align / 4096 : 0);
	if (sys->boot->alloc_pages(1, 2, pages, &a))                // at most this address, loader data
		fail("there is not enough memory");
	return (void *)ALIGN_UP(a, align);
}

static int uefi_read(struct disk *d, u64 off, void *buf, u32 len)
{
	static struct efi_block *last;
	efi_handle h = (efi_handle)d->size;                         // the handle travels in "size"
	struct efi_block *b;
	u8 *p = buf;
	if (sys->boot->handle_protocol(h, &block_guid, (void **)&b))
		return -1;
	last = b;
	u32 bs = b->media->block_size;
	while (len) {
		u32 skip = off % bs, part = MIN(len, (u32)BOUNCE_SIZE - skip);
		u64 total = ALIGN_UP((u64)skip + part, (u64)bs);
		if (total > BOUNCE_SIZE) {
			total = ALIGN_DOWN((u64)BOUNCE_SIZE, (u64)bs);
			part = total - skip;
		}
		if (last->read(last, last->media->id, off / bs, total, bounce))
			return -1;
		memcpy(p, bounce + skip, part);
		p += part;
		off += part;
		len -= part;
	}
	return 0;
}

// is the disk "h" the one this loader came from? Its device path is the start of ours.
static bool is_boot_disk(efi_handle h, const u8 *mine)
{
	const u8 *p;
	if (!mine || sys->boot->handle_protocol(h, &path_guid, (void **)&p))
		return false;
	while (p[0] != 0x7f) {
		u32 n = p[2] | p[3] << 8;
		if (n < 4 || memcmp(p, mine, n))
			return false;
		p += n;
		mine += n;
	}
	return true;
}

static bool find_volume(efi_handle image, struct disk *disk, struct volume *vol)
{
	static efi_handle list[256];
	u64 size = sizeof list;
	struct efi_loaded_image *li;
	const u8 *mine = 0;
	if (!sys->boot->handle_protocol(image, &image_guid, (void **)&li))
		sys->boot->handle_protocol(li->device, &path_guid, (void **)&mine);
	if (sys->boot->locate_handle(2, &block_guid, 0, &size, list))
		return false;
	for (int pass = 0; pass < 2; pass++) {
		for (u64 i = 0; i < size / sizeof list[0]; i++) {
			struct efi_block *b;
			if (sys->boot->handle_protocol(list[i], &block_guid, (void **)&b))
				continue;
			if (!b->media->present || b->media->partition || is_boot_disk(list[i], mine) != (pass == 0))
				continue;
			*disk = (struct disk){ .id = i, .size = (u64)list[i], .read = uefi_read };
			if (!find_kernel_volume(disk, vol))
				return true;
		}
	}
	return false;
}

static u8 mask_pos(u32 m) { return m ? __builtin_ctz(m) : 0; }
static u8 mask_size(u32 m) { return __builtin_popcount(m); }

static void get_screen(void)
{
	struct efi_gop *g;
	if (sys->boot->locate_protocol(&gop_guid, 0, (void **)&g) || !g->mode || !g->mode->fb)
		return;
	struct efi_gop_info *i = g->mode->info;
	u32 r = 0xff, gr = 0xff00, b = 0xff0000;
	if (i->format == 1) {
		r = 0xff0000;
		b = 0xff;
	} else if (i->format == 2) {
		r = i->mask[0];
		gr = i->mask[1];
		b = i->mask[2];
	} else if (i->format > 2) {
		return;                                            // no memory to draw in
	}
	info.fb = (struct boot_fb){
		.addr = g->mode->fb, .width = i->width, .height = i->height, .pitch = i->stride * 4, .bpp = 32,
		.red_pos = mask_pos(r), .red_size = mask_size(r), .green_pos = mask_pos(gr), .green_size = mask_size(gr),
		.blue_pos = mask_pos(b), .blue_size = mask_size(b),
	};
}

static void convert_memory_map(const u8 *map, u64 size, u64 entry)
{
	info.mem_count = 0;
	for (u64 at = 0; at < size; at += entry) {
		const struct efi_mem *m = (const void *)(map + at);
		u32 t = BOOT_MEM_RESERVED;
		if (m->type == 7 || m->type == 1 || m->type == 3 || m->type == 4)
			t = BOOT_MEM_USABLE;
		else if (m->type == 2)
			t = BOOT_MEM_LOADER;
		else if (m->type == 9)
			t = BOOT_MEM_ACPI;
		else if (m->type == 10)
			t = BOOT_MEM_NVS;
		struct boot_mem *last = info.mem_count ? &info.mem[info.mem_count - 1] : 0;
		if (last && last->type == t && last->base + last->len == m->phys)
			last->len += m->pages * 4096;
		else if (info.mem_count < ARRAY_LEN(info.mem))
			info.mem[info.mem_count++] = (struct boot_mem){ m->phys, m->pages * 4096, t, 0 };
	}
}

efi_status efi_main(efi_handle image, struct efi_system *system)
{
	static struct disk disk;
	static struct volume vol;
	static u8 map[65536];
	sys = system;
	sys->boot->set_watchdog(0, 0, 0, 0);
	bounce = fw_alloc(BOUNCE_SIZE, 4096);
	info.firmware = BOOT_FW_UEFI;
	if (!find_volume(image, &disk, &vol))
		fail("there is no /boot/windi.krn on any disk");
	u64 entry = load_kernel(&vol, &info);
	for (u64 i = 0; i < sys->table_count; i++) {
		if (!memcmp(&sys->tables[i].guid, &acpi2_guid, 16))
			info.rsdp = (u64)sys->tables[i].table;
		else if (!memcmp(&sys->tables[i].guid, &acpi1_guid, 16) && !info.rsdp)
			info.rsdp = (u64)sys->tables[i].table;
	}
	get_screen();
	u64 cr4;
	__asm__("mov %%cr4, %0" : "=r"(cr4));
	if (cr4 & 1 << 12)
		fail("this computer starts with 5-level page tables, which this version can't use yet");
	u64 cr3 = make_page_tables(&info);
	struct boot_info *bi = fw_alloc(sizeof info, 4096);
	u8 *hop = fw_alloc(4096, 4096);                             // code that is still there after the switch
	memcpy(hop, "\xfa\x0f\x22\xda\xff\xe6", 6);                 // cli; mov %rdx,%cr3; jmp *%rsi

	for (int tries = 0;; tries++) {
		u64 size = sizeof map, key, esize;
		u32 ver;
		if (tries > 8 || sys->boot->get_memory_map(&size, map, &key, &esize, &ver))
			fail("the firmware does not hand over the memory");
		if (!sys->boot->exit_boot_services(image, key)) {
			convert_memory_map(map, size, esize);
			break;
		}
	}
	*bi = info;
	__asm__ volatile("jmp *%0" : : "r"(hop), "D"((u64)bi + PHYS_BASE), "S"(entry), "d"(cr3));
	__builtin_unreachable();
}
