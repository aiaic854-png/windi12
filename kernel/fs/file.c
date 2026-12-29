// Open files: descriptors, reading and writing through the page cache, directories, locks.
#include "dev.h"
#include "fs.h"

// ---- descriptors ------------------------------------------------------------------------

struct files *files_new(void)
{
	struct files *f = kzalloc(sizeof *f);
	if (!f)
		return NULL;
	f->refs = 1;
	f->max = 64;
	f->fd = kzalloc(f->max * sizeof *f->fd);
	f->cloexec = kzalloc(f->max);
	if (!f->fd || !f->cloexec) {
		kfree(f->fd);
		kfree(f->cloexec);
		kfree(f);
		return NULL;
	}
	return f;
}

static bool files_grow(struct files *f, int want)
{
	int n = f->max;
	while (n <= want)
		n *= 2;
	struct file **fd = kzalloc(n * sizeof *fd);
	u8 *ce = kzalloc(n);
	if (!fd || !ce) {
		kfree(fd);
		kfree(ce);
		return false;
	}
	memcpy(fd, f->fd, f->max * sizeof *fd);
	memcpy(ce, f->cloexec, f->max);
	kfree(f->fd);
	kfree(f->cloexec);
	f->fd = fd;
	f->cloexec = ce;
	f->max = n;
	return true;
}

struct files *files_fork(struct files *o)
{
	struct files *f = files_new();
	if (!f)
		return NULL;
	if (o->max > f->max && !files_grow(f, o->max - 1)) {
		files_put(f);
		return NULL;
	}
	for (int i = 0; i < o->max; i++) {
		if (o->fd[i]) {
			f->fd[i] = o->fd[i];
			f->fd[i]->refs++;
			f->cloexec[i] = o->cloexec[i];
		}
	}
	return f;
}

void files_put(struct files *f)
{
	if (--f->refs)
		return;
	for (int i = 0; i < f->max; i++)
		if (f->fd[i])
			file_put(f->fd[i]);
	kfree(f->fd);
	kfree(f->cloexec);
	kfree(f);
}

void files_exec(struct files *f)
{
	for (int i = 0; i < f->max; i++) {
		if (f->fd[i] && f->cloexec[i]) {
			struct file *x = f->fd[i];
			f->fd[i] = NULL;
			f->cloexec[i] = 0;
			file_put(x);
		}
	}
}

struct file *fd_get(int fd)
{
	struct files *f = cur_proc()->files;
	if (fd < 0 || fd >= f->max || !f->fd[fd])
		return NULL;
	f->fd[fd]->refs++;
	return f->fd[fd];
}

int fd_install_from(struct file *x, bool cloexec, int from)
{
	struct files *f = cur_proc()->files;
	u64 limit = cur_proc()->limits[RLIMIT_NOFILE].cur;
	for (int i = from;; i++) {
		if ((u64)i >= limit)
			break;
		if (i >= f->max && !files_grow(f, i))
			break;
		if (!f->fd[i]) {
			f->fd[i] = x;
			f->cloexec[i] = cloexec;
			return i;
		}
	}
	file_put(x);
	return -EMFILE;
}
int fd_install(struct file *x, bool cloexec) { return fd_install_from(x, cloexec, 0); }

int fd_close(int fd)
{
	struct files *f = cur_proc()->files;
	if (fd < 0 || fd >= f->max || !f->fd[fd])
		return -EBADF;
	struct file *x = f->fd[fd];
	f->fd[fd] = NULL;
	f->cloexec[fd] = 0;
	locks_release(x, cur_proc());
	file_put(x);
	return 0;
}

i64 fd_dup_to(int old, int new, bool cloexec)
{
	struct files *f = cur_proc()->files;
	if (new < 0 || (u64)new >= cur_proc()->limits[RLIMIT_NOFILE].cur)
		return -EBADF;
	struct file *x = fd_get(old);
	if (!x)
		return -EBADF;
	if (new >= f->max && !files_grow(f, new)) {
		file_put(x);
		return -ENOMEM;
	}
	if (f->fd[new])
		fd_close(new);
	f->fd[new] = x;
	f->cloexec[new] = cloexec;
	return new;
}

// ---- files ------------------------------------------------------------------------------

struct file *file_new(struct dentry *d, struct inode *ino, u32 flags, const struct file_ops *ops)
{
	struct file *f = kzalloc(sizeof *f);
	if (!f)
		return NULL;
	f->refs = 1;
	f->flags = flags;
	f->ops = ops;
	mutex_init(&f->pos_lock);
	list_init(&f->epolls);
	if (d)
		f->dentry = dget(d);
	f->inode = ino;
	inode_get(ino);
	return f;
}

static u64 anon_ino = 1;

struct file *anon_file(const char *name, const struct file_ops *ops, void *priv, u32 flags)
{
	struct inode *i = inode_new(NULL, anon_ino++);
	if (!i)
		return NULL;
	i->mode = 0600;
	struct dentry *d = dentry_alone(i, name);
	struct file *f = d ? file_new(d, i, flags, ops) : NULL;
	if (d)
		dput(d);
	else
		inode_put(i);
	if (f)
		f->priv = priv;
	return f;
}

void file_put(struct file *f)
{
	ASSERT(f->refs > 0);
	if (--f->refs)
		return;
	extern void epoll_forget(struct file *f);
	if (!list_empty(&f->epolls))
		epoll_forget(f);
	if (f->ops && f->ops->release)
		f->ops->release(f);
	if (f->flags & O_ACCMODE && S_ISREG(f->inode->mode) && f->inode->writers && !(f->flags & O_PATH))
		f->inode->writers--;
	extern void flock_release(struct file *f);
	flock_release(f);
	inode_put(f->inode);
	dput(f->dentry);
	kfree(f);
}

static const struct file_ops path_fops;

int file_open(struct dentry *d, u32 flags, struct file **out)
{
	struct inode *i = d->inode;
	const struct file_ops *ops = flags & O_PATH ? &path_fops : S_ISDIR(i->mode) ? (i->fops ? i->fops : &dir_fops) : i->fops;
	if (!ops && !S_ISFIFO(i->mode))
		return -ENXIO;
	struct file *f = file_new(d, i, flags, ops);
	if (!f)
		return -ENOMEM;
	if (flags & O_ACCMODE && S_ISREG(i->mode) && !(flags & O_PATH))
		i->writers++;
	int e = 0;
	if (!(flags & O_PATH)) {
		if (S_ISFIFO(i->mode))
			e = fifo_open(i, f);
		else if (ops->open)
			e = ops->open(i, f);
	}
	if (e) {
		if (f->ops && f->ops->release) {
			static const struct file_ops none;
			f->ops = &none;                   // it was never really open
		}
		file_put(f);
		return e;
	}
	*out = f;
	return 0;
}

static bool is_running(struct inode *i)
{
	struct proc *p;
	list_for(p, &all_procs, all)
		if (p->exe && p->exe->inode == i && !p->zombie)
			return true;
	return false;
}

int do_truncate(struct inode *i, u64 size)
{
	if (S_ISDIR(i->mode))
		return -EISDIR;
	if (!S_ISREG(i->mode) || !i->ops->truncate)
		return -EINVAL;
	if (size > cur_proc()->limits[RLIMIT_FSIZE].cur) {
		send_signal_thread(current_thread(), SIGXFSZ, NULL);
		return -EFBIG;
	}
	mutex_lock(&i->lock);
	int e = i->ops->truncate(i, size);
	if (!e) {
		i->mtime = i->ctime = time_now();
		inode_dirty(i);
	}
	mutex_unlock(&i->lock);
	return e;
}

static size_t strspn_slash(const char *s)
{
	size_t n = 0;
	while (s[n] == '/')
		n++;
	return n;
}

i64 do_openat(int dirfd, const char *upath, u32 flags, u32 mode, u32 resolve)
{
	char *path;
	int e = path_from_user(&path, upath);
	if (e)
		return e;
	if (resolve & RESOLVE_IN_ROOT && *path == '/') {      // "/" is the directory it starts from
		size_t cut = strspn_slash(path);
		memmove(path, path + cut, strlen(path + cut) + 1);
		if (!*path)
			memcpy(path, ".", 2);
	}
	struct dentry *start = start_dir(dirfd, path, &e), *d = NULL;
	struct file *f = NULL;
	if (!start)
		goto out;
	current_thread()->resolve = resolve;                  // walk() keeps to it
	current_thread()->resolve_top = start;
	if (flags & O_PATH)
		flags &= O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
	bool created = false;
	if ((flags & O_TMPFILE) == O_TMPFILE) {
		e = -EOPNOTSUPP;
		goto out;
	}
	int look = flags & O_NOFOLLOW ? LOOKUP_NOFOLLOW : 0;
	for (int tries = 0; tries < 10; tries++) {
		if (flags & O_CREAT && flags & O_EXCL)
			e = -ENOENT;                      // vfs_mknod says so if it does exist
		else
			e = path_lookup(start, path, look, &d);
		if (e != -ENOENT || !(flags & O_CREAT))
			break;
		// a link to something that doesn't exist yet: make what it points to
		char *target = NULL;
		if (!(flags & O_EXCL) && !(look & LOOKUP_NOFOLLOW) && !path_lookup(start, path, LOOKUP_NOFOLLOW, &d)) {
			if (S_ISLNK(d->inode->mode) && !d->inode->ops->follow && (target = kmalloc(PATH_MAX * 2))) {
				ssize_t l = d->inode->ops->readlink(d->inode, target, PATH_MAX - 1);
				target[MAX(l, 0)] = 0;
				if (l > 0 && target[0] != '/') {
					char *cut = strrchr(path, '/');
					size_t n = cut ? cut - path + 1 : 0;
					if (n + l < PATH_MAX) {
						memmove(target + n, target, l + 1);
						memcpy(target, path, n);
					}
				}
			}
			dput(d);
			d = NULL;
		}
		if (target) {
			kfree(path);
			path = target;
			continue;
		}
		e = vfs_mknod(start, path, S_IFREG | (mode & 07777 & ~cur_proc()->fs->umask), 0, &d);
		created = !e;
		if (e != -EEXIST || flags & O_EXCL)
			break;
	}
	if (e)
		goto out;
	struct inode *i = d->inode;
	if (S_ISLNK(i->mode) && !(flags & O_PATH))
		e = -ELOOP;
	else if (flags & O_DIRECTORY && !S_ISDIR(i->mode))
		e = -ENOTDIR;
	else if (S_ISDIR(i->mode) && flags & (O_ACCMODE | O_CREAT) && !(flags & O_PATH))
		e = -EISDIR;
	else if (!created && !(flags & O_PATH)) {
		int acc = flags & O_ACCMODE;
		e = inode_permission(i, acc == 0 ? 4 : acc == 1 ? 2 : 6);
		if (!e && flags & O_TRUNC)
			e = inode_permission(i, 2);
		if (!e && (S_ISCHR(i->mode) || S_ISBLK(i->mode)) && i->sb && i->sb->flags & MS_NODEV)
			e = -EACCES;
		if (!e && acc && S_ISREG(i->mode) && is_running(i))
			e = -ETXTBSY;
	}
	if (!e && flags & O_TRUNC && S_ISREG(i->mode) && !created && i->size)
		e = do_truncate(i, 0);
	if (!e)
		e = file_open(d, flags & ~(O_CREAT | O_TRUNC | O_CLOEXEC | O_NOCTTY | (flags & O_CREAT ? O_EXCL : 0)), &f);
	if (!e && S_ISCHR(i->mode) && !(flags & O_NOCTTY)) {
		extern void tty_maybe_ctty(struct file *f);
		tty_maybe_ctty(f);
	}
out:
	current_thread()->resolve = 0;
	kfree(path);
	dput(start);
	dput(d);
	return e ? e : fd_install(f, flags & O_CLOEXEC);
}

// ---- contents through the page cache ----------------------------------------------------

ssize_t generic_read(struct file *f, void *user, size_t n, u64 *pos)
{
	struct inode *i = f->inode;
	struct mapping *m = &i->map;
	size_t done = 0;
	while (done < n && *pos < i->size) {
		u64 idx = *pos >> PAGE_SHIFT, at = *pos & (PAGE_SIZE - 1), last = DIV_UP(i->size, PAGE_SIZE);
		if (m->ops && !radix_has(m, idx)) {
			// somebody who reads in order gets more and more in advance
			f->ra_size = idx == f->ra_next && f->ra_size ? MIN(f->ra_size * 2, 128ull) : MAX(4ull, MIN(DIV_UP(at + n - done, PAGE_SIZE), 128ull));
			pc_readahead(m, idx, f->ra_size, last);
			f->ra_next = idx + f->ra_size;
		} else if (m->ops && f->ra_size && idx + f->ra_size / 2 == f->ra_next && f->ra_next < last) {
			f->ra_size = MIN(f->ra_size * 2, 128ull);
			pc_readahead(m, f->ra_next, f->ra_size, last);      // fetch the next piece before it is missed
			f->ra_next += f->ra_size;
		}
		struct page *p;
		if (!m->ops && !radix_has(m, idx)) {              // a hole in a file in memory
			size_t part = MIN(MIN(n - done, PAGE_SIZE - at), i->size - *pos);
			if (zero_user((u8 *)user + done, part))
				return done ? (ssize_t)done : -EFAULT;
			done += part;
			*pos += part;
			continue;
		}
		p = pc_get(m, idx, false);
		if (IS_ERR(p))
			return done ? (ssize_t)done : PTR_ERR(p);
		if (*pos >= i->size) {
			page_put(p);
			break;
		}
		size_t part = MIN(MIN(n - done, PAGE_SIZE - at), i->size - *pos);
		int e = copy_to_user((u8 *)user + done, (u8 *)page_virt(p) + at, part);
		page_put(p);
		if (e)
			return done ? (ssize_t)done : e;
		done += part;
		*pos += part;
		if (!(done & 0xffff)) {
			if (signal_pending(current_thread()) && current_thread()->pending_kill)
				break;
			kernel_breather();
		}
	}
	return done;
}

ssize_t generic_write(struct file *f, const void *user, size_t n, u64 *pos)
{
	struct inode *i = f->inode;
	struct mapping *m = &i->map;
	size_t done = 0;
	int e = 0;
	if (!n)
		return 0;
	mutex_lock(&i->lock);
	if (f->flags & O_APPEND)
		*pos = i->size;
	u64 limit = MIN(cur_proc()->limits[RLIMIT_FSIZE].cur, (u64)INT64_MAX);
	if (*pos >= limit) {
		mutex_unlock(&i->lock);
		send_signal_thread(current_thread(), SIGXFSZ, NULL);
		return -EFBIG;
	}
	n = MIN(n, limit - *pos);
	if (i->mode & (S_ISUID | S_ISGID) && cur_proc()->cred.fsuid) {
		i->mode &= ~(S_ISUID | (i->mode & 010 ? S_ISGID : 0));
		inode_dirty(i);
	}
	while (done < n) {
		u64 idx = *pos >> PAGE_SHIFT, at = *pos & (PAGE_SIZE - 1);
		size_t part = MIN(n - done, PAGE_SIZE - at);
		bool whole = part == PAGE_SIZE || *pos - at >= i->size;   // nothing of the old contents survives
		struct page *p = pc_get(m, idx, whole);
		if (IS_ERR(p)) {
			e = PTR_ERR(p);
			break;
		}
		if (m->ops && m->ops->begin)              // new blocks and the new size: both or neither
			m->ops->begin(m);
		if (m->ops && m->ops->make_room)
			e = m->ops->make_room(m, *pos, *pos + part);
		if (!e)
			e = copy_from_user((u8 *)page_virt(p) + at, (const u8 *)user + done, part);
		if (e) {
			if (whole && !(p->flags & PG_DIRTY) && *pos - at < i->size)
				p->flags &= ~PG_UPTODATE, p->flags |= PG_ERROR;     // half filled: read it again
			if (m->ops && m->ops->end)
				m->ops->end(m);
			page_put(p);
			break;
		}
		p->flags &= ~PG_ERROR;
		p->flags |= PG_UPTODATE;
		done += part;
		*pos += part;
		if (*pos > i->size) {
			i->size = *pos;
			inode_dirty(i);
		}
		pc_dirty_range(p, at, part);
		if (m->ops && m->ops->end)
			m->ops->end(m);
		page_put(p);
		if (mem.dirty > mem.total / 4) {                  // write no faster than the disk can take it
			mutex_unlock(&i->lock);
			mapping_sync(m, true);
			mutex_lock(&i->lock);
		}
		if (!(done & 0xffff)) {
			if (current_thread()->pending_kill)
				break;
			kernel_breather();
		}
	}
	if (done) {
		i->mtime = i->ctime = time_now();
		inode_dirty(i);
	}
	mutex_unlock(&i->lock);
	if (done && f->flags & (O_DSYNC | O_SYNC) & ~O_LARGEFILE && f->ops->fsync) {
		int e2 = f->ops->fsync(f, true);
		if (e2)
			return e2;
	}
	return done ? (ssize_t)done : e;
}

i64 generic_seek(struct file *f, i64 off, int whence)
{
	i64 size = f->inode->size, to;
	switch (whence) {
	case 0: to = off; break;
	case 1: to = f->pos + off; break;
	case 2: to = size + off; break;
	case 3: case 4:                                   // data and holes: everything counts as data
		if (off < 0 || off >= size)
			return -ENXIO;
		to = whence == 3 ? off : size;
		break;
	default: return -EINVAL;
	}
	if (to < 0)
		return -EINVAL;
	return f->pos = to;
}

i64 generic_mmap(struct file *f, struct mm *mm, u64 addr, u64 len, u32 fl, u64 off, bool fixed)
{
	return vm_map(mm, addr, len, fl, f, &f->inode->map, off, fixed);
}

int generic_fsync(struct file *f, bool data_only)
{
	struct inode *i = f->inode;
	(void)data_only;
	int e = mapping_sync(&i->map, true), e2 = 0;
	if (i->sb && i->sb->journaled) {
		e2 = i->sb->flags & MS_RDONLY ? 0 : i->sb->ops->commit(i->sb);
		if (!e2)
			e2 = blockdev_flush(i->sb->bdev);
		return e ? e : e2;
	}
	e2 = inode_sync(i);
	if (i->sb && i->sb->bdev) {
		int e3 = mapping_sync(&i->sb->bdev->inode->map, true), e4 = blockdev_flush(i->sb->bdev);
		e2 = e2 ? e2 : e3 ? e3 : e4;
	}
	return e ? e : e2;
}

ssize_t kernel_read(struct inode *i, u64 off, void *buf, size_t n)
{
	size_t done = 0;
	while (done < n && off < i->size) {
		struct page *p = pc_get(&i->map, off >> PAGE_SHIFT, false);
		if (IS_ERR(p))
			return PTR_ERR(p);
		size_t at = off & (PAGE_SIZE - 1), part = MIN(MIN(n - done, PAGE_SIZE - at), i->size - off);
		memcpy((u8 *)buf + done, (u8 *)page_virt(p) + at, part);
		page_put(p);
		done += part;
		off += part;
	}
	return done;
}

// ---- directories ------------------------------------------------------------------------

static int dir_readdir(struct file *f, dir_emit fn, void *arg)
{
	struct inode *i = f->inode;
	if (!i->ops || !i->ops->readdir)
		return -ENOTDIR;
	mutex_lock(&i->lock);
	int e = i->nlink ? 0 : -ENOENT;
	// "." and ".." look the same everywhere; positions 0 and 1 belong to them
	if (!e && f->pos == 0 && !(e = fn(arg, ".", 1, i->ino, 4, 1)))
		f->pos = 1;
	if (!e && f->pos == 1) {
		struct dentry *d = f->dentry;
		if (d->parent == d && i->sb && i->sb->point)
			d = i->sb->point;
		if (!(e = fn(arg, "..", 2, d->parent->inode->ino, 4, 2)))
			f->pos = 2;
	}
	if (!e)
		e = i->ops->readdir(i, &f->pos, fn, arg);
	mutex_unlock(&i->lock);
	return e;
}

static ssize_t dir_read(struct file *f, void *user, size_t n, u64 *pos)
{
	(void)f, (void)user, (void)n, (void)pos;
	return -EISDIR;
}

static i64 dir_seek(struct file *f, i64 off, int whence)
{
	if (whence == 1 && !off)
		return f->pos;
	if (whence || off < 0)
		return -EINVAL;
	return f->pos = off;
}

const struct file_ops dir_fops = { .read = dir_read, .seek = dir_seek, .readdir = dir_readdir, .fsync = generic_fsync };

u32 file_poll(struct file *f, struct polltable *pt)
{
	if (!f->ops || !f->ops->poll)
		return POLLIN | POLLOUT | POLLRDNORM | POLLWRNORM;
	return f->ops->poll(f, pt);
}

// ---- advisory locks ---------------------------------------------------------------------
// flock() locks belong to the open file, fcntl() locks to the process.

struct lock { struct list node; struct file *file; struct proc *proc; bool write; u64 from, to; };

static bool conflicts(struct lock *l, struct file *f, struct proc *p, bool write, u64 from, u64 to)
{
	if ((l->proc != NULL) != (p != NULL))
		return false;
	if (p ? l->proc == p : l->file == f)
		return false;
	return (write || l->write) && l->from <= to && from <= l->to;
}

static struct lock *find_conflict(struct inode *i, struct file *f, struct proc *p, bool write, u64 from, u64 to)
{
	struct lock *l;
	list_for(l, &i->locks, node)
		if (conflicts(l, f, p, write, from, to))
			return l;
	return NULL;
}

static void unlock_range(struct inode *i, struct file *f, struct proc *p, u64 from, u64 to)
{
	struct lock *l, *n;
	list_for_safe(l, n, &i->locks, node) {
		if (p ? l->proc != p : l->proc || l->file != f)
			continue;
		if (l->from > to || from > l->to)
			continue;
		if (l->from < from && l->to > to) {       // a hole in the middle
			struct lock *r = kmalloc(sizeof *r);
			if (r) {
				*r = *l;
				r->from = to + 1;
				list_add(&l->node, &r->node);
			}
			l->to = from - 1;
		} else if (l->from < from) {
			l->to = from - 1;
		} else if (l->to > to) {
			l->from = to + 1;
		} else {
			list_del(&l->node);
			kfree(l);
		}
	}
	wake_all(&i->lock_wait);
}

static int lock_range(struct inode *i, struct file *f, struct proc *p, bool write, u64 from, u64 to, bool wait)
{
	if (find_conflict(i, f, p, write, from, to)) {
		if (!wait)
			return -EAGAIN;
		int e = wait_event_intr(&i->lock_wait, !find_conflict(i, f, p, write, from, to));
		if (e)
			return e;
	}
	unlock_range(i, f, p, from, to);
	struct lock *l = kmalloc(sizeof *l);
	if (!l)
		return -ENOMEM;
	*l = (struct lock){ .file = f, .proc = p, .write = write, .from = from, .to = to };
	list_add(&i->locks, &l->node);
	return 0;
}

int do_flock(struct file *f, int op)
{
	int kind = op & 3;
	if (op & 8) {
		unlock_range(f->inode, f, NULL, 0, ~0ull);
		return 0;
	}
	return kind == 1 || kind == 2 ? lock_range(f->inode, f, NULL, kind == 2, 0, ~0ull, !(op & 4)) : -EINVAL;
}

void flock_release(struct file *f)
{
	if (!list_empty(&f->inode->locks))
		unlock_range(f->inode, f, NULL, 0, ~0ull);
}

void locks_release(struct file *f, struct proc *p)
{
	if (f) {
		if (!list_empty(&f->inode->locks))
			unlock_range(f->inode, NULL, p, 0, ~0ull);
		return;
	}
	for (int i = 0; p->files && i < p->files->max; i++)
		if (p->files->fd[i])
			locks_release(p->files->fd[i], p);
}

i64 fcntl_lock(struct file *f, int cmd, u64 arg)
{
	struct { i16 type, whence; int pad; i64 start, len; int pid, pad2; } l;
	if (copy_from_user(&l, (void *)arg, sizeof l))
		return -EFAULT;
	bool ofd = cmd >= 36;                             // locks that belong to the open file after all
	struct proc *p = ofd ? NULL : cur_proc();
	i64 from = l.start + (l.whence == 1 ? (i64)f->pos : l.whence == 2 ? (i64)f->inode->size : 0), to;
	if (l.len < 0) {
		to = from - 1;
		from += l.len;
	} else {
		to = l.len ? from + l.len - 1 : INT64_MAX;
	}
	if (from < 0 || to < from)
		return -EINVAL;
	if (cmd == 5 || cmd == 36) {
		struct lock *c = find_conflict(f->inode, f, p, l.type == 1, from, to);
		if (c) {
			l.type = c->write;
			l.whence = 0;
			l.start = c->from;
			l.len = c->to == INT64_MAX ? 0 : c->to - c->from + 1;
			l.pid = c->proc ? c->proc->pid : -1;
		} else {
			l.type = 2;
		}
		return copy_to_user((void *)arg, &l, sizeof l);
	}
	if (l.type == 2) {
		unlock_range(f->inode, f, p, from, to);
		return 0;
	}
	if ((l.type == 0 && (f->flags & O_ACCMODE) == O_WRONLY) || (l.type == 1 && !(f->flags & O_ACCMODE)))
		return -EBADF;
	return lock_range(f->inode, f, p, l.type == 1, from, to, cmd == 7 || cmd == 38);
}
