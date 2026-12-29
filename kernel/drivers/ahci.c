// SATA disks behind an AHCI controller, which is what nearly every PC since 2008 has.
#include "dev.h"
#include "sched.h"

enum { CAP = 0, GHC = 4, IS = 8, PI = 0xc, BOHC = 0x28 };
enum { CLB = 0, CLBU = 4, FB = 8, FBU = 0xc, PIS = 0x10, PIE = 0x14, CMD = 0x18, TFD = 0x20, SIG = 0x24, SSTS = 0x28, SCTL = 0x2c, SERR = 0x30, CI = 0x38 };
#define SLOTS 32

struct cmd_head { u16 flags, prdtl; u32 prdbc, ctba, ctbau, res[4]; } PACKED;
struct prd { u32 dba, dbau, res, dbc; } PACKED;
struct cmd_table { u8 cfis[64], acmd[16], res[48]; struct prd prd[BIO_SEGS + 1]; } PACKED;     // 672 bytes

struct port {
	volatile u8 *r;
	struct hba *hba;
	int no;
	struct cmd_head *heads;
	struct cmd_table *tables[SLOTS];
	struct bio *bios[SLOTS];
	u32 busy;                                         // slots in use
	int nslots;
	bool lba48;
	struct blockdev dev;
};
struct hba { volatile u8 *r; struct port *ports[32]; int nslots; bool a64; struct timer poll; bool polling; };

static u32 rd(volatile u8 *r, int o) { return mmio32(r + o); }
static void wr(volatile u8 *r, int o, u32 v) { mmio_write32(r + o, v); }

static bool wait_clear(volatile u8 *r, int o, u32 bits, int ms)
{
	for (int i = 0; i < ms * 10; i++) {
		if (!(rd(r, o) & bits))
			return true;
		udelay(100);
	}
	return false;
}

static void port_stop(struct port *p)
{
	wr(p->r, CMD, rd(p->r, CMD) & ~1u);
	wait_clear(p->r, CMD, 1 << 15, 500);
	wr(p->r, CMD, rd(p->r, CMD) & ~0x10u);
	wait_clear(p->r, CMD, 1 << 14, 500);
}

static void port_start(struct port *p)
{
	wait_clear(p->r, CMD, 1 << 15, 500);
	wr(p->r, CMD, rd(p->r, CMD) | 0x10);
	wr(p->r, CMD, rd(p->r, CMD) | 1);
}

static bool port_reset(struct port *p)
{
	port_stop(p);
	wr(p->r, SCTL, (rd(p->r, SCTL) & ~0xfu) | 1);
	udelay(1500);
	wr(p->r, SCTL, rd(p->r, SCTL) & ~0xfu);
	bool there = false;
	for (int i = 0; i < 1000 && !there; i++) {
		there = (rd(p->r, SSTS) & 0xf) == 3;
		if (!there)
			udelay(100);
	}
	wr(p->r, SERR, ~0u);
	if (!there)
		return false;
	bool ready = wait_clear(p->r, TFD, 0x88, 5000);
	port_start(p);
	return ready;
}

static void fill(struct port *p, int slot, u8 cmd, u64 lba, u32 sectors, bool write, const struct bio *b, u64 buf, u32 len)
{
	struct cmd_table *t = p->tables[slot];
	struct cmd_head *h = &p->heads[slot];
	memset(t->cfis, 0, 64);
	t->cfis[0] = 0x27;
	t->cfis[1] = 0x80;
	t->cfis[2] = cmd;
	t->cfis[4] = lba, t->cfis[5] = lba >> 8, t->cfis[6] = lba >> 16;
	t->cfis[7] = 0x40;
	t->cfis[8] = lba >> 24, t->cfis[9] = lba >> 32, t->cfis[10] = lba >> 40;
	t->cfis[12] = sectors, t->cfis[13] = sectors >> 8;
	int n = 0;
	if (b)
		for (; n < b->nseg; n++)
			t->prd[n] = (struct prd){ b->seg[n].phys, b->seg[n].phys >> 32, 0, b->seg[n].len - 1 };
	else if (len)
		t->prd[n++] = (struct prd){ buf, buf >> 32, 0, len - 1 };
	h->flags = 5 | (write ? 1 << 6 : 0) | 1 << 10;
	h->prdtl = n;
	h->prdbc = 0;
}

static int ahci_issue(struct blockdev *d, struct bio *b)
{
	struct port *p = d->priv;
	if (b->op == BIO_FLUSH && p->busy)                // a flush runs alone
		return -EBUSY;
	for (int s = 0; s < p->nslots; s++) {
		if (p->busy >> s & 1) {
			if (p->bios[s] && p->bios[s]->op == BIO_FLUSH)
				return -EBUSY;
			continue;
		}
		p->busy |= 1u << s;
		p->bios[s] = b;
		if (b->op == BIO_FLUSH)
			fill(p, s, p->lba48 ? 0xea : 0xe7, 0, 0, false, NULL, 0, 0);
		else
			fill(p, s, b->op == BIO_WRITE ? 0x35 : 0x25, b->sector, b->bytes / 512, b->op == BIO_WRITE, b, 0, 0);
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		wr(p->r, CI, 1u << s);
		return 0;
	}
	return -EBUSY;
}

static void port_irq(struct port *p)
{
	u32 is = rd(p->r, PIS);
	wr(p->r, PIS, is);
	bool error = is & 0x7dc00000 || rd(p->r, TFD) & 1;
	u32 left = rd(p->r, CI), done = p->busy & ~left;
	if (error && p->busy) {
		u32 failed = rd(p->r, CMD) >> 8 & 31;
		kdebug("%s: error, status %x, serr %x, slot %u\n", p->dev.name, rd(p->r, TFD), rd(p->r, SERR), failed);
		done = p->busy;                           // everything that was not finished starts over
		u32 again = left;
		port_stop(p);
		wr(p->r, SERR, ~0u);
		if (rd(p->r, TFD) & 0x88 || (rd(p->r, SSTS) & 15) != 3) {
			if (!port_reset(p) && (rd(p->r, SSTS) & 15) != 3)
				p->dev.gone = true;
		} else {
			port_start(p);
		}
		p->busy = 0;
		for (int s = 0; s < p->nslots; s++) {
			struct bio *b = p->bios[s];
			p->bios[s] = NULL;
			if (b && done >> s & 1) {
				if (again >> s & 1 && s != (int)failed)
					b->tries--;       // not its fault
				bio_done(b, again >> s & 1 ? -EIO : 0);
			}
		}
		return;
	}
	for (int s = 0; done; s++, done >>= 1) {
		if (!(done & 1))
			continue;
		struct bio *b = p->bios[s];
		p->bios[s] = NULL;
		p->busy &= ~(1u << s);
		if (b)
			bio_done(b, 0);
	}
}

static void hba_irq(void *arg)
{
	struct hba *h = arg;
	u32 is = rd(h->r, IS);
	wr(h->r, IS, is);
	for (int i = 0; i < 32; i++)
		if (h->ports[i] && (is >> i & 1 || h->polling))
			port_irq(h->ports[i]);
}

static void hba_poll(struct timer *t)
{
	struct hba *h = container_of(t, struct hba, poll);
	hba_irq(h);
	timer_start(t, now_ns() + 1 * MSEC);
}

static void ahci_timeout(struct blockdev *d)
{
	struct port *p = d->priv;
	port_irq(p);                                      // maybe only the interrupt got lost
	if (!p->busy)
		return;
	bool ok = port_reset(p);
	u32 busy = p->busy;
	p->busy = 0;
	if (!ok)
		d->gone = true;
	for (int s = 0; s < p->nslots; s++) {
		struct bio *b = p->bios[s];
		p->bios[s] = NULL;
		if (b && busy >> s & 1)
			bio_done(b, -EIO);
	}
}

static int identify(struct port *p, u16 *id)
{
	fill(p, 0, 0xec, 0, 0, false, NULL, virt_to_phys(id), 512);
	wr(p->r, CI, 1);
	for (int i = 0; i < 50000; i++) {
		if (!(rd(p->r, CI) & 1))
			return rd(p->r, TFD) & 1 ? -EIO : 0;
		if (rd(p->r, PIS) & 1 << 30)
			return -EIO;
		udelay(100);
	}
	return -ETIMEDOUT;
}

void ata_string(char *out, const u16 *id, int words)
{
	for (int i = 0; i < words; i++) {
		out[i * 2] = id[i] >> 8;
		out[i * 2 + 1] = id[i];
	}
	int n = words * 2;
	while (n && (out[n - 1] == ' ' || !out[n - 1]))
		n--;
	out[n] = 0;
}

int ata_letter;

static void port_probe(struct hba *h, int no)
{
	volatile u8 *r = h->r + 0x100 + no * 0x80;
	u8 *mem = NULL;
	struct port *p = kzalloc(sizeof *p);
	if (!p)
		return;
	p->r = r;
	p->hba = h;
	p->no = no;
	p->nslots = h->nslots;
	p->dev.name[0] = 0;
	port_stop(p);
	struct page *pg = page_alloc(3, GFP_ZERO);        // 1 KB list, 256 bytes for replies, 32 tables of 896 bytes
	if (!pg)
		goto fail;
	mem = page_virt(pg);
	p->heads = (void *)mem;
	for (int s = 0; s < SLOTS; s++) {
		p->tables[s] = (void *)(mem + 2048 + s * 896);
		u64 a = virt_to_phys(p->tables[s]);
		p->heads[s].ctba = a;
		p->heads[s].ctbau = a >> 32;
	}
	u64 a = virt_to_phys(mem);
	wr(r, CLB, a);
	wr(r, CLBU, a >> 32);
	wr(r, FB, a + 1024);
	wr(r, FBU, (a + 1024) >> 32);
	wr(r, PIE, 0);
	wr(r, SERR, ~0u);
	wr(r, PIS, ~0u);
	wr(r, CMD, (rd(r, CMD) & 0x0fffffffu) | 6 | 1u << 28);           // power, spin up, active
	if ((rd(r, SSTS) & 15) != 3 && !port_reset(p))
		goto fail;
	if (!wait_clear(r, TFD, 0x88, 5000) && !port_reset(p))
		goto fail;
	port_start(p);
	udelay(1000);
	if (rd(r, SIG) != 0x101)                          // a CD drive or something else
		goto fail;
	u16 *id = kzalloc(512);
	if (!id || identify(p, id)) {
		kfree(id);
		goto fail;
	}
	u64 sectors;
	memcpy(&sectors, &id[100], 8);
	p->lba48 = id[83] & 1 << 10;
	if (!p->lba48)
		memcpy(&sectors, &id[60], 4), sectors &= 0xfffffff;
	struct blockdev *d = &p->dev;
	d->sectors = sectors;
	d->sector_size = 512;
	if ((id[106] & 0xd000) == 0x5000) {
		u32 w;
		memcpy(&w, &id[117], 4);
		d->sector_size = w * 2;
	}
	d->max_bytes = 128 * KB;
	d->issue = ahci_issue;
	d->timeout = ahci_timeout;
	d->priv = p;
	ata_string(d->model, id + 27, 20);
	snprintf(d->name, sizeof d->name, "sd%c", 'a' + ata_letter++);
	kfree(id);
	wr(r, PIS, ~0u);
	wr(r, PIE, 0x7dc0007f);
	h->ports[no] = p;
	if (d->sector_size != 512) {
		kprintf("%s: %u byte sectors are not supported on SATA\n", d->name, d->sector_size);
		return;
	}
	blockdev_add(d);
	return;
fail:
	port_stop(p);
	if (mem)
		page_free(phys_to_page(virt_to_phys(mem)), 3);
	kfree(p);
}

static int ahci_probe(struct pci_dev *d)
{
	pci_enable(d);
	struct hba *h = kzalloc(sizeof *h);
	if (!h || !(h->r = pci_map_bar(d, 5, NULL)))
		return -ENODEV;
	if (rd(h->r, 0x24) & 1) {                         // take over from the firmware
		wr(h->r, BOHC, rd(h->r, BOHC) | 2);
		wait_clear(h->r, BOHC, 1, 2000);
	}
	wr(h->r, GHC, rd(h->r, GHC) | 1u << 31);
	wr(h->r, GHC, rd(h->r, GHC) & ~2u);
	u32 cap = rd(h->r, CAP), pi = rd(h->r, PI);
	h->nslots = (cap >> 8 & 31) + 1;
	h->a64 = cap >> 31;
	if (!h->a64 && max_pfn > 1 << 20)
		kprintf("ahci: this controller only reaches the first 4 GB of memory\n");
	if (pci_irq(d, hba_irq, h) < 0) {
		h->polling = true;
		h->poll.fn = hba_poll;
		timer_start(&h->poll, now_ns() + 1 * MSEC);
	}
	wr(h->r, IS, ~0u);
	wr(h->r, GHC, rd(h->r, GHC) | 2);
	for (int i = 0; i < 32; i++)
		if (pi >> i & 1)
			port_probe(h, i);
	return 0;
}

static bool ahci_match(struct pci_dev *d) { return d->class == 1 && d->subclass == 6 && d->prog == 1; }
static struct pci_driver ahci = { .name = "ahci", .match = ahci_match, .probe = ahci_probe };
void ahci_register(void) { pci_register(&ahci); }
