// NVMe solid state disks.
#include "dev.h"

struct sqe { u8 op, flags; u16 id; u32 ns; u64 res, meta, prp1, prp2; u32 cdw[6]; } PACKED;
struct cqe { u32 result, res; u16 sq_head, sq_id, id, status; } PACKED;
#define DEPTH 64

struct queue {
	struct sqe *sq;
	volatile struct cqe *cq;
	volatile u32 *sq_bell, *cq_bell;
	u16 tail, head, phase, no;
	struct bio *bios[DEPTH];
	u64 *prps[DEPTH];                                 // a list of pages for each command
	u64 used;
};
struct nvme {
	volatile u8 *r;
	struct queue admin, io;
	u32 stride, max_bytes;
	bool polling, dead;
	struct timer poll;
	volatile int admin_status;
	u32 admin_result;
};
struct ns { struct blockdev dev; struct nvme *n; u32 id, shift; };

static void submit(struct queue *q, struct sqe *e)
{
	q->sq[q->tail] = *e;
	q->tail = (q->tail + 1) % DEPTH;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	mmio_write32(q->sq_bell, q->tail);
}

static void reap(struct nvme *n, struct queue *q)
{
	bool any = false;
	for (;;) {
		volatile struct cqe *c = &q->cq[q->head];
		u16 st = c->status;
		if ((st & 1) != q->phase)
			break;
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		u16 id = c->id;
		u32 res = c->result;
		if (++q->head == DEPTH) {
			q->head = 0;
			q->phase ^= 1;
		}
		mmio_write32(q->cq_bell, q->head);
		any = true;
		if (q == &n->admin) {
			n->admin_result = res;
			n->admin_status = st >> 1;
		} else if (id < DEPTH && q->bios[id]) {
			struct bio *b = q->bios[id];
			q->bios[id] = NULL;
			q->used &= ~(1ull << id);
			if (st >> 1) {
				kdebug("%s: status %x for %s sector %lu, %u bytes in %d pieces\n", b->bdev->name, st >> 1, b->op == BIO_WRITE ? "writing" : "reading", b->sector, b->bytes, b->nseg);
				for (int i = 0; i < MIN(b->nseg, 8); i++)
					kdebug("  %lx + %x\n", b->seg[i].phys, b->seg[i].len);
			}
			bio_done(b, st >> 1 ? -EIO : 0);
		}
	}
	(void)any;
}

static int admin(struct nvme *n, struct sqe *e)
{
	n->admin_status = -1;
	submit(&n->admin, e);
	for (int i = 0; i < 50000; i++) {
		reap(n, &n->admin);
		if (n->admin_status >= 0)
			return n->admin_status ? -EIO : 0;
		udelay(100);
	}
	return -ETIMEDOUT;
}

static bool queue_init(struct nvme *n, struct queue *q, int no)
{
	struct page *a = page_alloc(0, GFP_ZERO), *b = page_alloc(0, GFP_ZERO);
	if (!a || !b)
		return false;
	memset(q, 0, sizeof *q);
	q->sq = page_virt(a);
	q->cq = page_virt(b);
	q->no = no;
	q->phase = 1;
	q->sq_bell = (void *)(n->r + 0x1000 + 2 * no * n->stride);
	q->cq_bell = (void *)(n->r + 0x1000 + (2 * no + 1) * n->stride);
	return true;
}

static int nvme_issue(struct blockdev *d, struct bio *b)
{
	struct ns *s = d->priv;
	struct nvme *n = s->n;
	struct queue *q = &n->io;
	if (n->dead || (b->bytes | (u32)b->sector << 9) & ((1u << s->shift) - 1))
		return -EIO;                              // broken, or not a multiple of what the disk can write
	int id = 0;
	while (id < DEPTH - 1 && q->used >> id & 1)
		id++;
	if (id >= DEPTH - 1)
		return -EBUSY;
	struct sqe e = { .op = b->op == BIO_FLUSH ? 0 : b->op == BIO_WRITE ? 1 : 2, .id = id, .ns = s->id };
	if (b->op != BIO_FLUSH) {
		u64 lba = b->sector >> (s->shift - 9);
		e.cdw[0] = lba;
		e.cdw[1] = lba >> 32;
		e.cdw[2] = (b->bytes >> s->shift) - 1;
		// the first page may start in the middle, all others are whole (the block layer sees to that)
		u64 *l = q->prps[id];
		int k = 0;
		for (int i = 0; i < b->nseg; i++) {
			u64 a = b->seg[i].phys, end = a + b->seg[i].len;
			while (a < end) {
				if (!i && a == b->seg[0].phys)
					e.prp1 = a;
				else
					l[k++] = a;
				a = ALIGN_DOWN(a, PAGE_SIZE) + PAGE_SIZE;
			}
		}
		e.prp2 = k == 1 ? l[0] : k ? virt_to_phys(l) : 0;
	}
	q->used |= 1ull << id;
	q->bios[id] = b;
	submit(q, &e);
	return 0;
}

static void nvme_irq(void *arg)
{
	struct nvme *n = arg;
	if (n->io.cq)
		reap(n, &n->io);
}

static void nvme_poll(struct timer *t)
{
	struct nvme *n = container_of(t, struct nvme, poll);
	reap(n, &n->io);
	timer_start(t, now_ns() + MSEC / 2);
}

static bool nvme_start(struct nvme *n)
{
	u64 cap = *(volatile u64 *)n->r;
	int ms = ((cap >> 24 & 0xff) + 1) * 500;
	mmio_write32(n->r + 0x14, 0);                     // off
	for (int i = 0; mmio32(n->r + 0x1c) & 1; i++) {
		if (i > ms)
			return false;
		udelay(1000);
	}
	if (!queue_init(n, &n->admin, 0))
		return false;
	mmio_write32(n->r + 0x24, (DEPTH - 1) << 16 | (DEPTH - 1));
	*(volatile u64 *)(n->r + 0x28) = virt_to_phys(n->admin.sq);
	*(volatile u64 *)(n->r + 0x30) = virt_to_phys((void *)n->admin.cq);
	mmio_write32(n->r + 0x14, 1 | 6 << 16 | 4 << 20);
	for (int i = 0; !(mmio32(n->r + 0x1c) & 1); i++) {
		if (i > ms || mmio32(n->r + 0x1c) & 2)
			return false;
		udelay(1000);
	}
	return true;
}

static int make_io_queue(struct nvme *n)
{
	u64 *lists[DEPTH];
	memcpy(lists, n->io.prps, sizeof lists);
	if (!queue_init(n, &n->io, 1))
		return -ENOMEM;
	memcpy(n->io.prps, lists, sizeof lists);
	for (int i = 0; i < DEPTH; i++)
		if (!n->io.prps[i] && !(n->io.prps[i] = kzalloc(512)))
			return -ENOMEM;
	struct sqe c = { .op = 5, .prp1 = virt_to_phys((void *)n->io.cq), .cdw = { (DEPTH - 1) << 16 | 1, n->polling ? 1 : 3 } };
	struct sqe s = { .op = 1, .prp1 = virt_to_phys(n->io.sq), .cdw = { (DEPTH - 1) << 16 | 1, 1 << 16 | 1 } };
	int e = admin(n, &c);
	return e ? e : admin(n, &s);
}

static void nvme_timeout(struct blockdev *d)
{
	struct nvme *n = ((struct ns *)d->priv)->n;
	reap(n, &n->io);
	if (!n->io.used)
		return;
	struct bio *old[DEPTH];
	memcpy(old, n->io.bios, sizeof old);
	n->dead = !nvme_start(n) || make_io_queue(n);
	if (n->dead)
		d->gone = true;
	for (int i = 0; i < DEPTH; i++)
		if (old[i])
			bio_done(old[i], -EIO);
}

static int nvme_probe(struct pci_dev *d)
{
	static int count;
	pci_enable(d);
	struct nvme *n = kzalloc(sizeof *n);
	if (!n || !(n->r = pci_map_bar(d, 0, NULL)))
		return -ENODEV;
	n->stride = 4u << (*(volatile u64 *)n->r >> 32 & 15);
	if (!nvme_start(n))
		return -EIO;
	u8 *id = kzalloc(4096);
	if (!id)
		return -ENOMEM;
	struct sqe e = { .op = 6, .prp1 = virt_to_phys(id), .cdw = { 1 } };
	int err = admin(n, &e);
	if (err)
		return err;
	char model[41] = "";
	memcpy(model, id + 24, 40);
	for (int i = 39; i >= 0 && model[i] == ' '; i--)
		model[i] = 0;
	n->max_bytes = id[77] ? MIN(4096u << id[77], 128u * 1024) : 128 * 1024;
	if (pci_irq(d, nvme_irq, n) < 0) {
		n->polling = true;
		n->poll.fn = nvme_poll;
		timer_start(&n->poll, now_ns() + MSEC);
	}
	if ((err = make_io_queue(n)))
		return err;
	u32 spaces;
	memcpy(&spaces, id + 516, 4);
	int me = count++;
	for (u32 k = 1; k <= MIN(spaces, 8u); k++) {
		memset(id, 0, 4096);
		e = (struct sqe){ .op = 6, .ns = k, .prp1 = virt_to_phys(id) };
		if (admin(n, &e))
			continue;
		u64 blocks;
		u32 fmt;
		memcpy(&blocks, id, 8);
		memcpy(&fmt, id + 128 + (id[26] & 15) * 4, 4);
		struct ns *s = kzalloc(sizeof *s);
		if (!blocks || !s)
			continue;
		s->n = n;
		s->id = k;
		s->shift = fmt >> 16 & 0xff;
		struct blockdev *b = &s->dev;
		snprintf(b->name, sizeof b->name, "nvme%dn%u", me, k);
		strlcpy(b->model, model, sizeof b->model);
		b->sector_size = 1u << s->shift;
		b->sectors = blocks << (s->shift - 9);
		b->max_bytes = n->max_bytes;
		b->whole_pages = true;
		b->issue = nvme_issue;
		b->timeout = nvme_timeout;
		b->priv = s;
		if (s->shift < 9 || s->shift > 12)
			continue;
		blockdev_add(b);
	}
	kfree(id);
	return 0;
}

static bool nvme_match(struct pci_dev *d) { return d->class == 1 && d->subclass == 8 && d->prog == 2; }
static struct pci_driver nvme = { .name = "nvme", .match = nvme_match, .probe = nvme_probe };
void nvme_register(void) { pci_register(&nvme); }
