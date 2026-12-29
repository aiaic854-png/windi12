// Sockets between programs of the same computer (AF_UNIX): streams, datagrams, and packets in
// order, with names in the file system or "abstract" ones, passing of open files and of
// proven identities. There is no network yet, so other families are refused.
#include "dev.h"
#include "fs.h"

enum { STREAM = 1, DGRAM = 2, SEQPACKET = 5 };
enum { MSG_PEEK = 2, MSG_CTRUNC = 8, MSG_TRUNC = 0x20, MSG_DONTWAIT = 0x40, MSG_WAITALL = 0x100, MSG_NOSIGNAL = 0x4000, MSG_CMSG_CLOEXEC = 0x40000000 };
#define ROOM (208 * KB)                       // unread bytes per socket
#define MAX_PACKET (128 * KB)
#define MAX_FILES 253

struct ucred { int pid; u32 uid, gid; };
struct addr { u16 family; char path[108]; };          // sockaddr_un
struct msghdr { struct addr *name; u32 namelen, pad; struct iovec *iov; u64 iovlen; void *control; u64 controllen; int flags, pad2; };
struct cmsg { u64 len; int level, type; };

struct msg {
	struct list node;
	int refs, nfiles;
	size_t len, at;
	struct ucred cred;
	u32 from_len;
	struct addr from;                     // sender of a datagram
	struct file *files[MAX_FILES];        // only as many as needed are allocated
};
#define MSG_SIZE(n) (offsetof(struct msg, files) + (n) * sizeof(struct file *))

struct sock {
	int refs, type;
	bool listening, connected, dead;      // connected: has or had somebody at the other end
	bool shut_in, shut_out, passcred;
	int err;
	struct sock *peer;                    // +1 reference
	struct list queue;                    // unread messages
	size_t used;
	struct list pending, in_pending;      // connections that nobody has accepted yet
	int npending, max_pending;
	struct waitq rd, wr;                  // wr: there is room in *our* queue again
	struct list bound;
	struct inode *ino;                    // the name in the file system
	u32 name_len;                         // 0 = none; otherwise as given to bind()
	struct addr name;
	struct ucred cred, peer_cred;
	u64 rcv_timeout, snd_timeout;
};

static struct list bound = LIST_INIT(bound);
static int files_under_way;
static const struct file_ops sock_fops;

static struct ucred my_cred(void)
{
	struct proc *p = cur_proc();
	return (struct ucred){ p->pid, p->cred.euid, p->cred.egid };
}

static struct sock *sock_new(int type)
{
	struct sock *s = kzalloc(sizeof *s);
	if (!s)
		return NULL;
	s->refs = 1;
	s->type = type;
	s->cred = my_cred();
	list_init(&s->queue);
	list_init(&s->pending);
	list_init(&s->in_pending);
	list_init(&s->bound);
	waitq_init(&s->rd);
	waitq_init(&s->wr);
	return s;
}

static void sock_put(struct sock *s)
{
	if (!--s->refs)
		kfree(s);
}

// ---- messages ---------------------------------------------------------------------------

// Open files can be under way in a socket that is itself under way in another one, and so on.
// So they are closed one after the other here and not by calls inside calls.
static void msg_put(struct msg *m)
{
	static struct list closing = LIST_INIT(closing);
	static bool busy;
	if (--m->refs)
		return;
	list_add_tail(&closing, &m->node);
	if (busy)
		return;
	busy = true;
	while (!list_empty(&closing)) {
		m = list_first(&closing, struct msg, node);
		list_del(&m->node);
		for (int i = 0; i < m->nfiles; i++)
			file_put(m->files[i]);
		files_under_way -= m->nfiles;
		kfree(m);
	}
	busy = false;
}

static u8 *msg_data(struct msg *m) { return (u8 *)&m->files[m->nfiles]; }

static void unqueue(struct sock *s, struct msg *m)
{
	list_del(&m->node);
	list_init(&m->node);
	s->used -= m->len + 64;
	wake_all(&s->wr);
	if (s->peer)                                          // whoever polls does it at the other end
		wake_all(&s->peer->wr);
}

static void drain(struct sock *s)
{
	while (!list_empty(&s->queue)) {
		struct msg *m = list_first(&s->queue, struct msg, node);
		unqueue(s, m);
		msg_put(m);
	}
}

// ---- closing ----------------------------------------------------------------------------

static void part(struct sock *s, int err)             // the connection ends
{
	struct sock *p = s->peer;
	s->peer = NULL;
	if (!p)
		return;
	if (s->type != DGRAM && p->peer == s) {
		p->peer = NULL;
		p->err = err;
		wake_all(&p->rd);
		wake_all(&p->wr);
		sock_put(s);
	}
	wake_all(&s->rd);
	wake_all(&s->wr);
	sock_put(p);
}

static void sock_close(struct sock *s)
{
	s->dead = true;
	list_del(&s->bound);
	list_init(&s->bound);
	while (!list_empty(&s->pending)) {
		struct sock *c = list_first(&s->pending, struct sock, in_pending);
		list_del(&c->in_pending);
		list_init(&c->in_pending);
		sock_close(c);                        // never listens itself, so this goes no deeper
	}
	part(s, list_empty(&s->queue) ? 0 : ECONNRESET);
	drain(s);
	if (s->ino)
		inode_put(s->ino);
	s->ino = NULL;
	wake_all(&s->rd);
	wake_all(&s->wr);
	sock_put(s);
}

static void sock_release(struct file *f) { sock_close(f->priv); }

static i64 sock_file(struct sock *s, u32 flags)       // takes over the reference
{
	static u64 no = 1;
	char name[32];
	snprintf(name, sizeof name, "socket:[%lu]", no++);
	struct file *f = anon_file(name, &sock_fops, s, O_RDWR | (flags & O_NONBLOCK));
	if (!f) {
		sock_close(s);
		return -ENOMEM;
	}
	f->inode->mode = S_IFSOCK | 0777;
	return fd_install(f, flags & O_CLOEXEC);
}

static struct sock *sock_get(int fd, struct file **f, int *err)
{
	*f = fd_get(fd);
	if (*f && (*f)->ops == &sock_fops)
		return (*f)->priv;
	*err = *f ? -ENOTSOCK : -EBADF;
	if (*f)
		file_put(*f);
	*f = NULL;
	return NULL;
}
#define SOCK(fd) struct file *f; int err_ = 0; struct sock *s = sock_get(fd, &f, &err_); if (!s) return err_

// ---- names ------------------------------------------------------------------------------

static int addr_in(struct addr *a, const void *user, u32 len)
{
	if (len < 2 || len > sizeof *a)
		return -EINVAL;
	memset(a, 0, sizeof *a);
	if (copy_from_user(a, user, len))
		return -EFAULT;
	return a->family == 1 ? 0 : -EAFNOSUPPORT;
}

static int addr_out(const struct addr *a, u32 len, void *user, u32 *ulen)
{
	u32 room;
	if (!user || !ulen)
		return 0;
	if (get_user(room, ulen))
		return -EFAULT;
	if ((int)room < 0)
		return -EINVAL;
	static const struct addr none = { .family = 1 };
	if (!len)
		a = &none, len = 2;
	return copy_to_user(user, a, MIN(room, len)) || put_user(len, ulen) ? -EFAULT : 0;
}

static struct sock *find_abstract(const struct addr *a, u32 len)
{
	struct sock *s;
	list_for(s, &bound, bound)
		if (!s->ino && s->name_len == len && !memcmp(&s->name, a, len))
			return s;
	return NULL;
}

// who listens at this address? +1 reference
static struct sock *find(const struct addr *a, u32 len, int type, int *err)
{
	struct sock *s = NULL, *x;
	if (len <= 2) {
		*err = -EINVAL;
		return NULL;
	}
	if (!a->path[0]) {
		s = find_abstract(a, len);
		*err = -ECONNREFUSED;
	} else {
		char path[sizeof a->path + 1];
		memcpy(path, a->path, sizeof a->path);
		path[len - 2] = 0;
		struct dentry *start = start_dir(-100, path, err), *d;
		if (!start)
			return NULL;
		*err = path_lookup(start, path, 0, &d);
		dput(start);
		if (*err)
			return NULL;
		*err = inode_permission(d->inode, 2);
		if (!*err) {
			*err = -ECONNREFUSED;
			list_for(x, &bound, bound)
				if (x->ino == d->inode)
					s = x;
		}
		dput(d);
	}
	if (s && s->type != type) {
		*err = -EPROTOTYPE;
		return NULL;
	}
	if (s) {
		*err = 0;
		s->refs++;
	}
	return s;
}

i64 sys_bind(int fd, const void *u, u32 len)
{
	SOCK(fd);
	struct addr a;
	i64 e = addr_in(&a, u, len);
	if (!e && s->name_len)
		e = -EINVAL;
	if (!e && len == 2) {                                 // the kernel chooses a name
		static u32 n;
		do
			len = 3 + snprintf(a.path + 1, sizeof a.path - 1, "%05x", n++ & 0xfffff);
		while (find_abstract(&a, len));
	} else if (!e && !a.path[0]) {
		if (find_abstract(&a, len))
			e = -EADDRINUSE;
	} else if (!e) {
		char path[sizeof a.path + 1];
		memcpy(path, a.path, sizeof a.path);
		path[len - 2] = 0;
		int e2;
		struct dentry *start = start_dir(-100, path, &e2), *d;
		e = e2;
		if (start) {
			e = vfs_mknod(start, path, S_IFSOCK | (0777 & ~cur_proc()->fs->umask), 0, &d);
			dput(start);
			if (e == -EEXIST)
				e = -EADDRINUSE;
			if (!e) {
				if (s->name_len) {            // somebody was faster while we slept
					e = -EINVAL;
				} else {
					s->ino = d->inode;
					inode_get(s->ino);
				}
				dput(d);
			}
		}
	}
	if (!e) {
		s->name = a;
		s->name_len = len;
		list_add(&bound, &s->bound);
	}
	file_put(f);
	return e;
}

i64 sys_getsockname(int fd, void *u, u32 *len)
{
	SOCK(fd);
	i64 e = addr_out(&s->name, s->name_len, u, len);
	file_put(f);
	return e;
}

i64 sys_getpeername(int fd, void *u, u32 *len)
{
	SOCK(fd);
	i64 e = -ENOTCONN;
	if (s->peer) {
		struct addr a = s->peer->name;
		e = addr_out(&a, s->peer->name_len, u, len);
	}
	file_put(f);
	return e;
}

// ---- connections ------------------------------------------------------------------------

static u64 until(u64 timeout) { return timeout ? now_ns() + timeout : 0; }

static int waited(int e, u64 t)                       // what the end of a wait means
{
	return e == -ETIMEDOUT ? -EAGAIN : e && t ? -EINTR : e;
}

static bool type_ok(int *type, u32 *flags)
{
	*flags = *type & (O_NONBLOCK | O_CLOEXEC);
	*type &= ~(O_NONBLOCK | O_CLOEXEC);
	return *type == STREAM || *type == DGRAM || *type == SEQPACKET;
}

i64 sys_socket(int family, int type, int proto)
{
	u32 fl;
	if (family != 1)
		return -EAFNOSUPPORT;
	if (!type_ok(&type, &fl))
		return -ESOCKTNOSUPPORT;
	if (proto && proto != 1)
		return -EPROTONOSUPPORT;
	struct sock *s = sock_new(type);
	return s ? sock_file(s, fl) : -ENOMEM;
}

static void join(struct sock *a, struct sock *b)
{
	a->peer = b;
	b->peer = a;
	a->refs++;
	b->refs++;
	a->connected = b->connected = true;
	a->peer_cred = b->cred;
	b->peer_cred = a->cred;
}

i64 sys_socketpair(int family, int type, int proto, int *u)
{
	u32 fl;
	int fd[2];
	if (family != 1)
		return -EAFNOSUPPORT;
	if (!type_ok(&type, &fl))
		return -ESOCKTNOSUPPORT;
	if (proto && proto != 1)
		return -EPROTONOSUPPORT;
	struct sock *a = sock_new(type), *b = sock_new(type);
	if (!a || !b) {
		kfree(a);
		kfree(b);
		return -ENOMEM;
	}
	join(a, b);
	b->refs++;                                            // until it has a file
	if ((fd[0] = sock_file(a, fl)) < 0) {
		sock_close(b);
		sock_put(b);
		return fd[0];
	}
	fd[1] = sock_file(b, fl);
	sock_put(b);
	if (fd[1] < 0) {
		fd_close(fd[0]);
		return fd[1];
	}
	if (!copy_to_user(u, fd, sizeof fd))
		return 0;
	fd_close(fd[0]);
	fd_close(fd[1]);
	return -EFAULT;
}

i64 sys_listen(int fd, int n)
{
	SOCK(fd);
	i64 e = s->type == DGRAM ? -EOPNOTSUPP : !s->name_len || s->connected ? -EINVAL : 0;
	if (!e) {
		s->listening = true;
		s->max_pending = CLAMP(n, 1, 4096);
		s->cred = my_cred();
	}
	file_put(f);
	return e;
}

static i64 connect_to(struct file *f, struct sock *s, const struct addr *a, u32 len)
{
	int e = 0;
	if (s->type == DGRAM) {
		struct sock *p = NULL;
		if (a->family == 1 && !(p = find(a, len, DGRAM, &e)))
			return e;
		part(s, 0);
		s->peer = p;
		return 0;
	}
	if (s->listening)
		return -EINVAL;
	if (s->connected)
		return -EISCONN;
	struct sock *l = find(a, len, s->type, &e);
	if (!l)
		return e;
	u64 t = until(s->snd_timeout);
	while (l->listening && !l->dead && l->npending >= l->max_pending) {
		e = f->flags & O_NONBLOCK ? -EAGAIN : waited(wait_event_until(&l->wr, l->npending < l->max_pending || l->dead, t), t);
		if (e) {
			sock_put(l);
			return e;
		}
	}
	struct sock *c = NULL;
	if (l->dead || !l->listening)
		e = -ECONNREFUSED;
	else if (s->connected)
		e = -EISCONN;
	else if (!(c = sock_new(s->type)))
		e = -ENOMEM;
	if (!e) {
		s->cred = my_cred();
		c->cred = l->cred;                            // the other side is who called listen()
		c->name = l->name;
		c->name_len = l->name_len;
		c->passcred = l->passcred;
		join(s, c);
		list_add_tail(&l->pending, &c->in_pending);
		l->npending++;
		wake_all(&l->rd);
	}
	sock_put(l);
	return e;
}

i64 sys_connect(int fd, const void *u, u32 len)
{
	SOCK(fd);
	struct addr a;
	i64 e = addr_in(&a, u, len);
	if (e == -EAFNOSUPPORT && !a.family && s->type == DGRAM)
		e = 0;                                        // AF_UNSPEC: no longer connected
	if (!e)
		e = connect_to(f, s, &a, len);
	file_put(f);
	return e;
}

i64 sys_accept4(int fd, void *u, u32 *ulen, u32 flags)
{
	if (flags & ~(O_NONBLOCK | O_CLOEXEC))
		return -EINVAL;
	SOCK(fd);
	i64 e = !s->listening ? (s->type == DGRAM ? -EOPNOTSUPP : -EINVAL) : 0;
	u64 t = until(s->rcv_timeout);
	while (!e && list_empty(&s->pending))
		e = s->shut_in ? -EINVAL : f->flags & O_NONBLOCK ? -EAGAIN : waited(wait_event_until(&s->rd, !list_empty(&s->pending) || s->shut_in, t), t);
	if (!e) {
		struct sock *c = list_first(&s->pending, struct sock, in_pending);
		list_del(&c->in_pending);
		list_init(&c->in_pending);
		s->npending--;
		wake_all(&s->wr);
		struct addr a = { .family = 1 };
		u32 n = 0;
		if (c->peer) {
			a = c->peer->name;
			n = c->peer->name_len;
		}
		e = sock_file(c, flags);
		if (e >= 0 && addr_out(&a, n, u, ulen)) {
			fd_close(e);
			e = -EFAULT;
		}
	}
	file_put(f);
	return e;
}
i64 sys_accept(int fd, void *u, u32 *n) { return sys_accept4(fd, u, n, 0); }

i64 sys_shutdown(int fd, int how)
{
	SOCK(fd);
	i64 e = how < 0 || how > 2 ? -EINVAL : !s->peer && !s->listening ? -ENOTCONN : 0;
	if (!e) {
		if (how != 1)
			s->shut_in = true;
		if (how != 0)
			s->shut_out = true;
		struct sock *p = s->type == DGRAM ? NULL : s->peer;
		if (p) {
			if (how != 1)
				p->shut_out = true;
			if (how != 0)
				p->shut_in = true;
			wake_all(&p->rd);
			wake_all(&p->wr);
		}
		wake_all(&s->rd);
		wake_all(&s->wr);
	}
	file_put(f);
	return e;
}

// ---- sending ----------------------------------------------------------------------------

struct extra { int nfiles; struct file **files; struct ucred cred; };

static void extra_drop(struct extra *x)
{
	for (int i = 0; i < x->nfiles; i++)
		file_put(x->files[i]);
	kfree(x->files);
	x->files = NULL;
	x->nfiles = 0;
}

static int extra_in(struct extra *x, u8 *user, u64 len)
{
	struct cmsg c;
	int e = 0;
	for (u64 at = 0; !e && at + sizeof c <= len; at += ALIGN_UP(c.len, 8ull)) {
		if (copy_from_user(&c, user + at, sizeof c))
			return -EFAULT;
		if (c.len < sizeof c || c.len > len - at)
			return -EINVAL;
		u64 n = c.len - sizeof c;
		if (c.level != 1)
			continue;
		if (c.type == 1) {
			int cnt = n / 4;
			if (cnt > MAX_FILES || x->files)
				return -EINVAL;
			x->files = kmalloc(cnt * sizeof *x->files + 1);
			if (!x->files)
				return -ENOMEM;
			for (; !e && x->nfiles < cnt; ) {
				int fd;
				struct file *f = NULL;
				if (get_user(fd, (int *)(user + at + sizeof c) + x->nfiles))
					e = -EFAULT;
				else if (!(f = fd_get(fd)))
					e = -EBADF;
				else
					x->files[x->nfiles++] = f;
			}
		} else if (c.type == 2) {
			struct ucred u;
			struct cred *me = &cur_proc()->cred;
			if (n < sizeof u || get_user(u, (struct ucred *)(user + at + sizeof c)))
				return -EFAULT;
			if (!is_root() && (u.pid != cur_proc()->pid || (u.uid != me->uid && u.uid != me->euid && u.uid != me->suid) ||
			                   (u.gid != me->gid && u.gid != me->egid && u.gid != me->sgid)))
				return -EPERM;
			x->cred = u;
		} else {
			return -EINVAL;
		}
	}
	return e;
}

static size_t iov_total(const struct iovec *v, int n)
{
	size_t sum = 0;
	for (int i = 0; i < n; i++)
		sum += MIN(v[i].len, 0x7ffff000ull);
	return sum;
}

// bytes "at" to "at + n" of a list of buffers
static int iov_copy(const struct iovec *v, int cnt, size_t at, void *k, size_t n, bool in)
{
	for (int i = 0; i < cnt && n; i++) {
		if (at >= v[i].len) {
			at -= v[i].len;
			continue;
		}
		size_t part = MIN(v[i].len - at, n);
		u8 *u = (u8 *)v[i].base + at;
		if (in ? copy_from_user(k, u, part) : copy_to_user(u, k, part))
			return -EFAULT;
		k = (u8 *)k + part;
		n -= part;
		at = 0;
	}
	return 0;
}

static i64 send(struct file *f, struct sock *s, const struct iovec *v, int cnt, u32 flags, const struct addr *to, u32 tolen, struct extra *x)
{
	bool wait = !(f->flags & O_NONBLOCK) && !(flags & MSG_DONTWAIT);
	size_t total = iov_total(v, cnt), done = 0;
	u64 t = until(s->snd_timeout);
	struct sock *p = NULL;
	i64 e = 0;
	if (s->type == DGRAM && to) {
		int e2 = 0;
		if (!(p = find(to, tolen, DGRAM, &e2)))
			return e2;
	} else {
		if (to && s->type != DGRAM)
			return s->connected ? -EISCONN : -EOPNOTSUPP;
		if (s->err) {
			e = -s->err;
			s->err = 0;
			return e;
		}
		if (!(p = s->peer) && !s->connected)
			return -ENOTCONN;
		if (p)
			p->refs++;
	}
	if (s->type != STREAM && total > MAX_PACKET)
		e = -EMSGSIZE;
	if (!e && x->nfiles && !is_root() && files_under_way > 4096)
		e = -ETOOMANYREFS;
	for (bool first = true; !e && (first || done < total); first = false) {
		if (!p || s->shut_out || (p->dead && s->type != DGRAM)) {
			e = -EPIPE;
			break;
		}
		size_t n = s->type == STREAM ? MIN(total - done, 16 * KB) : total;
		if (s->type == STREAM && !n)
			break;
		int nf = first ? x->nfiles : 0;
		struct msg *m = kmalloc(MSG_SIZE(nf) + n);
		if (!m) {
			e = -ENOBUFS;
			break;
		}
		m->refs = 1;
		m->nfiles = 0;
		m->len = n;
		m->at = 0;
		m->cred = x->cred;
		m->from = s->name;
		m->from_len = s->name_len;
		e = iov_copy(v, cnt, done, (u8 *)&m->files[nf], n, true);     // may sleep: nothing is queued yet
		while (!e && !p->dead && !p->shut_in && !s->shut_out && p->used && p->used + n + 64 > ROOM)
			e = !wait ? -EAGAIN : waited(wait_event_until(&p->wr, p->used + n + 64 <= ROOM || !p->used || p->dead || p->shut_in || s->shut_out, t), t);
		if (!e && (p->dead || p->shut_in || s->shut_out))
			e = p->dead && s->type == DGRAM ? -ECONNREFUSED : -EPIPE;
		if (e) {
			kfree(m);
			break;
		}
		if (nf) {
			memcpy(m->files, x->files, nf * sizeof *x->files);
			m->nfiles = nf;
			files_under_way += nf;
			x->nfiles = 0;
		}
		list_add_tail(&p->queue, &m->node);
		p->used += n + 64;
		done += n;
		wake_all(&p->rd);
	}
	if (p)
		sock_put(p);
	if (e == -EPIPE && !done && !(flags & MSG_NOSIGNAL) && s->type != DGRAM)
		send_signal_thread(current_thread(), SIGPIPE, NULL);
	return done || !e ? (i64)done : e;
}

// ---- receiving --------------------------------------------------------------------------

struct got { struct msg *m; bool truncated; size_t full; };       // m: the first one, with everything but the bytes (+1)

static i64 receive(struct file *f, struct sock *s, const struct iovec *v, int cnt, u32 flags, struct got *g)
{
	bool wait = !(f->flags & O_NONBLOCK) && !(flags & MSG_DONTWAIT);
	size_t room = iov_total(v, cnt), done = 0;
	u64 t = until(s->rcv_timeout);
	if (s->type != DGRAM && !s->connected)
		return s->listening ? -EINVAL : -ENOTCONN;
	if (s->type == STREAM && !room)
		return 0;
	for (;;) {
		if (list_empty(&s->queue)) {
			if (done && !(flags & MSG_WAITALL))
				return done;
			if (s->err && !done) {
				int e = -s->err;
				s->err = 0;
				return e;
			}
			if (s->shut_in || (s->type != DGRAM && !s->peer))
				return done;
			int e = !wait ? -EAGAIN : waited(wait_event_until(&s->rd, !list_empty(&s->queue) || s->shut_in || s->err || (s->type != DGRAM && !s->peer), t), t);
			if (e)
				return done ? (i64)done : e;
			continue;
		}
		struct msg *m = list_first(&s->queue, struct msg, node);
		if (done && (m->nfiles || (g->m && memcmp(&m->cred, &g->m->cred, sizeof m->cred))))
			return done;                          // belongs to another sender or brings files of its own
		size_t at = m->at, n = MIN(m->len - at, room - done);
		bool peek = flags & MSG_PEEK;
		m->refs++;
		if (s->type != STREAM) {
			g->truncated = n < m->len;
			g->full = m->len;
		}
		if (!peek) {
			// copying may sleep: take the bytes out first, so nobody else gets them
			m->at += n;
			if (m->at == m->len || s->type != STREAM) {
				unqueue(s, m);
				m->refs--;
			}
		}
		int e = iov_copy(v, cnt, done, msg_data(m) + at, n, false);
		done += n;
		bool files = m->nfiles;
		if (!g->m)
			g->m = m;
		else
			msg_put(m);
		if (e)
			return e;
		if (s->type != STREAM || peek || files || done == room)
			return done;
	}
}

static int extra_out(struct sock *s, struct msg *m, struct msghdr *h, u32 flags, int *out_flags)
{
	u8 *u = h->control;
	u64 at = 0, room = u ? h->controllen : 0;
	if (s->passcred) {
		struct { struct cmsg c; struct ucred u; } x = { { sizeof(struct cmsg) + sizeof(struct ucred), 1, 2 }, m->cred };
		if (room >= ALIGN_UP(sizeof x.c + sizeof x.u, 8ul)) {
			if (copy_to_user(u, &x, sizeof x.c + sizeof x.u))
				return -EFAULT;
			at = ALIGN_UP(sizeof x.c + sizeof x.u, 8ul);
		} else {
			*out_flags |= MSG_CTRUNC;
		}
	}
	if (m->nfiles) {
		int n = room > at + sizeof(struct cmsg) ? MIN((room - at - sizeof(struct cmsg)) / 4, (u64)m->nfiles) : 0, k = 0;
		for (; k < n; k++) {
			file_get(m->files[k]);
			int fd = fd_install(m->files[k], flags & MSG_CMSG_CLOEXEC);
			if (fd < 0)
				break;
			if (put_user(fd, (int *)(u + at + sizeof(struct cmsg)) + k)) {
				fd_close(fd);
				return -EFAULT;
			}
		}
		if (k < m->nfiles)
			*out_flags |= MSG_CTRUNC;
		if (k) {
			struct cmsg c = { sizeof c + k * 4, 1, 1 };
			if (copy_to_user(u + at, &c, sizeof c))
				return -EFAULT;
			at = MIN(at + ALIGN_UP(c.len, 8ull), room);
		}
	}
	h->controllen = at;
	return 0;
}

// ---- the calls --------------------------------------------------------------------------

i64 sock_rwv(struct file *f, struct iovec *v, int cnt, u32 flags, bool write)       // for readv and writev, too
{
	struct got g = { 0 };
	struct extra x = { .cred = my_cred() };
	if (write)
		return send(f, f->priv, v, cnt, flags, NULL, 0, &x);
	i64 r = receive(f, f->priv, v, cnt, flags, &g);
	if (g.m)
		msg_put(g.m);
	return r;
}

static ssize_t sock_read(struct file *f, void *u, size_t n, u64 *pos)
{
	(void)pos;
	struct iovec v = { u, n };
	return sock_rwv(f, &v, 1, 0, false);
}

static ssize_t sock_write(struct file *f, const void *u, size_t n, u64 *pos)
{
	(void)pos;
	struct iovec v = { (void *)u, n };
	return sock_rwv(f, &v, 1, 0, true);
}

i64 sys_sendto(int fd, const void *buf, u64 n, u32 flags, const void *to, u32 tolen)
{
	SOCK(fd);
	struct addr a;
	struct extra x = { .cred = my_cred() };
	struct iovec v = { (void *)buf, n };
	i64 e = to ? addr_in(&a, to, tolen) : 0;
	if (!e)
		e = send(f, s, &v, 1, flags, to ? &a : NULL, tolen, &x);
	file_put(f);
	return e;
}

i64 sys_recvfrom(int fd, void *buf, u64 n, u32 flags, void *from, u32 *fromlen)
{
	SOCK(fd);
	struct got g = { 0 };
	struct iovec v = { buf, n };
	i64 r = receive(f, s, &v, 1, flags, &g);
	if (r >= 0 && flags & MSG_TRUNC && g.full)
		r = g.full;
	if (r >= 0 && g.m && s->type == DGRAM && addr_out(&g.m->from, g.m->from_len, from, fromlen))
		r = -EFAULT;
	else if (r >= 0 && s->type != DGRAM && fromlen && put_user(0u, fromlen))
		r = -EFAULT;
	if (g.m)
		msg_put(g.m);
	file_put(f);
	return r;
}

static i64 msghdr_in(struct msghdr *h, struct msghdr *u, struct iovec **v)
{
	*v = NULL;
	if (copy_from_user(h, u, sizeof *h))
		return -EFAULT;
	if (h->iovlen > 1024)
		return -EMSGSIZE;
	*v = kmalloc(h->iovlen * sizeof **v + 1);
	return !*v ? -ENOMEM : copy_from_user(*v, h->iov, h->iovlen * sizeof **v) ? -EFAULT : 0;
}

i64 sys_sendmsg(int fd, struct msghdr *u, u32 flags)
{
	SOCK(fd);
	struct msghdr h;
	struct iovec *v;
	struct addr a;
	struct extra x = { .cred = my_cred() };
	i64 e = msghdr_in(&h, u, &v);
	bool to = !e && h.name && h.namelen;
	if (to)
		e = addr_in(&a, h.name, h.namelen);
	if (!e && h.control && h.controllen)
		e = extra_in(&x, h.control, h.controllen);
	if (!e)
		e = send(f, s, v, h.iovlen, flags, to ? &a : NULL, h.namelen, &x);
	extra_drop(&x);
	kfree(v);
	file_put(f);
	return e;
}

i64 sys_recvmsg(int fd, struct msghdr *u, u32 flags)
{
	SOCK(fd);
	struct msghdr h;
	struct iovec *v;
	struct got g = { 0 };
	i64 r = msghdr_in(&h, u, &v);
	if (!r)
		r = receive(f, s, v, h.iovlen, flags, &g);
	if (r >= 0) {
		int out = g.truncated ? MSG_TRUNC : 0, e = 0;
		if (g.m) {
			if (h.name && s->type == DGRAM)
				e = addr_out(&g.m->from, g.m->from_len, h.name, &u->namelen);
			else
				e = put_user(0u, &u->namelen);
			if (!e)
				e = extra_out(s, g.m, &h, flags, &out);
		} else {
			h.controllen = 0;
		}
		if (g.full && flags & MSG_TRUNC)
			r = g.full;
		if (e || put_user(h.controllen, &u->controllen) || put_user(out, &u->flags))
			r = -EFAULT;
	}
	if (g.m)
		msg_put(g.m);
	kfree(v);
	file_put(f);
	return r;
}

struct mmsghdr { struct msghdr h; u32 len, pad; };

i64 sys_sendmmsg(int fd, struct mmsghdr *u, u32 n, u32 flags)
{
	u32 k = 0;
	for (; k < MIN(n, 1024u); k++) {
		i64 r = sys_sendmsg(fd, &u[k].h, flags);
		if (r < 0)
			return k ? (i64)k : r;
		if (put_user((u32)r, &u[k].len))
			return -EFAULT;
	}
	return k;
}

i64 sys_recvmmsg(int fd, struct mmsghdr *u, u32 n, u32 flags)
{
	u32 k = 0;
	for (; k < MIN(n, 1024u); k++) {
		i64 r = sys_recvmsg(fd, &u[k].h, (flags & ~0x10000u) | (k ? MSG_DONTWAIT : 0));
		if (r < 0)
			return k ? (i64)k : r;
		if (put_user((u32)r, &u[k].len))
			return -EFAULT;
	}
	return k;
}

// ---- settings ---------------------------------------------------------------------------

struct tv { i64 s, us; };

i64 sys_setsockopt(int fd, int level, int opt, const void *u, u32 len)
{
	SOCK(fd);
	i64 e = 0;
	int v = 0;
	struct tv t;
	if (level != 1)
		e = -EOPNOTSUPP;
	else if (opt == 20 || opt == 21) {
		if (len < sizeof t)
			e = -EINVAL;
		else if (copy_from_user(&t, u, sizeof t))
			e = -EFAULT;
		else if (t.s < 0 || t.us < 0 || t.us >= 1000000)
			e = -EDOM;
		else
			*(opt == 20 ? &s->rcv_timeout : &s->snd_timeout) = MIN((u64)t.s, 1ull << 32) * NSEC + t.us * 1000;
	} else if (len < 4) {
		e = -EINVAL;
	} else if (get_user(v, (const int *)u)) {
		e = -EFAULT;
	} else if (opt == 16) {
		s->passcred = v;
	} else if (opt > 15 && opt != 29) {                   // sizes, reuse ... make no difference here
		e = -ENOPROTOOPT;
	}
	file_put(f);
	return e;
}

i64 sys_getsockopt(int fd, int level, int opt, void *u, u32 *ulen)
{
	SOCK(fd);
	union { int v; struct ucred c; struct tv t; } x = { .v = 0 };
	u32 n = 4, len;
	i64 e = get_user(len, ulen) ? -EFAULT : (int)len < 0 ? -EINVAL : level != 1 ? -EOPNOTSUPP : 0;
	u64 t = opt == 20 ? s->rcv_timeout : s->snd_timeout;
	switch (opt) {
	case 2: case 5: case 6: case 9: case 10: case 29: break;
	case 3: x.v = s->type; break;
	case 4: x.v = s->err; s->err = 0; break;
	case 7: case 8: x.v = ROOM; break;
	case 16: x.v = s->passcred; break;
	case 17: x.c = s->connected ? s->peer_cred : (struct ucred){ 0, -1u, -1u }; n = sizeof x.c; break;
	case 20: case 21: x.t = (struct tv){ t / NSEC, t % NSEC / 1000 }; n = sizeof x.t; break;
	case 30: x.v = s->listening; break;
	case 38: break;
	case 39: x.v = 1; break;
	default: e = e ? e : -ENOPROTOOPT;
	}
	if (!e && (copy_to_user(u, &x, MIN(n, len)) || put_user(MIN(n, len), ulen)))
		e = -EFAULT;
	file_put(f);
	return e;
}

static u32 sock_poll(struct file *f, struct polltable *pt)
{
	struct sock *s = f->priv, *p = s->peer;
	u32 r = 0;
	poll_wait(pt, &s->rd);
	poll_wait(pt, &s->wr);
	if (s->err)
		r |= POLLERR;
	if (s->listening)
		return r | (list_empty(&s->pending) ? 0 : POLLIN | POLLRDNORM);
	bool gone = s->type != DGRAM && !p;
	if (!list_empty(&s->queue) || s->shut_in || (gone && s->connected))
		r |= POLLIN | POLLRDNORM;
	if (s->shut_in || (gone && s->connected))
		r |= POLLRDHUP;
	if (gone || (s->shut_in && s->shut_out))
		r |= POLLHUP;
	// nobody would wake us if there was room again at an address that isn't connected back
	if (!p || p->used * 4 <= ROOM * 3 || p->dead || p->peer != s)
		r |= POLLOUT | POLLWRNORM;
	return r;
}

static i64 sock_ioctl(struct file *f, u32 cmd, u64 arg)
{
	struct sock *s = f->priv;
	struct msg *m;
	int n = 0;
	if (cmd != 0x541b)
		return -ENOTTY;
	list_for(m, &s->queue, node) {
		n += m->len - m->at;
		if (s->type != STREAM)
			break;
	}
	return put_user(n, (int *)arg);
}

static i64 sock_seek(struct file *f, i64 off, int whence)
{
	(void)f, (void)off, (void)whence;
	return -ESPIPE;
}

static const struct file_ops sock_fops = { .read = sock_read, .write = sock_write, .poll = sock_poll, .release = sock_release, .ioctl = sock_ioctl, .seek = sock_seek };
