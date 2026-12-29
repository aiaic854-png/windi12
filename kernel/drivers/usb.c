// USB: the xHCI controller that every PC since about 2012 has, hubs, keyboards, mice, and
// disks (sticks). One thread per controller finds out what is plugged in and out.
#include "dev.h"
#include "sched.h"

static bool memchr_(const u8 *p, u8 c, int n)
{
	for (int i = 0; i < n; i++)
		if (p[i] == c)
			return true;
	return false;
}

struct trb { u64 ptr; u32 status, ctl; } PACKED;
enum { T_NORMAL = 1, T_SETUP, T_DATA, T_STATUS, T_LINK = 6, T_ENABLE_SLOT = 9, T_DISABLE_SLOT, T_ADDRESS, T_CONFIGURE, T_EVALUATE,
       T_RESET_EP, T_STOP_EP, T_SET_DEQ, T_EV_XFER = 32, T_EV_CMD, T_EV_PORT };
#define RING 256
enum { CC_OK = 1, CC_STALL = 6, CC_SHORT = 13 };

struct xfer { bool done; int status; u32 left; void (*fn)(struct xfer *x); void *arg; struct waitq wait; };
struct ring { struct trb *t; u32 at; u8 cycle; struct xfer *x[RING]; };

struct usb_dev {
	struct hc *hc;
	struct usb_dev *parent, *next;
	int slot, speed, root_port, hub_port, depth;
	u32 route;
	u8 *ctx, *in;                                     // device and input context
	struct ring *ep[32];
	bool gone, is_hub, multi_tt;
	int hub_ports, tt_think;
	struct usb_dev *child[16];
	void (*removed)(struct usb_dev *d);
	void *priv;
	u16 vendor, product;
	u8 class, sub, proto;
};

struct hc {
	volatile u8 *cap, *op, *rt;
	volatile u32 *db;
	int slots, ports, ctx_size;
	u64 *dcbaa;
	struct ring cmd;
	struct trb *ev;
	u32 ev_at;
	u8 ev_cycle;
	struct usb_dev *devs[256], *root[64];
	struct xfer cmd_x;
	u32 cmd_slot;
	struct mutex cmd_lock;
	volatile bool changed;
	struct waitq work;
	struct timer poll;
	bool polling;
};

static u32 r32(volatile u8 *p, int o) { return mmio32(p + o); }
static void w32(volatile u8 *p, int o, u32 v) { mmio_write32(p + o, v); }
static void w64(volatile u8 *p, int o, u64 v) { w32(p, o, v); w32(p, o + 4, v >> 32); }

// ---- rings ------------------------------------------------------------------------------

static bool ring_init(struct ring *r)
{
	struct page *p = page_alloc(0, GFP_ZERO);
	if (!p)
		return false;
	memset(r, 0, sizeof *r);
	r->t = page_virt(p);
	r->cycle = 1;
	r->t[RING - 1] = (struct trb){ virt_to_phys(r->t), 0, T_LINK << 10 | 2 };
	return true;
}

static int push(struct ring *r, u64 ptr, u32 status, u32 ctl, struct xfer *x)
{
	int i = r->at;
	r->t[i].ptr = ptr;
	r->t[i].status = status;
	r->x[i] = x;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	r->t[i].ctl = ctl | r->cycle;
	if (++r->at == RING - 1) {                        // the last entry leads back to the start
		u32 chain = ctl & 0x10;
		r->t[RING - 1].ctl = T_LINK << 10 | 2 | chain | r->cycle;
		r->at = 0;
		r->cycle ^= 1;
	}
	return i;
}

static void finish(struct xfer *x, int status, u32 left)
{
	if (x->done)
		return;
	x->status = status;
	x->left = left;
	x->done = true;
	if (x->fn)
		x->fn(x);
	else
		wake_all(&x->wait);
}

static int wait_xfer(struct xfer *x, int ms)
{
	u64 end = now_ns() + ms * MSEC;
	while (!x->done && now_ns() < end)
		wait_event_state(&x->wait, x->done, T_WAITING, end);
	return x->done ? x->status : -ETIMEDOUT;
}

static void take_events(struct hc *h)
{
	bool any = false;
	for (;;) {
		volatile struct trb *t = &h->ev[h->ev_at];
		u32 ctl = t->ctl;
		if ((ctl & 1) != h->ev_cycle)
			break;
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		u64 ptr = t->ptr;
		u32 st = t->status;
		int cc = st >> 24, type = ctl >> 10 & 63;
		if (++h->ev_at == RING) {
			h->ev_at = 0;
			h->ev_cycle ^= 1;
		}
		any = true;
		if (type == T_EV_CMD) {
			h->cmd_slot = ctl >> 24;
			finish(&h->cmd_x, cc == CC_OK ? 0 : -EIO, cc);
		} else if (type == T_EV_PORT) {
			h->changed = true;
			wake_all(&h->work);
		} else if (type == T_EV_XFER) {
			struct usb_dev *d = h->devs[ctl >> 24];
			struct ring *r = d ? d->ep[ctl >> 16 & 31] : NULL;
			u64 base = r ? virt_to_phys(r->t) : 0;
			u32 i = (ptr - base) / 16;
			if (!r || ptr < base || i >= RING - 1)
				continue;
			// a short or failed transfer may be reported on an earlier piece: find the end of it
			for (int k = 0; !r->x[i] && k < 40; k++)
				i = (i + 1) % (RING - 1);
			struct xfer *x = r->x[i];
			r->x[i] = NULL;
			if (x)
				finish(x, cc == CC_OK || cc == CC_SHORT ? 0 : cc == CC_STALL ? -EPIPE : -EIO, st & 0xffffff);
		}
	}
	if (any)
		w64(h->rt, 0x20 + 0x18, virt_to_phys(&h->ev[h->ev_at]) | 8);
}

static void hc_irq(void *arg)
{
	struct hc *h = arg;
	u32 s = r32(h->op, 4);
	w32(h->op, 4, s & 0x1c);                          // these bits are cleared by writing them
	w32(h->rt, 0x20, r32(h->rt, 0x20) | 1);
	take_events(h);
}

static void hc_poll(struct timer *t)
{
	struct hc *h = container_of(t, struct hc, poll);
	take_events(h);
	timer_start(t, now_ns() + 2 * MSEC);
}

static int command(struct hc *h, u64 ptr, u32 ctl)
{
	mutex_lock(&h->cmd_lock);
	h->cmd_x = (struct xfer){ 0 };
	waitq_init(&h->cmd_x.wait);
	push(&h->cmd, ptr, 0, ctl, NULL);
	h->db[0] = 0;
	int e = wait_xfer(&h->cmd_x, 5000);
	mutex_unlock(&h->cmd_lock);
	return e;
}

// ---- transfers --------------------------------------------------------------------------

static u32 *context(struct usb_dev *d, u8 *base, int i) { return (u32 *)(base + i * d->hc->ctx_size); }

static void ring_reset(struct usb_dev *d, int ep)         // after a stall: start afresh
{
	struct ring *r = d->ep[ep];
	command(d->hc, 0, T_RESET_EP << 10 | ep << 16 | d->slot << 24);
	for (int i = 0; i < RING; i++)
		r->x[i] = NULL;
	command(d->hc, virt_to_phys(&r->t[r->at]) | r->cycle, T_SET_DEQ << 10 | ep << 16 | d->slot << 24);
}

static int control(struct usb_dev *d, u8 type, u8 req, u16 value, u16 index, void *buf, u16 len)
{
	struct xfer x = { 0 };
	struct ring *r = d->ep[1];
	bool in = type & 0x80;
	waitq_init(&x.wait);
	if (d->gone)
		return -ENODEV;
	push(r, type | req << 8 | (u64)value << 16 | (u64)index << 32 | (u64)len << 48, 8, T_SETUP << 10 | 0x40 | (len ? in ? 3 << 16 : 2 << 16 : 0), NULL);
	if (len)
		push(r, virt_to_phys(buf), len, T_DATA << 10 | in << 16 | 4, NULL);
	push(r, 0, 0, T_STATUS << 10 | (!in || !len) << 16 | 0x20, &x);
	d->hc->db[d->slot] = 1;
	int e = wait_xfer(&x, 3000);
	for (int i = 0; i < RING; i++)
		if (r->x[i] == &x)
			r->x[i] = NULL;
	if (e == -EPIPE || e == -EIO)
		ring_reset(d, 1);
	return e;
}

static int bulk(struct usb_dev *d, int ep, struct bio *b, void *buf, u32 len, u32 *left)
{
	struct xfer x = { 0 };
	struct ring *r = d->ep[ep];
	waitq_init(&x.wait);
	if (d->gone)
		return -ENODEV;
	if (b) {
		u32 rest = b->bytes;
		for (int i = 0; i < b->nseg; i++) {
			rest -= b->seg[i].len;
			bool last = i == b->nseg - 1;
			push(r, b->seg[i].phys, b->seg[i].len | MIN(rest / 512, 31u) << 17, T_NORMAL << 10 | (last ? 0x20 : 0x10) | 4, last ? &x : NULL);
		}
	} else {
		push(r, virt_to_phys(buf), len, T_NORMAL << 10 | 0x20 | 4, &x);
	}
	d->hc->db[d->slot] = ep;
	int e = wait_xfer(&x, 10000);
	for (int i = 0; i < RING; i++)
		if (r->x[i] == &x)
			r->x[i] = NULL;
	if (left)
		*left = x.left;
	if (e && !d->gone) {
		if (e == -ETIMEDOUT)
			command(d->hc, 0, T_STOP_EP << 10 | ep << 16 | d->slot << 24);
		ring_reset(d, ep);
		if (e == -EPIPE)
			control(d, 2, 1, 0, ep >> 1 | (ep & 1) << 7, NULL, 0);        // clear the halt
	}
	return e;
}

// ---- keyboards and mice -----------------------------------------------------------------

struct hid {
	struct usb_dev *d;
	struct input_dev in;
	int ep, size;
	u8 *buf, old[8];
	struct xfer x;
	struct timer repeat;
	int held, fails;
};

static const u8 hid_keys[] = {                            // USB key number -> the numbers used everywhere else
	0, 0, 0, 0, 30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38, 50, 49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45, 21, 44, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11,
	28, 1, 14, 15, 57, 12, 13, 26, 27, 43, 43, 39, 40, 41, 51, 52, 53, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 87, 88, 99, 70, 119, 110, 102, 104,
	111, 107, 109, 106, 105, 108, 103, 69, 98, 55, 74, 78, 96, 79, 80, 81, 75, 76, 77, 71, 72, 73, 82, 83, 86, 127,
};

static void hid_again(struct hid *h)
{
	h->x = (struct xfer){ .fn = h->x.fn, .arg = h };
	push(h->d->ep[h->ep], virt_to_phys(h->buf), h->size, T_NORMAL << 10 | 0x20 | 4, &h->x);
	h->d->hc->db[h->d->slot] = h->ep;
}

static void key_repeat(struct timer *t)
{
	struct hid *h = container_of(t, struct hid, repeat);
	if (!h->held)
		return;
	input_event(&h->in, EV_KEY, h->held, 1);
	input_sync(&h->in);
	timer_start(t, now_ns() + 33 * MSEC);
}

static void kbd_report(struct xfer *x)
{
	struct hid *h = x->arg;
	static const u8 mods[8] = { 29, 42, 56, 125, 97, 54, 100, 126 };
	if (x->status) {
		if (!h->d->gone && h->fails++ < 10)
			hid_again(h);
		return;
	}
	h->fails = 0;
	u8 *n = h->buf, *o = h->old;
	if (n[2] != 1) {                                  // 1 = too many keys at once
		for (int i = 0; i < 8; i++)
			if ((n[0] ^ o[0]) >> i & 1)
				input_event(&h->in, EV_KEY, mods[i], n[0] >> i & 1);
		for (int i = 2; i < 8; i++) {
			if (o[i] > 3 && !memchr_(n + 2, o[i], 6)) {
				int c = o[i] < sizeof hid_keys ? hid_keys[o[i]] : 0;
				if (c)
					input_event(&h->in, EV_KEY, c, 0);
				if (c == h->held) {
					h->held = 0;
					timer_stop(&h->repeat);
				}
			}
		}
		for (int i = 2; i < 8; i++) {
			if (n[i] > 3 && !memchr_(o + 2, n[i], 6)) {
				int c = n[i] < sizeof hid_keys ? hid_keys[n[i]] : 0;
				if (c) {
					input_event(&h->in, EV_KEY, c, 1);
					h->held = c;
					timer_start(&h->repeat, now_ns() + 400 * MSEC);
				}
			}
		}
		input_sync(&h->in);
		memcpy(o, n, 8);
	}
	hid_again(h);
}

static void mouse_report(struct xfer *x)
{
	struct hid *h = x->arg;
	if (x->status) {
		if (!h->d->gone && h->fails++ < 10)
			hid_again(h);
		return;
	}
	h->fails = 0;
	i8 *n = (i8 *)h->buf;
	for (int b = 0; b < 3; b++)
		if ((n[0] ^ h->old[0]) >> b & 1)
			input_event(&h->in, EV_KEY, 0x110 + b, n[0] >> b & 1);
	h->old[0] = n[0];
	if (n[1])
		input_event(&h->in, EV_REL, REL_X, n[1]);
	if (n[2])
		input_event(&h->in, EV_REL, REL_Y, n[2]);
	if (h->size - (int)x->left > 3 && n[3])
		input_event(&h->in, EV_REL, REL_WHEEL, n[3]);
	input_sync(&h->in);
	hid_again(h);
}

static void hid_removed(struct usb_dev *d)
{
	struct hid *h = d->priv;
	h->held = 0;
	timer_stop(&h->repeat);
}

static void hid_start(struct usb_dev *d, int iface, int ep, int size, bool keyboard)
{
	struct hid *h = kzalloc(sizeof *h);
	if (!h || !(h->buf = kzalloc(64)))
		return;
	control(d, 0x21, 0xb, 0, iface, NULL, 0);         // the simple report format
	control(d, 0x21, 0xa, 0, iface, NULL, 0);         // only when something changes
	h->d = d;
	h->ep = ep;
	h->size = MIN(size, 64);
	h->in = (struct input_dev){ .name = keyboard ? "USB keyboard" : "USB mouse", .keyboard = keyboard, .mouse = !keyboard };
	h->x.fn = keyboard ? kbd_report : mouse_report;
	h->repeat.fn = key_repeat;
	d->priv = h;
	d->removed = hid_removed;
	input_register(&h->in);
	hid_again(h);
}

// ---- disks ------------------------------------------------------------------------------

struct cbw { u32 sig, tag, len; u8 flags, lun, cblen, cb[16]; } PACKED;
struct msc { struct usb_dev *d; int in, out, iface; struct blockdev dev; struct list todo; struct waitq work; struct cbw *cbw; u8 *csw, *tmp; u32 tag; };

static int scsi(struct msc *m, const u8 *cb, int cblen, struct bio *b, void *buf, u32 len, bool write)
{
	struct cbw *w = m->cbw;
	*w = (struct cbw){ 0x43425355, ++m->tag, len, write ? 0 : 0x80, 0, cblen, { 0 } };
	memcpy(w->cb, cb, cblen);
	int e = bulk(m->d, m->out, NULL, w, 31, NULL), e2 = 0;
	if (e)
		goto reset;
	if (len)
		e2 = bulk(m->d, write ? m->out : m->in, b, buf, len, NULL);
	e = bulk(m->d, m->in, NULL, m->csw, 13, NULL);
	if (e == -EPIPE)
		e = bulk(m->d, m->in, NULL, m->csw, 13, NULL);
	u32 sig, tag;
	memcpy(&sig, m->csw, 4);
	memcpy(&tag, m->csw + 4, 4);
	if (!e && sig == 0x53425355 && tag == m->tag)
		return m->csw[12] ? -EIO : e2;
reset:
	if (!m->d->gone) {
		control(m->d, 0x21, 0xff, 0, m->iface, NULL, 0);
		control(m->d, 2, 1, 0, m->in >> 1 | 0x80, NULL, 0);
		control(m->d, 2, 1, 0, m->out >> 1, NULL, 0);
	}
	return e ? e : -EIO;
}

static int msc_issue(struct blockdev *b, struct bio *io)
{
	struct msc *m = b->priv;
	list_del(&io->node);
	list_add_tail(&m->todo, &io->node);
	wake_all(&m->work);
	return 0;
}

static int msc_run(struct msc *m, struct bio *b)
{
	u32 shift = __builtin_ctz(m->dev.sector_size) - 9, n = (b->bytes / 512) >> shift;
	u64 lba = b->sector >> shift;
	if (b->op == BIO_FLUSH) {
		u8 c[10] = { 0x35 };
		scsi(m, c, 10, NULL, NULL, 0, false);     // sticks that don't know it have nothing to flush
		return 0;
	}
	bool w = b->op == BIO_WRITE;
	if (lba >> 32) {
		u8 c[16] = { w ? 0x8a : 0x88, 0, lba >> 56, lba >> 48, lba >> 40, lba >> 32, lba >> 24, lba >> 16, lba >> 8, lba, 0, 0, n >> 8, n };
		return scsi(m, c, 16, b, NULL, b->bytes, w);
	}
	u8 c[10] = { w ? 0x2a : 0x28, 0, lba >> 24, lba >> 16, lba >> 8, lba, 0, n >> 8, n };
	return scsi(m, c, 10, b, NULL, b->bytes, w);
}

static void msc_worker(void *arg)
{
	struct msc *m = arg;
	for (;;) {
		wait_event(&m->work, !list_empty(&m->todo));
		struct bio *b = list_first(&m->todo, struct bio, node);
		list_del(&b->node);
		list_add_tail(&m->dev.active, &b->node);
		b->deadline = ~0ull;                      // the transfers have their own time limits
		int e = m->d->gone ? -ENODEV : msc_run(m, b);
		if (m->d->gone)
			m->dev.gone = true;
		bio_done(b, e);
	}
}

static void msc_removed(struct usb_dev *d)
{
	struct msc *m = d->priv;
	if (m->dev.sectors)
		blockdev_remove(&m->dev);
}

static void msc_start(struct usb_dev *d, int iface, int in, int out)
{
	extern int ata_letter;
	struct msc *m = kzalloc(sizeof *m);
	if (!m || !(m->cbw = kzalloc(64)) || !(m->csw = kzalloc(64)) || !(m->tmp = kzalloc(256)))
		return;
	m->d = d;
	m->iface = iface;
	m->in = in;
	m->out = out;
	waitq_init(&m->work);
	list_init(&m->todo);
	u8 inq[6] = { 0x12, 0, 0, 0, 36 }, ready[6] = { 0 }, sense[6] = { 3, 0, 0, 0, 18 }, cap[10] = { 0x25 };
	if (scsi(m, inq, 6, NULL, m->tmp, 36, false) || (m->tmp[0] & 31) > 0)
		return;
	char model[40] = "";
	memcpy(model, m->tmp + 8, 8);
	int k = 8;
	while (k && model[k - 1] == ' ')
		k--;
	model[k++] = ' ';
	memcpy(model + k, m->tmp + 16, 16);
	for (k += 15; k > 0 && model[k] == ' '; k--)
		model[k] = 0;
	bool ok = false;
	for (int i = 0; i < 20 && !ok && !d->gone; i++) { // it may need a moment to wake up
		ok = !scsi(m, ready, 6, NULL, NULL, 0, false);
		if (!ok) {
			scsi(m, sense, 6, NULL, m->tmp, 18, false);
			sleep_ms(100);
		}
	}
	if (!ok || scsi(m, cap, 10, NULL, m->tmp, 8, false))
		return;
	u32 last = __builtin_bswap32(*(u32 *)m->tmp), size = __builtin_bswap32(*(u32 *)(m->tmp + 4));
	u64 blocks = (u64)last + 1;
	if (last == ~0u) {
		u8 cap16[16] = { 0x9e, 0x10, [13] = 32 };
		if (scsi(m, cap16, 16, NULL, m->tmp, 32, false))
			return;
		blocks = __builtin_bswap64(*(u64 *)m->tmp) + 1;
		size = __builtin_bswap32(*(u32 *)(m->tmp + 8));
	}
	if (size < 512 || size > 4096 || size & (size - 1))
		return;
	u8 mode[6] = { 0x1a, 0, 0x3f, 0, 192 };
	bool ro = !scsi(m, mode, 6, NULL, m->tmp, 192, false) && m->tmp[2] & 0x80;
	struct blockdev *b = &m->dev;
	b->sector_size = size;
	b->sectors = blocks * (size / 512);
	b->max_bytes = 64 * KB;
	b->removable = true;
	b->read_only = ro;
	b->issue = msc_issue;
	b->priv = m;
	strlcpy(b->model, model, sizeof b->model);
	snprintf(b->name, sizeof b->name, "sd%c", 'a' + ata_letter++);
	d->priv = m;
	d->removed = msc_removed;
	kthread("usb-disk", msc_worker, m);
	blockdev_add(b);
}

// ---- getting to know a device -----------------------------------------------------------

static void unplug(struct usb_dev *d)
{
	struct hc *h = d->hc;
	d->gone = true;
	for (int i = 0; i < 16; i++)
		if (d->child[i])
			unplug(d->child[i]);
	for (int e = 1; e < 32; e++)
		for (int i = 0; d->ep[e] && i < RING; i++) {
			struct xfer *x = d->ep[e]->x[i];
			d->ep[e]->x[i] = NULL;
			if (x)
				finish(x, -ENODEV, 0);
		}
	if (d->removed)
		d->removed(d);
	if (d->slot) {
		command(h, 0, T_DISABLE_SLOT << 10 | d->slot << 24);
		h->devs[d->slot] = NULL;
		h->dcbaa[d->slot] = 0;
	}
	if (d->parent && d->hub_port)
		d->parent->child[d->hub_port] = NULL;
	// the memory stays: a thread or timer may still look at it, and this doesn't happen often
}

static void fill_ep(struct usb_dev *d, int ep, int type, int packet, int burst, int interval)
{
	u32 *c = context(d, d->in, ep + 1);
	u64 q = virt_to_phys(d->ep[ep]->t) | 1;
	c[0] = interval << 16;
	c[1] = 3 << 1 | type << 3 | burst << 8 | packet << 16;
	c[2] = q;
	c[3] = q >> 32;
	c[4] = type == 4 ? 8 : type == 7 ? packet | packet << 16 : 1024;
}

static struct usb_dev *new_device(struct hc *h, struct usb_dev *parent, int root_port, int hub_port, int speed);

static int configure(struct usb_dev *d, u8 *cfg, int len)
{
	// one interface that we know is enough; a keyboard with extra keys has several
	int iface = -1, kind = 0, in = 0, out = 0, in_size = 0;
	u32 add = 1;
	int top = 1;
	int found_kind = 0, f_iface = 0, f_in = 0, f_out = 0, f_size = 0;
	memset(context(d, d->in, 0), 0, d->hc->ctx_size);
	for (int at = 0; at + 2 <= len && cfg[at] >= 2; at += cfg[at]) {
		u8 *p = cfg + at;
		if (p[1] == 4) {
			if (found_kind)
				break;
			iface = p[2];
			in = out = 0;
			kind = p[3] ? 0 : p[5] == 3 && p[6] == 1 && p[7] == 1 ? 1 : p[5] == 3 && p[6] == 1 && p[7] == 2 ? 2 :
			       p[5] == 8 && p[6] == 6 && p[7] == 0x50 ? 3 : p[5] == 9 ? 4 : 0;
		} else if (p[1] == 5 && kind) {
			int n = p[2] & 15, isin = p[2] >> 7, type = p[3] & 3, ep = n * 2 + isin, packet = (p[4] | p[5] << 8) & 0x7ff, iv = p[6], burst = 0;
			if ((kind <= 2 || kind == 4) && (type != 3 || !isin))
				continue;
			if (kind == 3 && type != 2)
				continue;
			if (isin ? in : out)
				continue;
			if (d->speed >= 4 && at + p[0] + 3 <= len && p[p[0] + 1] == 0x30)
				burst = p[p[0] + 2];
			if (type == 3) {
				if (d->speed >= 3) {
					iv = MAX(iv, 1) - 1;
				} else {
					int k = 0;
					while (1 << (k + 1) <= MAX(iv, 1))
						k++;
					iv = k + 3;
				}
			} else {
				iv = 0;
			}
			struct ring *r = kmalloc(sizeof *r);
			if (!r || !ring_init(r))
				return -ENOMEM;
			d->ep[ep] = r;
			fill_ep(d, ep, type + (isin ? 4 : 0), packet, burst, iv);
			add |= 1u << ep;
			top = MAX(top, ep);
			if (isin)
				in = ep, in_size = packet;
			else
				out = ep;
			if (kind != 3 || (in && out))
				found_kind = kind, f_iface = iface, f_in = in, f_out = out, f_size = in_size;
		}
	}
	int e = control(d, 0, 9, cfg[5], 0, NULL, 0);
	if (e)
		return e;
	if (!found_kind)
		return 0;
	u32 *ctl = context(d, d->in, 0), *slot = context(d, d->in, 1), *now = context(d, d->ctx, 0);
	ctl[0] = 0;
	ctl[1] = add;
	memcpy(slot, now, 32);
	slot[0] = (slot[0] & 0x07ffffff) | top << 27;
	slot[3] = 0;
	if (found_kind == 4) {
		u8 *hd = d->hc->ctx_size ? kzalloc(64) : NULL;
		if (!hd || control(d, 0xa0, 6, d->speed >= 4 ? 0x2a00 : 0x2900, 0, hd, d->speed >= 4 ? 12 : 9))
			return -EIO;
		d->is_hub = true;
		d->hub_ports = MIN((int)hd[2], 15);
		slot[0] |= 1 << 26;
		slot[1] = (slot[1] & 0xffffff) | d->hub_ports << 24;
		if (d->speed == 3)
			slot[2] |= (hd[3] >> 5 & 3) << 16;
		kfree(hd);
	}
	e = command(d->hc, virt_to_phys(d->in), T_CONFIGURE << 10 | d->slot << 24);
	if (e)
		return e;
	if (found_kind == 1 || found_kind == 2) {
		hid_start(d, f_iface, f_in, f_size, found_kind == 1);
	} else if (found_kind == 3) {
		msc_start(d, f_iface, f_in, f_out);
	} else {
		for (int p = 1; p <= d->hub_ports; p++)
			control(d, 0x23, 3, 8, p, NULL, 0);       // power on
		sleep_ms(100);
		kdebug("usb: hub with %d ports\n", d->hub_ports);
	}
	return 0;
}

static struct usb_dev *new_device(struct hc *h, struct usb_dev *parent, int root_port, int hub_port, int speed)
{
	static const u16 ep0[8] = { 8, 8, 8, 64, 512, 512, 512, 512 };
	struct usb_dev *d = kzalloc(sizeof *d);
	struct page *a = page_alloc(0, GFP_ZERO), *b = page_alloc(0, GFP_ZERO);
	u8 *buf = kzalloc(1024);
	struct ring *r = kmalloc(sizeof *r);
	if (!d || !a || !b || !buf || !r || !ring_init(r))
		return NULL;
	d->hc = h;
	d->parent = parent;
	d->root_port = root_port;
	d->hub_port = hub_port;
	d->speed = speed;
	d->ctx = page_virt(a);
	d->in = page_virt(b);
	d->ep[1] = r;
	if (parent) {
		d->depth = parent->depth + 1;
		d->route = parent->route | (u32)hub_port << parent->depth * 4;
	}
	if (d->depth > 5 || command(h, 0, T_ENABLE_SLOT << 10)) {
		kfree(buf);
		return NULL;
	}
	d->slot = h->cmd_slot;
	h->devs[d->slot] = d;
	h->dcbaa[d->slot] = virt_to_phys(d->ctx);
	u32 *ctl = context(d, d->in, 0), *slot = context(d, d->in, 1);
	ctl[1] = 3;
	slot[0] = d->route | speed << 20 | 1 << 27;
	slot[1] = root_port << 16;
	if (speed < 3) {                                  // slow device behind a fast hub: the hub translates
		int port = hub_port;
		for (struct usb_dev *u = parent; u; port = u->hub_port, u = u->parent)
			if (u->speed == 3) {
				slot[2] = u->slot | port << 8;
				break;
			}
	}
	fill_ep(d, 1, 4, ep0[speed & 7], 0, 0);
	int e = command(h, virt_to_phys(d->in), T_ADDRESS << 10 | d->slot << 24);
	if (e) {
		kdebug("usb: port %d.%d: no address (%u)\n", root_port, hub_port, h->cmd_x.left);
		goto fail;
	}
	sleep_ms(10);
	if ((e = control(d, 0x80, 6, 0x100, 0, buf, 8)))
		goto fail;
	int packet = speed >= 4 ? 1 << buf[7] : buf[7];
	if (packet != ep0[speed & 7] && packet >= 8) {
		context(d, d->in, 0)[1] = 2;
		fill_ep(d, 1, 4, packet, 0, 0);
		if ((e = command(h, virt_to_phys(d->in), T_EVALUATE << 10 | d->slot << 24)))
			goto fail;
	}
	if ((e = control(d, 0x80, 6, 0x100, 0, buf, 18)))
		goto fail;
	d->vendor = buf[8] | buf[9] << 8;
	d->product = buf[10] | buf[11] << 8;
	d->class = buf[4];
	kdebug("usb: port %d.%d: device %04x:%04x, class %u, speed %d\n", root_port, hub_port, d->vendor, d->product, d->class, speed);
	if ((e = control(d, 0x80, 6, 0x200, 0, buf, 9)))
		goto fail;
	int len = MIN(buf[2] | buf[3] << 8, 1024);
	if ((e = control(d, 0x80, 6, 0x200, 0, buf, len)))
		goto fail;
	if ((e = configure(d, buf, len)))
		goto fail;
	kfree(buf);
	return d;
fail:
	kprintf("usb: the device at port %d.%d does not work (%d)\n", root_port, hub_port, e);
	kfree(buf);
	unplug(d);
	return NULL;
}

// ---- plugging in and out ----------------------------------------------------------------

static u32 port_read(struct hc *h, int p) { return r32(h->op, 0x400 + (p - 1) * 16); }
static void port_write(struct hc *h, int p, u32 set)      // without touching the bits that clear when written
{
	w32(h->op, 0x400 + (p - 1) * 16, (port_read(h, p) & ~0x80ff01ffu & ~0x00fe0002u) | (port_read(h, p) & 0x0e00c200) | set);
}

static void check_root(struct hc *h, int p)
{
	u32 s = port_read(h, p);
	port_write(h, p, s & 0x00fe0000);                 // seen
	bool there = s & 1;
	if (h->root[p] && (!there || s & 1 << 17)) {
		unplug(h->root[p]);
		h->root[p] = NULL;
	}
	if (!there || h->root[p])
		return;
	sleep_ms(100);                                    // contacts bounce
	if (!(port_read(h, p) & 1))
		return;
	if (!(port_read(h, p) & 2)) {                     // USB 2 needs a reset first
		port_write(h, p, 1 << 4);
		for (int i = 0; i < 50 && !(port_read(h, p) & 1 << 21); i++)
			sleep_ms(10);
		port_write(h, p, 1 << 21);
		sleep_ms(20);
	}
	s = port_read(h, p);
	if ((s & 3) != 3) {
		kdebug("usb: port %d does not come up (%x)\n", p, s);
		return;
	}
	h->root[p] = new_device(h, NULL, p, 0, s >> 10 & 15);
}

static void check_hub(struct usb_dev *d)
{
	u32 *st = kzalloc(64);
	if (!st)
		return;
	for (int p = 1; p <= d->hub_ports && !d->gone; p++) {
		if (control(d, 0xa3, 0, 0, p, st, 4))
			break;
		u32 s = *st;
		if (s >> 16 & 1)
			control(d, 0x23, 1, 16, p, NULL, 0);
		bool there = s & 1;
		if (d->child[p] && (!there || s >> 16 & 1)) {
			unplug(d->child[p]);
			d->child[p] = NULL;
		}
		if (!there || d->child[p] || (s >> 16 & 1) == 0)
			continue;
		sleep_ms(100);
		control(d, 0x23, 3, 4, p, NULL, 0);       // reset
		for (int i = 0; i < 50; i++) {
			sleep_ms(10);
			if (control(d, 0xa3, 0, 0, p, st, 4) || *st >> 20 & 1)
				break;
		}
		control(d, 0x23, 1, 20, p, NULL, 0);
		sleep_ms(20);
		if (control(d, 0xa3, 0, 0, p, st, 4) || !(*st & 2))
			continue;
		int speed = d->speed >= 4 ? d->speed : *st >> 9 & 1 ? 2 : *st >> 10 & 1 ? 3 : 1;
		d->child[p] = new_device(d->hc, d, d->root_port, p, speed);
	}
	kfree(st);
	for (int p = 1; p <= d->hub_ports; p++)
		if (d->child[p] && d->child[p]->is_hub)
			check_hub(d->child[p]);
}

static bool any_hub(struct hc *h)
{
	for (int p = 1; p <= h->ports; p++)
		if (h->root[p] && h->root[p]->is_hub)
			return true;
	return false;
}

static struct completion first_look = { false, WAITQ_INIT(first_look.wait) };
static int looking;

static void usb_thread(void *arg)
{
	struct hc *h = arg;
	sleep_ms(100);
	h->changed = true;
	for (bool first = true;; first = false) {
		if (h->changed || first) {
			h->changed = false;
			for (int p = 1; p <= h->ports; p++)
				check_root(h, p);
		}
		for (int p = 1; p <= h->ports; p++)
			if (h->root[p] && h->root[p]->is_hub)
				check_hub(h->root[p]);
		if (first && !--looking) {
			first_look.done = true;
			wake_all(&first_look.wait);
		}
		if (any_hub(h))                           // hubs are asked twice a second
			wait_event_state(&h->work, h->changed, T_WAITING, now_ns() + NSEC / 2);
		else
			wait_event(&h->work, h->changed);
	}
}

// ---- the controller ---------------------------------------------------------------------

static bool wait_bit(volatile u8 *r, int o, u32 bit, bool set, int ms)
{
	for (int i = 0; i < ms * 10; i++) {
		if (!!(r32(r, o) & bit) == set)
			return true;
		udelay(100);
	}
	return false;
}

static int xhci_probe(struct pci_dev *d)
{
	struct hc *h = kzalloc(sizeof *h);
	pci_enable(d);
	if (!h || !(h->cap = pci_map_bar(d, 0, NULL)))
		return -ENODEV;
	h->op = h->cap + (r32(h->cap, 0) & 0xff);
	u32 p1 = r32(h->cap, 4), p2 = r32(h->cap, 8), hc1 = r32(h->cap, 0x10);
	h->slots = p1 & 0xff;
	h->ports = MIN((int)(p1 >> 24), 63);
	h->ctx_size = hc1 & 4 ? 64 : 32;
	h->db = (void *)(h->cap + (r32(h->cap, 0x14) & ~3u));
	h->rt = h->cap + (r32(h->cap, 0x18) & ~31u);
	for (u32 x = (hc1 >> 16) * 4; x;) {               // take over from the firmware
		u32 v = r32(h->cap, x);
		if ((v & 0xff) == 1) {
			w32(h->cap, x, v | 1 << 24);
			wait_bit(h->cap, x, 1 << 16, false, 1000);
			w32(h->cap, x + 4, (r32(h->cap, x + 4) & 0x1f1fee) | 0xe0000000);
		}
		x = v >> 8 & 0xff ? x + (v >> 8 & 0xff) * 4 : 0;
	}
	w32(h->op, 0, r32(h->op, 0) & ~1u);
	wait_bit(h->op, 4, 1, true, 100);
	w32(h->op, 0, 2);
	if (!wait_bit(h->op, 0, 2, false, 1000) || !wait_bit(h->op, 4, 1 << 11, false, 1000))
		return -EIO;

	struct page *dc = page_alloc(0, GFP_ZERO), *ev = page_alloc(0, GFP_ZERO), *seg = page_alloc(0, GFP_ZERO);
	if (!dc || !ev || !seg || !ring_init(&h->cmd))
		return -ENOMEM;
	h->dcbaa = page_virt(dc);
	int scratch = (p2 >> 21 & 31) << 5 | p2 >> 27;
	if (scratch) {
		u64 *list = page_virt(page_alloc(0, GFP_ZERO));
		for (int i = 0; i < MIN(scratch, 512); i++) {
			struct page *s = page_alloc(0, GFP_ZERO);
			if (!s)
				return -ENOMEM;
			list[i] = page_to_phys(s);
		}
		h->dcbaa[0] = virt_to_phys(list);
	}
	h->ev = page_virt(ev);
	h->ev_cycle = 1;
	u64 *es = page_virt(seg);
	es[0] = page_to_phys(ev);
	es[1] = RING;
	w32(h->op, 0x38, h->slots);
	w64(h->op, 0x30, page_to_phys(dc));
	w64(h->op, 0x18, virt_to_phys(h->cmd.t) | 1);
	w32(h->rt, 0x20 + 8, 1);
	w64(h->rt, 0x20 + 0x18, page_to_phys(ev));
	w64(h->rt, 0x20 + 0x10, page_to_phys(seg));
	w32(h->rt, 0x20 + 4, 4000);                       // at most one interrupt per millisecond
	mutex_init(&h->cmd_lock);
	waitq_init(&h->work);
	if (pci_irq(d, hc_irq, h) < 0) {
		h->polling = true;
		h->poll.fn = hc_poll;
		timer_start(&h->poll, now_ns() + 2 * MSEC);
	}
	w32(h->rt, 0x20, 3);
	w32(h->op, 0, 1 | 4);
	if (!wait_bit(h->op, 4, 1, false, 100))
		return -EIO;
	kdebug("usb: controller with %d ports\n", h->ports);
	looking++;
	kthread("usb", usb_thread, h);
	return 0;
}

static bool xhci_match(struct pci_dev *d) { return d->class == 12 && d->subclass == 3 && d->prog == 0x30; }
static struct pci_driver xhci = { .name = "xhci", .match = xhci_match, .probe = xhci_probe };
void xhci_register(void) { pci_register(&xhci); }

// lets start-up wait until everything that was plugged in before has been seen
void usb_settle(void)
{
	if (looking)
		wait_event_state(&first_look.wait, first_look.done, T_WAITING, now_ns() + 8 * NSEC);
}
void usb_init(void) {}
