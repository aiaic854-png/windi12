// Waiting for many things at once: poll, select, epoll, and files that stand for a counter,
// a timer or a signal.
#include "fs.h"

// ---- poll and select --------------------------------------------------------------------

struct pwait { struct list node; struct waiter w; };
struct ptable { struct polltable pt; struct list waits; struct thread *t; bool failed; };

static void ptable_add(struct polltable *pt, struct waitq *q)
{
	struct ptable *p = container_of(pt, struct ptable, pt);
	struct pwait *w = kzalloc(sizeof *w);
	if (!w) {
		p->failed = true;
		return;
	}
	w->w.thread = p->t;
	list_add(&p->waits, &w->node);
	waiter_add(q, &w->w);
}

static void ptable_free(struct ptable *p)
{
	while (!list_empty(&p->waits)) {
		struct pwait *w = list_first(&p->waits, struct pwait, node);
		waiter_del(&w->w);
		list_del(&w->node);
		kfree(w);
	}
}

struct pollfd { int fd; i16 events, revents; };

static int do_poll(struct pollfd *fds, struct file **files, int n, u64 until)
{
	struct ptable t = { .pt.add = ptable_add, .t = current_thread() };
	list_init(&t.waits);
	int ready = 0, e = 0;
	for (bool first = true;; first = false) {
		for (int i = 0; i < n; i++) {
			fds[i].revents = 0;
			if (fds[i].fd < 0)
				continue;
			u32 r = files[i] ? file_poll(files[i], first && until != 1 ? &t.pt : NULL) : POLLNVAL;
			r &= (u16)fds[i].events | POLLERR | POLLHUP | POLLNVAL;
			fds[i].revents = r;
			ready += !!r;
		}
		if (ready || (until && now_ns() >= until))
			break;
		if (signal_pending(t.t)) {
			e = -ERESTART_NOHAND;
			break;
		}
		sleep_until(T_SLEEPING, until);
	}
	ptable_free(&t);
	return ready ? ready : e;
}

static u64 deadline(i64 s, i64 ns)                        // relative; 0 stays "at once", but not "never"
{
	if (!s && !ns)
		return 1;
	return now_ns() + MIN((u64)s, 1ull << 32) * NSEC + ns;
}

static i64 poll_common(struct pollfd *user, u64 n, u64 until)
{
	if (n > 65536)
		return -EINVAL;
	struct pollfd *f = kmalloc(n * sizeof *f + 1);
	struct file **fl = kzalloc(n * sizeof *fl + 1);
	i64 e = f && fl ? copy_from_user(f, user, n * sizeof *f) : -ENOMEM;
	if (!e) {
		for (u64 i = 0; i < n; i++)
			fl[i] = f[i].fd >= 0 ? fd_get(f[i].fd) : NULL;
		e = do_poll(f, fl, n, until);
		for (u64 i = 0; i < n; i++)
			if (fl[i])
				file_put(fl[i]);
		if (e >= 0 && copy_to_user(user, f, n * sizeof *f))
			e = -EFAULT;
	}
	kfree(f);
	kfree(fl);
	return e;
}

i64 sys_poll(struct pollfd *u, u64 n, int ms)
{
	return poll_common(u, n, ms < 0 ? 0 : deadline(ms / 1000, (i64)(ms % 1000) * 1000000));
}

static int temp_mask(const u64 *umask, u64 size)          // a signal mask only while waiting
{
	u64 m;
	if (!umask)
		return 0;
	if (size != 8)
		return -EINVAL;
	if (get_user(m, umask))
		return -EFAULT;
	struct thread *t = current_thread();
	t->saved_blocked = t->blocked;
	t->restore_blocked = true;
	set_blocked(m);
	return 0;
}

static int get_ts(const void *u, u64 *until)
{
	struct { i64 s, ns; } ts;
	*until = 0;
	if (!u)
		return 0;
	if (copy_from_user(&ts, u, sizeof ts))
		return -EFAULT;
	if (ts.s < 0 || (u64)ts.ns >= NSEC)
		return -EINVAL;
	*until = deadline(ts.s, ts.ns);
	return 0;
}

i64 sys_ppoll(struct pollfd *u, u64 n, const void *ts, const u64 *mask, u64 size)
{
	u64 until;
	int e = get_ts(ts, &until);
	if (!e)
		e = temp_mask(mask, size);
	return e ? e : poll_common(u, n, until);
}

static i64 select_common(int n, u64 *ur, u64 *uw, u64 *ux, u64 until)
{
	u64 *user[3] = { ur, uw, ux };
	static const i16 want[3] = { POLLIN | POLLRDNORM | POLLRDBAND, POLLOUT | POLLWRNORM, POLLPRI };
	static const u32 got[3] = { POLLIN | POLLHUP | POLLERR | POLLRDNORM, POLLOUT | POLLERR | POLLWRNORM, POLLPRI };
	if (n < 0)
		return -EINVAL;
	n = MIN(n, cur_proc()->files->max);
	int words = DIV_UP(n, 64), k = 0;
	u64 *b = kzalloc(words * 6 * 8 + 8);
	struct pollfd *f = kzalloc(n * sizeof *f + 1);
	struct file **fl = kzalloc(n * sizeof *fl + 1);
	i64 e = b && f && fl ? 0 : -ENOMEM;
	for (int s = 0; !e && s < 3; s++)
		if (user[s])
			e = copy_from_user(b + s * words, user[s], words * 8);
	for (int i = 0; !e && i < n; i++) {
		i16 ev = 0;
		for (int s = 0; s < 3; s++)
			if (b[s * words + i / 64] >> (i & 63) & 1)
				ev |= want[s];
		if (!ev)
			continue;
		f[k] = (struct pollfd){ i, ev, 0 };
		if (!(fl[k++] = fd_get(i)))
			e = -EBADF;
	}
	if (!e)
		e = do_poll(f, fl, k, until);
	if (e >= 0) {
		int bits = 0;
		for (int j = 0; j < k; j++)
			for (int s = 0; s < 3; s++)
				if (f[j].events & want[s] && f[j].revents & got[s]) {
					b[(3 + s) * words + f[j].fd / 64] |= 1ull << (f[j].fd & 63);
					bits++;
				}
		e = bits;
		for (int s = 0; s < 3; s++)
			if (user[s] && copy_to_user(user[s], b + (3 + s) * words, words * 8))
				e = -EFAULT;
	}
	for (int j = 0; j < k; j++)
		if (fl[j])
			file_put(fl[j]);
	kfree(b);
	kfree(f);
	kfree(fl);
	return e;
}

i64 sys_select(int n, u64 *r, u64 *w, u64 *x, i64 *tv)
{
	i64 t[2];
	u64 until = 0;
	if (tv) {
		if (copy_from_user(t, tv, sizeof t))
			return -EFAULT;
		if (t[0] < 0 || t[1] < 0)
			return -EINVAL;
		until = deadline(t[0] + t[1] / 1000000, t[1] % 1000000 * 1000);
	}
	i64 e = select_common(n, r, w, x, until);
	if (tv && e >= 0) {
		u64 now = now_ns(), left = until > now ? until - now : 0;
		t[0] = left / NSEC;
		t[1] = left % NSEC / 1000;
		if (copy_to_user(tv, t, sizeof t))
			return -EFAULT;
	}
	return e;
}

i64 sys_pselect6(int n, u64 *r, u64 *w, u64 *x, const void *ts, const u64 *sig)
{
	u64 until, s[2] = { 0, 8 };
	int e = get_ts(ts, &until);
	if (!e && sig && copy_from_user(s, sig, sizeof s))
		e = -EFAULT;
	if (!e)
		e = temp_mask((u64 *)s[0], s[1]);
	return e ? e : select_common(n, r, w, x, until);
}

// ---- epoll ------------------------------------------------------------------------------

enum { EPOLLET = 1 << 31, EPOLLONESHOT = 1 << 30, EPOLLEXCLUSIVE = 1 << 28 };
struct epoll_event { u32 events; u64 data; } PACKED;
struct ep { struct list items; struct waitq wait; };
struct epitem {
	struct list node, on_file;
	struct ep *ep;
	struct file *file;                                // no reference: closing the file ends it
	int fd;
	struct epoll_event ev;
	bool active, off;                                 // something happened since the last look
	struct epwait { struct waiter w; struct epitem *it; } waits[3];
	int nwaits;
};
struct eptable { struct polltable pt; struct epitem *it; };
static const struct file_ops ep_fops;

static void ep_event(struct waiter *w)
{
	struct epitem *it = container_of(w, struct epwait, w)->it;
	it->active = true;
	wake_up(&it->ep->wait);
}

static void ep_add_wait(struct polltable *pt, struct waitq *q)
{
	struct epitem *it = container_of(pt, struct eptable, pt)->it;
	if (it->nwaits == ARRAY_LEN(it->waits))
		return;
	struct epwait *w = &it->waits[it->nwaits++];
	w->it = it;
	w->w.fn = ep_event;
	waiter_add(q, &w->w);
}

static void ep_remove(struct epitem *it)
{
	for (int i = 0; i < it->nwaits; i++)
		waiter_del(&it->waits[i].w);
	list_del(&it->node);
	list_del(&it->on_file);
	kfree(it);
}

void epoll_forget(struct file *f)
{
	while (!list_empty(&f->epolls))
		ep_remove(list_first(&f->epolls, struct epitem, on_file));
}

static void ep_release(struct file *f)
{
	struct ep *ep = f->priv;
	while (!list_empty(&ep->items))
		ep_remove(list_first(&ep->items, struct epitem, node));
	kfree(ep);
}

static int ep_collect(struct ep *ep, struct epoll_event *out, int max)
{
	struct epitem *it, *tmp;
	int n = 0;
	list_for_safe(it, tmp, &ep->items, node) {
		if (n == max)
			break;
		if (it->off || !it->active)
			continue;
		u32 r = file_poll(it->file, NULL) & (it->ev.events | POLLERR | POLLHUP);
		if (!r) {
			it->active = false;
			continue;
		}
		if (out) {
			out[n].events = r;
			out[n].data = it->ev.data;
			if (it->ev.events & EPOLLET)
				it->active = false;       // tell once, until something new happens
			if (it->ev.events & EPOLLONESHOT)
				it->off = true;
			list_del(&it->node);              // to the end, so everybody gets a turn
			list_add_tail(&ep->items, &it->node);
		}
		n++;
		if (n >= 1024)
			break;
	}
	return n;
}

static u32 ep_poll(struct file *f, struct polltable *pt)
{
	struct ep *ep = f->priv;
	poll_wait(pt, &ep->wait);
	return ep_collect(ep, NULL, 1) ? POLLIN | POLLRDNORM : 0;
}
static const struct file_ops ep_fops = { .release = ep_release, .poll = ep_poll };

i64 sys_epoll_create1(int flags)
{
	struct ep *ep = kzalloc(sizeof *ep);
	if (!ep)
		return -ENOMEM;
	list_init(&ep->items);
	waitq_init(&ep->wait);
	struct file *f = anon_file("anon_inode:[eventpoll]", &ep_fops, ep, O_RDWR);
	return f ? fd_install(f, flags & O_CLOEXEC) : -ENOMEM;
}

i64 sys_epoll_ctl(int epfd, int op, int fd, struct epoll_event *uev)
{
	struct epoll_event ev = { 0 };
	struct epitem *it, *found = NULL;
	if (op != 2 && copy_from_user(&ev, uev, sizeof ev))
		return -EFAULT;
	struct file *e = fd_get(epfd), *f = fd_get(fd);
	i64 r = !e || !f ? -EBADF : e->ops != &ep_fops || e == f ? -EINVAL : 0;
	if (!r && (!f->ops || !f->ops->poll))
		r = -EPERM;
	if (!r) {
		struct ep *ep = e->priv;
		list_for(it, &ep->items, node)
			if (it->file == f && it->fd == fd)
				found = it;
		if (op == 1) {
			it = found ? NULL : kzalloc(sizeof *it);
			if (found) {
				r = -EEXIST;
			} else if (!it) {
				r = -ENOMEM;
			} else {
				it->ep = ep;
				it->file = f;
				it->fd = fd;
				it->ev = ev;
				it->active = true;
				list_add_tail(&ep->items, &it->node);
				list_add(&f->epolls, &it->on_file);
				struct eptable t = { { ep_add_wait }, it };
				if (file_poll(f, &t.pt) & (ev.events | POLLERR | POLLHUP))
					wake_up(&ep->wait);
			}
		} else if (!found) {
			r = -ENOENT;
		} else if (op == 2) {
			ep_remove(found);
		} else if (op == 3) {
			found->ev = ev;
			found->off = false;
			found->active = true;
			wake_up(&ep->wait);
		} else {
			r = -EINVAL;
		}
	}
	if (e)
		file_put(e);
	if (f)
		file_put(f);
	return r;
}

static i64 ep_wait(int epfd, struct epoll_event *uev, int max, u64 until)
{
	struct file *f = fd_get(epfd);
	if (!f)
		return -EBADF;
	i64 n = -EINVAL;
	max = MIN(max, 256);
	struct epoll_event *ev = max > 0 && f->ops == &ep_fops ? kmalloc(max * sizeof *ev) : NULL;
	if (ev) {
		struct ep *ep = f->priv;
		int e = 0, got = 0;
		struct waiter w = { .thread = current_thread(), .exclusive = true };
		waiter_add(&ep->wait, &w);
		for (;;) {
			got = ep_collect(ep, ev, max);
			if (got || (until && now_ns() >= until))
				break;
			if (signal_pending(current_thread())) {
				e = -EINTR;
				break;
			}
			sleep_until(T_SLEEPING, until);
		}
		waiter_del(&w);
		if (got && !list_empty(&ep->wait.waiters))
			wake_up(&ep->wait);               // maybe there is something left for the next one
		n = got ? (copy_to_user(uev, ev, got * sizeof *ev) ? -EFAULT : got) : e;
		kfree(ev);
	}
	file_put(f);
	return n;
}

i64 sys_epoll_wait(int epfd, struct epoll_event *ev, int max, int ms)
{
	return ep_wait(epfd, ev, max, ms < 0 ? 0 : deadline(ms / 1000, (i64)(ms % 1000) * 1000000));
}
i64 sys_epoll_pwait(int epfd, struct epoll_event *ev, int max, int ms, const u64 *mask, u64 size)
{
	int e = temp_mask(mask, size);
	return e ? e : sys_epoll_wait(epfd, ev, max, ms);
}
i64 sys_epoll_pwait2(int epfd, struct epoll_event *ev, int max, const void *ts, const u64 *mask, u64 size)
{
	u64 until;
	int e = get_ts(ts, &until);
	if (!e)
		e = temp_mask(mask, size);
	return e ? e : ep_wait(epfd, ev, max, until);
}

// ---- eventfd ----------------------------------------------------------------------------

struct evfd { u64 n; bool sem; struct waitq wait; };

static ssize_t evfd_read(struct file *f, void *u, size_t n, u64 *pos)
{
	struct evfd *e = f->priv;
	(void)pos;
	if (n < 8)
		return -EINVAL;
	if (!e->n) {
		if (f->flags & O_NONBLOCK)
			return -EAGAIN;
		int r = wait_event_intr(&e->wait, e->n);
		if (r)
			return r;
	}
	u64 v = e->sem ? 1 : e->n;
	e->n -= v;
	wake_all(&e->wait);
	return copy_to_user(u, &v, 8) ? -EFAULT : 8;
}

static ssize_t evfd_write(struct file *f, const void *u, size_t n, u64 *pos)
{
	struct evfd *e = f->priv;
	u64 v;
	(void)pos;
	if (n < 8 || copy_from_user(&v, u, 8))
		return n < 8 ? -EINVAL : -EFAULT;
	if (v == ~0ull)
		return -EINVAL;
	if (e->n + v < v || e->n + v == ~0ull) {
		if (f->flags & O_NONBLOCK)
			return -EAGAIN;
		int r = wait_event_intr(&e->wait, e->n + v >= v && e->n + v != ~0ull);
		if (r)
			return r;
	}
	e->n += v;
	wake_all(&e->wait);
	return 8;
}

static u32 evfd_poll(struct file *f, struct polltable *pt)
{
	struct evfd *e = f->priv;
	poll_wait(pt, &e->wait);
	return (e->n ? POLLIN | POLLRDNORM : 0) | (e->n < ~0ull - 1 ? POLLOUT | POLLWRNORM : 0);
}
static void free_priv(struct file *f) { kfree(f->priv); }
static const struct file_ops evfd_fops = { .read = evfd_read, .write = evfd_write, .poll = evfd_poll, .release = free_priv };

i64 sys_eventfd2(u32 n, int flags)
{
	struct evfd *e = kzalloc(sizeof *e);
	if (!e)
		return -ENOMEM;
	e->n = n;
	e->sem = flags & 1;
	waitq_init(&e->wait);
	struct file *f = anon_file("anon_inode:[eventfd]", &evfd_fops, e, O_RDWR | (flags & O_NONBLOCK));
	return f ? fd_install(f, flags & O_CLOEXEC) : -ENOMEM;
}

// ---- timerfd ----------------------------------------------------------------------------

struct tfd { struct timer t; u64 every, fired; int clock; struct waitq wait; };

static void tfd_fire(struct timer *t)
{
	struct tfd *x = container_of(t, struct tfd, t);
	x->fired++;
	if (x->every) {
		u64 now = now_ns(), next = t->when + x->every;
		if (next <= now) {                        // fell behind: count what was missed
			u64 k = (now - next) / x->every + 1;
			x->fired += k;
			next += k * x->every;
		}
		timer_start(t, next);
	}
	wake_all(&x->wait);
}

static ssize_t tfd_read(struct file *f, void *u, size_t n, u64 *pos)
{
	struct tfd *x = f->priv;
	(void)pos;
	if (n < 8)
		return -EINVAL;
	if (!x->fired) {
		if (f->flags & O_NONBLOCK)
			return -EAGAIN;
		int r = wait_event_intr(&x->wait, x->fired);
		if (r)
			return r;
	}
	u64 v = x->fired;
	x->fired = 0;
	return copy_to_user(u, &v, 8) ? -EFAULT : 8;
}
static u32 tfd_poll(struct file *f, struct polltable *pt)
{
	struct tfd *x = f->priv;
	poll_wait(pt, &x->wait);
	return x->fired ? POLLIN | POLLRDNORM : 0;
}
static void tfd_release(struct file *f)
{
	timer_stop(&((struct tfd *)f->priv)->t);
	kfree(f->priv);
}
static const struct file_ops tfd_fops = { .read = tfd_read, .poll = tfd_poll, .release = tfd_release };

i64 sys_timerfd_create(int clock, int flags)
{
	struct tfd *x = kzalloc(sizeof *x);
	if (!x)
		return -ENOMEM;
	x->clock = clock;
	x->t.fn = tfd_fire;
	waitq_init(&x->wait);
	struct file *f = anon_file("anon_inode:[timerfd]", &tfd_fops, x, O_RDWR | (flags & O_NONBLOCK));
	return f ? fd_install(f, flags & O_CLOEXEC) : -ENOMEM;
}

struct its { i64 every_s, every_ns, value_s, value_ns; };

static struct its tfd_state(struct tfd *x)
{
	u64 now = now_ns(), left = x->t.active ? MAX(x->t.when, now + 1) - now : 0;
	return (struct its){ x->every / NSEC, x->every % NSEC, left / NSEC, left % NSEC };
}

i64 sys_timerfd_settime(int fd, int flags, const struct its *un, struct its *uo)
{
	struct its n, o;
	if (copy_from_user(&n, un, sizeof n))
		return -EFAULT;
	if ((u64)n.every_ns >= NSEC || (u64)n.value_ns >= NSEC || n.every_s < 0 || n.value_s < 0)
		return -EINVAL;
	struct file *f = fd_get(fd);
	if (!f || f->ops != &tfd_fops) {
		if (f)
			file_put(f);
		return f ? -EINVAL : -EBADF;
	}
	struct tfd *x = f->priv;
	o = tfd_state(x);
	timer_stop(&x->t);
	x->fired = 0;
	x->every = MIN((u64)n.every_s, 1ull << 32) * NSEC + n.every_ns;
	u64 v = MIN((u64)n.value_s, 1ull << 33) * NSEC + n.value_ns, now = now_ns();
	if (v) {
		if (!(flags & 1))
			v += now;
		else if (x->clock == 0)
			v = v > wall_ns() ? now + v - wall_ns() : now;
		timer_start(&x->t, v);
	}
	file_put(f);
	return uo && copy_to_user(uo, &o, sizeof o) ? -EFAULT : 0;
}

i64 sys_timerfd_gettime(int fd, struct its *uo)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	i64 e = -EINVAL;
	if (f->ops == &tfd_fops) {
		struct its o = tfd_state(f->priv);
		e = copy_to_user(uo, &o, sizeof o);
	}
	file_put(f);
	return e;
}

// ---- signalfd ---------------------------------------------------------------------------

struct waitq signalfd_wait = WAITQ_INIT(signalfd_wait);

static ssize_t sfd_read(struct file *f, void *u, size_t n, u64 *pos)
{
	u64 mask = (u64)f->priv;
	struct thread *t = current_thread();
	size_t done = 0;
	(void)pos;
	if (n < 128)
		return -EINVAL;
	while (done + 128 <= n) {
		struct siginfo si;
		int sig = dequeue_signal(t, mask, &si);
		if (!sig) {
			if (done)
				break;
			if (f->flags & O_NONBLOCK)
				return -EAGAIN;
			int e = wait_event_intr(&signalfd_wait, (t->sig.set | t->proc->sig.set) & mask);
			if (e)
				return e;
			continue;
		}
		u32 o[32] = { sig, si.err, si.code, si.from.pid, si.from.uid };
		o[10] = si.from.chld.status;
		o[11] = si.from.chld.status;
		*(u64 *)&o[12] = si.from.value;
		if (copy_to_user((u8 *)u + done, o, 128))
			return -EFAULT;
		done += 128;
	}
	return done;
}
static u32 sfd_poll(struct file *f, struct polltable *pt)
{
	struct thread *t = current_thread();
	poll_wait(pt, &signalfd_wait);
	return (t->sig.set | t->proc->sig.set) & (u64)f->priv ? POLLIN | POLLRDNORM : 0;
}
static const struct file_ops sfd_fops = { .read = sfd_read, .poll = sfd_poll };

i64 sys_signalfd4(int fd, const u64 *umask, u64 size, int flags)
{
	u64 m;
	if (size != 8 || get_user(m, umask))
		return size != 8 ? -EINVAL : -EFAULT;
	m &= ~(SIGBIT(SIGKILL) | SIGBIT(SIGSTOP));
	if (fd >= 0) {
		struct file *f = fd_get(fd);
		if (!f)
			return -EBADF;
		i64 r = f->ops == &sfd_fops ? fd : -EINVAL;
		if (r >= 0)
			f->priv = (void *)m;
		file_put(f);
		return r;
	}
	struct file *f = anon_file("anon_inode:[signalfd]", &sfd_fops, (void *)m, O_RDWR | (flags & O_NONBLOCK));
	return f ? fd_install(f, flags & O_CLOEXEC) : -ENOMEM;
}
