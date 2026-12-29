// Old IDE disks, by polling. Slow, but works on every PC from the 1990s on and in emulators.
#include "dev.h"
#include "sched.h"

struct chan { u16 io, ctl; struct mutex lock; struct blockdev *devs[2]; struct waitq work; struct list todo; };
struct ide { struct blockdev dev; struct chan *c; int unit; bool lba48; };

static bool wait_ready(struct chan *c, bool drq)
{
	for (int i = 0; i < 50000; i++) {
		u8 s = inb(c->io + 7);
		if (!(s & 0x80)) {
			if (s & 0x21)
				return false;
			if (!drq || s & 8)
				return true;
		}
		if (i < 100)
			udelay(10);
		else
			sleep_ms(1);
	}
	return false;
}

static int command(struct ide *d, u8 cmd, u64 lba, u32 n)
{
	struct chan *c = d->c;
	outb(c->io + 6, 0xe0 | d->unit << 4 | (d->lba48 ? 0 : lba >> 24 & 15));
	for (int i = 0; i < 4; i++)
		inb(c->ctl);
	for (int i = 0; inb(c->io + 7) & 0x80; i++) {
		if (i > 30000)
			return -EIO;
		udelay(100);
	}
	if (d->lba48) {
		outb(c->io + 2, n >> 8);
		outb(c->io + 3, lba >> 24);
		outb(c->io + 4, lba >> 32);
		outb(c->io + 5, lba >> 40);
	}
	outb(c->io + 2, n);
	outb(c->io + 3, lba);
	outb(c->io + 4, lba >> 8);
	outb(c->io + 5, lba >> 16);
	outb(c->io + 7, cmd);
	for (int i = 0; i < 4; i++)
		inb(c->ctl);
	return 0;
}

static int run(struct ide *d, struct bio *b)
{
	struct chan *c = d->c;
	if (b->op == BIO_FLUSH)
		return command(d, d->lba48 ? 0xea : 0xe7, 0, 0) || !wait_ready(c, false) ? -EIO : 0;
	bool w = b->op == BIO_WRITE;
	u8 cmd = d->lba48 ? (w ? 0x34 : 0x24) : (w ? 0x30 : 0x20);
	if (command(d, cmd, b->sector, b->bytes / 512))
		return -EIO;
	for (int i = 0; i < b->nseg; i++) {
		u8 *p = phys_to_virt(b->seg[i].phys);
		for (u32 at = 0; at < b->seg[i].len; at += 512) {
			if (!wait_ready(c, true))
				return -EIO;
			u64 n = 256;
			void *q = p + at;
			if (w)
				__asm__ volatile("rep outsw" : "+S"(q), "+c"(n) : "d"(c->io));
			else
				__asm__ volatile("rep insw" : "+D"(q), "+c"(n) : "d"(c->io) : "memory");
		}
		kernel_breather();
	}
	return wait_ready(c, false) ? 0 : -EIO;
}

static int ide_issue(struct blockdev *b, struct bio *io)
{
	struct ide *d = b->priv;
	list_del(&io->node);                              // the worker takes it from its own list
	list_add_tail(&d->c->todo, &io->node);
	wake_all(&d->c->work);
	return 0;
}

static void worker(void *arg)
{
	struct chan *c = arg;
	for (;;) {
		wait_event(&c->work, !list_empty(&c->todo));
		struct bio *b = list_first(&c->todo, struct bio, node);
		list_del(&b->node);
		list_add_tail(&b->bdev->active, &b->node);
		b->deadline = ~0ull;
		int e = run(b->bdev->priv, b);
		bio_done(b, e);
	}
}

static void ide_channel(u16 io, u16 ctl)
{
	extern void ata_string(char *out, const u16 *id, int words);
	extern int ata_letter;
	struct chan *c = NULL;
	if (inb(io + 7) == 0xff)
		return;
	for (int u = 0; u < 2; u++) {
		outb(io + 6, 0xa0 | u << 4);
		udelay(400);
		outb(io + 2, 0);
		outb(io + 3, 0);
		outb(io + 4, 0);
		outb(io + 5, 0);
		outb(io + 7, 0xec);
		udelay(400);
		if (!inb(io + 7))
			continue;
		bool ok = false;
		for (int i = 0; i < 10000 && !ok; i++) {
			u8 s = inb(io + 7);
			if (!(s & 0x80) && (s & 1 || inb(io + 4) || inb(io + 5)))
				break;                    // not a hard disk
			ok = !(s & 0x80) && s & 8;
			udelay(100);
		}
		if (!ok)
			continue;
		static u16 id[256];
		void *q = id;
		u64 n = 256;
		__asm__ volatile("rep insw" : "+D"(q), "+c"(n) : "d"(io) : "memory");
		struct ide *d = kzalloc(sizeof *d);
		if (!c && (c = kzalloc(sizeof *c))) {
			c->io = io;
			c->ctl = ctl;
			waitq_init(&c->work);
			list_init(&c->todo);
			kthread("ide", worker, c);
		}
		if (!d || !c)
			return;
		d->c = c;
		d->unit = u;
		d->lba48 = id[83] & 1 << 10;
		struct blockdev *b = &d->dev;
		if (d->lba48)
			memcpy(&b->sectors, &id[100], 8);
		else
			memcpy(&b->sectors, &id[60], 4);
		b->sector_size = 512;
		b->max_bytes = 64 * KB;
		b->issue = ide_issue;
		b->priv = d;
		ata_string(b->model, id + 27, 20);
		snprintf(b->name, sizeof b->name, "sd%c", 'a' + ata_letter++);
		outb(ctl, 2);                             // no interrupts, please
		blockdev_add(b);
	}
}

static int ide_probe(struct pci_dev *d)
{
	bool io;
	pci_write(d, 4, 2, pci_read(d, 4, 2) | 5);
	for (int ch = 0; ch < 2; ch++) {
		if (d->prog >> ch * 2 & 1) {
			u16 a = pci_bar(d, ch * 2, NULL, &io), b = pci_bar(d, ch * 2 + 1, NULL, &io);
			if (a && io)
				ide_channel(a, b + 2);
		} else {
			ide_channel(ch ? 0x170 : 0x1f0, ch ? 0x376 : 0x3f6);
		}
	}
	return 0;
}

static bool ide_match(struct pci_dev *d) { return d->class == 1 && d->subclass == 1; }
static struct pci_driver ide = { .name = "ide", .match = ide_match, .probe = ide_probe };
void ide_register(void) { pci_register(&ide); }
