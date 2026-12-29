// Terminals: line editing, echo, Ctrl-C and friends, and which program is in the foreground.
#include "dev.h"
#include "fs.h"

enum { ISTRIP = 040, INLCR = 0100, IGNCR = 0200, ICRNL = 0400, IXON = 02000, IUTF8 = 040000 };
enum { OPOST = 1, ONLCR = 4, OCRNL = 010, ONLRET = 040 };
enum { ISIG = 1, ICANON = 2, ECHO = 010, ECHOE = 020, ECHOK = 040, ECHONL = 0100, NOFLSH = 0200, TOSTOP = 0400, ECHOCTL = 01000, ECHOKE = 04000, IEXTEN = 0100000 };
enum { VINTR, VQUIT, VERASE, VKILL, VEOF, VTIME, VMIN, VSWTC, VSTART, VSTOP, VSUSP, VEOL, VREPRINT, VDISCARD, VWERASE, VLNEXT, VEOL2 };
#define EOF_MARK 0x100

struct termios { u32 iflag, oflag, cflag, lflag; u8 line, cc[19]; };
struct termios2 { struct termios t; u32 ispeed, ospeed; };
struct winsize { u16 rows, cols, x, y; };

struct tty {
	const char *name;
	u32 rdev;
	struct termios2 tio;
	struct winsize ws;
	u16 q[4096];                                      // finished input
	u32 head, used, lines;
	char line[4096];                                  // the line being typed
	u32 len, col;
	bool literal, stopped, graphics, kbd_off;
	int session, pgrp;
	struct waitq rd, wr;
	void (*out)(struct tty *t, const char *s, size_t n);
};

struct tty *console_tty, *screen_tty;
static struct tty *ttys[8];
static int tty_count;
static const struct file_ops tty_fops;

static const struct termios2 sane = {
	{ ICRNL | IXON | IUTF8, OPOST | ONLCR, 0xbf, ISIG | ICANON | ECHO | ECHOE | ECHOK | ECHOCTL | ECHOKE | IEXTEN, 0,
	  { 3, 28, 127, 21, 4, 0, 1, 0, 17, 19, 26, 0, 18, 15, 23, 22, 0 } }, 38400, 38400,
};

u32 tty_dev(struct tty *t) { return t ? t->rdev >> 20 << 8 | (t->rdev & 255) : 0; }
int tty_pgrp(struct tty *t) { return t->pgrp; }

// ---- output -----------------------------------------------------------------------------

static void put(struct tty *t, const char *s, size_t n)
{
	if (!(t->tio.t.oflag & OPOST)) {
		t->out(t, s, n);
		return;
	}
	size_t from = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] == '\n' && t->tio.t.oflag & ONLCR) {
			t->out(t, s + from, i - from);
			t->out(t, "\r\n", 2);
			from = i + 1;
		} else if (s[i] == '\r' && t->tio.t.oflag & OCRNL) {
			t->out(t, s + from, i - from);
			t->out(t, "\n", 1);
			from = i + 1;
		}
	}
	t->out(t, s + from, n - from);
}

static void echo(struct tty *t, u8 c)
{
	if (c < 32 && c != '\n' && c != '\t' && t->tio.t.lflag & ECHOCTL) {
		char b[2] = { '^', c + 64 };
		put(t, b, 2);
	} else if (c == 127 && t->tio.t.lflag & ECHOCTL) {
		put(t, "^?", 2);
	} else {
		put(t, (char *)&c, 1);
	}
}

// ---- input ------------------------------------------------------------------------------

static void push(struct tty *t, u16 c)
{
	if (t->used < ARRAY_LEN(t->q))
		t->q[(t->head + t->used++) % ARRAY_LEN(t->q)] = c;
}

static void commit(struct tty *t)
{
	for (u32 i = 0; i < t->len; i++)
		push(t, (u8)t->line[i]);
	t->len = 0;
	t->lines++;
	wake_all(&t->rd);
}

static void erase_one(struct tty *t)
{
	if (!t->len)
		return;
	u8 c = t->line[--t->len];
	while (t->tio.t.iflag & IUTF8 && (c & 0xc0) == 0x80 && t->len)     // a letter can be several bytes long
		c = t->line[--t->len];
	if (t->tio.t.lflag & ECHOE && t->tio.t.lflag & ECHO) {
		if (c == '\t') {
			put(t, "\b \b", 3);
		} else {
			put(t, "\b \b", 3);
			if (c < 32 && t->tio.t.lflag & ECHOCTL)
				put(t, "\b \b", 3);
		}
	}
}

static void flush_input(struct tty *t)
{
	t->used = t->len = t->lines = 0;
}

static void input_char(struct tty *t, u8 c)
{
	struct termios *o = &t->tio.t;
	if (o->iflag & ISTRIP)
		c &= 127;
	if (t->literal) {
		t->literal = false;
		goto plain;
	}
	if (o->lflag & ISIG && c) {
		int sig = c == o->cc[VINTR] ? SIGINT : c == o->cc[VQUIT] ? SIGQUIT : c == o->cc[VSUSP] ? SIGTSTP : 0;
		if (sig) {
			if (!(o->lflag & NOFLSH))
				flush_input(t);
			t->stopped = false;
			if (o->lflag & ECHO)
				echo(t, c);
			if (t->pgrp)
				kill_pgrp(t->pgrp, sig, NULL);
			wake_all(&t->wr);
			return;
		}
	}
	if (o->iflag & IXON && c) {
		if (c == o->cc[VSTOP]) {
			t->stopped = true;
			return;
		}
		if (c == o->cc[VSTART] || t->stopped) {
			t->stopped = false;
			wake_all(&t->wr);
			if (c == o->cc[VSTART])
				return;
		}
	}
	if (c == '\r') {
		if (o->iflag & IGNCR)
			return;
		if (o->iflag & ICRNL)
			c = '\n';
	} else if (c == '\n' && o->iflag & INLCR) {
		c = '\r';
	}
	if (o->lflag & ICANON) {
		if (c && c == o->cc[VERASE]) {
			erase_one(t);
			return;
		}
		if (c && c == o->cc[VKILL]) {
			while (t->len)
				erase_one(t);
			return;
		}
		if (c && c == o->cc[VWERASE] && o->lflag & IEXTEN) {
			while (t->len && t->line[t->len - 1] == ' ')
				erase_one(t);
			while (t->len && t->line[t->len - 1] != ' ')
				erase_one(t);
			return;
		}
		if (c && c == o->cc[VLNEXT] && o->lflag & IEXTEN) {
			t->literal = true;
			return;
		}
		if (c && c == o->cc[VEOF]) {
			commit(t);
			push(t, EOF_MARK);
			return;
		}
		if (c == '\n' || (c && (c == o->cc[VEOL] || c == o->cc[VEOL2]))) {
			if (o->lflag & (ECHO | ECHONL))
				put(t, (char *)&c, 1);
			t->line[t->len++] = c;
			commit(t);
			return;
		}
plain:
		if (o->lflag & ICANON) {
			if (t->len + 2 >= sizeof t->line)
				return;
			t->line[t->len++] = c;
			if (o->lflag & ECHO)
				echo(t, c);
			return;
		}
	}
	push(t, c);
	if (o->lflag & ECHO)
		echo(t, c);
	wake_all(&t->rd);
}

void tty_input(struct tty *t, const char *s, size_t n)
{
	if (t->kbd_off)
		return;
	for (size_t i = 0; i < n; i++)
		input_char(t, s[i]);
}

// ---- job control ------------------------------------------------------------------------

static int check_foreground(struct tty *t, int sig)
{
	struct proc *p = cur_proc();
	if (p->tty != t || !t->pgrp || p->pgid == t->pgrp)
		return 0;
	struct sigaction *a = &p->sighand->act[sig - 1];
	if (a->handler == 1 || current_thread()->blocked & SIGBIT(sig))
		return sig == SIGTTIN ? -EIO : 0;
	kill_pgrp(p->pgid, sig, NULL);
	return -ERESTART;
}

static struct tty *file_tty(struct file *f) { return f->priv; }

void tty_hangup_session(struct proc *p)
{
	struct tty *t = p->tty;
	if (!t || t->session != p->sid)
		return;
	if (t->pgrp)
		kill_pgrp(t->pgrp, SIGHUP, NULL);
	if (t->pgrp)
		kill_pgrp(t->pgrp, SIGCONT, NULL);
	t->session = t->pgrp = 0;
	t->tio = sane;
	t->graphics = t->kbd_off = false;
	struct proc *q;
	list_for(q, &all_procs, all)
		if (q->tty == t)
			q->tty = NULL;
}

void tty_maybe_ctty(struct file *f)
{
	struct proc *p = cur_proc();
	struct tty *t = f->ops == &tty_fops ? file_tty(f) : NULL;
	if (t && p->sid == p->pid && !p->tty && !t->session) {
		p->tty = t;
		t->session = p->sid;
		t->pgrp = p->pgid;
	}
}

// ---- file -------------------------------------------------------------------------------

static int tty_open(struct inode *i, struct file *f)
{
	struct tty *t = NULL;
	if (i->rdev == MKDEV(5, 0))
		t = cur_proc()->tty;
	else if (i->rdev == MKDEV(5, 1) || i->rdev == MKDEV(4, 0))
		t = console_tty;
	for (int k = 0; k < tty_count && !t; k++)
		if (ttys[k]->rdev == i->rdev)
			t = ttys[k];
	f->priv = t;
	return t ? 0 : -ENXIO;
}

static bool ready(struct tty *t)
{
	return t->tio.t.lflag & ICANON ? t->lines > 0 : t->used >= MAX((u32)t->tio.t.cc[VMIN], 1u);
}

static ssize_t tty_read(struct file *f, void *user, size_t n, u64 *pos)
{
	struct tty *t = file_tty(f);
	(void)pos;
	if (!n)
		return 0;
	int e = check_foreground(t, SIGTTIN);
	if (e)
		return e;
	bool canon = t->tio.t.lflag & ICANON;
	u8 vmin = t->tio.t.cc[VMIN], vtime = t->tio.t.cc[VTIME];
	if (!ready(t) && !(!canon && t->used && vmin <= t->used)) {
		if (f->flags & O_NONBLOCK) {
			if (canon || !t->used)
				return -EAGAIN;
		} else if (!canon && !vmin) {
			if (!t->used && vtime)
				wait_event_until(&t->rd, t->used, now_ns() + vtime * 100 * MSEC);
			if (!t->used)
				return 0;
		} else if (!canon && vtime) {             // the clock starts with the first letter
			e = wait_event_intr(&t->rd, t->used);
			u32 had = 0;
			while (!e && t->used < vmin && had != t->used) {
				had = t->used;
				wait_event_until(&t->rd, t->used != had, now_ns() + vtime * 100 * MSEC);
			}
		} else {
			e = wait_event_intr(&t->rd, ready(t) || canon != !!(t->tio.t.lflag & ICANON));
		}
		if (e)
			return e;
		if (canon != !!(t->tio.t.lflag & ICANON))
			return tty_read(f, user, n, pos);
	}
	size_t done = 0;
	u8 tmp[256];
	while (done < n && t->used) {
		size_t k = 0;
		bool end = false;
		while (k < sizeof tmp && done + k < n && t->used && !end) {
			u16 c = t->q[t->head];
			t->head = (t->head + 1) % ARRAY_LEN(t->q);
			t->used--;
			if (c == EOF_MARK) {
				end = true;
				break;
			}
			tmp[k++] = c;
			if (canon && (c == '\n' || (c && (c == t->tio.t.cc[VEOL] || c == t->tio.t.cc[VEOL2])))) {
				end = true;
				t->lines -= !!t->lines;
			}
		}
		if (end && !(k && canon && tmp[k - 1] == '\n'))
			t->lines -= !!t->lines;
		// a line that ends exactly at the end of the buffer with ^D: take the mark along
		if (!end && canon && done + k == n && t->used && t->q[t->head] == EOF_MARK) {
			t->head = (t->head + 1) % ARRAY_LEN(t->q);
			t->used--;
			t->lines -= !!t->lines;
		}
		if (copy_to_user((u8 *)user + done, tmp, k))
			return done ? (ssize_t)done : -EFAULT;
		done += k;
		if (end)
			break;
	}
	return done;
}

static ssize_t tty_write(struct file *f, const void *user, size_t n, u64 *pos)
{
	struct tty *t = file_tty(f);
	(void)pos;
	if (t->tio.t.lflag & TOSTOP) {
		int e = check_foreground(t, SIGTTOU);
		if (e)
			return e;
	}
	size_t done = 0;
	char tmp[512];
	while (done < n) {
		size_t part = MIN(n - done, sizeof tmp);
		if (t->stopped) {
			if (f->flags & O_NONBLOCK)
				return done ? (ssize_t)done : -EAGAIN;
			int e = wait_event_intr(&t->wr, !t->stopped);
			if (e)
				return done ? (ssize_t)done : e;
		}
		if (copy_from_user(tmp, (const u8 *)user + done, part))
			return done ? (ssize_t)done : -EFAULT;
		put(t, tmp, part);
		done += part;
		if (done < n) {
			kernel_breather();
			if (signal_pending(current_thread()))
				break;
		}
	}
	return done;
}

static u32 tty_poll(struct file *f, struct polltable *pt)
{
	struct tty *t = file_tty(f);
	poll_wait(pt, &t->rd);
	poll_wait(pt, &t->wr);
	return (ready(t) ? POLLIN | POLLRDNORM : 0) | (t->stopped ? 0 : POLLOUT | POLLWRNORM);
}

static int set_termios(struct tty *t, const void *user, bool two, bool flush)
{
	struct termios2 n = t->tio;
	int e = check_foreground(t, SIGTTOU);
	if (e)
		return e;
	if (copy_from_user(&n, user, two ? sizeof n : sizeof n.t))
		return -EFAULT;
	if (flush)
		flush_input(t);
	bool was = t->tio.t.lflag & ICANON;
	t->tio = n;
	if (was && !(n.t.lflag & ICANON)) {               // what was typed so far is there at once
		for (u32 i = 0; i < t->len; i++)
			push(t, (u8)t->line[i]);
		t->len = t->lines = 0;
	} else if (!was && n.t.lflag & ICANON) {
		t->lines = 0;
		for (u32 i = 0; i < t->used; i++)
			t->lines += t->q[(t->head + i) % ARRAY_LEN(t->q)] == '\n';
	}
	wake_all(&t->rd);
	return 0;
}

static i64 tty_ioctl(struct file *f, u32 cmd, u64 arg)
{
	struct tty *t = file_tty(f);
	struct proc *p = cur_proc();
	void *u = (void *)arg;
	int v, e;
	switch (cmd) {
	case 0x5401: return copy_to_user(u, &t->tio.t, sizeof t->tio.t);
	case 0x802c542a: return copy_to_user(u, &t->tio, sizeof t->tio);
	case 0x5402: case 0x5403: return set_termios(t, u, false, false);
	case 0x5404: return set_termios(t, u, false, true);
	case 0x402c542b: case 0x402c542c: return set_termios(t, u, true, false);
	case 0x402c542d: return set_termios(t, u, true, true);
	case 0x5409: case 0x5425: return 0;                                     // break, drain
	case 0x540a:
		t->stopped = arg == 0;
		if (!t->stopped)
			wake_all(&t->wr);
		return 0;
	case 0x540b:
		if (arg != 1)
			flush_input(t);
		return 0;
	case 0x540e:                                                            // TIOCSCTTY
		if (p->sid != p->pid || (p->tty && p->tty != t))
			return -EPERM;
		if (t->session && t->session != p->sid) {
			if (!is_root() || arg != 1)
				return -EPERM;
			struct proc *q;
			list_for(q, &all_procs, all)
				if (q->tty == t)
					q->tty = NULL;
		}
		p->tty = t;
		t->session = p->sid;
		t->pgrp = p->pgid;
		return 0;
	case 0x5422:                                                            // TIOCNOTTY
		if (p->tty != t)
			return -ENOTTY;
		if (p->sid == p->pid)
			tty_hangup_session(p);
		p->tty = NULL;
		return 0;
	case 0x540f:
		return p->tty == t ? put_user(t->pgrp, (int *)u) : -ENOTTY;
	case 0x5410: {
		if (p->tty != t || t->session != p->sid)
			return -ENOTTY;
		if (get_user(v, (int *)u))
			return -EFAULT;
		if ((e = check_foreground(t, SIGTTOU)))
			return e;
		bool ok = false;
		struct proc *q;
		list_for(q, &all_procs, all)
			ok = ok || (q->pgid == v && q->sid == p->sid);
		if (!ok)
			return -EPERM;
		t->pgrp = v;
		return 0;
	}
	case 0x5429: return p->tty == t ? put_user(t->session, (int *)u) : -ENOTTY;
	case 0x5413: return copy_to_user(u, &t->ws, sizeof t->ws);
	case 0x5414:
		if (copy_from_user(&t->ws, u, sizeof t->ws))
			return -EFAULT;
		if (t->pgrp)
			kill_pgrp(t->pgrp, SIGWINCH, NULL);
		return 0;
	case 0x541b: return put_user((int)t->used, (int *)u);
	case 0x5411: return put_user(0, (int *)u);
	case 0x5421:
		if (get_user(v, (int *)u))
			return -EFAULT;
		f->flags = v ? f->flags | O_NONBLOCK : f->flags & ~O_NONBLOCK;
		return 0;
	}
	if (t == screen_tty && MAJOR(t->rdev) == 4 && MINOR(t->rdev) < 64) {   // taking over the screen
		switch (cmd) {
		case 0x4b3a:                                                    // KDSETMODE
			t->graphics = arg == 1;
			console_blank(t->graphics);
			return 0;
		case 0x4b3b: return put_user((int)t->graphics, (int *)u);
		case 0x4b45:                                                    // KDSKBMODE
			t->kbd_off = arg == 4 || arg == 0 || arg == 2;
			return 0;
		case 0x4b44: return put_user(t->kbd_off ? 4 : 3, (int *)u);
		case 0x4b51: t->kbd_off = arg; return 0;                        // KDSKBMUTE
		case 0x4b33: return put_user((char)2, (char *)u);               // KDGKBTYPE
		case 0x5600: return put_user(1, (int *)u);                      // VT_OPENQRY
		case 0x5603: {
			u16 s[3] = { 1, 0, 2 };
			return copy_to_user(u, s, sizeof s);
		}
		case 0x5601: case 0x5602: case 0x5605: case 0x5606: case 0x5607: return 0;
		}
	}
	return -ENOTTY;
}

static i64 tty_seek(struct file *f, i64 o, int w) { (void)f, (void)o, (void)w; return -ESPIPE; }
static const struct file_ops tty_fops = { .open = tty_open, .read = tty_read, .write = tty_write, .poll = tty_poll, .ioctl = tty_ioctl, .seek = tty_seek };

void tty_winsize(struct tty *t, int cols, int rows)
{
	t->ws.cols = cols;
	t->ws.rows = rows;
	if (t->pgrp)
		kill_pgrp(t->pgrp, SIGWINCH, NULL);
}

struct tty *tty_new(const char *name, int minor, void (*out)(struct tty *t, const char *s, size_t n))
{
	struct tty *t = kzalloc(sizeof *t);
	ASSERT(t && tty_count < (int)ARRAY_LEN(ttys));
	t->name = name;
	t->rdev = MKDEV(4, minor);
	t->tio = sane;
	t->out = out;
	t->ws = (struct winsize){ 25, 80, 0, 0 };
	waitq_init(&t->rd);
	waitq_init(&t->wr);
	ttys[tty_count++] = t;
	dev_register_char(t->rdev, name, 0620, &tty_fops);
	return t;
}

void open_console(void)
{
	struct dentry *d;
	struct file *f;
	if (path_lookup(root_dentry, "/dev/console", 0, &d))
		return;
	if (!file_open(d, O_RDWR, &f)) {
		file_get(f);
		file_get(f);
		for (int i = 0; i < 3; i++)
			fd_install(f, false);
	}
	dput(d);
}

static void screen_out(struct tty *t, const char *s, size_t n)
{
	(void)t;
	console_write(s, n);
}

void tty_init(void)
{
	int c, r;
	console_tty = screen_tty = tty_new("tty1", 1, screen_out);
	console_size(&c, &r);
	console_tty->ws.cols = c;
	console_tty->ws.rows = r;
	dev_register_char(MKDEV(4, 0), "tty0", 0620, &tty_fops);
	dev_register_char(MKDEV(5, 0), "tty", 0666, &tty_fops);
	dev_register_char(MKDEV(5, 1), "console", 0600, &tty_fops);
	mem_devices_init();
}

// ---- serial line ------------------------------------------------------------------------

static bool have_serial;
static struct tty *serial_tty;

void serial_early_init(void)
{
	outb(0x3f8 + 1, 0);
	outb(0x3f8 + 3, 0x80);
	outb(0x3f8, 1);
	outb(0x3f8 + 1, 0);
	outb(0x3f8 + 3, 3);
	outb(0x3f8 + 2, 7);
	outb(0x3f8 + 4, 0xb);
	outb(0x3f8 + 7, 0xa5);
	have_serial = inb(0x3f8 + 7) == 0xa5;
}

void serial_write(const char *s, size_t n)
{
	if (!have_serial)
		return;
	for (size_t i = 0; i < n; i++) {
		if (s[i] == '\n' && (!i || s[i - 1] != '\r')) {
			while (!(inb(0x3f8 + 5) & 0x20))
				;
			outb(0x3f8, '\r');
		}
		for (int k = 0; k < 100000 && !(inb(0x3f8 + 5) & 0x20); k++)
			;
		outb(0x3f8, s[i]);
	}
}

static void serial_out(struct tty *t, const char *s, size_t n)
{
	(void)t;
	for (size_t i = 0; i < n; i++) {
		for (int k = 0; k < 100000 && !(inb(0x3f8 + 5) & 0x20); k++)
			;
		outb(0x3f8, s[i]);
	}
}

static void serial_irq(void *arg)
{
	(void)arg;
	while (inb(0x3f8 + 5) & 1) {
		char c = inb(0x3f8);
		tty_input(serial_tty, &c, 1);
	}
	inb(0x3f8 + 2);
}

void serial_init(void)
{
	char name[16];
	if (!have_serial)
		return;
	serial_tty = tty_new("ttyS0", 64, serial_out);
	serial_tty->ws.cols = 100;
	serial_tty->ws.rows = 30;
	if (!irq_isa(4, serial_irq, NULL))
		outb(0x3f8 + 1, 1);
	if (cmdline_get("console", name, sizeof name) && !strncmp(name, "ttyS0", 5))
		console_tty = serial_tty;
}
