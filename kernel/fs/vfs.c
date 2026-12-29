// Names and inodes: finding files, mounting file systems, who may do what.
#include "dev.h"
#include "fs.h"

struct list all_supers = LIST_INIT(all_supers);
struct dentry *root_dentry;
static struct list unused = LIST_INIT(unused);            // dentries nobody uses at the moment, oldest first
static struct list dhash[1024];
static struct fs_type *types;
static int dirty_inodes;

struct time time_now(void)
{
	u64 t = wall_ns();
	return (struct time){ t / NSEC, t % NSEC };
}

// ---- inodes -----------------------------------------------------------------------------

struct inode *inode_find(struct super *sb, u64 ino)
{
	struct inode *i;
	list_for(i, &sb->hash[ino & 63], hash) {
		if (i->ino == ino && !i->dead) {
			i->refs++;
			return i;
		}
	}
	return NULL;
}

struct inode *inode_new(struct super *sb, u64 ino)
{
	struct inode *i = kzalloc(sizeof *i);
	if (!i)
		return NULL;
	i->sb = sb;
	i->ino = ino;
	i->refs = 1;
	i->nlink = 1;
	i->atime = i->mtime = i->ctime = i->btime = time_now();
	mutex_init(&i->lock);
	waitq_init(&i->lock_wait);
	list_init(&i->locks);
	list_init(&i->lru);
	list_init(&i->hash);
	list_init(&i->orphan);
	mapping_init(&i->map, i, NULL);
	if (sb) {
		list_add(&sb->hash[ino & 63], &i->hash);
		list_add(&sb->inodes, &i->lru);
		sb->inode_count++;
	}
	return i;
}

void inode_dirty(struct inode *i)
{
	if (!i->dirty && i->sb && i->sb->ops && i->sb->ops->write_inode && !(i->sb->flags & MS_RDONLY)) {
		i->dirty = true;
		dirty_inodes++;
		i->sb->inodes_dirty++;
	}
}

int inode_sync(struct inode *i)
{
	if (!i->dirty)
		return 0;
	i->dirty = false;
	dirty_inodes--;
	i->sb->inodes_dirty--;
	return i->sb->ops->write_inode(i);
}

void inode_put(struct inode *i)
{
	ASSERT(i->refs > 0);
	if (i->refs > 1) {
		i->refs--;
		return;
	}
	const struct super_ops *ops = i->sb ? i->sb->ops : NULL;
	if (i->nlink && ops && ops->write_inode) {        // still has a name: save what is new about it
		mapping_sync(&i->map, true);
		inode_sync(i);
		if (i->refs > 1) {                        // somebody found it while we were writing
			i->refs--;
			return;
		}
	}
	i->dead = true;
	i->refs = 0;
	mapping_free(&i->map);
	if (i->dirty) {
		i->dirty = false;
		dirty_inodes--;
		i->sb->inodes_dirty--;
	}
	if (!i->nlink && ops && ops->delete_inode)
		ops->delete_inode(i);
	if (ops && ops->drop_inode)
		ops->drop_inode(i);
	if (i->pipe)
		pipe_free(i);
	list_del(&i->hash);
	list_del(&i->lru);
	if (i->sb)
		i->sb->inode_count--;
	kfree(i);
}

int inode_permission(struct inode *i, int want)
{
	struct proc *p = current_thread()->proc;
	struct cred *c = &p->cred;
	if (want & 2 && i->sb && i->sb->flags & MS_RDONLY && (S_ISREG(i->mode) || S_ISDIR(i->mode) || S_ISLNK(i->mode)))
		return -EROFS;
	if (i->ops && i->ops->permission)
		return i->ops->permission(i, want);
	if (!c->fsuid)
		return want & 1 && !S_ISDIR(i->mode) && !(i->mode & 0111) ? -EACCES : 0;
	u32 m = i->mode;
	if (i->uid == c->fsuid) {
		m >>= 6;
	} else {
		bool in = i->gid == c->fsgid;
		for (int k = 0; k < c->ngroups; k++)
			in = in || c->groups[k] == i->gid;
		if (in)
			m >>= 3;
	}
	return (m & want) == (u32)want ? 0 : -EACCES;
}

// ---- dentries ---------------------------------------------------------------------------

static struct list *bucket(struct dentry *dir, const char *name, int len)
{
	u64 h = (u64)dir >> 6;
	for (int i = 0; i < len; i++)
		h = h * 31 + (u8)name[i];
	return &dhash[(h ^ h >> 13) & 1023];
}

static struct dentry *dentry_new(struct dentry *parent, const char *name, int len, struct inode *ino)
{
	struct dentry *d = kzalloc(sizeof *d);
	if (d)
		d->name = kmalloc(len + 1);
	if (!d || !d->name) {
		kfree(d);
		return NULL;
	}
	memcpy(d->name, name, len);
	d->name[len] = 0;
	d->len = len;
	d->refs = 1;
	d->inode = ino;
	list_init(&d->children);
	list_init(&d->siblings);
	list_init(&d->lru);
	list_init(&d->hash);
	if (parent) {
		d->parent = dget(parent);
		list_add(&parent->children, &d->siblings);
		list_add(bucket(parent, name, len), &d->hash);
	} else {
		d->parent = d;
	}
	return d;
}

struct dentry *dentry_alone(struct inode *ino, const char *name)
{
	struct dentry *d = dentry_new(NULL, name, strlen(name), ino);
	if (d)
		d->unhashed = true;
	return d;
}

static void dentry_free(struct dentry *d)
{
	list_del(&d->lru);
	list_del(&d->hash);
	list_del(&d->siblings);
	struct dentry *up = d->parent == d ? NULL : d->parent;
	struct inode *i = d->inode;
	kfree(d->name);
	kfree(d);
	if (i)
		inode_put(i);
	if (up)
		dput(up);
}

void dput(struct dentry *d)
{
	if (!d)
		return;
	ASSERT(d->refs > 0);
	if (--d->refs)
		return;
	if (d->unhashed || !d->inode || !d->inode->nlink || d->inode->fleeting)
		dentry_free(d);
	else
		list_add_tail(&unused, &d->lru);          // keep it for the next one who asks
}

void dentry_drop(struct dentry *d)
{
	d->unhashed = true;
	list_del(&d->hash);
	list_del(&d->siblings);
}

// Forgets files that nobody uses, so their pages can go. Only ones that need no writing.
u64 inode_shrink(int n)
{
	struct thread *t = current_thread();
	u64 before = mem.free;
	if (!t || !t->proc || t->in_irq || !dhash[0].next)
		return 0;
	struct dentry *d, *tmp;
	list_for_safe(d, tmp, &unused, lru) {
		if (!n)
			break;
		struct inode *i = d->inode;
		if (i->dirty || i->map.dirty || i->map.writing || i->refs > 1 || !i->map.ops || d->unhashed)
			continue;
		if (!list_empty(&i->map.vmas))
			continue;
		dentry_free(d);
		n--;
		break;                                    // the list may look different now
	}
	return mem.free > before ? mem.free - before : 0;
}

static struct dentry *cached_child(struct dentry *dir, const char *name, int len)
{
	struct dentry *d;
	list_for(d, bucket(dir, name, len), hash) {
		if (d->parent == dir && d->len == len && !memcmp(d->name, name, len)) {
			if (!d->refs)
				list_del(&d->lru);
			return dget(d);
		}
	}
	return NULL;
}

// the caller holds the lock of the directory
static struct dentry *child_locked(struct dentry *dir, const char *name, int len)
{
	struct dentry *d = cached_child(dir, name, len);
	if (d)
		return d;
	struct inode *di = dir->inode;
	if (!di->ops || !di->ops->lookup)
		return ERR_PTR(-ENOTDIR);
	if (di->dead || !di->nlink)
		return ERR_PTR(-ENOENT);
	struct inode *i = di->ops->lookup(di, name, len);
	if (IS_ERR(i))
		return (void *)i;
	d = dentry_new(dir, name, len, i);
	if (!d) {
		inode_put(i);
		return ERR_PTR(-ENOMEM);
	}
	return d;
}

struct dentry *dentry_child(struct dentry *dir, const char *name, int len)
{
	struct dentry *d = cached_child(dir, name, len);
	if (d)
		return d;
	mutex_lock(&dir->inode->lock);
	d = child_locked(dir, name, len);
	mutex_unlock(&dir->inode->lock);
	return d;
}

static struct dentry *cross_mounts(struct dentry *d)      // takes and returns a reference
{
	while (d->mounted) {
		struct dentry *r = dget(d->mounted->root);
		dput(d);
		d = r;
	}
	return d;
}

static struct dentry *proc_root(void)
{
	struct proc *p = current_thread()->proc;
	return p && p->fs ? p->fs->root : root_dentry;
}

static struct dentry *go_up(struct dentry *d)
{
	struct dentry *top = proc_root(), *n;
	for (;;) {
		if (d == top || d == root_dentry)
			return d;
		if (d->parent != d) {
			n = dget(d->parent);
			dput(d);
			return cross_mounts(n);
		}
		if (!d->inode->sb || !d->inode->sb->point || d->inode->sb->root != d)
			return d;
		n = dget(d->inode->sb->point);            // root of a mounted file system: step out of it
		dput(d);
		d = n;
	}
}

// ---- walking along a path ---------------------------------------------------------------

struct walk { int links, depth; };

static int walk(struct walk *w, struct dentry *start, const char *path, int flags, struct dentry **out, struct path_end *end)
{
	u32 rules = current_thread()->resolve;                // only openat2 sets any
	if (*path == '/' && rules & RESOLVE_BENEATH)
		return -EXDEV;
	struct dentry *top = rules & RESOLVE_IN_ROOT ? current_thread()->resolve_top : proc_root();
	struct dentry *d = dget(*path == '/' || !start ? top : start);
	if (*path == '/')
		d = cross_mounts(d);
	for (;;) {
		while (*path == '/')
			path++;
		int len = 0;
		while (path[len] && path[len] != '/')
			len++;
		const char *rest = path + len;
		bool slash = *rest == '/';
		while (*rest == '/')
			rest++;
		bool last = !*rest;
		if (!len) {
			if (end) {                        // "/" or "": there is no last name
				end->len = 0;
				end->dir = d;
				return 0;
			}
			break;
		}
		int e = 0;
		if (!S_ISDIR(d->inode->mode))
			e = -ENOTDIR;
		else if (len > NAME_MAX)
			e = -ENAMETOOLONG;
		else
			e = inode_permission(d->inode, 1);
		if (e) {
			dput(d);
			return e;
		}
		if (last && end) {
			memcpy(end->name, path, len);
			end->name[len] = 0;
			end->len = len;
			end->slash = slash;
			end->dir = d;
			return 0;
		}
		if (len == 1 && path[0] == '.') {
			path = rest;
			continue;
		}
		if (len == 2 && path[0] == '.' && path[1] == '.') {
			if (rules & (RESOLVE_BENEATH | RESOLVE_IN_ROOT) && d == current_thread()->resolve_top) {
				if (rules & RESOLVE_BENEATH) {
					dput(d);
					return -EXDEV;
				}
			} else {
				struct super *from = d->inode->sb;
				d = go_up(d);
				if (rules & RESOLVE_NO_XDEV && d->inode->sb != from) {
					dput(d);
					return -EXDEV;
				}
			}
			path = rest;
			continue;
		}
		struct dentry *n = dentry_child(d, path, len);
		if (IS_ERR(n)) {
			dput(d);
			return PTR_ERR(n);
		}
		bool leaves = n->mounted;
		n = cross_mounts(n);
		if (rules & RESOLVE_NO_XDEV && leaves) {
			dput(n);
			dput(d);
			return -EXDEV;
		}
		if (S_ISLNK(n->inode->mode) && (!last || slash || !(flags & LOOKUP_NOFOLLOW))) {
			bool magic = n->inode->ops->follow;
			if (magic && rules & (RESOLVE_BENEATH | RESOLVE_IN_ROOT)) {
				dput(n);
				dput(d);
				return -EXDEV;
			}
			if (++w->links > 40 || w->depth >= 8 ||      // the kernel stack is small
			    rules & RESOLVE_NO_SYMLINKS || (magic && rules & RESOLVE_NO_MAGICLINKS)) {
				dput(n);
				dput(d);
				return -ELOOP;
			}
			struct dentry *to = NULL;
			if (n->inode->ops->follow) {      // /proc/self/fd/3 is more than its text
				to = n->inode->ops->follow(n->inode);
				if (IS_ERR(to))
					e = PTR_ERR(to);
			} else {
				char *t = kmalloc(PATH_MAX);
				ssize_t l = t ? n->inode->ops->readlink(n->inode, t, PATH_MAX - 1) : -ENOMEM;
				if (l <= 0) {
					e = l ? l : -ENOENT;
				} else {
					t[l] = 0;
					w->depth++;
					e = walk(w, d, t, 0, &to, NULL);
					w->depth--;
				}
				kfree(t);
			}
			dput(n);
			dput(d);
			if (e)
				return e;
			d = to;
		} else {
			dput(d);
			d = n;
		}
		if (slash && !S_ISDIR(d->inode->mode)) {
			dput(d);
			return -ENOTDIR;
		}
		path = rest;
	}
	if (flags & LOOKUP_DIRECTORY && !S_ISDIR(d->inode->mode)) {
		dput(d);
		return -ENOTDIR;
	}
	*out = d;
	return 0;
}

int path_lookup(struct dentry *start, const char *path, int flags, struct dentry **out)
{
	struct walk w = { 0 };
	if (!*path && !(flags & LOOKUP_EMPTY))
		return -ENOENT;
	return walk(&w, start, path, flags, out, NULL);
}

int path_parent(struct dentry *start, const char *path, struct path_end *out)
{
	struct walk w = { 0 };
	out->slash = false;
	if (!*path)
		return -ENOENT;
	return walk(&w, start, path, 0, NULL, out);
}

int path_from_user(char **out, const char *user)
{
	char *p = kmalloc(PATH_MAX);
	if (!p)
		return -ENOMEM;
	ssize_t n = strncpy_from_user(p, user, PATH_MAX);
	if (n <= 0) {
		kfree(p);
		return n ? n : -ENOENT;
	}
	*out = p;
	return 0;
}

struct dentry *start_dir(int dirfd, const char *path, int *err)
{
	*err = 0;
	if (path && *path == '/')
		return dget(proc_root());
	if (dirfd == -100)
		return dget(cur_proc()->fs->cwd);
	struct file *f = fd_get(dirfd);
	struct dentry *d = f && f->dentry ? dget(f->dentry) : NULL;
	if (f)
		file_put(f);
	if (!d)
		*err = -EBADF;
	else if (path && *path && !S_ISDIR(d->inode->mode)) {
		dput(d);
		d = NULL;
		*err = -ENOTDIR;
	}
	return d;
}

char *dentry_path(struct dentry *d, char *buf, size_t n)
{
	char *p = buf + n - 1;
	struct dentry *top = proc_root();
	*p = 0;
	if (d->unhashed && d->parent == d) {              // pipes and the like: just their name
		p -= MIN((size_t)d->len, n - 1);
		return memcpy(p, d->name, buf + n - 1 - p);
	}
	bool gone = d->unhashed;
	if (gone) {
		p -= 10;
		memcpy(p, " (deleted)", 10);
	}
	char *start = p;
	while (d != top && d != root_dentry) {
		if (d->parent == d) {
			struct super *sb = d->inode->sb;
			if (!sb || !sb->point || sb->root != d)
				break;
			d = sb->point;
			continue;
		}
		if (p - buf < d->len + 1)
			break;
		p -= d->len;
		memcpy(p, d->name, d->len);
		*--p = '/';
		d = d->parent;
	}
	if (p == start && p > buf)
		*--p = '/';
	return p;
}

// ---- creating ---------------------------------------------------------------------------

int vfs_mknod(struct dentry *start, const char *path, u32 mode, u32 rdev, struct dentry **out)
{
	struct path_end pe;
	int e = path_parent(start, path, &pe);
	if (e)
		return e;
	struct inode *dir = pe.dir->inode;
	bool dots = pe.len <= 2 && !memcmp(pe.name, "..", pe.len);
	mutex_lock(&dir->lock);
	struct dentry *d = pe.len && !dots ? child_locked(pe.dir, pe.name, pe.len) : ERR_PTR(-EEXIST);
	if (!IS_ERR(d)) {
		dput(d);
		e = -EEXIST;
	} else if (PTR_ERR(d) != -ENOENT) {
		e = PTR_ERR(d);
	} else if (pe.slash && !S_ISDIR(mode)) {
		e = -ENOENT;
	} else if (!(e = inode_permission(dir, 3))) {
		struct inode *i = dir->ops->create && dir->nlink ? dir->ops->create(dir, pe.name, pe.len, mode, rdev) : ERR_PTR(dir->nlink ? -EPERM : -ENOENT);
		if (IS_ERR(i)) {
			e = PTR_ERR(i);
		} else {
			d = dentry_new(pe.dir, pe.name, pe.len, i);
			if (!d) {
				inode_put(i);
				e = -ENOMEM;
			} else if (out) {
				*out = d;
			} else {
				dput(d);
			}
		}
	}
	mutex_unlock(&dir->lock);
	dput(pe.dir);
	return e;
}

i64 vfs_symlink(struct dentry *start, const char *target, const char *path)
{
	struct path_end pe;
	int e = path_parent(start, path, &pe);
	if (e)
		return e;
	struct inode *dir = pe.dir->inode;
	mutex_lock(&dir->lock);
	struct dentry *d = pe.len ? child_locked(pe.dir, pe.name, pe.len) : ERR_PTR(-EEXIST);
	if (!IS_ERR(d)) {
		dput(d);
		e = -EEXIST;
	} else if (PTR_ERR(d) != -ENOENT) {
		e = PTR_ERR(d);
	} else if (!(e = inode_permission(dir, 3))) {
		struct inode *i;
		e = dir->ops->symlink ? dir->ops->symlink(dir, pe.name, pe.len, target, &i) : -EPERM;
		if (!e)
			inode_put(i);
	}
	mutex_unlock(&dir->lock);
	dput(pe.dir);
	return e;
}

static bool sticky_denies(struct inode *dir, struct inode *i)
{
	u32 me = cur_proc()->cred.fsuid;
	return dir->mode & S_ISVTX && me && i->uid != me && dir->uid != me;
}

i64 vfs_link(struct dentry *from, struct dentry *start, const char *path)
{
	struct path_end pe;
	struct inode *i = from->inode;
	if (S_ISDIR(i->mode))
		return -EPERM;
	int e = path_parent(start, path, &pe);
	if (e)
		return e;
	struct inode *dir = pe.dir->inode;
	mutex_lock(&dir->lock);
	struct dentry *d = pe.len ? child_locked(pe.dir, pe.name, pe.len) : ERR_PTR(-EEXIST);
	if (!IS_ERR(d)) {
		dput(d);
		e = -EEXIST;
	} else if (PTR_ERR(d) != -ENOENT) {
		e = PTR_ERR(d);
	} else if (i->sb != dir->sb) {
		e = -EXDEV;
	} else if (!(e = inode_permission(dir, 3))) {
		e = dir->ops->link ? dir->ops->link(dir, pe.name, pe.len, i) : -EPERM;
		if (!e)
			i->ctime = time_now();
	}
	mutex_unlock(&dir->lock);
	dput(pe.dir);
	return e;
}

i64 vfs_unlink(struct dentry *start, const char *path, bool dir_wanted)
{
	struct path_end pe;
	int e = path_parent(start, path, &pe);
	if (e)
		return e;
	struct inode *dir = pe.dir->inode;
	if (!pe.len || (pe.len <= 2 && !memcmp(pe.name, "..", pe.len))) {
		dput(pe.dir);
		return dir_wanted ? (pe.len == 1 ? -EINVAL : pe.len ? -ENOTEMPTY : -EBUSY) : -EISDIR;
	}
	mutex_lock(&dir->lock);
	struct dentry *d = child_locked(pe.dir, pe.name, pe.len);
	if (IS_ERR(d)) {
		e = PTR_ERR(d);
		d = NULL;
	} else if ((e = inode_permission(dir, 3)) || (e = sticky_denies(dir, d->inode) ? -EPERM : 0)) {
	} else if (d->mounted) {
		e = -EBUSY;
	} else if (dir_wanted) {
		if (!S_ISDIR(d->inode->mode))
			e = -ENOTDIR;
		else if (!dir->ops->rmdir)
			e = -EPERM;
		else {
			mutex_lock(&d->inode->lock);
			e = dir->ops->rmdir(dir, pe.name, pe.len, d->inode);
			mutex_unlock(&d->inode->lock);
		}
	} else {
		e = S_ISDIR(d->inode->mode) ? -EISDIR : pe.slash ? -ENOTDIR : dir->ops->unlink ? dir->ops->unlink(dir, pe.name, pe.len, d->inode) : -EPERM;
	}
	if (!e) {
		d->inode->ctime = time_now();
		dentry_drop(d);
	}
	mutex_unlock(&dir->lock);
	dput(d);
	dput(pe.dir);
	return e;
}

static struct mutex rename_lock = { NULL, WAITQ_INIT(rename_lock.wait) };

static bool is_below(struct dentry *d, struct dentry *top)
{
	for (;; d = d->parent) {
		if (d == top)
			return true;
		if (d->parent == d)
			return false;
	}
}

i64 vfs_rename(struct dentry *os, const char *op, struct dentry *ns, const char *np, u32 flags)
{
	struct path_end a, b;
	if (flags & ~1u)
		return -EINVAL;                           // only "don't replace" is there
	int e = path_parent(os, op, &a);
	if (e)
		return e;
	e = path_parent(ns, np, &b);
	if (e) {
		dput(a.dir);
		return e;
	}
	struct inode *ad = a.dir->inode, *bd = b.dir->inode;
	struct dentry *x = NULL, *y = NULL;
	mutex_lock(&rename_lock);                         // directories can only move one at a time
	struct inode *l1 = ad < bd ? ad : bd, *l2 = ad < bd ? bd : ad;
	mutex_lock(&l1->lock);
	if (l1 != l2)
		mutex_lock(&l2->lock);
	bool dots = !a.len || !b.len || (a.len <= 2 && !memcmp(a.name, "..", a.len)) || (b.len <= 2 && !memcmp(b.name, "..", b.len));
	if (dots) {
		e = -EBUSY;
		goto out;
	}
	if (ad->sb != bd->sb) {
		e = -EXDEV;
		goto out;
	}
	x = child_locked(a.dir, a.name, a.len);
	if (IS_ERR(x)) {
		e = PTR_ERR(x);
		x = NULL;
		goto out;
	}
	y = child_locked(b.dir, b.name, b.len);
	if (IS_ERR(y)) {
		e = PTR_ERR(y);
		y = NULL;
		if (e != -ENOENT)
			goto out;
	}
	bool isdir = S_ISDIR(x->inode->mode);
	e = inode_permission(ad, 3);
	if (!e)
		e = inode_permission(bd, 3);
	if (!e && (sticky_denies(ad, x->inode) || (y && sticky_denies(bd, y->inode))))
		e = -EPERM;
	if (!e && y && flags & 1)
		e = -EEXIST;
	if (!e && isdir && is_below(b.dir, x))
		e = -EINVAL;
	if (!e && (x->mounted || (y && y->mounted)))
		e = -EBUSY;
	if (!e && (a.slash || b.slash) && !isdir)
		e = -ENOTDIR;
	if (!e && y && isdir != S_ISDIR(y->inode->mode))
		e = isdir ? -ENOTDIR : -EISDIR;
	if (!e && !ad->ops->rename)
		e = -EPERM;
	if (e || (y && x->inode == y->inode))
		goto out;
	e = ad->ops->rename(ad, a.name, a.len, bd, b.name, b.len, x->inode, y ? y->inode : NULL);
	if (e)
		goto out;
	x->inode->ctime = time_now();
	if (y)
		dentry_drop(y);
	char *name = kmalloc(b.len + 1);                  // the dentry moves, open files keep it
	if (name) {
		memcpy(name, b.name, b.len + 1);
		kfree(x->name);
		x->name = name;
		x->len = b.len;
		list_del(&x->hash);
		list_del(&x->siblings);
		if (x->parent != b.dir) {
			struct dentry *old = x->parent;
			x->parent = dget(b.dir);
			dput(old);
		}
		list_add(&b.dir->children, &x->siblings);
		list_add(bucket(b.dir, x->name, x->len), &x->hash);
	} else {
		dentry_drop(x);
	}
out:
	if (l1 != l2)
		mutex_unlock(&l2->lock);
	mutex_unlock(&l1->lock);
	mutex_unlock(&rename_lock);
	dput(x);
	dput(y);
	dput(a.dir);
	dput(b.dir);
	return e;
}

// ---- mounting ---------------------------------------------------------------------------

void fs_register(struct fs_type *t)
{
	t->next = types;
	types = t;
}

int filesystems_text(char *buf, size_t n)
{
	int k = 0;
	for (struct fs_type *t = types; t; t = t->next)
		k += snprintf(buf + k, n - k, "%s\t%s\n", t->needs_disk ? "" : "nodev", t->name);
	return k;
}

int do_mount(const char *source, struct dentry *at, const char *type, u32 flags, const char *opts)
{
	static u32 next_dev = 1;
	struct fs_type *t;
	if (flags & MS_REMOUNT) {
		struct super *sb = at->inode->sb;
		if (sb->root != at)
			return -EINVAL;
		if (flags & MS_RDONLY && !(sb->flags & MS_RDONLY)) {
			sync_everything();
			int e = sb->ops->remount ? sb->ops->remount(sb, false) : 0;
			if (e)
				return e;
			sb->flags |= MS_RDONLY;
			sync_everything();
		} else if (!(flags & MS_RDONLY) && sb->flags & MS_RDONLY) {
			if (sb->bdev && sb->bdev->read_only)
				return -EROFS;
			sb->flags &= ~MS_RDONLY;
			int e = sb->ops->remount ? sb->ops->remount(sb, true) : 0;
			if (e) {
				sb->flags |= MS_RDONLY;
				return e;
			}
		}
		u32 keep = MS_NOSUID | MS_NODEV | MS_NOEXEC | MS_NOATIME;
		sb->flags = (sb->flags & ~keep) | (flags & keep);
		return 0;
	}
	if (flags & (MS_BIND | MS_MOVE))
		return -EINVAL;
	for (t = types; t && strcmp(t->name, type); t = t->next)
		;
	if (!t)
		return -ENODEV;
	if (at && !S_ISDIR(at->inode->mode))
		return -ENOTDIR;
	struct super *sb = kzalloc(sizeof *sb);
	if (!sb)
		return -ENOMEM;
	sb->type = t;
	sb->flags = flags;
	list_init(&sb->inodes);
	list_init(&sb->all);
	for (int i = 0; i < 64; i++)
		list_init(&sb->hash[i]);
	strlcpy(sb->source, source, sizeof sb->source);
	sb->dev = MKDEV(0, next_dev++);
	int e = 0;
	if (t->needs_disk) {
		const char *n = !strncmp(source, "/dev/", 5) ? source + 5 : source;
		sb->bdev = blockdev_find(n);
		struct super *o;
		if (!sb->bdev)
			e = -ENODEV;
		else
			list_for(o, &all_supers, all)
				if (o->bdev == sb->bdev)
					e = -EBUSY;
		if (!e) {
			sb->dev = sb->bdev->rdev;
			if (sb->bdev->read_only)
				sb->flags |= MS_RDONLY;
			if (!sb->bdev->opens)
				blockdev_drop_cache(sb->bdev);
		}
	}
	if (!e)
		e = t->mount(sb, opts);
	if (e) {
		kfree(sb);
		return e;
	}
	list_add_tail(&all_supers, &sb->all);
	if (at) {
		sb->point = dget(at);
		at->mounted = sb;
	} else {
		root_dentry = dget(sb->root);
	}
	return 0;
}

int do_umount(struct dentry *d, int flags)
{
	struct super *sb = d->inode->sb, *o;
	struct proc *p;
	if (!sb || sb->root != d)
		return -EINVAL;
	if (!sb->point)
		return -EBUSY;                            // the root file system stays
	list_for(o, &all_supers, all)
		if (o->point && o->point->inode->sb == sb)
			return -EBUSY;
	list_for(p, &all_procs, all)
		if (p->fs && (p->fs->cwd->inode->sb == sb || p->fs->root->inode->sb == sb))
			return -EBUSY;
	if (sync_everything())
		kprintf("%s: some changes could not be written and are lost\n", sb->source);
	struct dentry *u;
again:
	list_for(u, &unused, lru) {
		if (u->inode->sb == sb) {
			dentry_free(u);
			goto again;
		}
	}
	while (sb->users)
		sleep_ms(1);
	// "d" is held by our caller, the root by the file system itself
	if (sb->root->refs > 2 || !list_empty(&sb->root->children)) {
		if (!(flags & 2))
			return -EBUSY;
		struct dentry *pt = sb->point;            // lazy: gone from view now, really gone never
		pt->mounted = NULL;
		sb->point = NULL;
		dput(pt);
		return 0;
	}
	sb->point->mounted = NULL;
	dput(sb->point);
	sb->point = NULL;
	list_del(&sb->all);
	// the caller's reference must be the last one: hand the file system over to it
	struct dentry *root = sb->root;
	dput(root);
	ASSERT(root->refs == 1);
	root->unhashed = true;
	struct inode *ri = root->inode;
	root->inode = NULL;
	inode_put(ri);
	if (sb->ops->unmount)
		sb->ops->unmount(sb);
	if (sb->bdev) {
		blockdev_drop_cache(sb->bdev);
		blockdev_flush(sb->bdev);
	}
	while (!list_empty(&sb->inodes)) {
		struct inode *i = list_first(&sb->inodes, struct inode, lru);
		kdebug("umount %s: inode %lu still has %u users\n", sb->source, i->ino, i->refs);
		i->sb = NULL;
		list_del(&i->lru);
	}
	kfree(sb);
	return 0;
}

void super_writeback(bool all)
{
	struct super *sb;
	list_for(sb, &all_supers, all) {
		struct inode *i;
		sb->users++;                              // unmounting waits for us
		if (sb->ops->commit && !(sb->flags & MS_RDONLY)) {
			int e = all ? sb->ops->commit(sb) : 0;    // otherwise the journal has a clock of its own
			if (e != -EOPNOTSUPP && (e || all || sb->journaled)) {
				sb->users--;
				continue;
			}
		}
	again:
		list_for(i, &sb->inodes, lru) {
			if (i->dirty && i->refs) {
				i->refs++;
				inode_sync(i);
				inode_put(i);
				if (dirty_inodes)
					goto again;
				break;
			}
		}
		if (sb->ops->sync && !(sb->flags & MS_RDONLY))
			sb->ops->sync(sb);
		sb->users--;
	}
}

int mounts_text(char *buf, size_t n)
{
	struct super *sb;
	char *path = kmalloc(PATH_MAX);
	int k = 0;
	if (!path)
		return 0;
	list_for(sb, &all_supers, all) {
		if (sb->root != root_dentry && !sb->point)
			continue;
		const char *p = sb->point ? dentry_path(sb->point, path, PATH_MAX) : "/";
		k += snprintf(buf + k, n - k, "%s%s %s %s %s%s%s%s%s 0 0\n", sb->bdev ? "/dev/" : "", sb->bdev ? sb->bdev->name : sb->source, p, sb->type->name,
		              sb->flags & MS_RDONLY ? "ro" : "rw", sb->flags & MS_NOSUID ? ",nosuid" : "", sb->flags & MS_NODEV ? ",nodev" : "",
		              sb->flags & MS_NOEXEC ? ",noexec" : "", sb->flags & MS_NOATIME ? ",noatime" : "");
		if (k >= (int)n - 1)
			break;
	}
	kfree(path);
	return MIN(k, (int)n - 1);
}

void vfs_init(void)
{
	for (int i = 0; i < 1024; i++)
		list_init(&dhash[i]);
	tmpfs_init();
	devfs_init();
	procfs_init();
	ext2_init();
}
