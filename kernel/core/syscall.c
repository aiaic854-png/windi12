// System calls. Numbers, structures and error codes are those of Linux on x86-64, so
// programs built for it run without being changed. Everything behind them is our own.
#include "dev.h"
#include "fs.h"
#include "mm.h"
#include "sched.h"

struct ts { i64 s, ns; };
#define AT_FDCWD (-100)
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_REMOVEDIR 0x200
#define AT_SYMLINK_FOLLOW 0x400
#define AT_EMPTY_PATH 0x1000

i64 vfs_link(struct dentry *from, struct dentry *start, const char *path);
i64 vfs_symlink(struct dentry *start, const char *target, const char *path);
i64 vfs_unlink(struct dentry *start, const char *path, bool dir);
i64 vfs_rename(struct dentry *os, const char *op, struct dentry *ns, const char *np, u32 flags);
int do_truncate(struct inode *i, u64 size);
int fd_install_from(struct file *x, bool cloexec, int from);
i64 fd_dup_to(int old, int new, bool cloexec);
char *get_hostname(void);

// ---- reading and writing ----------------------------------------------------------------

static bool can_read(struct file *f) { return (f->flags & O_ACCMODE) != O_WRONLY && !(f->flags & O_PATH); }
static bool can_write(struct file *f) { return f->flags & O_ACCMODE && !(f->flags & O_PATH); }

static ssize_t rw(struct file *f, void *buf, size_t n, u64 *pos, bool write)
{
	if (write ? !can_write(f) : !can_read(f))
		return -EBADF;
	if (n > 0x7ffff000)
		n = 0x7ffff000;
	if (!f->ops || (write ? !f->ops->write : !f->ops->read))
		return -EINVAL;
	return write ? f->ops->write(f, buf, n, pos) : f->ops->read(f, buf, n, pos);
}

static i64 rw_fd(int fd, void *buf, u64 n, bool write)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	bool lock = S_ISREG(f->inode->mode) && f->refs > 2;       // shared position: one after the other
	if (lock)
		mutex_lock(&f->pos_lock);
	ssize_t r = rw(f, buf, n, &f->pos, write);
	if (lock)
		mutex_unlock(&f->pos_lock);
	file_put(f);
	return r;
}
static i64 sys_read(int fd, void *b, u64 n) { return rw_fd(fd, b, n, false); }
static i64 sys_write(int fd, void *b, u64 n) { return rw_fd(fd, b, n, true); }

static i64 prw_fd(int fd, void *buf, u64 n, i64 pos, bool write)
{
	struct file *f = fd_get(fd);
	u64 p = pos;
	if (!f)
		return -EBADF;
	i64 r = pos < 0 ? -EINVAL : !S_ISREG(f->inode->mode) && !S_ISBLK(f->inode->mode) && !(f->ops && f->ops->seek && !S_ISFIFO(f->inode->mode)) ? -ESPIPE
	      : rw(f, buf, n, &p, write);
	file_put(f);
	return r;
}
static i64 sys_pread64(int fd, void *b, u64 n, i64 pos) { return prw_fd(fd, b, n, pos, false); }
static i64 sys_pwrite64(int fd, void *b, u64 n, i64 pos) { return prw_fd(fd, b, n, pos, true); }

static i64 rwv(int fd, struct iovec *uv, int cnt, i64 pos, bool at, bool write)
{
	if (cnt < 0 || cnt > 1024)
		return -EINVAL;
	struct iovec *v = kmalloc(cnt * sizeof *v + 1);
	struct file *f = fd_get(fd);
	i64 done = !v ? -ENOMEM : !f ? -EBADF : 0;
	if (!done && copy_from_user(v, uv, cnt * sizeof *v))
		done = -EFAULT;
	if (!done && at && pos < 0)
		done = -EINVAL;
	if (!done && (f->inode->mode & S_IFMT) == S_IFSOCK && !at) {
		done = sock_rwv(f, v, cnt, 0, write);
		cnt = 0;
	}
	if (!done && write && S_ISFIFO(f->inode->mode)) {     // small writes to a pipe are not torn apart
		u64 total = 0;
		for (int i = 0; i < cnt; i++)
			total += MIN(v[i].len, (u64)PAGE_SIZE + 1);
		if (total <= PAGE_SIZE)
			done = pipe_wait_room(f, total);
	}
	u64 p = pos;
	for (int i = 0; done >= 0 && i < cnt; i++) {
		if (!v[i].len)
			continue;
		ssize_t r = rw(f, v[i].base, v[i].len, at ? &p : &f->pos, write);
		if (r < 0) {
			done = done ? done : r;
			break;
		}
		done += r;
		if ((u64)r < v[i].len)
			break;
	}
	kfree(v);
	if (f)
		file_put(f);
	return done;
}
static i64 sys_readv(int fd, struct iovec *v, int n) { return rwv(fd, v, n, 0, false, false); }
static i64 sys_writev(int fd, struct iovec *v, int n) { return rwv(fd, v, n, 0, false, true); }
static i64 sys_preadv(int fd, struct iovec *v, int n, i64 pos) { return rwv(fd, v, n, pos, true, false); }
static i64 sys_pwritev(int fd, struct iovec *v, int n, i64 pos) { return rwv(fd, v, n, pos, true, true); }
static i64 sys_preadv2(int fd, struct iovec *v, int n, i64 pos) { return rwv(fd, v, n, pos, pos != -1, false); }
static i64 sys_pwritev2(int fd, struct iovec *v, int n, i64 pos) { return rwv(fd, v, n, pos, pos != -1, true); }

static i64 sys_lseek(int fd, i64 off, int whence)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	i64 r = f->ops && f->ops->seek && !(f->flags & O_PATH) ? f->ops->seek(f, off, whence) : -ESPIPE;
	file_put(f);
	return r;
}

// Copies between files inside the kernel, through a piece of memory of the calling program:
// read and write only know program memory.
static i64 copy_files(struct file *in, u64 *ip, struct file *out, u64 *op, u64 n)
{
	struct mm *mm = cur_proc()->mm;
	i64 buf = vm_map(mm, 0, 64 * KB, VM_READ | VM_WRITE, NULL, NULL, 0, false), done = 0;
	if (buf < 0)
		return buf;
	while (n) {
		if (signal_pending(current_thread())) {
			done = done ? done : -ERESTART;
			break;
		}
		ssize_t r = rw(in, (void *)buf, MIN(n, 64 * KB), ip, false);
		if (r <= 0) {
			done = done ? done : r;
			break;
		}
		ssize_t w = 0;
		while (w < r) {
			ssize_t k = rw(out, (void *)(buf + w), r - w, op, true);
			if (k <= 0) {
				done = done || w ? done : k;
				break;
			}
			w += k;
		}
		done += w;
		n -= w;
		if (w < r) {
			*ip -= r - w;
			break;
		}
	}
	vm_unmap(mm, buf, 64 * KB);
	return done;
}

static i64 sys_sendfile(int ofd, int ifd, u64 *uoff, u64 n)
{
	struct file *in = fd_get(ifd), *out = fd_get(ofd);
	u64 off;
	i64 r = !in || !out ? -EBADF : uoff && get_user(off, uoff) ? -EFAULT : 0;
	if (!r) {
		r = copy_files(in, uoff ? &off : &in->pos, out, &out->pos, n);
		if (uoff && put_user(off, uoff))
			r = -EFAULT;
	}
	if (in)
		file_put(in);
	if (out)
		file_put(out);
	return r;
}

static i64 sys_copy_file_range(int ifd, u64 *uip, int ofd, u64 *uop, u64 n, u32 flags)
{
	struct file *in = fd_get(ifd), *out = fd_get(ofd);
	u64 ip = 0, op = 0;
	i64 r = flags ? -EINVAL : !in || !out ? -EBADF : 0;
	if (!r && (!S_ISREG(in->inode->mode) || !S_ISREG(out->inode->mode) || in->inode == out->inode))
		r = -EINVAL;
	if (!r && ((uip && get_user(ip, uip)) || (uop && get_user(op, uop))))
		r = -EFAULT;
	if (!r)
		r = copy_files(in, uip ? &ip : &in->pos, out, uop ? &op : &out->pos, n);
	if (r >= 0 && ((uip && put_user(ip, uip)) || (uop && put_user(op, uop))))
		r = -EFAULT;
	if (in)
		file_put(in);
	if (out)
		file_put(out);
	return r;
}

// ---- opening, closing, descriptors ------------------------------------------------------

static i64 sys_open(const char *p, u32 fl, u32 mode) { return do_openat(AT_FDCWD, p, fl, mode, 0); }
static i64 sys_creat(const char *p, u32 mode) { return do_openat(AT_FDCWD, p, O_CREAT | O_WRONLY | O_TRUNC, mode, 0); }
static i64 sys_openat(int d, const char *p, u32 fl, u32 mode) { return do_openat(d, p, fl, mode, 0); }
static i64 sys_openat2(int d, const char *p, const u64 *how, u64 size)
{
	u64 h[3], more;
	if (size < 24 || copy_from_user(h, how, 24))
		return size < 24 ? -EINVAL : -EFAULT;
	for (u64 i = 3; i < size / 8; i++)                    // something newer than us
		if (i >= 512 || get_user(more, how + i) || more)
			return -E2BIG;
	if (h[2] & ~0x3full || (h[2] & 24) == 24 || h[0] >> 32 || h[1] & ~07777ull || (h[1] && !(h[0] & O_CREAT)))
		return -EINVAL;
	return h[2] & RESOLVE_CACHED ? -EAGAIN : do_openat(d, p, h[0], h[1], h[2]);
}
static i64 sys_close(int fd) { return fd_close(fd); }
static i64 sys_close_range(u32 a, u32 b, u32 fl)
{
	struct files *f = cur_proc()->files;
	if (a > b)
		return -EINVAL;
	for (u32 i = a; i <= b && i < (u32)f->max; i++) {
		if (fl & 4) {
			if (f->fd[i])
				f->cloexec[i] = 1;
		} else {
			fd_close(i);
		}
	}
	return 0;
}
static i64 sys_dup(int fd)
{
	struct file *f = fd_get(fd);
	return f ? fd_install(f, false) : -EBADF;
}
static i64 sys_dup2(int a, int b)
{
	if (a == b) {
		struct file *f = fd_get(a);
		if (!f)
			return -EBADF;
		file_put(f);
		return b;
	}
	return fd_dup_to(a, b, false);
}
static i64 sys_dup3(int a, int b, int fl) { return a == b ? -EINVAL : fd_dup_to(a, b, fl & O_CLOEXEC); }

static i64 sys_pipe2(int *u, u32 fl)
{
	int fds[2];
	if (fl & ~(O_CLOEXEC | O_NONBLOCK | O_DIRECT))
		return -EINVAL;
	int e = pipe_pair(fds, fl);
	if (!e && copy_to_user(u, fds, sizeof fds)) {
		fd_close(fds[0]);
		fd_close(fds[1]);
		e = -EFAULT;
	}
	return e;
}
static i64 sys_pipe(int *u) { return sys_pipe2(u, 0); }

static i64 sys_fcntl(int fd, int cmd, u64 arg)
{
	struct file *f = fd_get(fd);
	struct files *fs = cur_proc()->files;
	i64 r = 0;
	if (!f)
		return -EBADF;
	switch (cmd) {
	case 0: return arg >= cur_proc()->limits[RLIMIT_NOFILE].cur ? (file_put(f), -EINVAL) : fd_install_from(f, false, arg);
	case 1030: return arg >= cur_proc()->limits[RLIMIT_NOFILE].cur ? (file_put(f), -EINVAL) : fd_install_from(f, true, arg);
	case 1: r = fs->cloexec[fd]; break;
	case 2: fs->cloexec[fd] = arg & 1; break;
	case 3: r = f->flags | (S_ISREG(f->inode->mode) ? O_LARGEFILE : 0); break;
	case 4: f->flags = (f->flags & ~(O_APPEND | O_NONBLOCK | O_NOATIME)) | (arg & (O_APPEND | O_NONBLOCK | O_NOATIME)); break;
	case 5: case 6: case 7: case 36: case 37: case 38: r = fcntl_lock(f, cmd, arg); break;
	case 8: f->owner = arg; break;
	case 9: r = f->owner; break;
	case 1032: r = 65536; break;
	case 1031: r = S_ISFIFO(f->inode->mode) ? 65536 : -EBADF; break;
	case 1033: case 1034: r = -EINVAL; break;                               // seals
	default: r = -EINVAL;
	}
	file_put(f);
	return r;
}

static i64 sys_ioctl(int fd, u32 cmd, u64 arg)
{
	struct file *f = fd_get(fd);
	i64 r;
	if (!f)
		return -EBADF;
	if (cmd == 0x5451 || cmd == 0x5450) {                                   // FIOCLEX, FIONCLEX
		cur_proc()->files->cloexec[fd] = cmd == 0x5451;
		r = 0;
	} else if (cmd == 0x5421) {
		int v;
		r = get_user(v, (int *)arg);
		if (!r)
			f->flags = v ? f->flags | O_NONBLOCK : f->flags & ~O_NONBLOCK;
	} else if (cmd == 0x541b && S_ISREG(f->inode->mode)) {
		r = put_user((int)(f->inode->size - MIN(f->pos, f->inode->size)), (int *)arg);
	} else {
		r = f->ops && f->ops->ioctl ? f->ops->ioctl(f, cmd, arg) : -ENOTTY;
	}
	file_put(f);
	return r;
}

static i64 sys_flock(int fd, int op)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	i64 r = do_flock(f, op);
	file_put(f);
	return r;
}

static i64 sync_fd(int fd, bool data)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	i64 r = f->ops && f->ops->fsync ? f->ops->fsync(f, data) : -EINVAL;
	file_put(f);
	return r;
}
static i64 sys_fsync(int fd) { return sync_fd(fd, false); }
static i64 sys_fdatasync(int fd) { return sync_fd(fd, true); }
static i64 sys_sync(void) { sync_everything(); return 0; }
static i64 sys_syncfs(int fd)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	file_put(f);
	return sync_everything();
}

// ---- names ------------------------------------------------------------------------------

struct at { char *path; struct dentry *start; };

static int at_get(struct at *a, int fd, const char *u, bool empty_ok)
{
	a->path = NULL;
	a->start = NULL;
	int e = path_from_user(&a->path, u);
	if (e == -ENOENT && empty_ok)
		e = (a->path = kstrdup("")) ? 0 : -ENOMEM;
	if (!e)
		a->start = start_dir(fd, a->path, &e);
	return e;
}
static i64 at_done(struct at *a, i64 r)
{
	kfree(a->path);
	dput(a->start);
	return r;
}
static int at_find(int fd, const char *u, int flags, struct dentry **d)
{
	struct at a;
	int e = at_get(&a, fd, u, flags & AT_EMPTY_PATH);
	if (!e)
		e = path_lookup(a.start, a.path, (flags & AT_SYMLINK_NOFOLLOW ? LOOKUP_NOFOLLOW : 0) | (flags & AT_EMPTY_PATH ? LOOKUP_EMPTY : 0), d);
	return at_done(&a, e);
}

static i64 sys_mkdirat(int fd, const char *u, u32 mode)
{
	struct at a;
	int e = at_get(&a, fd, u, false);
	return at_done(&a, e ? e : vfs_mknod(a.start, a.path, S_IFDIR | (mode & 01777 & ~cur_proc()->fs->umask), 0, NULL));
}
static i64 sys_mkdir(const char *u, u32 mode) { return sys_mkdirat(AT_FDCWD, u, mode); }

static i64 sys_mknodat(int fd, const char *u, u32 mode, u32 dev)
{
	struct at a;
	u32 t = mode & S_IFMT;
	if (!t)
		mode |= t = S_IFREG;
	if ((t == S_IFCHR || t == S_IFBLK) && !is_root())
		return -EPERM;
	if (t == S_IFDIR || (t != S_IFREG && t != S_IFCHR && t != S_IFBLK && t != S_IFIFO && t != S_IFSOCK))
		return -EINVAL;
	u32 rdev = MKDEV(dev >> 8 & 0xfff, (dev & 0xff) | (dev >> 12 & 0xfff00));
	int e = at_get(&a, fd, u, false);
	return at_done(&a, e ? e : vfs_mknod(a.start, a.path, t | (mode & 07777 & ~cur_proc()->fs->umask), rdev, NULL));
}
static i64 sys_mknod(const char *u, u32 mode, u32 dev) { return sys_mknodat(AT_FDCWD, u, mode, dev); }

static i64 sys_unlinkat(int fd, const char *u, int flags)
{
	struct at a;
	int e = at_get(&a, fd, u, false);
	return at_done(&a, e ? e : vfs_unlink(a.start, a.path, flags & AT_REMOVEDIR));
}
static i64 sys_unlink(const char *u) { return sys_unlinkat(AT_FDCWD, u, 0); }
static i64 sys_rmdir(const char *u) { return sys_unlinkat(AT_FDCWD, u, AT_REMOVEDIR); }

static i64 sys_renameat2(int f1, const char *u1, int f2, const char *u2, u32 flags)
{
	struct at a, b = { 0 };
	int e = at_get(&a, f1, u1, false);
	if (!e)
		e = at_get(&b, f2, u2, false);
	i64 r = e ? e : vfs_rename(a.start, a.path, b.start, b.path, flags);
	at_done(&b, 0);
	return at_done(&a, r);
}
static i64 sys_renameat(int f1, const char *u1, int f2, const char *u2) { return sys_renameat2(f1, u1, f2, u2, 0); }
static i64 sys_rename(const char *u1, const char *u2) { return sys_renameat2(AT_FDCWD, u1, AT_FDCWD, u2, 0); }

static i64 sys_linkat(int f1, const char *u1, int f2, const char *u2, int flags)
{
	struct at b;
	struct dentry *d;
	int e = at_find(f1, u1, (flags & AT_SYMLINK_FOLLOW ? 0 : AT_SYMLINK_NOFOLLOW) | (flags & AT_EMPTY_PATH), &d);
	if (e)
		return e;
	e = at_get(&b, f2, u2, false);
	i64 r = e ? e : vfs_link(d, b.start, b.path);
	dput(d);
	return at_done(&b, r);
}
static i64 sys_link(const char *a, const char *b) { return sys_linkat(AT_FDCWD, a, AT_FDCWD, b, 0); }

static i64 sys_symlinkat(const char *utarget, int fd, const char *u)
{
	struct at a = { 0 };
	char *t;
	int e = path_from_user(&t, utarget);
	if (e)
		return e;
	e = at_get(&a, fd, u, false);
	i64 r = e ? e : vfs_symlink(a.start, t, a.path);
	kfree(t);
	return at_done(&a, r);
}
static i64 sys_symlink(const char *t, const char *u) { return sys_symlinkat(t, AT_FDCWD, u); }

static i64 sys_readlinkat(int fd, const char *u, char *buf, int n)
{
	struct dentry *d;
	if (n <= 0)
		return -EINVAL;
	int e = at_find(fd, u, AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH, &d);
	if (e)
		return e;
	char *k = kmalloc(PATH_MAX);
	i64 r = !k ? -ENOMEM : !S_ISLNK(d->inode->mode) ? -EINVAL : d->inode->ops->readlink(d->inode, k, MIN((size_t)n, (size_t)PATH_MAX));
	if (r > 0 && copy_to_user(buf, k, r))
		r = -EFAULT;
	kfree(k);
	dput(d);
	return r;
}
static i64 sys_readlink(const char *u, char *buf, int n) { return sys_readlinkat(AT_FDCWD, u, buf, n); }

static i64 sys_getcwd(char *buf, u64 n)
{
	char *k = kmalloc(PATH_MAX);
	if (!k)
		return -ENOMEM;
	struct dentry *d = cur_proc()->fs->cwd;
	char *s = dentry_path(d, k, PATH_MAX);
	size_t l = strlen(s) + 1;
	i64 r = d->unhashed && d->parent != d ? -ENOENT : l > n ? -ERANGE : copy_to_user(buf, s, l) ? -EFAULT : (i64)l;
	kfree(k);
	return r;
}

static i64 change_dir(struct dentry *d, struct dentry **where)
{
	int e = !S_ISDIR(d->inode->mode) ? -ENOTDIR : inode_permission(d->inode, 1);
	if (e) {
		dput(d);
		return e;
	}
	struct dentry *old = *where;
	*where = d;
	dput(old);
	return 0;
}
static i64 sys_chdir(const char *u)
{
	struct dentry *d;
	int e = at_find(AT_FDCWD, u, 0, &d);
	return e ? e : change_dir(d, &cur_proc()->fs->cwd);
}
static i64 sys_fchdir(int fd)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	i64 r = f->dentry ? change_dir(dget(f->dentry), &cur_proc()->fs->cwd) : -ENOTDIR;
	file_put(f);
	return r;
}
static i64 sys_chroot(const char *u)
{
	struct dentry *d;
	if (!is_root())
		return -EPERM;
	int e = at_find(AT_FDCWD, u, 0, &d);
	return e ? e : change_dir(d, &cur_proc()->fs->root);
}

struct dents { u8 *to; size_t left; int n; };
static int emit_dent(void *arg, const char *name, int len, u64 ino, int type, u64 next)
{
	struct dents *d = arg;
	u8 b[24 + NAME_MAX + 8] ALIGNED(8);
	u32 rl = ALIGN_UP(19 + len + 1, 8);
	if (rl > d->left)
		return d->n ? 1 : -EINVAL;
	memset(b, 0, rl);
	*(u64 *)b = ino;
	*(u64 *)(b + 8) = next;
	*(u16 *)(b + 16) = rl;
	b[18] = type;
	memcpy(b + 19, name, len);
	if (copy_to_user(d->to, b, rl))
		return -EFAULT;
	d->to += rl;
	d->left -= rl;
	d->n++;
	return 0;
}

static i64 sys_getdents64(int fd, void *u, u32 n)
{
	struct file *f = fd_get(fd);
	struct dents d = { u, n, 0 };
	if (!f)
		return -EBADF;
	int e = f->ops && f->ops->readdir ? f->ops->readdir(f, emit_dent, &d) : -ENOTDIR;
	file_put(f);
	return d.n ? (i64)(n - d.left) : e < 0 ? e : 0;
}

// ---- what is known about files ----------------------------------------------------------

static u64 dev_out(u32 d) { return (MINOR(d) & 0xff) | (u64)MAJOR(d) << 8 | (u64)(MINOR(d) & ~0xffu) << 12; }

struct stat { u64 dev, ino, nlink; u32 mode, uid, gid, pad; u64 rdev; i64 size, blksize, blocks; struct ts at, mt, ct; i64 res[3]; };

static i64 put_stat(struct inode *i, struct stat *u)
{
	if (i->ops && i->ops->getattr)
		i->ops->getattr(i);
	struct stat s = {
		.dev = i->sb ? dev_out(i->sb->dev) : 1, .ino = i->ino, .nlink = i->nlink, .mode = i->mode, .uid = i->uid, .gid = i->gid,
		.rdev = dev_out(i->rdev), .size = S_ISBLK(i->mode) ? 0 : i->size, .blksize = 4096, .blocks = i->blocks,
		.at = { i->atime.sec, i->atime.nsec }, .mt = { i->mtime.sec, i->mtime.nsec }, .ct = { i->ctime.sec, i->ctime.nsec },
	};
	return copy_to_user(u, &s, sizeof s);
}

static i64 sys_newfstatat(int fd, const char *p, struct stat *u, int flags)
{
	struct dentry *d;
	int e = at_find(fd, p, flags, &d);
	if (e)
		return e;
	i64 r = put_stat(d->inode, u);
	dput(d);
	return r;
}
static i64 sys_stat(const char *p, struct stat *u) { return sys_newfstatat(AT_FDCWD, p, u, 0); }
static i64 sys_lstat(const char *p, struct stat *u) { return sys_newfstatat(AT_FDCWD, p, u, AT_SYMLINK_NOFOLLOW); }
static i64 sys_fstat(int fd, struct stat *u)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	i64 r = put_stat(f->dentry ? f->dentry->inode : f->inode, u);
	file_put(f);
	return r;
}

static i64 sys_statx(int fd, const char *p, int flags, u32 mask, void *u)
{
	struct { i64 s; u32 ns, pad; } t;
	struct dentry *d;
	(void)mask;
	int e = 0;
	if (!p && flags & AT_EMPTY_PATH) {
		struct file *f = fd_get(fd);
		if (!f)
			return -EBADF;
		d = f->dentry ? dget(f->dentry) : NULL;
		file_put(f);
		if (!d)
			return -EBADF;
	} else {
		e = at_find(fd, p, flags, &d);
	}
	if (e)
		return e;
	struct inode *i = d->inode;
	if (i->ops && i->ops->getattr)
		i->ops->getattr(i);
	u8 b[256] = { 0 };
	u32 *w = (u32 *)b;
	u64 *q = (u64 *)b;
	w[0] = 0xfff;
	w[1] = 4096;
	w[4] = i->nlink;
	w[5] = i->uid;
	w[6] = i->gid;
	*(u16 *)(b + 28) = i->mode;
	q[4] = i->ino;
	q[5] = S_ISBLK(i->mode) ? 0 : i->size;
	q[6] = i->blocks;
	struct time *tm[4] = { &i->atime, &i->btime, &i->ctime, &i->mtime };
	for (int k = 0; k < 4; k++) {
		t.s = tm[k]->sec;
		t.ns = tm[k]->nsec;
		t.pad = 0;
		memcpy(b + 64 + k * 16, &t, 16);
	}
	w[32] = MAJOR(i->rdev);
	w[33] = MINOR(i->rdev);
	w[34] = i->sb ? MAJOR(i->sb->dev) : 0;
	w[35] = i->sb ? MINOR(i->sb->dev) : 1;
	dput(d);
	return copy_to_user(u, b, sizeof b);
}

static i64 put_statfs(struct inode *i, u64 *u)
{
	u64 o[8] = { 0 }, s[15] = { 0 };
	if (!i->sb || !i->sb->ops || !i->sb->ops->statfs)
		return -ENOSYS;
	i->sb->ops->statfs(i->sb, o);
	s[0] = o[0], s[1] = o[1], s[2] = o[2], s[3] = o[3], s[4] = o[4], s[5] = o[5], s[6] = o[6];
	s[7] = i->sb->dev;
	s[8] = o[7];
	s[9] = o[1];
	s[10] = i->sb->flags & 0xf;
	return copy_to_user(u, s, 120);
}
static i64 sys_statfs(const char *p, u64 *u)
{
	struct dentry *d;
	int e = at_find(AT_FDCWD, p, 0, &d);
	if (e)
		return e;
	i64 r = put_statfs(d->inode, u);
	dput(d);
	return r;
}
static i64 sys_fstatfs(int fd, u64 *u)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	i64 r = put_statfs(f->inode, u);
	file_put(f);
	return r;
}

static i64 sys_faccessat2(int fd, const char *p, int mode, int flags)
{
	struct cred *c = &cur_proc()->cred;
	u32 u = c->fsuid, g = c->fsgid;
	struct dentry *d;
	if (mode & ~7)
		return -EINVAL;
	if (!(flags & 0x200)) {                                                 // asks about the real user, not the borrowed rights
		c->fsuid = c->uid;
		c->fsgid = c->gid;
	}
	int e = at_find(fd, p, flags & (AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH), &d);
	if (!e) {
		e = mode ? inode_permission(d->inode, mode) : 0;
		dput(d);
	}
	c->fsuid = u;
	c->fsgid = g;
	return e;
}
static i64 sys_faccessat(int fd, const char *p, int mode) { return sys_faccessat2(fd, p, mode, 0); }
static i64 sys_access(const char *p, int mode) { return sys_faccessat2(AT_FDCWD, p, mode, 0); }

static bool owns(struct inode *i) { u32 u = cur_proc()->cred.fsuid; return !u || u == i->uid; }

static i64 chmod_inode(struct inode *i, u32 mode)
{
	if (i->sb && i->sb->flags & MS_RDONLY)
		return -EROFS;
	if (!owns(i))
		return -EPERM;
	if (S_ISLNK(i->mode))
		return -EOPNOTSUPP;
	i->mode = (i->mode & S_IFMT) | (mode & 07777);
	i->ctime = time_now();
	inode_dirty(i);
	return 0;
}
static i64 sys_fchmodat2(int fd, const char *p, u32 mode, int flags)
{
	struct dentry *d;
	int e = at_find(fd, p, flags, &d);
	if (e)
		return e;
	i64 r = chmod_inode(d->inode, mode);
	dput(d);
	return r;
}
static i64 sys_fchmodat(int fd, const char *p, u32 mode) { return sys_fchmodat2(fd, p, mode, 0); }
static i64 sys_chmod(const char *p, u32 mode) { return sys_fchmodat2(AT_FDCWD, p, mode, 0); }
static i64 sys_fchmod(int fd, u32 mode)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	i64 r = chmod_inode(f->inode, mode);
	file_put(f);
	return r;
}

static i64 chown_inode(struct inode *i, u32 u, u32 g)
{
	struct cred *c = &cur_proc()->cred;
	if (i->sb && i->sb->flags & MS_RDONLY)
		return -EROFS;
	if (c->fsuid) {
		bool in = g == ~0u || g == c->fsgid || g == i->gid;
		for (int k = 0; k < c->ngroups; k++)
			in = in || c->groups[k] == g;
		if ((u != ~0u && u != i->uid) || c->fsuid != i->uid || !in)
			return -EPERM;
	}
	if (u != ~0u)
		i->uid = u;
	if (g != ~0u)
		i->gid = g;
	if (!S_ISDIR(i->mode) && (u != ~0u || g != ~0u))
		i->mode &= ~(S_ISUID | (i->mode & 010 ? S_ISGID : 0));
	i->ctime = time_now();
	inode_dirty(i);
	return 0;
}
static i64 sys_fchownat(int fd, const char *p, u32 u, u32 g, int flags)
{
	struct dentry *d;
	int e = at_find(fd, p, flags, &d);
	if (e)
		return e;
	i64 r = chown_inode(d->inode, u, g);
	dput(d);
	return r;
}
static i64 sys_chown(const char *p, u32 u, u32 g) { return sys_fchownat(AT_FDCWD, p, u, g, 0); }
static i64 sys_lchown(const char *p, u32 u, u32 g) { return sys_fchownat(AT_FDCWD, p, u, g, AT_SYMLINK_NOFOLLOW); }
static i64 sys_fchown(int fd, u32 u, u32 g)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	i64 r = chown_inode(f->inode, u, g);
	file_put(f);
	return r;
}

static i64 set_times(int fd, const char *p, const struct ts *t, int flags)
{
	struct dentry *d;
	if (!p) {
		struct file *f = fd_get(fd);
		if (!f)
			return -EBADF;
		d = f->dentry ? dget(f->dentry) : NULL;
		file_put(f);
		if (!d)
			return -EINVAL;
	} else {
		int e = at_find(fd, p, flags, &d);
		if (e)
			return e;
	}
	struct inode *i = d->inode;
	bool now = !t || (t[0].ns == 0x3fffffff && t[1].ns == 0x3fffffff);
	i64 r = i->sb && i->sb->flags & MS_RDONLY ? -EROFS : owns(i) ? 0 : now ? inode_permission(i, 2) : -EPERM;
	if (!r) {
		struct time n = time_now();
		if (!t || t[0].ns != 0x3ffffffe)
			i->atime = !t || t[0].ns == 0x3fffffff ? n : (struct time){ t[0].s, t[0].ns };
		if (!t || t[1].ns != 0x3ffffffe)
			i->mtime = !t || t[1].ns == 0x3fffffff ? n : (struct time){ t[1].s, t[1].ns };
		i->ctime = n;
		inode_dirty(i);
	}
	dput(d);
	return r;
}
static i64 sys_utimensat(int fd, const char *p, const struct ts *u, int flags)
{
	struct ts t[2];
	if (u && copy_from_user(t, u, sizeof t))
		return -EFAULT;
	return set_times(fd, p, u ? t : NULL, flags);
}
static i64 sys_futimesat(int fd, const char *p, const struct ts *u)
{
	struct ts t[2] = { 0 };
	if (u && copy_from_user(t, u, sizeof t))
		return -EFAULT;
	t[0].ns *= 1000;
	t[1].ns *= 1000;
	return set_times(fd, p, u ? t : NULL, 0);
}
static i64 sys_utimes(const char *p, const struct ts *u) { return sys_futimesat(AT_FDCWD, p, u); }
static i64 sys_utime(const char *p, const i64 *u)
{
	i64 v[2] = { 0 };
	if (u && copy_from_user(v, u, sizeof v))
		return -EFAULT;
	struct ts t[2] = { { v[0], 0 }, { v[1], 0 } };
	return set_times(AT_FDCWD, p, u ? t : NULL, 0);
}

static i64 sys_truncate(const char *p, i64 n)
{
	struct dentry *d;
	int e = at_find(AT_FDCWD, p, 0, &d);
	if (e)
		return e;
	i64 r = n < 0 ? -EINVAL : inode_permission(d->inode, 2);
	if (!r)
		r = do_truncate(d->inode, n);
	dput(d);
	return r;
}
static i64 sys_ftruncate(int fd, i64 n)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	i64 r = n < 0 || !can_write(f) ? -EINVAL : do_truncate(f->inode, n);
	file_put(f);
	return r;
}
static i64 sys_fallocate(int fd, int mode, i64 off, i64 len)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	i64 r = off < 0 || len <= 0 ? -EINVAL : !can_write(f) ? -EBADF : !S_ISREG(f->inode->mode) || mode & ~1 ? -EOPNOTSUPP : 0;
	struct mapping *m = &f->inode->map;
	if (!r && m->ops && m->ops->make_room)
		r = -EOPNOTSUPP;                                                // glibc then writes zeros, which is just as good
	if (!r && !(mode & 1) && (u64)(off + len) > f->inode->size)
		r = do_truncate(f->inode, off + len);
	file_put(f);
	return r;
}
static i64 sys_umask(u32 m)
{
	struct fs_info *f = cur_proc()->fs;
	u32 o = f->umask;
	f->umask = m & 0777;
	return o;
}

static i64 sys_mount(const char *usrc, const char *udir, const char *utype, u32 flags, const char *uopts)
{
	char src[64] = "none", type[32] = "", opts[256] = "";
	struct dentry *d;
	if (!is_root())
		return -EPERM;
	if ((usrc && strncpy_from_user(src, usrc, sizeof src) < 0) || (utype && strncpy_from_user(type, utype, sizeof type) < 0))
		return -EFAULT;
	if (uopts)
		strncpy_from_user(opts, uopts, sizeof opts - 1);
	int e = at_find(AT_FDCWD, udir, 0, &d);
	if (e)
		return e;
	// "/dev/disk" may be a link to the real name
	struct dentry *s;
	if (src[0] == '/' && !path_lookup(root_dentry, src, 0, &s)) {
		struct blockdev *b = S_ISBLK(s->inode->mode) ? blockdev_by_rdev(s->inode->rdev) : NULL;
		if (b)
			strlcpy(src, b->name, sizeof src);
		dput(s);
	}
	e = do_mount(src, d, type, flags, opts);
	dput(d);
	return e;
}
static i64 sys_umount2(const char *u, int flags)
{
	struct dentry *d;
	if (!is_root())
		return -EPERM;
	int e = at_find(AT_FDCWD, u, 0, &d);
	if (e)
		return e;
	e = do_umount(d, flags);
	dput(d);
	return e;
}

// ---- memory -----------------------------------------------------------------------------

static i64 sys_mmap(u64 addr, u64 len, u32 prot, u32 fl, int fd, u64 off)
{
	struct proc *p = cur_proc();
	u32 v = prot & 7;
	bool shared = fl & 1, fixed = fl & (0x10 | 0x100000);
	i64 r;
	if (!len || off & (PAGE_SIZE - 1) || !(fl & 3))
		return -EINVAL;
	if (fl & 0x100000) {                                                    // MAP_FIXED_NOREPLACE
		struct vma *x = vma_find(p->mm, addr);
		if (x && x->start < addr + ALIGN_UP(len, PAGE_SIZE))
			return -EEXIST;
	}
	if (fl & 0x20) {
		if (!shared)
			return vm_map(p->mm, addr, len, v, NULL, NULL, 0, fixed);
		struct inode *i = tmpfs_anon(ALIGN_UP(len, PAGE_SIZE));
		struct dentry *d = i ? dentry_alone(i, "/dev/zero (deleted)") : NULL;
		struct file *f = d ? file_new(d, i, O_RDWR, i->fops) : NULL;
		dput(d);
		if (!f)
			return -ENOMEM;
		r = vm_map(p->mm, addr, len, v | VM_SHARED, f, &i->map, 0, fixed);
		file_put(f);
		return r;
	}
	struct file *f = fd_get(fd);
	if (!f)
		return -EBADF;
	if (!f->ops || !f->ops->mmap)
		r = -ENODEV;
	else if (!can_read(f) || (shared && v & VM_WRITE && !can_write(f)))
		r = -EACCES;
	else if (v & VM_EXEC && f->inode->sb && f->inode->sb->flags & MS_NOEXEC)
		r = -EPERM;
	else
		r = f->ops->mmap(f, p->mm, addr, len, v | (shared ? VM_SHARED : 0), off, fixed);
	file_put(f);
	return r;
}
static i64 sys_munmap(u64 a, u64 n) { return n ? vm_unmap(cur_proc()->mm, a, n) : -EINVAL; }
static i64 sys_mprotect(u64 a, u64 n, u32 prot) { return n ? vm_protect(cur_proc()->mm, a, n, prot & 7) : 0; }
static i64 sys_brk(u64 to) { return vm_brk(cur_proc()->mm, to); }
static i64 sys_mremap(u64 o, u64 ol, u64 nl, int fl, u64 na) { return vm_remap(cur_proc()->mm, o, ol, nl, fl, na); }
static i64 sys_msync(u64 a, u64 n, int fl)
{
	struct mm *mm = cur_proc()->mm;
	u64 end = a + n;
	int e = 0;
	if (a & (PAGE_SIZE - 1))
		return -EINVAL;
	while (a < end) {
		struct vma *v = vma_find(mm, a);
		if (!v || v->start > a)
			return -ENOMEM;
		a = v->end;
		if (v->file && v->flags & VM_SHARED && fl & 4) {
			struct file *f = v->file;
			file_get(f);
			if (f->ops->fsync)
				e = f->ops->fsync(f, true);
			file_put(f);
		}
	}
	return e;
}
static i64 sys_madvise(u64 a, u64 n, int how)
{
	if (a & (PAGE_SIZE - 1))
		return -EINVAL;
	return how == 4 ? vm_forget(cur_proc()->mm, a, n) : how <= 25 ? 0 : -EINVAL;
}
static i64 sys_mincore(u64 a, u64 n, u8 *u)
{
	for (u64 o = 0; o < n; o += PAGE_SIZE) {
		struct vma *v = vma_find(cur_proc()->mm, a + o);
		if (!v || v->start > a + o)
			return -ENOMEM;
		u64 *e = pte_walk(cur_proc()->mm->cr3, a + o, false);
		if (put_user((u8)(e && *e & PTE_P), u + o / PAGE_SIZE))
			return -EFAULT;
	}
	return 0;
}
static i64 sys_memfd_create(const char *un, u32 fl)
{
	char name[64] = "memfd:";
	if (strncpy_from_user(name + 6, un, sizeof name - 7) < 0)
		return -EFAULT;
	struct inode *i = tmpfs_anon(0);
	struct dentry *d = i ? dentry_alone(i, name) : NULL;
	struct file *f = d ? file_new(d, i, O_RDWR, i->fops) : NULL;
	dput(d);
	return f ? fd_install(f, fl & 1) : -ENOMEM;
}
static i64 zero(void) { return 0; }

// ---- processes --------------------------------------------------------------------------

static i64 sys_getpid(void) { return cur_proc()->pid; }
static i64 sys_gettid(void) { return current_thread()->tid; }
static i64 sys_getppid(void) { return cur_proc()->parent->pid; }
static i64 sys_fork(void) { return do_clone(current_thread()->regs, 0, 0, NULL, NULL, 0, SIGCHLD); }
static i64 sys_vfork(void) { return do_clone(current_thread()->regs, 0x4100, 0, NULL, NULL, 0, SIGCHLD); }
static i64 sys_clone(u64 fl, u64 sp, u32 *ptid, u32 *ctid, u64 tls) { return do_clone(current_thread()->regs, fl & ~0xffull, sp, ptid, ctid, tls, fl & 0xff); }
static i64 sys_clone3(const void *u, u64 size)
{
	struct { u64 flags, pidfd, ctid, ptid, sig, stack, stack_size, tls, set_tid, set_tid_size, cgroup; } a = { 0 };
	if (size < 64)
		return -EINVAL;
	if (copy_from_user(&a, u, MIN(size, sizeof a)))
		return -EFAULT;
	if (a.flags & 0xff || a.sig > NSIG || a.set_tid_size || a.flags & (0x1000 | 0x200000000ull))
		return -EINVAL;
	return do_clone(current_thread()->regs, a.flags, a.stack ? a.stack + a.stack_size : 0, (u32 *)a.ptid, (u32 *)a.ctid, a.tls, a.sig);
}
static i64 sys_exit(int c) { thread_exit((c & 255) << 8); }
static i64 sys_exit_group(int c) { exit_group((c & 255) << 8); }

struct rusage { struct { i64 s, us; } ut, st; i64 v[14]; };
static void fill_ru(struct rusage *r, u64 ut, u64 st, u64 mi, u64 ma, u64 rss)
{
	*r = (struct rusage){ .ut = { ut / NSEC, ut % NSEC / 1000 }, .st = { st / NSEC, st % NSEC / 1000 } };
	r->v[0] = rss * 4;
	r->v[4] = mi;
	r->v[5] = ma;
}
static i64 sys_wait4(int pid, int *ust, int opt, struct rusage *uru)
{
	int st = 0;
	u64 ru[4] = { 0 };
	struct rusage r;
	if (opt & ~(1 | 2 | 8 | 0x20000000 | 0x40000000 | (int)0x80000000))
		return -EINVAL;
	i64 e = do_wait(pid > 0 ? 1 : pid == -1 ? 0 : 2, pid > 0 ? pid : pid == 0 ? cur_proc()->pgid : -pid, opt | 4, &st, NULL, ru);
	if (e > 0) {
		fill_ru(&r, ru[0], ru[1], ru[2], ru[3], 0);
		if ((ust && put_user(st, ust)) || (uru && copy_to_user(uru, &r, sizeof r)))
			return -EFAULT;
	}
	return e;
}
static i64 sys_waitid(int which, int id, struct siginfo *u, int opt, struct rusage *uru)
{
	int st = 0;
	struct siginfo si = { 0 };
	u64 ru[4] = { 0 };
	struct rusage r;
	if (which < 0 || which > 2 || !(opt & (2 | 4 | 8)))
		return -EINVAL;
	i64 e = do_wait(which, which == 2 && !id ? cur_proc()->pgid : id, opt, &st, &si, ru);
	if (e < 0)
		return e;
	fill_ru(&r, ru[0], ru[1], ru[2], ru[3], 0);
	return (u && copy_to_user(u, &si, sizeof si)) || (uru && copy_to_user(uru, &r, sizeof r)) ? -EFAULT : 0;
}
static i64 sys_getrusage(int who, struct rusage *u)
{
	struct proc *p = cur_proc();
	struct thread *t, *me = current_thread();
	struct rusage r;
	u64 ut = p->utime, st = p->stime, mi = p->min_faults, ma = p->maj_faults;
	list_for(t, &p->threads, in_proc)
		ut += t->utime, st += t->stime, mi += t->min_faults, ma += t->maj_faults;
	if (who == 0)
		fill_ru(&r, ut, st, mi, ma, p->mm->peak);
	else if (who == -1)
		fill_ru(&r, p->cutime, p->cstime, 0, 0, 0);
	else if (who == 1)
		fill_ru(&r, me->utime, me->stime, me->min_faults, me->maj_faults, p->mm->peak);
	else
		return -EINVAL;
	return copy_to_user(u, &r, sizeof r);
}
static i64 sys_times(i64 *u)
{
	struct proc *p = cur_proc();
	struct thread *t;
	u64 ut = p->utime, st = p->stime, h = NSEC / 100;
	list_for(t, &p->threads, in_proc)
		ut += t->utime, st += t->stime;
	i64 v[4] = { ut / h, st / h, p->cutime / h, p->cstime / h };
	return u && copy_to_user(u, v, sizeof v) ? -EFAULT : (i64)(now_ns() / h);
}

static i64 sys_setpgid(int pid, int pgid)
{
	struct proc *me = cur_proc(), *p = pid ? proc_find(pid) : me, *q;
	if (pgid < 0)
		return -EINVAL;
	if (!p || (p != me && p->parent != me))
		return -ESRCH;
	if (p != me && p->did_exec)
		return -EACCES;
	if (p->sid == p->pid || p->sid != me->sid)
		return -EPERM;
	if (!pgid)
		pgid = p->pid;
	if (pgid != p->pid) {
		bool ok = false;
		list_for(q, &all_procs, all)
			ok = ok || (q->pgid == pgid && q->sid == me->sid);
		if (!ok)
			return -EPERM;
	}
	p->pgid = pgid;
	return 0;
}
static i64 sys_getpgid(int pid)
{
	struct proc *p = pid ? proc_find(pid) : cur_proc();
	return p ? p->pgid : -ESRCH;
}
static i64 sys_getpgrp(void) { return cur_proc()->pgid; }
static i64 sys_getsid(int pid)
{
	struct proc *p = pid ? proc_find(pid) : cur_proc();
	return p ? p->sid : -ESRCH;
}
static i64 sys_setsid(void)
{
	struct proc *p = cur_proc(), *q;
	list_for(q, &all_procs, all)
		if (q->pgid == p->pid)
			return -EPERM;
	p->sid = p->pgid = p->pid;
	p->tty = NULL;
	return p->pid;
}

// ---- users ------------------------------------------------------------------------------

#define C (&cur_proc()->cred)
static i64 sys_getuid(void) { return C->uid; }
static i64 sys_geteuid(void) { return C->euid; }
static i64 sys_getgid(void) { return C->gid; }
static i64 sys_getegid(void) { return C->egid; }
static bool uid_ok(u32 u) { return u == ~0u || !C->euid || u == C->uid || u == C->euid || u == C->suid; }
static bool gid_ok(u32 g) { return g == ~0u || !C->euid || g == C->gid || g == C->egid || g == C->sgid; }
static i64 sys_setresuid(u32 r, u32 e, u32 s)
{
	if (!uid_ok(r) || !uid_ok(e) || !uid_ok(s))
		return -EPERM;
	if (r != ~0u) C->uid = r;
	if (e != ~0u) C->euid = e;
	if (s != ~0u) C->suid = s;
	C->fsuid = C->euid;
	return 0;
}
static i64 sys_setresgid(u32 r, u32 e, u32 s)
{
	if (!gid_ok(r) || !gid_ok(e) || !gid_ok(s))
		return -EPERM;
	if (r != ~0u) C->gid = r;
	if (e != ~0u) C->egid = e;
	if (s != ~0u) C->sgid = s;
	C->fsgid = C->egid;
	return 0;
}
static i64 sys_setuid(u32 u) { return !C->euid ? sys_setresuid(u, u, u) : sys_setresuid(-1, u, -1); }
static i64 sys_setgid(u32 g) { return !C->euid ? sys_setresgid(g, g, g) : sys_setresgid(-1, g, -1); }
static i64 sys_setreuid(u32 r, u32 e) { return sys_setresuid(r, e, r != ~0u || (e != ~0u && e != C->uid) ? (e != ~0u ? e : C->euid) : ~0u); }
static i64 sys_setregid(u32 r, u32 e) { return sys_setresgid(r, e, r != ~0u || (e != ~0u && e != C->gid) ? (e != ~0u ? e : C->egid) : ~0u); }
static i64 sys_getresuid(u32 *r, u32 *e, u32 *s) { return put_user(C->uid, r) || put_user(C->euid, e) || put_user(C->suid, s) ? -EFAULT : 0; }
static i64 sys_getresgid(u32 *r, u32 *e, u32 *s) { return put_user(C->gid, r) || put_user(C->egid, e) || put_user(C->sgid, s) ? -EFAULT : 0; }
static i64 sys_setfsuid(u32 u) { u32 o = C->fsuid; if (u != ~0u && (uid_ok(u) || u == o)) C->fsuid = u; return o; }
static i64 sys_setfsgid(u32 g) { u32 o = C->fsgid; if (g != ~0u && (gid_ok(g) || g == o)) C->fsgid = g; return o; }
static i64 sys_getgroups(int n, u32 *u)
{
	if (n && n < C->ngroups)
		return -EINVAL;
	return n && copy_to_user(u, C->groups, C->ngroups * 4) ? -EFAULT : C->ngroups;
}
static i64 sys_setgroups(int n, const u32 *u)
{
	if (C->euid)
		return -EPERM;
	if (n < 0 || n > (int)ARRAY_LEN(C->groups))
		return -EINVAL;
	u32 g[32];
	if (copy_from_user(g, u, n * 4))
		return -EFAULT;
	memcpy(C->groups, g, n * 4);
	C->ngroups = n;
	return 0;
}
static i64 sys_capget(u32 *h, u32 *d)
{
	u32 v, all = C->euid ? 0 : ~0u, o[6] = { all, all, 0, all & 0x1ff, all & 0x1ff, 0 };
	if (get_user(v, h))
		return -EFAULT;
	if (v != 0x20080522 && v != 0x20071026) {
		put_user(0x20080522u, h);
		return d ? -EINVAL : 0;
	}
	return d && copy_to_user(d, o, sizeof o) ? -EFAULT : 0;
}

// ---- signals ----------------------------------------------------------------------------

static i64 sys_rt_sigaction(int sig, const struct sigaction *un, struct sigaction *uo, u64 size)
{
	struct sigaction n, *a;
	if (size != 8 || sig < 1 || sig > NSIG || (un && (sig == SIGKILL || sig == SIGSTOP)))
		return -EINVAL;
	a = &cur_proc()->sighand->act[sig - 1];
	if (un && copy_from_user(&n, un, sizeof n))
		return -EFAULT;
	if (uo && copy_to_user(uo, a, sizeof *a))
		return -EFAULT;
	if (un) {
		n.mask &= ~(SIGBIT(SIGKILL) | SIGBIT(SIGSTOP));
		*a = n;
	}
	return 0;
}
static i64 sys_rt_sigprocmask(int how, const u64 *un, u64 *uo, u64 size)
{
	struct thread *t = current_thread();
	u64 n, o = t->blocked;
	if (size != 8)
		return -EINVAL;
	if (un) {
		if (get_user(n, un))
			return -EFAULT;
		if (how == 0) set_blocked(o | n);
		else if (how == 1) set_blocked(o & ~n);
		else if (how == 2) set_blocked(n);
		else return -EINVAL;
	}
	return uo ? put_user(o, uo) : 0;
}
static i64 sys_rt_sigpending(u64 *u, u64 size)
{
	struct thread *t = current_thread();
	return size != 8 ? -EINVAL : put_user((t->sig.set | t->proc->sig.set) & t->blocked, u);
}
static i64 sys_rt_sigsuspend(const u64 *u, u64 size)
{
	struct thread *t = current_thread();
	u64 m;
	if (size != 8 || get_user(m, u))
		return size != 8 ? -EINVAL : -EFAULT;
	t->saved_blocked = t->blocked;
	t->restore_blocked = true;
	set_blocked(m);
	while (!signal_pending(t))
		sleep_until(T_SLEEPING, 0);
	return -ERESTART_NOHAND;
}
static i64 sys_pause(void)
{
	while (!signal_pending(current_thread()))
		sleep_until(T_SLEEPING, 0);
	return -ERESTART_NOHAND;
}
static i64 sys_rt_sigtimedwait(const u64 *um, struct siginfo *ui, const struct ts *uts, u64 size)
{
	struct thread *t = current_thread();
	struct siginfo si;
	struct ts ts;
	u64 m, until = 0;
	int sig;
	if (size != 8 || get_user(m, um))
		return size != 8 ? -EINVAL : -EFAULT;
	if (uts) {
		if (copy_from_user(&ts, uts, sizeof ts))
			return -EFAULT;
		until = now_ns() + MIN((u64)ts.s, 1ull << 32) * NSEC + ts.ns;
	}
	m &= ~(SIGBIT(SIGKILL) | SIGBIT(SIGSTOP));
	u64 old = t->blocked;
	t->blocked &= ~m;                                                       // so that they wake us
	while (!(sig = dequeue_signal(t, m, &si))) {
		if (until && now_ns() >= until)
			break;
		if (signal_pending(t)) {
			t->blocked = old;
			return -EINTR;
		}
		sleep_until(T_SLEEPING, until);
	}
	t->blocked = old;
	if (!sig)
		return -EAGAIN;
	return ui && copy_to_user(ui, &si, sizeof si) ? -EFAULT : sig;
}
static i64 sys_kill(int pid, int sig)
{
	struct proc *me = cur_proc(), *p;
	struct siginfo si = { .signo = sig };
	si.from.pid = me->pid;
	si.from.uid = me->cred.uid;
	if (sig < 0 || sig > NSIG)
		return -EINVAL;
	if (pid > 0) {
		p = proc_find(pid);
		if (!p)
			return -ESRCH;
		if (!may_kill(p) && !(sig == SIGCONT && p->sid == me->sid))
			return -EPERM;
		return sig ? send_signal(p, sig, &si) : 0;
	}
	int n = 0, denied = 0;
	list_for(p, &all_procs, all) {
		if (p->zombie || (pid == -1 ? p->pid == 1 || p == me : p->pgid != (pid ? -pid : me->pgid)))
			continue;
		if (!may_kill(p)) {
			denied++;
			continue;
		}
		n++;
		if (sig)
			send_signal(p, sig, &si);
	}
	return n ? 0 : denied ? -EPERM : -ESRCH;
}
static i64 tkill(int tgid, int tid, int sig, struct siginfo *si)
{
	struct thread *t = thread_find(tid);
	if (sig < 0 || sig > NSIG || tid <= 0)
		return -EINVAL;
	if (!t || !t->proc || t->kernel_only || (tgid > 0 && t->proc->pid != tgid))
		return -ESRCH;
	if (!may_kill(t->proc))
		return -EPERM;
	return sig ? send_signal_thread(t, sig, si) : 0;
}
static i64 sys_tgkill(int tgid, int tid, int sig)
{
	struct siginfo si = { .signo = sig, .code = -6 };
	si.from.pid = cur_proc()->pid;
	si.from.uid = C->uid;
	return tkill(tgid, tid, sig, &si);
}
static i64 sys_tkill(int tid, int sig) { return sys_tgkill(0, tid, sig); }
static i64 sys_rt_sigqueueinfo(int pid, int sig, const struct siginfo *u)
{
	struct siginfo si;
	struct proc *p = proc_find(pid);
	if (copy_from_user(&si, u, sizeof si))
		return -EFAULT;
	if (!p || !may_kill(p))
		return p ? -EPERM : -ESRCH;
	si.signo = sig;
	return sig ? send_signal(p, sig, &si) : 0;
}
static i64 sys_rt_tgsigqueueinfo(int tgid, int tid, int sig, const struct siginfo *u)
{
	struct siginfo si;
	if (copy_from_user(&si, u, sizeof si))
		return -EFAULT;
	si.signo = sig;
	return tkill(tgid, tid, sig, &si);
}
struct stack { u64 sp; int flags, pad; u64 size; };
static i64 sys_sigaltstack(const struct stack *un, struct stack *uo)
{
	struct thread *t = current_thread();
	struct stack n, o = { t->alt_sp, 0, 0, t->alt_size };
	bool on = t->alt_size && t->regs->rsp > t->alt_sp && t->regs->rsp - t->alt_sp <= t->alt_size;
	o.flags = !t->alt_size ? 2 : on;
	if (un && copy_from_user(&n, un, sizeof n))
		return -EFAULT;
	if (un) {
		if (on)
			return -EPERM;
		if (n.flags & 2)
			n.size = n.sp = 0;
		else if (n.size < 2048)
			return -ENOMEM;
		t->alt_sp = n.sp;
		t->alt_size = n.size;
	}
	return uo ? copy_to_user(uo, &o, sizeof o) : 0;
}

// ---- time and priorities ----------------------------------------------------------------

static i64 sys_gettimeofday(i64 *u, int *tz)
{
	u64 t = wall_ns();
	i64 v[2] = { t / NSEC, t % NSEC / 1000 };
	int z[2] = { 0, 0 };
	return (u && copy_to_user(u, v, sizeof v)) || (tz && copy_to_user(tz, z, sizeof z)) ? -EFAULT : 0;
}
static i64 sys_time(i64 *u)
{
	i64 t = wall_ns() / NSEC;
	return u && put_user(t, u) ? -EFAULT : t;
}
static i64 sys_sched_yield(void)
{
	current_thread()->vtime += 1000000;
	schedule();
	return 0;
}
static struct thread *who(int id)
{
	struct thread *t = id ? thread_find(id) : current_thread();
	return t && t->proc && !t->kernel_only ? t : NULL;
}
static i64 sys_getpriority(int which, int id)
{
	struct thread *t = which == 0 ? who(id) : current_thread();
	return t ? 20 - t->nice : -ESRCH;
}
static i64 sys_setpriority(int which, int id, int nice)
{
	struct proc *p = which == 0 ? (id ? proc_find(id) : cur_proc()) : cur_proc();
	struct thread *t;
	nice = MAX(-20, MIN(19, nice));
	if (!p)
		return -ESRCH;
	if (!may_kill(p))
		return -EPERM;
	list_for(t, &p->threads, in_proc) {
		if (nice < t->nice && C->euid && (u64)(20 - nice) > p->limits[RLIMIT_NICE].cur)
			return -EACCES;
		sched_nice(t, nice);
	}
	return 0;
}
static i64 sys_sched_getaffinity(int id, u64 n, u64 *u)
{
	struct thread *t = who(id);
	u64 m;
	if (!t)
		return -ESRCH;
	if (n < 8)
		return -EINVAL;
	m = t->affinity & ((1ull << cpu_count) - 1);
	return put_user(m, u) ? -EFAULT : 8;
}
static i64 sys_sched_setaffinity(int id, u64 n, const u64 *u)
{
	struct thread *t = who(id);
	u64 m = 0;
	if (!t)
		return -ESRCH;
	if (copy_from_user(&m, u, MIN(n, 8ull)))
		return -EFAULT;
	m &= (1ull << cpu_count) - 1;
	if (!m)
		return -EINVAL;
	if (!may_kill(t->proc))
		return -EPERM;
	sched_affinity(t, m);
	return 0;
}
static i64 set_policy(struct thread *t, int policy, int prio)
{
	if (policy < 0 || policy > 5 || policy == 4)
		return -EINVAL;
	bool rt = policy == 1 || policy == 2;
	if (rt ? prio < 1 || prio > 99 : prio)
		return -EINVAL;
	if (rt && C->euid && (u64)prio > t->proc->limits[RLIMIT_RTPRIO].cur)
		return -EPERM;
	t->policy = policy;
	t->rt_prio = rt ? prio : 0;
	return 0;
}
static i64 sys_sched_setscheduler(int id, int policy, const int *u)
{
	struct thread *t = who(id);
	int p;
	if (!t)
		return -ESRCH;
	return get_user(p, u) ? -EFAULT : set_policy(t, policy & 0xff, p);
}
static i64 sys_sched_setparam(int id, const int *u)
{
	struct thread *t = who(id);
	int p;
	if (!t)
		return -ESRCH;
	return get_user(p, u) ? -EFAULT : set_policy(t, t->policy, p);
}
static i64 sys_sched_getscheduler(int id) { struct thread *t = who(id); return t ? t->policy : -ESRCH; }
static i64 sys_sched_getparam(int id, int *u) { struct thread *t = who(id); return t ? put_user(t->rt_prio, u) : -ESRCH; }
static i64 sys_sched_get_priority_max(int p) { return p == 1 || p == 2 ? 99 : 0; }
static i64 sys_sched_get_priority_min(int p) { return p == 1 || p == 2 ? 1 : 0; }
static i64 sys_sched_rr_get_interval(int id, struct ts *u) { struct ts t = { 0, 6000000 }; return who(id) ? copy_to_user(u, &t, sizeof t) : -ESRCH; }
static i64 sys_sched_getattr(int id, u32 *u, u32 size)
{
	struct thread *t = who(id);
	u32 a[14] = { 48, 0, 0, 0, 0, 0 };
	if (!t)
		return -ESRCH;
	a[1] = t->policy;
	a[4] = t->nice;
	a[5] = t->rt_prio;
	return size < 48 ? -EINVAL : copy_to_user(u, a, 48);
}

// ---- limits and the system --------------------------------------------------------------

static i64 sys_prlimit64(int pid, u32 r, const struct rlimit *un, struct rlimit *uo)
{
	struct proc *p = pid ? proc_find(pid) : cur_proc();
	struct rlimit n;
	if (!p)
		return -ESRCH;
	if (r >= RLIM_COUNT)
		return -EINVAL;
	if (p != cur_proc() && !may_kill(p))
		return -EPERM;
	struct rlimit o = p->limits[r];
	if (un) {
		if (copy_from_user(&n, un, sizeof n))
			return -EFAULT;
		if (n.cur > n.max)
			return -EINVAL;
		if (n.max > o.max && C->euid)
			return -EPERM;
		if (r == RLIMIT_NOFILE && n.max > 1048576)
			return -EPERM;
		p->limits[r] = n;
	}
	return uo ? copy_to_user(uo, &o, sizeof o) : 0;
}
static i64 sys_getrlimit(u32 r, struct rlimit *u) { return sys_prlimit64(0, r, NULL, u); }
static i64 sys_setrlimit(u32 r, const struct rlimit *u) { return sys_prlimit64(0, r, u, NULL); }

// The first number says which Linux interface programs can expect, not what this is.
const char *os_release(void) { return "6.1.0-windi" WINDI_KERNEL_VERSION; }
static char domain[65] = "(none)";
static i64 sys_uname(char *u)
{
	char b[6][65] = { "Windi", "", "", "Windi kernel " WINDI_KERNEL_VERSION, "x86_64", "" };
	strlcpy(b[1], get_hostname(), 65);
	strlcpy(b[2], os_release(), 65);
	strlcpy(b[5], domain, 65);
	return copy_to_user(u, b, sizeof b);
}
static i64 set_name(char *to, const char *u, u64 n)
{
	char b[65] = { 0 };
	if (C->euid)
		return -EPERM;
	if (n > 64)
		return -EINVAL;
	if (copy_from_user(b, u, n))
		return -EFAULT;
	memcpy(to, b, 65);
	return 0;
}
static i64 sys_sethostname(const char *u, u64 n) { return set_name(get_hostname(), u, n); }
static i64 sys_setdomainname(const char *u, u64 n) { return set_name(domain, u, n); }
static i64 sys_sysinfo(void *u)
{
	struct { i64 up; u64 load[3], total, free, shared, buffer, swap, swap_free; u16 procs, pad; u32 pad2; u64 high, high_free; u32 unit; } s = { 0 };
	s.up = now_ns() / NSEC;
	load_average(s.load);
	s.total = mem.total << 12;
	s.free = mem.free << 12;
	s.buffer = mem.cached << 12;
	s.procs = proc_count;
	s.unit = 1;
	return copy_to_user(u, &s, 112);
}
static i64 sys_syslog(int type, char *u, int n)
{
	static u64 cleared;
	u64 end = klog_end(), next;
	if (type == 10)
		return 256 * 1024;
	if (type == 9)
		return end - cleared;
	if (type != 3 && type != 4 && type != 2)
		return type == 5 ? (cleared = end, 0) : 0;
	if (n < 0)
		return -EINVAL;
	u64 from = end - cleared > (u64)n ? end - n : cleared;
	i64 done = 0;
	char b[512];
	while (from < end && done < n) {
		size_t k = klog_read(b, from, MIN((size_t)(n - done), sizeof b), &next);
		if (!k)
			break;
		if (copy_to_user(u + done, b, k))
			return -EFAULT;
		done += k;
		from = next;
	}
	if (type == 4)
		cleared = end;
	return done;
}
static i64 sys_reboot(u32 m1, u32 m2, u32 cmd)
{
	(void)m2;
	if (!is_root())
		return -EPERM;
	if (m1 != 0xfee1dead)
		return -EINVAL;
	if (cmd == 0x89abcdef || cmd == 0)                                      // what Ctrl+Alt+Del does: it goes to init anyway
		return 0;
	if (cmd != 0x01234567 && cmd != 0x4321fedc && cmd != 0xcdef0123)
		return -EINVAL;
	sync_everything();
	kprintf(cmd == 0x01234567 ? "restarting\n" : "switching off\n");
	if (cmd == 0x01234567)
		machine_reboot();
	machine_poweroff();
}
static i64 sys_getrandom(u8 *u, u64 n, u32 fl)
{
	u8 b[256];
	(void)fl;
	n = MIN(n, 32ull * MB);
	for (u64 at = 0; at < n; at += sizeof b) {
		size_t k = MIN(n - at, sizeof b);
		random_bytes(b, k);
		if (copy_to_user(u + at, b, k))
			return -EFAULT;
		if (at && !(at & 0xffff)) {
			kernel_breather();
			if (signal_pending(current_thread()))
				return at + k;
		}
	}
	return n;
}
static i64 sys_getcpu(u32 *c, u32 *n)
{
	return (c && put_user(this_cpu()->id, c)) || (n && put_user(0u, n)) ? -EFAULT : 0;
}
static i64 sys_arch_prctl(int op, u64 a)
{
	struct thread *t = current_thread();
	switch (op) {
	case 0x1001: case 0x1002:
		if (a >= USER_TOP)
			return -EPERM;
		if (op == 0x1002)
			t->fsbase = a;
		else
			t->gsbase = a;
		load_user_segments(t->fsbase, t->gsbase);
		return 0;
	case 0x1003: return put_user(t->fsbase, (u64 *)a);
	case 0x1004: return put_user(t->gsbase, (u64 *)a);
	}
	return -EINVAL;
}
static i64 sys_prctl(int op, u64 a, u64 b)
{
	struct proc *p = cur_proc();
	struct thread *t = current_thread();
	char name[16] = { 0 };
	switch (op) {
	case 15:
		if (strncpy_from_user(name, (char *)a, 15) == -EFAULT)
			return -EFAULT;
		name[15] = 0;
		memcpy(t->name, name, 16);
		if (t == p->leader)
			memcpy(p->comm, name, 16);
		return 0;
	case 16: return copy_to_user((void *)a, t->name, 16);
	case 1: case 2: return op == 2 ? put_user(0, (int *)a) : 0;             // death of the parent: not told
	case 3: return p->dumpable;
	case 4: p->dumpable = a; return 0;
	case 38: p->no_new_privs = p->no_new_privs || a == 1; return 0;
	case 39: return p->no_new_privs;
	case 36: case 37: return op == 37 ? put_user(0, (int *)a) : -EINVAL;
	case 23: return a <= 40 ? 1 : -EINVAL;
	case 27: case 28: case 29: case 30: case 8: case 7: return 0;
	case 47: return b > 40 ? -EINVAL : 0;
	}
	return -EINVAL;
}
static i64 sys_personality(u32 p) { return p == ~0u || !p ? 0 : -EINVAL; }
static i64 sys_set_tid_address(u32 *u) { current_thread()->clear_tid = u; return current_thread()->tid; }
static i64 sys_set_robust_list(u64 h, u64 n) { current_thread()->robust_list = h; current_thread()->robust_len = n; return n == 24 ? 0 : -EINVAL; }
static i64 sys_membarrier(int cmd)
{
	if (cmd == 0)
		return 1 | 8 | 16;
	for (int i = 0; i < cpu_count; i++)                                     // an interrupt on each processor is a barrier
		if (i != (int)this_cpu()->id)
			send_wake(&cpus[i]);
	return 0;
}
static i64 no_xattr(void) { return -EOPNOTSUPP; }

// ---- the table --------------------------------------------------------------------------

i64 sys_socket(), sys_connect(), sys_accept(), sys_accept4(), sys_sendto(), sys_recvfrom(), sys_sendmsg(), sys_recvmsg(), sys_sendmmsg(), sys_recvmmsg(),
    sys_shutdown(), sys_bind(), sys_listen(), sys_getsockname(), sys_getpeername(), sys_socketpair(), sys_setsockopt(), sys_getsockopt();
i64 sys_futex(), sys_execveat(), sys_poll(), sys_ppoll(), sys_select(), sys_pselect6(), sys_epoll_create1(), sys_epoll_ctl(), sys_epoll_wait(),
	sys_epoll_pwait(), sys_epoll_pwait2(), sys_eventfd2(), sys_timerfd_create(), sys_timerfd_settime(), sys_timerfd_gettime(), sys_signalfd4(),
	sys_clock_gettime(), sys_clock_getres(), sys_clock_settime(), sys_clock_nanosleep(), sys_nanosleep(), sys_restart_syscall(), sys_alarm(),
	sys_getitimer(), sys_setitimer(), sys_timer_create(), sys_timer_settime(), sys_timer_gettime(), sys_timer_getoverrun(), sys_timer_delete();
static i64 sys_execve(const char *p, u64 *a, u64 *e) { return sys_execveat(AT_FDCWD, p, a, e, 0); }
static i64 sys_epoll_create(int n) { return n > 0 ? sys_epoll_create1(0) : -EINVAL; }
static i64 sys_eventfd(u32 n) { return sys_eventfd2(n, 0); }
static i64 sys_signalfd(int fd, const u64 *m, u64 s) { return sys_signalfd4(fd, m, s, 0); }

typedef i64 (*call)(u64, u64, u64, u64, u64, u64);
#define S(n, f) [n] = (call)(void *)f
static const call table[] = {
	S(0, sys_read), S(1, sys_write), S(2, sys_open), S(3, sys_close), S(4, sys_stat), S(5, sys_fstat), S(6, sys_lstat), S(7, sys_poll),
	S(8, sys_lseek), S(9, sys_mmap), S(10, sys_mprotect), S(11, sys_munmap), S(12, sys_brk), S(13, sys_rt_sigaction), S(14, sys_rt_sigprocmask),
	S(16, sys_ioctl), S(17, sys_pread64), S(18, sys_pwrite64), S(19, sys_readv), S(20, sys_writev), S(21, sys_access), S(22, sys_pipe),
	S(23, sys_select), S(24, sys_sched_yield), S(25, sys_mremap), S(26, sys_msync), S(27, sys_mincore), S(28, sys_madvise), S(32, sys_dup),
	S(33, sys_dup2), S(34, sys_pause), S(35, sys_nanosleep), S(36, sys_getitimer), S(37, sys_alarm), S(38, sys_setitimer), S(39, sys_getpid),
	S(40, sys_sendfile), S(41, sys_socket), S(42, sys_connect), S(43, sys_accept), S(44, sys_sendto), S(45, sys_recvfrom),
	S(46, sys_sendmsg), S(47, sys_recvmsg), S(48, sys_shutdown), S(49, sys_bind), S(50, sys_listen), S(51, sys_getsockname), S(52, sys_getpeername),
	S(53, sys_socketpair), S(54, sys_setsockopt), S(55, sys_getsockopt), S(56, sys_clone), S(57, sys_fork), S(58, sys_vfork), S(59, sys_execve), S(60, sys_exit),
	S(61, sys_wait4), S(62, sys_kill), S(63, sys_uname), S(72, sys_fcntl), S(73, sys_flock), S(74, sys_fsync), S(75, sys_fdatasync),
	S(76, sys_truncate), S(77, sys_ftruncate), S(79, sys_getcwd), S(80, sys_chdir), S(81, sys_fchdir), S(82, sys_rename), S(83, sys_mkdir),
	S(84, sys_rmdir), S(85, sys_creat), S(86, sys_link), S(87, sys_unlink), S(88, sys_symlink), S(89, sys_readlink), S(90, sys_chmod),
	S(91, sys_fchmod), S(92, sys_chown), S(93, sys_fchown), S(94, sys_lchown), S(95, sys_umask), S(96, sys_gettimeofday), S(97, sys_getrlimit),
	S(98, sys_getrusage), S(99, sys_sysinfo), S(100, sys_times), S(102, sys_getuid), S(103, sys_syslog), S(104, sys_getgid), S(105, sys_setuid),
	S(106, sys_setgid), S(107, sys_geteuid), S(108, sys_getegid), S(109, sys_setpgid), S(110, sys_getppid), S(111, sys_getpgrp), S(112, sys_setsid),
	S(113, sys_setreuid), S(114, sys_setregid), S(115, sys_getgroups), S(116, sys_setgroups), S(117, sys_setresuid), S(118, sys_getresuid),
	S(119, sys_setresgid), S(120, sys_getresgid), S(121, sys_getpgid), S(122, sys_setfsuid), S(123, sys_setfsgid), S(124, sys_getsid),
	S(125, sys_capget), S(126, zero), S(127, sys_rt_sigpending), S(128, sys_rt_sigtimedwait), S(129, sys_rt_sigqueueinfo),
	S(130, sys_rt_sigsuspend), S(131, sys_sigaltstack), S(132, sys_utime), S(133, sys_mknod), S(135, sys_personality), S(137, sys_statfs),
	S(138, sys_fstatfs), S(140, sys_getpriority), S(141, sys_setpriority), S(142, sys_sched_setparam), S(143, sys_sched_getparam),
	S(144, sys_sched_setscheduler), S(145, sys_sched_getscheduler), S(146, sys_sched_get_priority_max), S(147, sys_sched_get_priority_min),
	S(148, sys_sched_rr_get_interval), S(149, zero), S(150, zero), S(151, zero), S(152, zero), S(157, sys_prctl), S(158, sys_arch_prctl),
	S(160, sys_setrlimit), S(161, sys_chroot), S(162, sys_sync), S(165, sys_mount), S(166, sys_umount2), S(169, sys_reboot), S(170, sys_sethostname),
	S(171, sys_setdomainname), S(186, sys_gettid), S(187, zero), S(188, no_xattr), S(189, no_xattr), S(190, no_xattr), S(191, no_xattr),
	S(192, no_xattr), S(193, no_xattr), S(194, no_xattr), S(195, no_xattr), S(196, no_xattr), S(197, no_xattr), S(198, no_xattr), S(199, no_xattr),
	S(200, sys_tkill), S(201, sys_time), S(202, sys_futex), S(203, sys_sched_setaffinity), S(204, sys_sched_getaffinity), S(213, sys_epoll_create),
	S(217, sys_getdents64), S(218, sys_set_tid_address), S(219, sys_restart_syscall), S(221, zero), S(222, sys_timer_create), S(223, sys_timer_settime),
	S(224, sys_timer_gettime), S(225, sys_timer_getoverrun), S(226, sys_timer_delete), S(227, sys_clock_settime), S(228, sys_clock_gettime),
	S(229, sys_clock_getres), S(230, sys_clock_nanosleep), S(231, sys_exit_group), S(232, sys_epoll_wait), S(233, sys_epoll_ctl), S(234, sys_tgkill),
	S(235, sys_utimes), S(247, sys_waitid), S(257, sys_openat), S(258, sys_mkdirat), S(259, sys_mknodat), S(260, sys_fchownat), S(261, sys_futimesat),
	S(262, sys_newfstatat), S(263, sys_unlinkat), S(264, sys_renameat), S(265, sys_linkat), S(266, sys_symlinkat), S(267, sys_readlinkat),
	S(268, sys_fchmodat), S(269, sys_faccessat), S(270, sys_pselect6), S(271, sys_ppoll), S(273, sys_set_robust_list), S(277, zero),
	S(280, sys_utimensat), S(281, sys_epoll_pwait), S(282, sys_signalfd), S(283, sys_timerfd_create), S(284, sys_eventfd), S(285, sys_fallocate),
	S(286, sys_timerfd_settime), S(287, sys_timerfd_gettime), S(288, sys_accept4), S(289, sys_signalfd4), S(290, sys_eventfd2), S(291, sys_epoll_create1), S(292, sys_dup3),
	S(293, sys_pipe2), S(295, sys_preadv), S(296, sys_pwritev), S(297, sys_rt_tgsigqueueinfo), S(299, sys_recvmmsg), S(307, sys_sendmmsg), S(302, sys_prlimit64), S(306, sys_syncfs),
	S(309, sys_getcpu), S(315, sys_sched_getattr), S(316, sys_renameat2), S(318, sys_getrandom), S(319, sys_memfd_create), S(322, sys_execveat),
	S(324, sys_membarrier), S(326, sys_copy_file_range), S(327, sys_preadv2), S(328, sys_pwritev2), S(332, sys_statx), S(435, sys_clone3),
	S(436, sys_close_range), S(437, sys_openat2), S(439, sys_faccessat2), S(441, sys_epoll_pwait2), S(452, sys_fchmodat2),
};

void syscall_dispatch(struct regs *r)
{
	klock();
	struct thread *t = current_thread();
	thread_enter_kernel(t, r);
	u32 nr = r->rax;
	r->vec = nr;
	t->syscall_nr = nr;
	if (nr == 15) {
		sys_rt_sigreturn(r);
	} else {
		call f = nr < ARRAY_LEN(table) ? table[nr] : NULL;
		i64 v = -ENOSYS;
		if (f) {
			v = f(r->rdi, r->rsi, r->rdx, r->r10, r->r8, r->r9);
		} else {
			static u8 told[64];
			if (nr < 512 && !(told[nr / 8] >> (nr & 7) & 1)) {      // say it once, it helps to know
				told[nr / 8] |= 1 << (nr & 7);
				kdebug("%s[%d]: system call %u is not there\n", t->name, t->tid, nr);
			}
		}
		r->rax = v;
	}
	exit_to_user(r);
	kunlock();
}
