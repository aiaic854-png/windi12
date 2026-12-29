// Pseudo terminals: a terminal whose other end is not a screen but a program (/dev/ptmx).
// That's what a terminal window, "script" or a remote sign-in is made of.
#include "tty.h"

#define ROOM (16 * KB)
#define MAX_PTYS 256

struct pty {
	struct tty t;                                     // the inner end, /dev/pts/N
	int no, inner;                                    // how often the inner end is open
	bool outer, locked, was_open;
	u8 buf[ROOM];                                     // written inside, not yet read outside
	size_t at, used;
	struct waitq rd;
	char name[12];
};

static struct pty *ptys[MAX_PTYS];
static const struct file_ops ptmx_fops;

static struct pty *pty_of(struct tty *t) { return container_of(t, struct pty, t); }

static size_t inner_room(struct tty *t) { return ROOM - pty_of(t)->used; }

static void inner_out(struct tty *t, const char *s, size_t n)
{
	struct pty *p = pty_of(t);
	for (size_t i = 0; i < n && p->used < ROOM; i++)     // only an echo can come when it is full
		p->buf[(p->at + p->used++) % ROOM] = s[i];
	wake_all(&p->rd);
}

static void inner_users(struct tty *t, int d)
{
	struct pty *p = pty_of(t);
	p->inner += d;
	p->was_open = true;
	wake_all(&p->rd);
}

struct tty *pty_open(u32 no, int *err)
{
	struct pty *p = no < MAX_PTYS ? ptys[no] : NULL;
	*err = -EIO;
	return p && p->outer && !p->locked ? &p->t : NULL;
}

static bool in_use(struct pty *p)
{
	struct proc *q;
	if (p->outer || p->inner)
		return true;
	list_for(q, &all_procs, all)
		if (q->tty == &p->t)
			return true;
	return false;
}

static int ptmx_open(struct inode *i, struct file *f)
{
	int no = 0;
	(void)i;
	while (no < MAX_PTYS && ptys[no] && in_use(ptys[no]))
		no++;
	if (no == MAX_PTYS)
		return -ENOSPC;
	struct pty *p = ptys[no];
	if (!p) {                                             // stays for ever, and is used again
		p = kzalloc(sizeof *p);
		if (!p)
			return -ENOMEM;
		p->no = no;
		snprintf(p->name, sizeof p->name, "pts/%d", no);
		p->t.name = p->name;
		p->t.rdev = MKDEV(136, no);
		p->t.pty = true;
		p->t.out = inner_out;
		p->t.room = inner_room;
		p->t.users = inner_users;
		waitq_init(&p->t.rd);
		waitq_init(&p->t.wr);
		waitq_init(&p->rd);
		dev_driver(p->t.rdev, &tty_fops);
		ptys[no] = p;
	}
	struct cred *c = &cur_proc()->cred;
	int e = dev_node(p->name, 0620, p->t.rdev, c->fsuid, 5);
	if (e)
		return e;
	tty_reset(&p->t);
	p->t.hung = p->was_open = false;
	p->t.session = p->t.pgrp = 0;
	p->t.ws = (struct winsize){ 0 };
	p->at = p->used = 0;
	p->outer = p->locked = true;
	f->priv = p;
	return 0;
}

static void ptmx_release(struct file *f)
{
	struct pty *p = f->priv;
	struct proc *q;
	p->outer = false;
	p->t.hung = true;
	dev_unregister(p->name);
	if (p->t.pgrp) {
		kill_pgrp(p->t.pgrp, SIGHUP, NULL);
		kill_pgrp(p->t.pgrp, SIGCONT, NULL);
	}
	list_for(q, &all_procs, all) {
		if (q->tty == &p->t) {
			if (q->pid == q->sid && q->pgid != p->t.pgrp) {       // the shell, if it isn't in the foreground
				send_signal(q, SIGHUP, NULL);
				send_signal(q, SIGCONT, NULL);
			}
			q->tty = NULL;
		}
	}
	p->t.session = p->t.pgrp = 0;
	wake_all(&p->t.rd);
	wake_all(&p->t.wr);
}

static ssize_t ptmx_read(struct file *f, void *user, size_t n, u64 *pos)
{
	struct pty *p = f->priv;
	size_t done = 0;
	u8 tmp[512];
	(void)pos;
	while (n && !p->used) {
		if (p->was_open && !p->inner)
			return -EIO;                              // everybody inside has gone
		if (f->flags & O_NONBLOCK)
			return -EAGAIN;
		int e = wait_event_intr(&p->rd, p->used || (p->was_open && !p->inner));
		if (e)
			return e;
	}
	while (done < n && p->used) {
		size_t k = MIN(MIN(n - done, p->used), sizeof tmp);
		for (size_t i = 0; i < k; i++)
			tmp[i] = p->buf[(p->at + i) % ROOM];
		p->at = (p->at + k) % ROOM;
		p->used -= k;
		if (copy_to_user((u8 *)user + done, tmp, k))
			return done ? (ssize_t)done : -EFAULT;
		done += k;
	}
	wake_all(&p->t.wr);
	return done;
}

static ssize_t ptmx_write(struct file *f, const void *user, size_t n, u64 *pos)
{
	struct pty *p = f->priv;
	size_t done = 0;
	char tmp[256];
	(void)pos;
	while (done < n) {
		size_t k = MIN(n - done, sizeof tmp);
		if (p->was_open && !p->inner)
			return done ? (ssize_t)done : -EIO;
		// a raw terminal must not lose anything: wait until somebody reads
		while (!(p->t.tio.t.lflag & ICANON) && p->t.used + k > ARRAY_LEN(p->t.q)) {
			if (f->flags & O_NONBLOCK)
				return done ? (ssize_t)done : -EAGAIN;
			if (p->was_open && !p->inner)
				return done ? (ssize_t)done : -EIO;
			int e = wait_event_until(&p->rd, p->was_open && !p->inner, now_ns() + 5 * MSEC);
			if (e && e != -ETIMEDOUT)
				return done ? (ssize_t)done : e;
		}
		if (copy_from_user(tmp, (const u8 *)user + done, k))
			return done ? (ssize_t)done : -EFAULT;
		tty_input(&p->t, tmp, k);
		done += k;
	}
	return done;
}

static u32 ptmx_poll(struct file *f, struct polltable *pt)
{
	struct pty *p = f->priv;
	poll_wait(pt, &p->rd);
	return (p->used ? POLLIN | POLLRDNORM : 0) | (p->was_open && !p->inner ? POLLHUP : 0) | POLLOUT | POLLWRNORM;
}

static i64 open_inner(struct pty *p, u32 flags)
{
	char path[24];
	struct dentry *d;
	struct file *f;
	snprintf(path, sizeof path, "/dev/%s", p->name);
	int e = path_lookup(root_dentry, path, 0, &d);
	if (e)
		return e;
	bool locked = p->locked;
	p->locked = false;                                    // whoever has the outer end may
	e = d->inode->rdev == p->t.rdev ? file_open(d, flags & (O_ACCMODE | O_NONBLOCK), &f) : -EIO;
	p->locked = locked;
	dput(d);
	return e ? e : fd_install(f, flags & O_CLOEXEC);
}

static i64 ptmx_ioctl(struct file *f, u32 cmd, u64 arg)
{
	struct pty *p = f->priv;
	struct tty *t = &p->t;
	void *u = (void *)arg;
	int v;
	switch (cmd) {
	case 0x80045430: return put_user(p->no, (int *)u);                      // TIOCGPTN
	case 0x40045431:                                                        // TIOCSPTLCK
		if (get_user(v, (int *)u))
			return -EFAULT;
		p->locked = v;
		return 0;
	case 0x80045439: return put_user((int)p->locked, (int *)u);
	case 0x5441: return open_inner(p, arg);                                 // TIOCGPTPEER
	case 0x40045436:                                                        // TIOCSIG
		if (arg < 1 || arg > 31)
			return -EINVAL;
		if (t->pgrp)
			kill_pgrp(t->pgrp, arg, NULL);
		return 0;
	case 0x541b: return put_user((int)p->used, (int *)u);
	case 0x540f: return put_user(t->pgrp, (int *)u);
	case 0x5429: return t->session ? put_user(t->session, (int *)u) : -ENOTTY;
	case 0x5413: return copy_to_user(u, &t->ws, sizeof t->ws);
	case 0x5414: {
		struct winsize n;
		if (copy_from_user(&n, u, sizeof n))
			return -EFAULT;
		bool same = !memcmp(&n, &t->ws, sizeof n);
		t->ws = n;
		if (!same && t->pgrp)
			kill_pgrp(t->pgrp, SIGWINCH, NULL);
		return 0;
	}
	case 0x5401: return copy_to_user(u, &t->tio.t, sizeof t->tio.t);
	case 0x802c542a: return copy_to_user(u, &t->tio, sizeof t->tio);
	case 0x5402: case 0x5403: return tty_set_termios(t, u, false, false);
	case 0x5404: return tty_set_termios(t, u, false, true);
	case 0x402c542b: case 0x402c542c: return tty_set_termios(t, u, true, false);
	case 0x402c542d: return tty_set_termios(t, u, true, true);
	case 0x5409: case 0x5425: return 0;
	case 0x540b:
		if (arg != 0)
			p->used = 0;                              // what comes from inside is input here
		if (arg != 1)
			tty_flush_input(t);
		return 0;
	}
	return -ENOTTY;
}

static i64 ptmx_seek(struct file *f, i64 o, int w) { (void)f, (void)o, (void)w; return -ESPIPE; }
static const struct file_ops ptmx_fops = { .open = ptmx_open, .release = ptmx_release, .read = ptmx_read, .write = ptmx_write, .poll = ptmx_poll, .ioctl = ptmx_ioctl, .seek = ptmx_seek };

void pty_init(void) { dev_register_char(MKDEV(5, 2), "ptmx", 0666, &ptmx_fops); }
