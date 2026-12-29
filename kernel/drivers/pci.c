// The PCI bus: finding devices, their registers and their interrupts.
#include "dev.h"

struct pci_dev *pci_devices;
static struct pci_driver *drivers;
static struct { u64 base; u16 seg; u8 first, last; u32 res; } *ecam;
static volatile u8 *ecam_map[256];

static volatile u8 *ecam_at(int bus)
{
	if (!ecam || ecam->seg || bus < ecam->first || bus > ecam->last)
		return NULL;
	if (!ecam_map[bus])
		ecam_map[bus] = ioremap(ecam->base + ((u64)bus << 20), 1 * MB, PTE_UC);
	return ecam_map[bus];
}

u32 pci_read(struct pci_dev *d, int reg, int size)
{
	volatile u8 *m = reg >= 256 ? ecam_at(d->bus) : NULL;     // the old way reaches the first 256 bytes everywhere
	if (reg >= 256) {
		if (!m)
			return ~0u;
		return *(volatile u32 *)(m + (d->slot << 15 | d->fn << 12) + reg);
	}
	outl(0xcf8, 0x80000000 | d->bus << 16 | d->slot << 11 | d->fn << 8 | (reg & 0xfc));
	u32 v = inl(0xcfc) >> (reg & 3) * 8;
	return size == 1 ? v & 0xff : size == 2 ? v & 0xffff : v;
}

void pci_write(struct pci_dev *d, int reg, int size, u32 v)
{
	outl(0xcf8, 0x80000000 | d->bus << 16 | d->slot << 11 | d->fn << 8 | (reg & 0xfc));
	if (size == 4)
		outl(0xcfc, v);
	else if (size == 2)
		outw(0xcfc + (reg & 2), v);
	else
		outb(0xcfc + (reg & 3), v);
}

int pci_cap(struct pci_dev *d, int id, int after)
{
	if (!(pci_read(d, 6, 2) & 0x10))
		return 0;
	int at = after ? pci_read(d, after + 1, 1) : pci_read(d, 0x34, 1);
	for (int i = 0; i < 48 && at >= 0x40; i++) {
		at &= 0xfc;
		if (pci_read(d, at, 1) == (u32)id)
			return at;
		at = pci_read(d, at + 1, 1);
	}
	return 0;
}

u64 pci_bar(struct pci_dev *d, int n, u64 *size, bool *io)
{
	int reg = 0x10 + n * 4;
	u32 lo = pci_read(d, reg, 4), hi = 0, cmd = pci_read(d, 4, 2);
	bool wide = !(lo & 1) && (lo & 6) == 4;
	if (io)
		*io = lo & 1;
	pci_write(d, 4, 2, cmd & ~3u);                    // it must not answer while its size is asked for
	pci_write(d, reg, 4, ~0u);
	u64 mask = pci_read(d, reg, 4);
	pci_write(d, reg, 4, lo);
	if (wide) {
		hi = pci_read(d, reg + 4, 4);
		pci_write(d, reg + 4, 4, ~0u);
		mask |= (u64)pci_read(d, reg + 4, 4) << 32;
		pci_write(d, reg + 4, 4, hi);
	} else {
		mask |= 0xffffffff00000000ull;
	}
	pci_write(d, 4, 2, cmd);
	mask &= lo & 1 ? ~3ull : ~15ull;
	if (size)
		*size = lo & 1 ? (-mask & 0xffff) : -mask;
	return lo & 1 ? lo & ~3u : (lo & ~15u) | (u64)hi << 32;
}

void *pci_map_bar(struct pci_dev *d, int n, u64 *size)
{
	u64 len;
	bool io;
	u64 a = pci_bar(d, n, &len, &io);
	if (size)
		*size = len;
	if (io || !a || !len || len > 1 * GB)
		return NULL;
	return ioremap(a, len, PTE_UC);
}

void pci_enable(struct pci_dev *d) { pci_write(d, 4, 2, (pci_read(d, 4, 2) & ~0x400u) | 7); }

int pci_irq(struct pci_dev *d, irq_fn fn, void *arg)
{
	int cap, vec;
	if (cmdline_has("nomsi") || cmdline_has("safe"))
		return -ENODEV;
	if ((cap = pci_cap(d, 0x11, 0))) {                // MSI-X
		u32 tab = pci_read(d, cap + 4, 4);
		volatile u32 *t = pci_map_bar(d, tab & 7, NULL);
		if (t && (vec = irq_vector(fn, arg)) > 0) {
			t += (tab & ~7u) / 4;
			u32 n = (pci_read(d, cap + 2, 2) & 0x7ff) + 1;
			for (u32 i = 0; i < n; i++)
				t[i * 4 + 3] = 1;
			t[0] = msi_address();
			t[1] = 0;
			t[2] = vec;
			t[3] = 0;
			pci_write(d, cap + 2, 2, (pci_read(d, cap + 2, 2) & ~0x4000u) | 0x8000);
			pci_write(d, 4, 2, pci_read(d, 4, 2) | 0x400);
			return vec;
		}
	}
	if ((cap = pci_cap(d, 5, 0)) && (vec = irq_vector(fn, arg)) > 0) {
		u32 ctl = pci_read(d, cap + 2, 2);
		pci_write(d, cap + 4, 4, msi_address());
		if (ctl & 0x80) {
			pci_write(d, cap + 8, 4, 0);
			pci_write(d, cap + 12, 2, vec);
		} else {
			pci_write(d, cap + 8, 2, vec);
		}
		pci_write(d, cap + 2, 2, (ctl & ~0x70u) | 1);
		pci_write(d, 4, 2, pci_read(d, 4, 2) | 0x400);
		return vec;
	}
	return -ENODEV;
}

static void scan_bus(int bus);

static void add_fn(int bus, int slot, int fn)
{
	struct pci_dev t = { .bus = bus, .slot = slot, .fn = fn }, **p = &pci_devices;
	u32 id = pci_read(&t, 0, 4);
	if ((id & 0xffff) == 0xffff || !(id & 0xffff))
		return;
	struct pci_dev *d = kmalloc(sizeof *d);
	if (!d)
		return;
	*d = t;
	d->vendor = id;
	d->device = id >> 16;
	u32 c = pci_read(d, 8, 4);
	d->rev = c;
	d->prog = c >> 8;
	d->subclass = c >> 16;
	d->class = c >> 24;
	d->irq = pci_read(d, 0x3c, 1);
	while (*p)
		p = &(*p)->next;
	*p = d;
	if (d->class == 6 && d->subclass == 4) {
		int sec = pci_read(d, 0x19, 1);
		if (sec > bus)
			scan_bus(sec);
	}
}

static void scan_bus(int bus)
{
	for (int s = 0; s < 32; s++) {
		struct pci_dev t = { .bus = bus, .slot = s };
		if (pci_read(&t, 0, 2) == 0xffff)
			continue;
		int n = pci_read(&t, 0xe, 1) & 0x80 ? 8 : 1;
		for (int f = 0; f < n; f++)
			add_fn(bus, s, f);
	}
}

void pci_register(struct pci_driver *drv)
{
	drv->next = drivers;
	drivers = drv;
}

void pci_init(void)
{
	u8 *m = acpi_table("MCFG");
	u32 len;
	if (m) {
		memcpy(&len, m + 4, 4);
		if (len >= 60)
			ecam = (void *)(m + 44);
	}
	struct pci_dev host = { 0 };
	if (pci_read(&host, 0xe, 1) & 0x80) {             // several host bridges, each with a bus of its own
		for (int f = 0; f < 8; f++) {
			host.fn = f;
			if (pci_read(&host, 0, 2) != 0xffff)
				scan_bus(f);
		}
	} else {
		scan_bus(0);
	}
	extern void ahci_register(void), nvme_register(void), virtio_blk_register(void), xhci_register(void), ide_register(void), display_register(void);
	ahci_register();
	nvme_register();
	virtio_blk_register();
	ide_register();
	xhci_register();
	display_register();
}

void pci_probe(void)
{
	for (struct pci_dev *d = pci_devices; d; d = d->next) {
		for (struct pci_driver *v = drivers; v && !d->driver; v = v->next) {
			if (!v->match(d))
				continue;
			d->driver = v;
			int e = v->probe(d);
			if (e) {
				kprintf("%s at %02x:%02x.%x: does not work (%d)\n", v->name, d->bus, d->slot, d->fn, e);
				d->driver = NULL;
			}
		}
	}
}
