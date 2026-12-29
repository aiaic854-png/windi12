// Disks of virtual machines (virtio 1.0 over PCI).
#include "dev.h"

struct desc { u64 addr; u32 len; u16 flags, next; } PACKED;
struct avail { u16 flags, idx, ring[]; } PACKED;
struct used { u16 flags, idx; struct { u32 id, len; } ring[]; } PACKED;
struct req { u32 type, res; u64 sector; u8 status; } PACKED;
enum { MAX_Q = 256, PER_REQ = BIO_SEGS + 2 };

struct vblk {
	struct blockdev dev;
	volatile u8 *common, *notify, *isr, *cfg;
	u32 notify_mul;
	int size, nreq;
	struct desc *d;
	struct avail *a;
	volatile struct used *u;
	u16 seen, notify_off;
	struct req *reqs;
	struct bio *bios[MAX_Q];
	bool flush, polling;
	struct timer poll;
};

static int vblk_issue(struct blockdev *b, struct bio *io)
{
	struct vblk *v = b->priv;
	int r = 0;
	while (r < v->nreq && v->bios[r])
		r++;
	if (r == v->nreq)
		return -EBUSY;
	if (io->op == BIO_FLUSH && !v->flush) {
		// nothing to do; the caller takes it off the list, so report it from here
		list_del(&io->node);
		io->status = 0;
		io->done = true;
		if (io->end)
			io->end(io);
		else
			wake_all(io->priv);
		return 0;
	}
	struct req *q = &v->reqs[r];
	int k = r * PER_REQ, first = k;
	*q = (struct req){ io->op == BIO_FLUSH ? 4 : io->op == BIO_WRITE, 0, io->sector, 0xff };
	v->d[k] = (struct desc){ virt_to_phys(q), 16, 1, k + 1 };
	for (int i = 0; i < io->nseg; i++) {
		k++;
		v->d[k] = (struct desc){ io->seg[i].phys, io->seg[i].len, 1 | (io->op == BIO_READ ? 2 : 0), k + 1 };
	}
	k++;
	v->d[k] = (struct desc){ virt_to_phys(&q->status), 1, 2, 0 };
	v->bios[r] = io;
	v->a->ring[v->a->idx % v->size] = first;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	v->a->idx++;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	*(volatile u16 *)(v->notify + v->notify_off * v->notify_mul) = 0;
	return 0;
}

static void vblk_irq(void *arg)
{
	struct vblk *v = arg;
	while (v->seen != v->u->idx) {
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		int r = v->u->ring[v->seen++ % v->size].id / PER_REQ;
		struct bio *b = r < v->nreq ? v->bios[r] : NULL;
		if (!b)
			continue;
		v->bios[r] = NULL;
		bio_done(b, v->reqs[r].status ? -EIO : 0);
	}
}

static void vblk_poll(struct timer *t)
{
	vblk_irq(container_of(t, struct vblk, poll));
	timer_start(t, now_ns() + MSEC / 2);
}

static int vblk_probe(struct pci_dev *d)
{
	static int count;
	struct vblk *v = kzalloc(sizeof *v);
	if (!v)
		return -ENOMEM;
	pci_enable(d);
	for (int c = pci_cap(d, 9, 0); c; c = pci_cap(d, 9, c)) {
		int type = pci_read(d, c + 3, 1), bar = pci_read(d, c + 4, 1);
		u32 off = pci_read(d, c + 8, 4);
		if (type < 1 || type > 4 || bar > 5)
			continue;
		volatile u8 *p = pci_map_bar(d, bar, NULL);
		if (!p)
			continue;
		if (type == 1 && !v->common) v->common = p + off;
		if (type == 2 && !v->notify) v->notify = p + off, v->notify_mul = pci_read(d, c + 16, 4);
		if (type == 3 && !v->isr) v->isr = p + off;
		if (type == 4 && !v->cfg) v->cfg = p + off;
	}
	if (!v->common || !v->notify || !v->cfg)
		return -ENODEV;                           // only speaks the old version
	volatile u8 *c = v->common, *status = c + 20;
	*status = 0;
	while (*status)
		cpu_pause();
	*status = 1;
	*status = 3;
	mmio_write32(c, 0);
	u32 lo = mmio32(c + 4);
	mmio_write32(c, 1);
	u32 hi = mmio32(c + 4);
	if (!(hi & 1))
		return -ENODEV;
	v->flush = lo >> 9 & 1;
	bool ro = lo >> 5 & 1;
	mmio_write32(c + 8, 0);
	mmio_write32(c + 12, lo & (1 << 9 | 1 << 5));
	mmio_write32(c + 8, 1);
	mmio_write32(c + 12, 1);
	*status = 11;
	if (!(*status & 8))
		return -ENODEV;
	*(volatile u16 *)(c + 22) = 0;
	v->size = MIN(*(volatile u16 *)(c + 24), (u16)MAX_Q);
	*(volatile u16 *)(c + 24) = v->size;
	v->nreq = v->size / PER_REQ;
	struct page *pg = page_alloc(2, GFP_ZERO);        // descriptors, both rings, request headers
	if (!pg || !v->nreq)
		return -ENOMEM;
	u8 *m = page_virt(pg);
	v->d = (void *)m;
	v->a = (void *)(m + 4096);
	v->u = (void *)(m + 8192);
	v->reqs = (void *)(m + 12288);
	*(volatile u32 *)(c + 32) = virt_to_phys(v->d), *(volatile u32 *)(c + 36) = virt_to_phys(v->d) >> 32;
	*(volatile u32 *)(c + 40) = virt_to_phys(v->a), *(volatile u32 *)(c + 44) = virt_to_phys(v->a) >> 32;
	*(volatile u32 *)(c + 48) = virt_to_phys((void *)v->u), *(volatile u32 *)(c + 52) = virt_to_phys((void *)v->u) >> 32;
	v->notify_off = *(volatile u16 *)(c + 30);
	*(volatile u16 *)(c + 16) = 0xffff;
	*(volatile u16 *)(c + 26) = 0;                    // interrupt table entry 0
	if (pci_irq(d, vblk_irq, v) < 0) {
		v->polling = true;
		v->poll.fn = vblk_poll;
		timer_start(&v->poll, now_ns() + MSEC);
	}
	*(volatile u16 *)(c + 26) = 0;
	*(volatile u16 *)(c + 28) = 1;
	*status = 15;
	struct blockdev *b = &v->dev;
	snprintf(b->name, sizeof b->name, "vd%c", 'a' + count++);
	strlcpy(b->model, "virtual disk", sizeof b->model);
	b->sectors = mmio32(v->cfg) | (u64)mmio32(v->cfg + 4) << 32;
	b->sector_size = 512;
	b->max_bytes = 128 * KB;
	b->read_only = ro;
	b->issue = vblk_issue;
	b->priv = v;
	blockdev_add(b);
	return 0;
}

static bool vblk_match(struct pci_dev *d) { return d->vendor == 0x1af4 && (d->device == 0x1042 || d->device == 0x1001); }
static struct pci_driver vblk = { .name = "virtio-blk", .match = vblk_match, .probe = vblk_probe };
void virtio_blk_register(void) { pci_register(&vblk); }
