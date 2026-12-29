// Disks: requests to the drivers, partitions, and disks as files in /dev.
#include "dev.h"
#include "fs.h"

struct blockdev *blockdevs;
static u32 next_minor;
static const struct mapping_ops bdev_map_ops;

// ---- requests ---------------------------------------------------------------------------

struct bio *bio_new(struct blockdev *d, int op, u64 sector)
{
	struct bio *b = kzalloc(sizeof *b);
	if (!b)
		return NULL;
	b->bdev = d;
	b->op = op;
	b->sector = sector;
	return b;
}

bool bio_add(struct bio *b, u64 phys, u32 len)
{
	struct blockdev *d = b->bdev->parent ? b->bdev->parent : b->bdev;
	if (b->bytes + len > d->max_bytes)
		return false;
	if (b->nseg && b->seg[b->nseg - 1].phys + b->seg[b->nseg - 1].len == phys && phys & 0xffff) {     // no piece crosses 64 KB
		b->seg[b->nseg - 1].len += len;
	} else {
		if (b->nseg == BIO_SEGS)
			return false;
		u64 end = b->nseg ? b->seg[b->nseg - 1].phys + b->seg[b->nseg - 1].len : 0;
		if (d->whole_pages && b->nseg && (end | phys) & (PAGE_SIZE - 1))
			return false;
		b->seg[b->nseg].phys = phys;
		b->seg[b->nseg++].len = len;
	}
	b->bytes += len;
	return true;
}

static void finish(struct bio *b, int status)
{
	b->status = status;
	b->done = true;
	if (b->end)
		b->end(b);
	else
		wake_all(b->priv);
}

static void start_queue(struct blockdev *d)
{
	while (!list_empty(&d->queue)) {
		struct bio *b = list_first(&d->queue, struct bio, node);
		if (d->gone) {
			list_del(&b->node);
			finish(b, -EIO);
			continue;
		}
		list_del(&b->node);
		list_add_tail(&d->active, &b->node);
		b->deadline = now_ns() + 15 * NSEC;
		int e = d->issue(d, b);
		if (e == -EBUSY) {                        // the hardware has enough to do; bio_done comes back here
			list_del(&b->node);
			list_add(&d->queue, &b->node);
			break;
		}
		if (e) {
			list_del(&b->node);
			finish(b, e);
		}
	}
}

void bio_done(struct bio *b, int status)
{
	struct blockdev *d = b->bdev;
	list_del(&b->node);
	if (status && !d->gone && b->tries++ < 3) {
		kprintf("%s: %s at sector %lu failed, trying again\n", d->name, b->op == BIO_READ ? "reading" : "writing", b->sector);
		list_add_tail(&d->queue, &b->node);
	} else {
		if (status)
			kprintf("%s: %s at sector %lu failed for good\n", d->name, b->op == BIO_READ ? "reading" : "writing", b->sector);
		finish(b, status);
	}
	start_queue(d);
}

void bio_submit(struct bio *b)
{
	struct blockdev *d = b->bdev;
	if (b->op != BIO_FLUSH && (b->sector + b->bytes / 512 > d->sectors || (b->op == BIO_WRITE && d->read_only))) {
		finish(b, -EIO);
		return;
	}
	if (b->op == BIO_READ)
		d->reads++, d->read_sectors += b->bytes / 512;
	else if (b->op == BIO_WRITE)
		d->writes++, d->write_sectors += b->bytes / 512;
	if (d->parent) {
		b->sector += d->start;
		d = b->bdev = d->parent;
	}
	list_add_tail(&d->queue, &b->node);
	start_queue(d);
}

int bio_wait(struct bio *b)
{
	struct waitq q = WAITQ_INIT(q);
	b->priv = &q;
	bio_submit(b);
	wait_event(&q, b->done);
	int s = b->status;
	kfree(b);
	return s;
}

int blockdev_rw(struct blockdev *d, int op, u64 sector, void *buf, u32 bytes)
{
	u8 *p = buf;
	while (bytes) {
		struct bio *b = bio_new(d, op, sector);
		u32 n = 0;
		if (!b)
			return -ENOMEM;
		while (n < bytes) {
			u32 part = MIN(bytes - n, (u32)PAGE_SIZE - ((u64)(p + n) & (PAGE_SIZE - 1)));
			if (!bio_add(b, virt_to_phys(p + n), part))
				break;
			n += part;
		}
		int e = bio_wait(b);
		if (e)
			return e;
		p += n;
		sector += n / 512;
		bytes -= n;
	}
	return 0;
}

int blockdev_flush(struct blockdev *d)
{
	if (d->read_only)
		return 0;
	struct bio *b = bio_new(d, BIO_FLUSH, 0);
	return b ? bio_wait(b) : -ENOMEM;
}

int blockdev_flush_all(void)
{
	int e = 0;
	for (struct blockdev *d = blockdevs; d; d = d->next)
		if (!d->parent && !d->gone && d->writes) {
			int x = blockdev_flush(d);
			e = e ? e : x;
		}
	return e;
}

// A disk that doesn't answer gets reset once in a while instead of hanging the system.
static void watchdog(void *arg)
{
	(void)arg;
	for (;;) {
		sleep_ms(1000);
		for (struct blockdev *d = blockdevs; d; d = d->next) {
			if (d->parent || list_empty(&d->active))
				continue;
			struct bio *b = list_first(&d->active, struct bio, node);
			if (now_ns() < b->deadline)
				continue;
			kprintf("%s: no answer for 15 seconds, resetting it\n", d->name);
			b->deadline = now_ns() + 15 * NSEC;
			if (d->timeout)
				d->timeout(d);
		}
	}
}

// ---- the cache of a disk ----------------------------------------------------------------

// A page can be spread over several requests: the last one reports. "inuse" counts them.
void bio_pages_done(struct bio *b)
{
	for (int i = 0; i < b->npages; i++) {
		struct page *p = b->pages[i];
		if (b->status)
			p->flags |= PG_ERROR;
		if (--p->inuse == 0)
			pc_end_io(p, p->flags & PG_ERROR ? -EIO : 0, b->op == BIO_WRITE);
	}
	kfree(b);
}

static int bdev_transfer(struct mapping *m, struct page **pg, int n, bool write)
{
	struct blockdev *d = m->inode->priv;
	struct bio *b = NULL;
	u64 next = 0;
	for (int k = 0; k < n; k++) {
		struct page *p = pg[k];
		u64 s = p->index * 8;
		u32 count = s >= d->sectors ? 0 : MIN(d->sectors - s, 8ull), mask = write ? p->sectors : 0xff;
		p->sectors = 0;
		p->inuse = 1;                             // ours, until everything is on its way
		p->flags &= ~PG_ERROR;
		if (count < 8 && !write)
			memset((u8 *)page_virt(p) + count * 512, 0, PAGE_SIZE - count * 512);
		u32 unit = d->sector_size / 512;          // a disk with bigger sectors can't write less than one
		for (u32 q = 0; unit > 1 && q < 8; q += unit)
			if (mask >> q & ((1u << unit) - 1))
				mask |= ((1u << unit) - 1) << q;
		for (u32 q = 0; q < count;) {
			u32 len = 0;
			while (q + len < count && mask >> (q + len) & 1)
				len++;
			if (!len) {
				q++;
				continue;
			}
			bool same = b && b->npages && b->pages[b->npages - 1] == p;
			if (b && (s + q != next || (!same && b->npages == BIO_SEGS) || !bio_add(b, page_to_phys(p) + q * 512, len * 512))) {
				bio_submit(b);
				b = NULL;
			}
			if (!b) {
				b = bio_new(d, write ? BIO_WRITE : BIO_READ, s + q);
				if (!b) {
					p->flags |= PG_ERROR;
					break;
				}
				b->end = bio_pages_done;
				bio_add(b, page_to_phys(p) + q * 512, len * 512);
				same = false;
			}
			if (!same) {
				b->pages[b->npages++] = p;
				p->inuse++;
			}
			q += len;
			next = s + q;
		}
	}
	if (b)
		bio_submit(b);
	for (int k = 0; k < n; k++)
		if (--pg[k]->inuse == 0)
			pc_end_io(pg[k], pg[k]->flags & PG_ERROR ? -EIO : 0, write);
	return 0;
}
static int bdev_read(struct mapping *m, struct page **pg, int n) { return bdev_transfer(m, pg, n, false); }
static int bdev_write(struct mapping *m, struct page **pg, int n) { return bdev_transfer(m, pg, n, true); }
static const struct mapping_ops bdev_map_ops = { .read = bdev_read, .write = bdev_write };

int buf_read(struct blockdev *d, u64 byte, u32 size, struct buf *b)
{
	b->page = NULL;
	if (byte / 512 >= d->sectors)
		return -EIO;
	struct mapping *m = &d->inode->map;
	u64 idx = byte >> PAGE_SHIFT;
	if (!radix_has(m, idx))
		pc_readahead(m, idx, 4, DIV_UP(d->sectors, 8));
	struct page *p = pc_get(m, idx, false);
	if (IS_ERR(p))
		return PTR_ERR(p);
	b->page = p;
	b->size = size;
	b->data = (u8 *)page_virt(p) + (byte & (PAGE_SIZE - 1));
	return 0;
}

int buf_fresh(struct blockdev *d, u64 byte, u32 size, struct buf *b)
{
	b->page = NULL;
	struct page *p = pc_get(&d->inode->map, byte >> PAGE_SHIFT, size == PAGE_SIZE);
	if (IS_ERR(p))
		return PTR_ERR(p);
	b->page = p;
	b->size = size;
	b->data = (u8 *)page_virt(p) + (byte & (PAGE_SIZE - 1));
	return 0;
}

// A block that held file system data gets a new use. An old change that is still waiting to be
// written must not land on top of the new contents later.
void buf_forget(struct blockdev *d, u64 byte, u32 size)
{
	struct page *p = pc_find(&d->inode->map, byte >> PAGE_SHIFT);
	u32 at = byte & (PAGE_SIZE - 1);
	if (!p)
		return;
	pc_wait_write(p);
	p->sectors &= ~((2u << (at + size - 1) / 512) - (1u << at / 512));
	page_put(p);
}

// Files have a cache of their own, so what is remembered about the bare disk gets out of date
// while it is mounted, and the other way round.
void blockdev_drop_cache(struct blockdev *d)
{
	mapping_sync(&d->inode->map, true);
	mapping_truncate(&d->inode->map, 0);
}

bool blockdev_mounted(struct blockdev *d)
{
	struct super *sb;
	list_for(sb, &all_supers, all)
		if (sb->bdev && (sb->bdev == d || sb->bdev->parent == d || sb->bdev == d->parent))
			return true;
	return false;
}

// ---- disks as files ---------------------------------------------------------------------

struct blockdev *blockdev_by_rdev(u32 rdev)
{
	for (struct blockdev *d = blockdevs; d; d = d->next)
		if (d->rdev == rdev)
			return d;
	return NULL;
}

struct blockdev *blockdev_find(const char *name)
{
	const char *n = !strncmp(name, "/dev/", 5) ? name + 5 : name;
	for (struct blockdev *d = blockdevs; d; d = d->next)
		if (!strcmp(d->name, n) && !d->gone)
			return d;
	return NULL;
}

static int bdev_open(struct inode *i, struct file *f)
{
	struct blockdev *d = blockdev_by_rdev(i->rdev);
	if (!d || d->gone)
		return -ENXIO;
	if (f->flags & O_ACCMODE && d->read_only)
		return -EROFS;
	if (f->flags & O_EXCL && blockdev_mounted(d))     // how mke2fs and others make sure it is free
		return -EBUSY;
	// every way to this disk leads to the same cache
	inode_put(f->inode);
	f->inode = d->inode;
	inode_get(d->inode);
	d->opens++;
	return 0;
}

static void bdev_release(struct file *f)
{
	struct blockdev *d = f->inode->priv;
	if (--d->opens == 0 && !blockdev_mounted(d))
		blockdev_drop_cache(d);
}

static ssize_t bdev_fread(struct file *f, void *user, size_t n, u64 *pos) { return generic_read(f, user, n, pos); }

static ssize_t bdev_fwrite(struct file *f, const void *user, size_t n, u64 *pos)
{
	if (*pos >= f->inode->size)
		return n ? -ENOSPC : 0;
	return generic_write(f, user, MIN(n, f->inode->size - *pos), pos);
}

static i64 bdev_ioctl(struct file *f, u32 cmd, u64 arg)
{
	struct blockdev *d = f->inode->priv;
	switch (cmd) {
	case 0x1260: return put_user((u64)d->sectors, (u64 *)arg);                      // BLKGETSIZE
	case 0x80081272: return put_user(d->sectors * 512, (u64 *)arg);                 // BLKGETSIZE64
	case 0x1268: return put_user((int)d->sector_size, (int *)arg);                  // BLKSSZGET
	case 0x127b: return put_user((u32)d->sector_size, (u32 *)arg);                  // BLKPBSZGET
	case 0x1278: case 0x1279: return put_user(4096u, (u32 *)arg);                   // BLKIOMIN, BLKIOOPT
	case 0x127a: return put_user(0u, (u32 *)arg);                                   // BLKALIGNOFF
	case 0x127e: return put_user((u16)0, (u16 *)arg);                               // BLKROTATIONAL
	case 0x125e: return put_user((int)d->read_only, (int *)arg);                    // BLKROGET
	case 0x1270: return put_user(4096, (int *)arg);                                 // BLKBSZGET
	case 0x40081271: return 0;                                                      // BLKBSZSET
	case 0x1261: {                                                                  // BLKFLSBUF
		int e = mapping_sync(&d->inode->map, true);
		return e ? e : blockdev_flush(d);
	}
	case 0x125f: return d->parent ? -EINVAL : blockdev_rescan(d);                   // BLKRRPART
	case 0x301: {                                                                   // HDIO_GETGEO
		struct { u8 heads, sectors; u16 cyl; u64 start; } g = { 255, 63, MIN(d->sectors / 255 / 63, 65535ull), d->start };
		return copy_to_user((void *)arg, &g, sizeof g);
	}
	}
	return -ENOTTY;
}

const struct file_ops blockdev_fops = {
	.open = bdev_open, .release = bdev_release, .read = bdev_fread, .write = bdev_fwrite, .seek = generic_seek, .mmap = generic_mmap, .fsync = generic_fsync, .ioctl = bdev_ioctl,
};

// ---- finding partitions -----------------------------------------------------------------

static struct blockdev *register_dev(struct blockdev *d)
{
	d->rdev = MKDEV(259, next_minor++);
	d->inode = inode_new(NULL, d->rdev);
	if (!d->inode)
		return NULL;
	d->inode->mode = S_IFBLK | 0660;
	d->inode->rdev = d->rdev;
	d->inode->size = d->sectors * 512;
	d->inode->priv = d;
	d->inode->fops = &blockdev_fops;
	mapping_init(&d->inode->map, d->inode, &bdev_map_ops);
	list_init(&d->queue);
	list_init(&d->active);
	struct blockdev **p = &blockdevs;
	while (*p)
		p = &(*p)->next;
	*p = d;
	dev_register_block(d);
	return d;
}

static void add_partition(struct blockdev *disk, int no, u64 start, u64 sectors, const u8 *type, const u8 *uuid)
{
	if (!sectors || start >= disk->sectors || sectors > disk->sectors - start)
		return;
	struct blockdev *p = kzalloc(sizeof *p);
	if (!p)
		return;
	size_t n = strlen(disk->name);
	bool digit = disk->name[n - 1] >= '0' && disk->name[n - 1] <= '9';
	snprintf(p->name, sizeof p->name, "%s%s%d", disk->name, digit ? "p" : "", no);
	p->parent = disk;
	p->start = start;
	p->sectors = sectors;
	p->sector_size = disk->sector_size;
	p->max_bytes = disk->max_bytes;
	p->read_only = disk->read_only;
	p->removable = disk->removable;
	p->part_no = no;
	if (type)
		memcpy(p->part_type, type, 16);
	if (uuid)
		memcpy(p->part_uuid, uuid, 16);
	if (!register_dev(p))
		kfree(p);
	else
		kprintf("  %s: %lu MB\n", p->name, p->sectors >> 11);
}

static u32 rd32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
static u64 rd64(const u8 *p) { u64 v; memcpy(&v, p, 8); return v; }

static bool scan_gpt(struct blockdev *d)
{
	struct buf b;
	u32 ss = d->sector_size;
	if (buf_read(d, ss, 512, &b))
		return false;
	const u8 *h = b.data;
	bool ok = !memcmp(h, "EFI PART", 8);
	u64 tab = rd64(h + 72) * ss;
	u32 count = MIN(rd32(h + 80), 128u), size = rd32(h + 84);
	buf_put(&b);
	if (!ok || size < 128 || size > 4096)
		return false;
	for (u32 i = 0; i < count; i++) {
		static const u8 none[16];
		if (buf_read(d, tab + (u64)i * size, 128, &b))
			return true;
		const u8 *e = b.data;
		if (memcmp(e, none, 16)) {
			u64 a = rd64(e + 32), z = rd64(e + 40);
			if (z >= a)
				add_partition(d, i + 1, a * (ss / 512), (z - a + 1) * (ss / 512), e, e + 16);
		}
		buf_put(&b);
	}
	return true;
}

static void scan_mbr(struct blockdev *d)
{
	struct buf b;
	u8 s[512];
	if (buf_read(d, 0, 512, &b))
		return;
	memcpy(s, b.data, 512);
	buf_put(&b);
	if (s[510] != 0x55 || s[511] != 0xaa)
		return;
	int logical = 5;
	for (int i = 0; i < 4; i++) {
		const u8 *e = s + 446 + i * 16;
		u8 type[16] = { e[4] };
		if ((e[0] & 0x7f) || !e[4])
			continue;
		if (e[4] == 5 || e[4] == 15) {
			u64 base = rd32(e + 8), at = base;
			for (int k = 0; k < 60 && at; k++) {
				u8 x[512];
				if (buf_read(d, at * 512, 512, &b))
					break;
				memcpy(x, b.data, 512);
				buf_put(&b);
				if (x[510] != 0x55 || x[511] != 0xaa)
					break;
				type[0] = x[450];
				add_partition(d, logical++, at + rd32(x + 454), rd32(x + 458), type, NULL);
				at = x[466] ? base + rd32(x + 470) : 0;
			}
		} else {
			add_partition(d, i + 1, rd32(e + 8), rd32(e + 12), type, NULL);
		}
	}
}

static void scan(struct blockdev *d)
{
	if (d->sectors > 64 && !scan_gpt(d))
		scan_mbr(d);
}

void blockdev_add(struct blockdev *d)
{
	if (!register_dev(d))
		return;
	kprintf("%s: %s, %lu MB%s\n", d->name, d->model, d->sectors >> 11, d->read_only ? ", read only" : "");
	scan(d);
}

static bool in_use(struct blockdev *d)
{
	struct super *sb;
	list_for(sb, &all_supers, all)
		if (sb->bdev == d)
			return true;
	return d->opens > 0;
}

static void unregister_dev(struct blockdev *d)
{
	extern void dev_unregister(const char *name);
	struct blockdev **p = &blockdevs;
	while (*p && *p != d)
		p = &(*p)->next;
	if (*p)
		*p = d->next;
	dev_unregister(d->name);
}

int blockdev_rescan(struct blockdev *d)
{
	struct blockdev *p, *next;
	for (p = blockdevs; p; p = p->next)
		if (p->parent == d && in_use(p))
			return -EBUSY;
	mapping_sync(&d->inode->map, true);
	for (p = blockdevs; p; p = next) {
		next = p->next;
		if (p->parent != d)
			continue;
		mapping_sync(&p->inode->map, true);
		unregister_dev(p);
		inode_put(p->inode);
		kfree(p);
	}
	scan(d);
	return 0;
}

// Pulled out while in use: everything that wants to read or write it gets an error from now on.
void blockdev_remove(struct blockdev *d)
{
	d->gone = true;
	for (struct blockdev *p = blockdevs, *next; p; p = next) {
		next = p->next;
		if (p->parent == d || p == d) {
			p->gone = true;
			unregister_dev(p);                // the memory stays: somebody may still hold it
		}
	}
	struct bio *b, *t;
	list_for_safe(b, t, &d->active, node) {
		list_del(&b->node);
		finish(b, -EIO);
	}
	start_queue(d);
	kprintf("%s is gone\n", d->name);
}

void block_init(void) { kthread("disk-watch", watchdog, NULL); }
