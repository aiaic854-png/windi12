// Keyboards and mice, whatever they are plugged into. Programs read them from
// /dev/input/event*, in the same format as on Linux; the console gets the keys as text.
#include "dev.h"

struct ievent { u64 sec, usec; u16 type, code; i32 value; };
struct reader { struct list node; struct ievent q[256]; u32 head, used; bool dropped; struct waitq wait; struct input_dev *dev; };

static struct input_dev *devs;
static struct list readers = LIST_INIT(readers);
static struct input_dev *grabbed;
static u8 key_down[96];
static const struct file_ops event_fops;

// ---- letters ----------------------------------------------------------------------------

static const char plain[] = "\0\0331234567890-=\177\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
static const char shifted[] = "\0\033!@#$%^&*()_+\177\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
static bool shift, ctrl, alt, caps, numlock = true;

bool __attribute__((weak)) tty_app_cursor(void) { return false; }

static void type(const char *s) { tty_input(console_tty, s, strlen(s)); }

void console_key(int code, bool down, bool repeat)
{
	extern void console_scroll(int lines);
	char b[8];
	switch (code) {
	case 42: case 54: shift = down; return;
	case 29: case 97: ctrl = down; return;
	case 56: case 100: alt = down; return;
	case 58:
		if (down && !repeat)
			caps = !caps;
		return;
	case 69:
		if (down && !repeat)
			numlock = !numlock;
		return;
	}
	if (!down || !console_tty)
		return;
	if (ctrl && alt && code == 111) {                 // Ctrl+Alt+Del
		if (init_proc)
			send_signal(init_proc, SIGINT, NULL);
		return;
	}
	if (shift && (code == 104 || code == 109)) {
		console_scroll(code == 104 ? 1 : -1);
		return;
	}
	bool app = tty_app_cursor();
	static const struct { u8 code; const char *s; } special[] = {
		{ 103, "[A" }, { 108, "[B" }, { 106, "[C" }, { 105, "[D" }, { 102, "[1~" }, { 107, "[4~" }, { 104, "[5~" }, { 109, "[6~" },
		{ 110, "[2~" }, { 111, "[3~" }, { 59, "[[A" }, { 60, "[[B" }, { 61, "[[C" }, { 62, "[[D" }, { 63, "[[E" }, { 64, "[17~" },
		{ 65, "[18~" }, { 66, "[19~" }, { 67, "[20~" }, { 68, "[21~" }, { 87, "[23~" }, { 88, "[24~" },
	};
	for (u32 i = 0; i < ARRAY_LEN(special); i++) {
		if (special[i].code == code) {
			b[0] = 27;
			strlcpy(b + 1, special[i].s, 7);
			if (app && code >= 103 && code <= 108 && code != 104 && code != 107)
				b[1] = 'O';
			type(b);
			return;
		}
	}
	if (code >= 71 && code <= 83) {                   // number pad
		static const char pad[] = "789-456+1230.";
		static const u8 nav[] = { 102, 103, 104, 0, 105, 0, 106, 0, 107, 108, 109, 110, 111 };
		if (!numlock && nav[code - 71]) {
			console_key(nav[code - 71], true, repeat);
			return;
		}
		b[0] = pad[code - 71];
		b[1] = 0;
		type(b);
		return;
	}
	char c = 0;
	if (code == 96) c = '\r';
	else if (code == 98) c = '/';
	else if (code < (int)sizeof plain - 1) {
		c = shift ? shifted[code] : plain[code];
		if (caps && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
			c ^= 32;
	}
	if (!c)
		return;
	if (ctrl) {
		if (c == ' ' || c == '@' || c == '2')
			c = 0;
		else if ((c >= '@' && c <= '_') || (c >= 'a' && c <= 'z'))
			c &= 31;
		else if (c == '/')
			c = 31;
	}
	if (code == 15 && shift) {
		type("\033[Z");
		return;
	}
	if (alt)
		tty_input(console_tty, "\033", 1);
	tty_input(console_tty, &c, 1);
}

// ---- events -----------------------------------------------------------------------------

static void deliver(struct input_dev *d, int t, int code, int value)
{
	struct reader *r;
	u64 now = now_ns();
	list_for(r, &readers, node) {
		if (r->dev != d)
			continue;
		if (r->used == ARRAY_LEN(r->q)) {
			r->used = 0;                      // too slow: start afresh and say so
			r->dropped = true;
		}
		r->q[(r->head + r->used++) % ARRAY_LEN(r->q)] = (struct ievent){ now / NSEC, now % NSEC / 1000, t, code, value };
		if (t == EV_SYN)
			wake_all(&r->wait);
	}
}

void input_event(struct input_dev *d, int t, int code, int value)
{
	if (t == EV_KEY && code < 768) {
		bool was = key_down[code >> 3] >> (code & 7) & 1;
		if (value)
			key_down[code >> 3] |= 1 << (code & 7);
		else
			key_down[code >> 3] &= ~(1 << (code & 7));
		if (value && was)
			value = 2;                        // held down
		else if (!value && !was)
			return;
		if (code < 0x100 && !grabbed)
			console_key(code, value, value == 2);
	}
	deliver(d, t, code, value);
}

void input_sync(struct input_dev *d) { deliver(d, EV_SYN, 0, 0); }

void input_register(struct input_dev *d)
{
	static int count;
	char name[24];
	d->id = count++;
	d->next = devs;
	devs = d;
	snprintf(name, sizeof name, "input/event%d", d->id);
	dev_register_char(MKDEV(13, 64 + d->id), name, 0660, &event_fops);
	kprintf("input: %s\n", d->name);
}

static int event_open(struct inode *i, struct file *f)
{
	struct input_dev *d = devs;
	while (d && d->id != (int)MINOR(i->rdev) - 64)
		d = d->next;
	struct reader *r = d ? kzalloc(sizeof *r) : NULL;
	if (!r)
		return -ENODEV;
	r->dev = d;
	waitq_init(&r->wait);
	list_add(&readers, &r->node);
	f->priv = r;
	return 0;
}

static void event_release(struct file *f)
{
	struct reader *r = f->priv;
	if (grabbed == r->dev)
		grabbed = NULL;
	list_del(&r->node);
	kfree(r);
}

static ssize_t event_read(struct file *f, void *user, size_t n, u64 *pos)
{
	struct reader *r = f->priv;
	size_t done = 0;
	(void)pos;
	if (n < sizeof(struct ievent))
		return -EINVAL;
	if (!r->used) {
		if (f->flags & O_NONBLOCK)
			return -EAGAIN;
		int e = wait_event_intr(&r->wait, r->used);
		if (e)
			return e;
	}
	while (r->used && done + sizeof(struct ievent) <= n) {
		struct ievent e = r->q[r->head];
		if (r->dropped) {
			r->dropped = false;
			e.type = EV_SYN;
			e.code = 3;                       // SYN_DROPPED
			e.value = 0;
		} else {
			r->head = (r->head + 1) % ARRAY_LEN(r->q);
			r->used--;
		}
		if (copy_to_user((u8 *)user + done, &e, sizeof e))
			return -EFAULT;
		done += sizeof e;
	}
	return done;
}

static u32 event_poll(struct file *f, struct polltable *pt)
{
	struct reader *r = f->priv;
	poll_wait(pt, &r->wait);
	return r->used ? POLLIN | POLLRDNORM : 0;
}

static i64 give(u64 arg, u32 size, const void *d, u32 n)
{
	n = MIN(n, size);
	return copy_to_user((void *)arg, d, n) ? -EFAULT : (i64)n;
}

static i64 event_ioctl(struct file *f, u32 cmd, u64 arg)
{
	struct input_dev *d = ((struct reader *)f->priv)->dev;
	u32 nr = cmd & 0xff, size = cmd >> 16 & 0x3fff;
	u8 bits[96] = { 0 };
	if ((cmd >> 8 & 0xff) != 'E')
		return -ENOTTY;
	if (cmd == 0x40044590) {                          // EVIOCGRAB
		grabbed = arg ? d : NULL;
		return 0;
	}
	if (nr == 1)
		return put_user(0x10001, (int *)arg);
	if (nr == 2) {
		u16 id[4] = { d->keyboard ? 0x11 : 3, 1, d->id + 1, 1 };
		return copy_to_user((void *)arg, id, sizeof id);
	}
	if (nr == 6)
		return give(arg, size, d->name, strlen(d->name) + 1);
	if (nr == 7 || nr == 8)
		return -ENOENT;
	if (nr == 9)
		return give(arg, size, bits, 8);
	if (nr == 0x18)
		return give(arg, size, key_down, sizeof key_down);
	if (nr == 0x19 || nr == 0x1b)
		return give(arg, size, bits, 8);
	if (nr >= 0x20 && nr < 0x40) {
		int t = nr - 0x20;
		if (t == 0)
			bits[0] = d->keyboard ? 1 << EV_SYN | 1 << EV_KEY : 1 << EV_SYN | 1 << EV_KEY | 1 << EV_REL;
		else if (t == EV_KEY && d->keyboard)
			for (int i = 1; i < 128; i++)
				bits[i >> 3] |= 1 << (i & 7);
		else if (t == EV_KEY)
			bits[0x110 >> 3] = 7;
		else if (t == EV_REL && d->mouse)
			bits[0] = 1 << REL_X | 1 << REL_Y, bits[1] = 1 << (REL_WHEEL - 8);
		return give(arg, size, bits, sizeof bits);
	}
	if (nr == 0xa0)                                   // which clock the time stamps use
		return 0;
	return -EINVAL;
}

static const struct file_ops event_fops = { .open = event_open, .release = event_release, .read = event_read, .poll = event_poll, .ioctl = event_ioctl };

// While a program has the screen in graphics mode, keys must not also be typed into the shell
// behind it; it says so with KDSKBMODE (see tty.c).
void input_init(void) {}

// ---- PS/2 -------------------------------------------------------------------------------

static struct input_dev kbd = { .name = "PS/2 keyboard", .keyboard = true }, mouse = { .name = "PS/2 mouse", .mouse = true };

static bool ps2_wait(int bit, bool set)
{
	for (int i = 0; i < 10000; i++) {
		if (!!(inb(0x64) & bit) == set)
			return true;
		udelay(10);
	}
	return false;
}
static void ctl_write(u8 c) { ps2_wait(2, false); outb(0x64, c); }
static void data_write(u8 c) { ps2_wait(2, false); outb(0x60, c); }
static int data_read(void) { return ps2_wait(1, true) ? inb(0x60) : -1; }
static int mouse_cmd(u8 c) { ctl_write(0xd4); data_write(c); return data_read(); }

static const u8 e0_keys[128] = {
	[0x1c] = 96, [0x1d] = 97, [0x35] = 98, [0x37] = 99, [0x38] = 100, [0x47] = 102, [0x48] = 103, [0x49] = 104, [0x4b] = 105, [0x4d] = 106,
	[0x4f] = 107, [0x50] = 108, [0x51] = 109, [0x52] = 110, [0x53] = 111, [0x5b] = 125, [0x5c] = 126, [0x5d] = 127, [0x20] = 113, [0x2e] = 114, [0x30] = 115,
};

static void kbd_byte(u8 c)
{
	static int prefix, skip;
	if (skip) {
		skip--;
		return;
	}
	if (c == 0xe0) {
		prefix = 1;
		return;
	}
	if (c == 0xe1) {                                  // the Pause key sends five more
		skip = 5;
		return;
	}
	int code = prefix ? e0_keys[c & 127] : c & 127;
	if (prefix && ((c & 127) == 0x2a || (c & 127) == 0x36))
		code = 0;                                 // made-up shift keys
	prefix = 0;
	if (code && c != 0xfa && c != 0xfe) {
		input_event(&kbd, EV_KEY, code, !(c & 0x80));
		input_sync(&kbd);
	}
}

static u8 mouse_id;
static void mouse_byte(u8 c)
{
	static u8 p[4], n, buttons;
	static u64 last;
	u64 now = now_ns();
	if (n && now - last > 500 * MSEC)                 // lost a byte somewhere: start again
		n = 0;
	last = now;
	if (!n && !(c & 8))
		return;
	p[n++] = c;
	if (n < (mouse_id == 3 ? 4 : 3))
		return;
	n = 0;
	if (p[0] & 0xc0)
		return;
	int dx = p[1] - (p[0] << 4 & 0x100), dy = p[2] - (p[0] << 3 & 0x100);
	for (int b = 0; b < 3; b++)
		if ((p[0] ^ buttons) >> b & 1)
			input_event(&mouse, EV_KEY, 0x110 + b, p[0] >> b & 1);
	buttons = p[0] & 7;
	if (dx)
		input_event(&mouse, EV_REL, REL_X, dx);
	if (dy)
		input_event(&mouse, EV_REL, REL_Y, -dy);
	if (mouse_id == 3 && (i8)p[3])
		input_event(&mouse, EV_REL, REL_WHEEL, -(i8)p[3]);
	input_sync(&mouse);
}

static void ps2_irq(void *arg)
{
	(void)arg;
	for (int i = 0; i < 32; i++) {
		u8 s = inb(0x64);
		if (!(s & 1))
			break;
		u8 c = inb(0x60);
		if (s & 0x20)
			mouse_byte(c);
		else
			kbd_byte(c);
	}
}

void ps2_init(void)
{
	if (inb(0x64) == 0xff)
		return;                                   // no such controller
	ctl_write(0xad);
	ctl_write(0xa7);
	for (int i = 0; i < 100 && inb(0x64) & 1; i++)
		inb(0x60);
	ctl_write(0x20);
	int cfg = data_read();
	if (cfg < 0)
		return;
	ctl_write(0x60);
	data_write((cfg & ~0x33) | 0x40);                 // no interrupts yet, translate to the old key numbers
	ctl_write(0xae);
	ctl_write(0xa8);
	data_write(0xf4);                                 // keyboard: start sending
	bool have_kbd = data_read() == 0xfa;
	bool have_mouse = mouse_cmd(0xf6) == 0xfa;
	if (have_mouse) {
		static const u8 magic[] = { 0xf3, 200, 0xf3, 100, 0xf3, 80 };        // switches the wheel on
		for (u32 i = 0; i < sizeof magic; i++)
			mouse_cmd(magic[i]);
		if (mouse_cmd(0xf2) == 0xfa)
			mouse_id = data_read();
		mouse_cmd(0xf4);
	}
	for (int i = 0; i < 100 && inb(0x64) & 1; i++)
		inb(0x60);
	if (have_kbd) {
		input_register(&kbd);
		irq_isa(1, ps2_irq, NULL);
	}
	if (have_mouse) {
		input_register(&mouse);
		irq_isa(12, ps2_irq, NULL);
	}
	ctl_write(0x60);
	data_write((cfg & ~0x30) | 0x40 | have_kbd | have_mouse << 1);
}
