// File systems that live in memory: tmpfs for files, devfs for the devices in /dev, and the
// archive the live system starts from.
#include "dev.h"
#include "fs.h"

struct tnode { struct list node; struct inode *inode; u64 pos; int len; char name[]; };
struct tdir { struct list entries; u64 next_pos; };
static u64 next_ino = 2;
static const struct inode_ops tmpfs_dir_ops, tmpfs_file_ops, tmpfs_link_ops;
static const struct file_ops tmpfs_fops = { .read = generic_read, .write = generic_write, .seek = generic_seek, .mmap = generic_mmap, .fsync = generic_fsync };
static const struct super_ops tmpfs_super;

static struct file_ops const *char_ops(u32 rdev);

static struct inode *new_inode(struct super *sb, u32 mode, u32 rdev)
{
	struct inode *i = inode_new(sb, next_ino++);
	if (!i)
		return NULL;
	struct thread *t = current_thread();
	i->mode = mode;
	i->rdev = rdev;
	if (t->proc) {
		i->uid = t->proc->cred.fsuid;
		i->gid = t->proc->cred.fsgid;
	}
	switch (mode & S_IFMT) {
	case S_IFDIR: {
		struct tdir *d = kmalloc(sizeof *d);
		if (!d) {
			inode_put(i);
			return NULL;
		}
		list_init(&d->entries);
		d->next_pos = 2;
		i->priv = d;
		i->ops = &tmpfs_dir_ops;
		i->nlink = 2;
		break;
	}
	case S_IFREG:
		i->ops = &tmpfs_file_ops;
		i->fops = &tmpfs_fops;
		break;
	case S_IFCHR:
		i->ops = &tmpfs_file_ops;
		i->fops = char_ops(rdev);
		break;
	case S_IFBLK:
		i->ops = &tmpfs_file_ops;
		extern const struct file_ops blockdev_fops;
		i->fops = &blockdev_fops;
		break;
	default:
		i->ops = &tmpfs_file_ops;
	}
	return i;
}

static struct tnode *find(struct inode *dir, const char *name, int len)
{
	struct tnode *n;
	list_for(n, &((struct tdir *)dir->priv)->entries, node)
		if (n->len == len && !memcmp(n->name, name, len))
			return n;
	return NULL;
}

static int insert(struct inode *dir, const char *name, int len, struct inode *i)
{
	struct tnode *n = kmalloc(sizeof *n + len + 1);
	if (!n)
		return -ENOMEM;
	n->len = len;
	n->pos = ((struct tdir *)dir->priv)->next_pos++;     // never used again, so listing survives deletions
	n->inode = i;
	memcpy(n->name, name, len);
	n->name[len] = 0;
	inode_get(i);                                     // the directory keeps it alive
	list_add_tail(&((struct tdir *)dir->priv)->entries, &n->node);
	dir->size += 32;
	dir->mtime = dir->ctime = time_now();
	return 0;
}

static void erase(struct inode *dir, struct tnode *n)
{
	struct inode *i = n->inode;
	list_del(&n->node);
	kfree(n);
	dir->size -= 32;
	dir->mtime = dir->ctime = time_now();
	inode_put(i);
}

static struct inode *tmpfs_lookup(struct inode *dir, const char *name, int len)
{
	struct tnode *n = find(dir, name, len);
	if (!n)
		return ERR_PTR(-ENOENT);
	inode_get(n->inode);
	return n->inode;
}

static struct inode *tmpfs_create(struct inode *dir, const char *name, int len, u32 mode, u32 rdev)
{
	struct inode *i = new_inode(dir->sb, mode, rdev);
	if (!i)
		return ERR_PTR(-ENOMEM);
	if (dir->mode & S_ISGID) {
		i->gid = dir->gid;
		if (S_ISDIR(mode))
			i->mode |= S_ISGID;
	}
	if (insert(dir, name, len, i)) {
		i->nlink = 0;
		inode_put(i);
		return ERR_PTR(-ENOMEM);
	}
	if (S_ISDIR(mode))
		dir->nlink++;
	return i;
}

static int tmpfs_symlink(struct inode *dir, const char *name, int len, const char *target, struct inode **out)
{
	struct inode *i = tmpfs_create(dir, name, len, S_IFLNK | 0777, 0);
	if (IS_ERR(i))
		return PTR_ERR(i);
	i->ops = &tmpfs_link_ops;
	i->link = kstrdup(target);
	i->size = strlen(target);
	*out = i;
	return i->link ? 0 : -ENOMEM;
}

static int tmpfs_link(struct inode *dir, const char *name, int len, struct inode *i)
{
	int e = insert(dir, name, len, i);
	if (!e)
		i->nlink++;
	return e;
}

static int tmpfs_unlink(struct inode *dir, const char *name, int len, struct inode *i)
{
	struct tnode *n = find(dir, name, len);
	if (!n)
		return -ENOENT;
	i->nlink--;
	erase(dir, n);
	return 0;
}

static int tmpfs_rmdir(struct inode *dir, const char *name, int len, struct inode *i)
{
	struct tnode *n = find(dir, name, len);
	if (!n)
		return -ENOENT;
	if (!list_empty(&((struct tdir *)i->priv)->entries))
		return -ENOTEMPTY;
	i->nlink = 0;
	dir->nlink--;
	erase(dir, n);
	return 0;
}

static int tmpfs_rename(struct inode *od, const char *on, int ol, struct inode *nd, const char *nn, int nl, struct inode *i, struct inode *old)
{
	if (old) {
		int e = S_ISDIR(old->mode) ? tmpfs_rmdir(nd, nn, nl, old) : tmpfs_unlink(nd, nn, nl, old);
		if (e)
			return e;
	}
	int e = insert(nd, nn, nl, i);
	if (e)
		return e;
	erase(od, find(od, on, ol));
	if (S_ISDIR(i->mode) && od != nd) {
		od->nlink--;
		nd->nlink++;
	}
	return 0;
}

static int tmpfs_readdir(struct inode *dir, u64 *pos, dir_emit fn, void *arg)
{
	struct tnode *n;
	list_for(n, &((struct tdir *)dir->priv)->entries, node) {
		if (n->pos < *pos)
			continue;
		int e = fn(arg, n->name, n->len, n->inode->ino, n->inode->mode >> 12 & 15, n->pos + 1);
		if (e)
			return e;
		*pos = n->pos + 1;
	}
	return 0;
}

static ssize_t tmpfs_readlink(struct inode *i, char *buf, size_t n)
{
	size_t l = MIN(strlen(i->link), n);
	memcpy(buf, i->link, l);
	return l;
}

static int tmpfs_truncate(struct inode *i, u64 size)
{
	if (size < i->size)
		mapping_truncate(&i->map, size);
	i->size = size;
	return 0;
}

static int tmpfs_getattr(struct inode *i)
{
	i->blocks = i->map.pages * 8;
	return 0;
}

static void tmpfs_drop(struct inode *i)
{
	if (S_ISDIR(i->mode)) {
		struct tdir *d = i->priv;
		while (d && !list_empty(&d->entries))
			erase(i, list_first(&d->entries, struct tnode, node));
		kfree(d);
	} else if (S_ISLNK(i->mode)) {
		kfree(i->link);
	}
}

static int tmpfs_statfs(struct super *sb, u64 o[8])
{
	o[0] = 0x01021994;
	o[1] = PAGE_SIZE;
	o[2] = mem.total / 2;
	o[3] = o[4] = MIN(mem.free, mem.total / 2);
	o[5] = mem.total / 2;
	o[6] = mem.total / 2 - sb->inode_count;
	o[7] = NAME_MAX;
	return 0;
}

static const struct inode_ops tmpfs_dir_ops = {
	.lookup = tmpfs_lookup, .create = tmpfs_create, .symlink = tmpfs_symlink, .link = tmpfs_link, .unlink = tmpfs_unlink,
	.rmdir = tmpfs_rmdir, .rename = tmpfs_rename, .readdir = tmpfs_readdir,
};
static const struct inode_ops tmpfs_file_ops = { .truncate = tmpfs_truncate, .getattr = tmpfs_getattr };
static const struct inode_ops tmpfs_link_ops = { .readlink = tmpfs_readlink };
static const struct super_ops tmpfs_super = { .drop_inode = tmpfs_drop, .statfs = tmpfs_statfs };

static int tmpfs_mount(struct super *sb, const char *opts)
{
	u32 mode = 01777;
	const char *m = opts ? strstr(opts, "mode=") : NULL;
	if (m)
		mode = strtou(m + 5, NULL, 8) & 07777;
	if (!root_dentry)
		mode = 0755;
	struct inode *i = new_inode(sb, S_IFDIR | mode, 0);
	if (!i)
		return -ENOMEM;
	sb->ops = &tmpfs_super;
	sb->root = dentry_alone(i, "/");
	if (!sb->root)
		return -ENOMEM;
	sb->root->unhashed = false;
	return 0;
}

struct inode *tmpfs_anon(u64 size)
{
	struct inode *i = new_inode(NULL, S_IFREG | 0600, 0);
	if (i)
		i->size = size;
	return i;
}

// ---- /dev -------------------------------------------------------------------------------

static struct super *devfs;
static struct cdev { struct cdev *next; u32 rdev; const struct file_ops *ops; } *cdevs;

static const struct file_ops *char_ops(u32 rdev)
{
	for (struct cdev *c = cdevs; c; c = c->next)
		if (c->rdev == rdev)
			return c->ops;
	return NULL;
}

const struct file_ops *char_ops_of(u32 rdev) { return char_ops(rdev); }

static struct inode *dev_dir(const char **name)           // makes "input" for "input/event0"
{
	struct inode *dir = devfs->root->inode;
	const char *cut;
	while ((cut = strchr(*name, '/'))) {
		struct tnode *n = find(dir, *name, cut - *name);
		if (!n) {
			struct inode *i = tmpfs_create(dir, *name, cut - *name, S_IFDIR | 0755, 0);
			ASSERT(!IS_ERR(i));
			inode_put(i);
			n = find(dir, *name, cut - *name);
		}
		dir = n->inode;
		*name = cut + 1;
	}
	return dir;
}

int dev_node(const char *name, u32 mode, u32 rdev, u32 uid, u32 gid)
{
	struct inode *dir = dev_dir(&name), *i = tmpfs_create(dir, name, strlen(name), S_IFCHR | mode, rdev);
	if (IS_ERR(i))
		return PTR_ERR(i);
	i->uid = uid;
	i->gid = gid;
	inode_put(i);
	return 0;
}

void dev_driver(u32 rdev, const struct file_ops *ops)     // without a name in /dev
{
	struct cdev *c = kmalloc(sizeof *c);
	ASSERT(c);
	*c = (struct cdev){ cdevs, rdev, ops };
	cdevs = c;
}

void dev_register_char(u32 rdev, const char *name, u32 mode, const struct file_ops *ops)
{
	dev_driver(rdev, ops);
	if (dev_node(name, mode, rdev, 0, 0))
		panic("no memory for /dev/%s", name);
}

void dev_register_block(struct blockdev *b)
{
	struct inode *dir = devfs->root->inode;
	struct tnode *n = find(dir, b->name, strlen(b->name));
	if (n)
		return;
	struct inode *i = tmpfs_create(dir, b->name, strlen(b->name), S_IFBLK | 0660, b->rdev);
	if (!IS_ERR(i)) {
		i->gid = 6;
		inode_put(i);
	}
}

static struct dentry *known(struct dentry *at, struct inode *dir, const char *name)     // a name that was looked up before
{
	struct dentry *d, *r = NULL;
	list_for(d, &at->children, siblings) {
		if (at->inode == dir ? !strcmp(d->name, name) : S_ISDIR(d->inode->mode) && (r = known(d, dir, name)))
			return at->inode == dir ? d : r;
	}
	return NULL;
}

void dev_unregister(const char *name)
{
	struct inode *dir = dev_dir(&name);
	struct tnode *n = find(dir, name, strlen(name));
	if (!n)
		return;
	struct dentry *d = known(devfs->root, dir, name); // don't find it by its old name
	if (d) {
		dget(d);
		dentry_drop(d);
		dput(d);
	}
	n->inode->nlink--;
	erase(dir, n);
}

void devfs_link(const char *name, const char *target)
{
	struct inode *dir = dev_dir(&name), *i;
	if (!tmpfs_symlink(dir, name, strlen(name), target, &i))
		inode_put(i);
}

static int devfs_mount(struct super *sb, const char *opts)
{
	(void)opts;
	if (devfs->point)
		return -EBUSY;
	sb->ops = &tmpfs_super;                           // the tree exists already, this only shows it
	sb->root = devfs->root;
	devfs->root->inode->sb = sb;
	devfs->point = devfs->root;
	return 0;
}

static struct fs_type tmpfs_type = { .name = "tmpfs", .mount = tmpfs_mount };
static struct fs_type devfs_type = { .name = "devfs", .mount = devfs_mount };

void tmpfs_init(void) { fs_register(&tmpfs_type); }

void devfs_init(void)
{
	devfs = kzalloc(sizeof *devfs);
	ASSERT(devfs);
	devfs->type = &devfs_type;
	devfs->dev = MKDEV(0, 1000);
	list_init(&devfs->inodes);
	for (int i = 0; i < 64; i++)
		list_init(&devfs->hash[i]);
	struct dentry *keep = root_dentry;
	root_dentry = NULL;
	int e = tmpfs_mount(devfs, "");
	root_dentry = keep;
	ASSERT(!e);
	devfs->root->refs++;
	fs_register(&devfs_type);
	devfs_link("fd", "/proc/self/fd");
	devfs_link("stdin", "/proc/self/fd/0");
	devfs_link("stdout", "/proc/self/fd/1");
	devfs_link("stderr", "/proc/self/fd/2");
}

// ---- the archive of the live system -----------------------------------------------------
// A "newc" cpio archive, the format Linux uses too, in lz4 compressed pieces of up to 1 MB:
// "WNDC", compressed length, plain length, data, padding to 4 bytes.

static u32 hex8(const u8 *p)
{
	u32 v = 0;
	for (int i = 0; i < 8; i++)
		v = v << 4 | (p[i] <= '9' ? p[i] - '0' : (p[i] | 32) - 'a' + 10);
	return v;
}

struct hard { struct hard *next; u32 ino; struct dentry *d; };

// The archive arrives in pieces that end anywhere, so this remembers where it was.
static struct unpack {
	enum { HEADER, NAME, DATA, PAD, END } state;
	u32 have, want;                       // of the part being collected
	u8 head[112];
	char *text;                           // name, then target of a symbolic link
	char name[PATH_MAX];
	u32 ino, mode, uid, gid, nlink, mtime, size, rdev, at;
	struct dentry *d;
	struct hard *links;
	int files;
	u64 bytes;
} *u;

static int file_begin(void)
{
	extern i64 vfs_link(struct dentry *from, struct dentry *start, const char *path);
	struct hard *h = NULL;
	u->d = NULL;
	u->at = 0;
	if (!strcmp(u->name, "TRAILER!!!")) {
		u->state = END;
		return 0;
	}
	if (S_ISLNK(u->mode) || !strcmp(u->name, "."))
		return 0;
	if (u->nlink > 1 && S_ISREG(u->mode))
		for (h = u->links; h && h->ino != u->ino; h = h->next)
			;
	if (h) {
		int e = vfs_link(h->d, root_dentry, u->name);
		u->d = dget(h->d);
		return e;
	}
	int e = vfs_mknod(root_dentry, u->name, u->mode, u->rdev, &u->d);
	if (!e && u->nlink > 1 && S_ISREG(u->mode) && (h = kmalloc(sizeof *h))) {
		*h = (struct hard){ u->links, u->ino, dget(u->d) };
		u->links = h;
	}
	return e;
}

static int file_data(const u8 *p, u32 n)
{
	if (S_ISLNK(u->mode)) {
		if (u->at + n >= PATH_MAX)
			return -EINVAL;
		memcpy(u->text + u->at, p, n);
		u->text[u->at + n] = 0;
		u->at += n;
		return 0;
	}
	while (n) {
		struct inode *i = u->d->inode;
		u32 in = u->at & (PAGE_SIZE - 1), part = MIN(n, (u32)PAGE_SIZE - in);
		struct page *pg = pc_get(&i->map, u->at >> PAGE_SHIFT, true);
		if (IS_ERR(pg))
			return PTR_ERR(pg);
		memcpy((u8 *)page_virt(pg) + in, p, part);
		page_put(pg);
		u->at += part;
		i->size = MAX(i->size, (u64)u->at);
		p += part;
		n -= part;
	}
	return 0;
}

static int file_end(void)
{
	extern i64 vfs_symlink(struct dentry *start, const char *target, const char *path);
	if (S_ISLNK(u->mode)) {
		int e = vfs_symlink(root_dentry, u->text, u->name);
		if (!e)
			e = path_lookup(root_dentry, u->name, LOOKUP_NOFOLLOW, &u->d);
		if (e)
			return e;
	}
	if (!u->d)
		return 0;
	struct inode *i = u->d->inode;
	i->mode = u->mode;
	i->uid = u->uid;
	i->gid = u->gid;
	i->mtime = i->ctime = i->atime = (struct time){ u->mtime, 0 };
	u->files++;
	u->bytes += u->size;
	dput(u->d);
	u->d = NULL;
	return 0;
}

static int unpack_feed(const u8 *p, size_t n)
{
	while (n && u->state != END) {
		u32 part = MIN(n, (size_t)(u->want - u->have));
		int e = 0;
		if (u->state == HEADER)
			memcpy(u->head + u->have, p, part);
		else if (u->state == NAME)
			memcpy(u->name + u->have, p, part);
		else if (u->state == DATA)
			e = file_data(p, part);
		p += part;
		n -= part;
		u->have += part;
		if (e)
			return e;
		if (u->have < u->want)
			break;
		u->have = 0;
		if (u->state == HEADER) {
			const u8 *h = u->head;
			if (memcmp(h, "070701", 6))
				return -EINVAL;
			u->ino = hex8(h + 6), u->mode = hex8(h + 14), u->uid = hex8(h + 22), u->gid = hex8(h + 30), u->nlink = hex8(h + 38);
			u->mtime = hex8(h + 46), u->size = hex8(h + 54), u->rdev = MKDEV(hex8(h + 78), hex8(h + 86));
			u->want = ALIGN_UP(110 + hex8(h + 94), 4u) - 110;
			if (u->want > PATH_MAX || u->want < 2)
				return -EINVAL;
			u->state = NAME;
			continue;
		}
		if (u->state == NAME) {
			u->name[PATH_MAX - 1] = 0;
			e = file_begin();
			if (e) {
				kprintf("%s can't be created (%d)\n", u->name, e);
				return e;
			}
			if (u->state == END)
				break;
			u->state = DATA;
			u->want = u->size;
			if (u->size)
				continue;
		}
		if (u->state == DATA) {
			e = file_end();
			if (e)
				return e;
			u->state = PAD;
			u->want = -u->size & 3;
			if (u->want)
				continue;
		}
		u->state = HEADER;
		u->want = 110;
	}
	return 0;
}

int unpack_initrd(const u8 *img, size_t n)
{
	size_t max = 1 * MB, at = 0;
	u8 *tmp = kmalloc(max);
	u = kzalloc(sizeof *u);
	if (u)
		u->text = kmalloc(PATH_MAX);
	if (!tmp || !u || !u->text)
		return -ENOMEM;
	u->want = 110;
	int e = 0;
	while (!e && at + 12 <= n && !memcmp(img + at, "WNDC", 4)) {
		u32 len, raw;
		size_t got = 0;
		memcpy(&len, img + at + 4, 4);
		memcpy(&raw, img + at + 8, 4);
		at += 12;
		if (len > n - at || raw > max) {
			e = -EINVAL;
		} else if (len == raw) {                  // did not get any smaller
			e = unpack_feed(img + at, len);
		} else {
			e = lz4_unpack(img + at, len, tmp, max, &got);
			if (!e)
				e = got == raw ? unpack_feed(tmp, got) : -EINVAL;
		}
		at += ALIGN_UP(len, 4u);
		kernel_breather();
	}
	if (!e && u->state != END)
		e = -EINVAL;
	kdebug("start-up archive: %d files, %lu KB\n", u->files, u->bytes >> 10);
	while (u->links) {
		struct hard *h = u->links;
		u->links = h->next;
		dput(h->d);
		kfree(h);
	}
	kfree(u->text);
	kfree(u);
	kfree(tmp);
	return e;
}
