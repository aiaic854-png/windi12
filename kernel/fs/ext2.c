// ext2 and ext3: files that are still there after switching off. The format is the one Linux
// and e2fsck know, so a disk written by Windi can be checked and read anywhere. ext3 is ext2
// with a journal (journal.c). ext4 can be read as long as it uses nothing newer than extents.
#include "dev.h"
#include "fs.h"
#include "journal.h"

struct ext2_super {
	u32 inodes, blocks, reserved, free_blocks, free_inodes, first_data, log_block, log_frag, blocks_per_group, frags_per_group,
	    inodes_per_group, mtime, wtime;
	u16 mounts, max_mounts, magic, state, errors, minor;
	u32 checked, interval, creator, rev;
	u16 def_uid, def_gid;
	u32 first_ino;
	u16 inode_size, group_nr;
	u32 compat, incompat, ro_compat;
	u8 uuid[16];
	char volume[16], mounted[64];
	u32 bitmap_algo;
	u8 prealloc, prealloc_dir;
	u16 gdt_reserved;
	u8 journal_uuid[16];
	u32 journal_ino, journal_dev, orphan;
	u32 hash_seed[4];
	u8 hash_version, res1;
	u16 desc_size;
} PACKED;
struct ext2_group { u32 block_bitmap, inode_bitmap, inode_table; u16 free_blocks, free_inodes, dirs, flags; u32 res[3]; } PACKED;
struct ext2_inode {
	u16 mode, uid;
	u32 size, atime, ctime, mtime, dtime;
	u16 gid, links;
	u32 blocks, flags, osd1, block[15], generation, acl, size_high, faddr;
	u16 frag, blocks_high, uid_high, gid_high;
	u32 res;
	u16 extra, checksum;
	u32 ctime_x, mtime_x, atime_x, crtime, crtime_x;
} PACKED;
struct ext2_dirent { u32 ino; u16 len; u8 name_len, type; char name[]; } PACKED;

enum { COMPAT_JOURNAL = 4 };
enum { INCOMPAT_FILETYPE = 2, INCOMPAT_RECOVER = 4, INCOMPAT_EXTENTS = 0x40, INCOMPAT_64BIT = 0x80, INCOMPAT_FLEX_BG = 0x200 };
enum { RO_SPARSE = 1, RO_LARGE = 2 };
enum { FL_IMMUTABLE = 0x10, FL_APPEND = 0x20, FL_INDEX = 0x1000, FL_EXTENTS = 0x80000 };

struct ext2 {
	struct super *sb;
	struct blockdev *bdev;
	struct ext2_super s;
	u32 bs, per_block, groups, ino_size, desc_size;
	struct ext2_group *g;
	bool *g_dirty, s_dirty, was_clean;
	struct mutex alloc;                               // bitmaps and counters
	struct journal *j, *journal;                      // j: in use, journal: there, but not in use while read only
	struct list orphans;                              // files without a name that are still open
};
#define FS(i) ((struct ext2 *)(i)->sb->priv)

static const struct inode_ops ext2_dir_ops, ext2_file_ops, ext2_link_ops;
static const struct mapping_ops ext2_map_ops;
static const struct file_ops ext2_fops = { .read = generic_read, .write = generic_write, .seek = generic_seek, .mmap = generic_mmap, .fsync = generic_fsync };

static int super_now(struct ext2 *fs);

static int damaged(struct super *sb, const char *what, u64 n)
{
	struct ext2 *fs = sb->priv;
	kprintf("ext2 on %s: %s (%lu); from now on it is only read. Run e2fsck on it.\n", sb->bdev->name, what, n);
	if (!(sb->flags & MS_RDONLY)) {
		fs->s.state |= 2;                         // tells e2fsck to look closely
		super_now(fs);
	}
	sb->flags |= MS_RDONLY;
	return -EUCLEAN;
}

static int block_read(struct ext2 *fs, u32 b, struct buf *out)
{
	if (b < fs->s.first_data || b >= fs->s.blocks)
		return damaged(fs->sb, "a block number is impossible", b);
	return buf_read(fs->bdev, (u64)b * fs->bs, fs->bs, out);
}

// ---- changes to the structure -----------------------------------------------------------
// With a journal they are collected there, otherwise they go to the cache of the disk.

static void begin(struct ext2 *fs) { if (fs->j) jbegin(); }
static void end(struct ext2 *fs) { if (fs->j) jend(); }

static void mark(struct ext2 *fs, struct buf *b, u32 blk)
{
	if (fs->j)
		jdirty(fs->j, b->page, ((u64)b->data & (PAGE_SIZE - 1)) & ~(fs->bs - 1), blk);
	else
		buf_dirty(b);
}

static int bmap(struct inode *i, u32 n, bool create, u32 *out);

static void mark_dir(struct inode *dir, struct page *p, const void *where)
{
	struct ext2 *fs = FS(dir);
	u32 at = ((u64)where & (PAGE_SIZE - 1)) & ~(fs->bs - 1), blk;
	if (!fs->j) {
		pc_dirty(p);
		return;
	}
	if (bmap(dir, ((p->index << PAGE_SHIFT) + at) / fs->bs, false, &blk) || !blk) {
		damaged(dir->sb, "a directory has a hole", dir->ino);
		return;
	}
	jkeep(fs->j, dir);
	jdirty(fs->j, p, at, blk);
}

// The super block, at once and past the journal: for the marks that say what state the rest is in.
static int super_now(struct ext2 *fs)
{
	struct buf b;
	int e = buf_read(fs->bdev, 0, PAGE_SIZE, &b);
	if (e)
		return e;
	fs->s.wtime = wall_ns() / NSEC;
	memcpy((u8 *)b.data + 1024, &fs->s, sizeof fs->s);
	e = blockdev_rw(fs->bdev, BIO_WRITE, 0, b.data, PAGE_SIZE);
	buf_put(&b);
	return e ? e : blockdev_flush(fs->bdev);
}

// Files whose last name is gone while they are open are on a list on the disk, so that their
// space comes back even if the power fails before they are closed.
static void orphan_add(struct inode *i)
{
	struct ext2 *fs = FS(i);
	if (!fs->j || i->nlink || !list_empty(&i->orphan))
		return;
	list_add(&fs->orphans, &i->orphan);
	fs->s.orphan = i->ino;
	fs->s_dirty = true;
	inode_dirty(i);
}

static u32 orphan_next(struct inode *i)
{
	return i->orphan.next == &FS(i)->orphans ? 0 : list_entry(i->orphan.next, struct inode, orphan)->ino;
}

static void orphan_del(struct inode *i)
{
	struct ext2 *fs = FS(i);
	if (list_empty(&i->orphan))
		return;
	if (i->orphan.prev == &fs->orphans) {
		fs->s.orphan = orphan_next(i);
		fs->s_dirty = true;
	} else {
		inode_dirty(list_entry(i->orphan.prev, struct inode, orphan));
	}
	list_del(&i->orphan);
}

// ---- handing out blocks and inodes ------------------------------------------------------

static int find_zero(const u8 *map, u32 from, u32 to)
{
	for (u32 i = from; i < to;) {
		if (!(i & 63) && *(const u64 *)(map + i / 8) == ~0ull) {
			i += 64;
			continue;
		}
		if (!(map[i / 8] >> (i & 7) & 1))
			return i;
		i++;
	}
	return -1;
}

static u32 group_blocks(struct ext2 *fs, u32 g)
{
	return g == fs->groups - 1 ? fs->s.blocks - fs->s.first_data - g * fs->s.blocks_per_group : fs->s.blocks_per_group;
}

// near "goal", so files end up in one piece
static int alloc_block(struct inode *i, u32 goal, u32 *out)
{
	struct ext2 *fs = FS(i);
	int e = -ENOSPC;
	mutex_lock(&fs->alloc);
	if (fs->s.free_blocks <= fs->s.reserved && cur_proc()->cred.fsuid && cur_proc()->pid)
		goto out;
	if (goal < fs->s.first_data || goal >= fs->s.blocks)
		goal = fs->s.first_data + (i->ino - 1) / fs->s.inodes_per_group * fs->s.blocks_per_group;
	u32 start = (goal - fs->s.first_data) / fs->s.blocks_per_group, bit = (goal - fs->s.first_data) % fs->s.blocks_per_group;
	for (u32 k = 0; k <= fs->groups; k++, bit = 0) {
		u32 g = (start + k) % fs->groups;
		if (!fs->g[g].free_blocks)
			continue;
		struct buf b;
		e = block_read(fs, fs->g[g].block_bitmap, &b);
		if (e)
			goto out;
		u32 base = fs->s.first_data + g * fs->s.blocks_per_group;
		int f = find_zero(b.data, bit, group_blocks(fs, g));
		if (f < 0 && k == fs->groups)
			f = find_zero(b.data, 0, group_blocks(fs, g));
		while (f >= 0 && fs->j && jheld(fs->j, base + f))      // freed, but that isn't certain yet
			f = find_zero(b.data, f + 1, group_blocks(fs, g));
		if (f < 0) {
			buf_put(&b);
			e = -ENOSPC;
			continue;
		}
		((u8 *)b.data)[f / 8] |= 1 << (f & 7);
		mark(fs, &b, fs->g[g].block_bitmap);
		buf_put(&b);
		fs->g[g].free_blocks--;
		fs->g_dirty[g] = true;
		fs->s.free_blocks--;
		fs->s_dirty = true;
		*out = base + f;
		i->blocks += fs->bs / 512;
		e = 0;
		goto out;
	}
out:
	mutex_unlock(&fs->alloc);
	if (!e)
		buf_forget(fs->bdev, (u64)*out * fs->bs, fs->bs);
	return e;
}

static void free_block_nr(struct inode *i, u32 b)
{
	struct ext2 *fs = FS(i);
	struct buf m;
	if (b < fs->s.first_data || b >= fs->s.blocks) {
		damaged(fs->sb, "a block number is impossible", b);
		return;
	}
	u32 g = (b - fs->s.first_data) / fs->s.blocks_per_group, bit = (b - fs->s.first_data) % fs->s.blocks_per_group;
	mutex_lock(&fs->alloc);
	if (!block_read(fs, fs->g[g].block_bitmap, &m)) {
		u8 *p = m.data;
		if (p[bit / 8] >> (bit & 7) & 1) {
			p[bit / 8] &= ~(1 << (bit & 7));
			mark(fs, &m, fs->g[g].block_bitmap);
			if (fs->j)
				jfree(fs->j, b);
			fs->g[g].free_blocks++;
			fs->g_dirty[g] = true;
			fs->s.free_blocks++;
			fs->s_dirty = true;
			i->blocks -= MIN(i->blocks, (u64)fs->bs / 512);
		} else {
			damaged(fs->sb, "a block is freed twice", b);
		}
		buf_put(&m);
	}
	mutex_unlock(&fs->alloc);
}

static int alloc_inode(struct inode *dir, bool isdir, u32 *out)
{
	struct ext2 *fs = FS(dir);
	u32 home = (dir->ino - 1) / fs->s.inodes_per_group;
	int e = -ENOSPC;
	mutex_lock(&fs->alloc);
	if (isdir && dir->ino == 2) {                     // spread the big branches over the disk
		u32 best = 0;
		for (u32 g = 0; g < fs->groups; g++)
			if (fs->g[g].free_inodes && fs->g[g].free_blocks > best) {
				best = fs->g[g].free_blocks;
				home = g;
			}
	}
	for (u32 k = 0; k < fs->groups; k++) {
		u32 g = (home + k) % fs->groups;
		if (!fs->g[g].free_inodes)
			continue;
		struct buf b;
		e = block_read(fs, fs->g[g].inode_bitmap, &b);
		if (e)
			break;
		int f = find_zero(b.data, g ? 0 : fs->s.first_ino - 1, fs->s.inodes_per_group);
		if (f < 0) {
			buf_put(&b);
			e = -ENOSPC;
			continue;
		}
		((u8 *)b.data)[f / 8] |= 1 << (f & 7);
		mark(fs, &b, fs->g[g].inode_bitmap);
		buf_put(&b);
		fs->g[g].free_inodes--;
		fs->g[g].dirs += isdir;
		fs->g_dirty[g] = true;
		fs->s.free_inodes--;
		fs->s_dirty = true;
		*out = g * fs->s.inodes_per_group + f + 1;
		e = 0;
		break;
	}
	mutex_unlock(&fs->alloc);
	return e;
}

static void free_inode_nr(struct ext2 *fs, u32 ino, bool isdir)
{
	u32 g = (ino - 1) / fs->s.inodes_per_group, bit = (ino - 1) % fs->s.inodes_per_group;
	struct buf b;
	mutex_lock(&fs->alloc);
	if (!block_read(fs, fs->g[g].inode_bitmap, &b)) {
		((u8 *)b.data)[bit / 8] &= ~(1 << (bit & 7));
		mark(fs, &b, fs->g[g].inode_bitmap);
		buf_put(&b);
		fs->g[g].free_inodes++;
		fs->g[g].dirs -= isdir;
		fs->g_dirty[g] = true;
		fs->s.free_inodes++;
		fs->s_dirty = true;
	}
	mutex_unlock(&fs->alloc);
}

// ---- which block holds which part of a file ---------------------------------------------

struct extent_head { u16 magic, entries, max, depth; u32 gen; } PACKED;
struct extent { u32 block; u16 len, start_hi; u32 start; } PACKED;

static int extent_map(struct inode *i, u32 n, u32 *out)
{
	struct ext2 *fs = FS(i);
	struct buf b = { 0 };
	struct extent_head *h = (void *)i->block;
	*out = 0;
	for (int depth = 0; depth < 6; depth++) {
		struct extent *x = (void *)(h + 1), *best = NULL;
		if (h->magic != 0xf30a || h->entries > h->max) {
			buf_put(&b);
			return damaged(i->sb, "a file has a damaged map", i->ino);
		}
		for (int k = 0; k < h->entries && x[k].block <= n; k++)
			best = &x[k];
		if (!best)
			break;
		if (!h->depth) {
			u32 len = best->len > 32768 ? best->len - 32768 : best->len;       // written in advance: reads as zero
			if (n - best->block < len && best->len <= 32768)
				*out = best->start + n - best->block;
			break;
		}
		u32 next = ((u32 *)best)[1];                      // index: block, leaf_lo, leaf_hi
		buf_put(&b);
		int e = block_read(fs, next, &b);
		if (e)
			return e;
		h = b.data;
	}
	buf_put(&b);
	return 0;
}

static int bmap(struct inode *i, u32 n, bool create, u32 *out)
{
	struct ext2 *fs = FS(i);
	u32 p = fs->per_block, path[4], depth, goal = 0;
	*out = 0;
	if (i->fs_flags & FL_EXTENTS)
		return create ? -EROFS : extent_map(i, n, out);
	if (n < 12) {
		path[0] = n;
		depth = 1;
	} else if ((n -= 12) < p) {
		path[0] = 12, path[1] = n;
		depth = 2;
	} else if ((n -= p) < p * p) {
		path[0] = 13, path[1] = n / p, path[2] = n % p;
		depth = 3;
	} else if ((n -= p * p) / p / p < p) {
		path[0] = 14, path[1] = n / p / p, path[2] = n / p % p, path[3] = n % p;
		depth = 4;
	} else {
		return -EFBIG;
	}
	struct buf b = { 0 };
	u32 *slot = &i->block[path[0]], table = 0;
	if (path[0] && path[0] < 12)
		goal = i->block[path[0] - 1] + 1;
	else if (path[0] >= 12)
		goal = i->block[path[0] - 1] + 1;
	for (u32 d = 0;; d++) {
		u32 v = *slot;
		if (!v) {
			if (!create) {
				buf_put(&b);
				return 0;
			}
			int e = alloc_block(i, goal > 1 ? goal : 0, &v);
			if (!e && d + 1 < depth) {        // a new table starts empty
				struct buf t;
				e = buf_fresh(fs->bdev, (u64)v * fs->bs, fs->bs, &t);
				if (!e) {
					memset(t.data, 0, fs->bs);
					mark(fs, &t, v);
					buf_put(&t);
				} else {
					free_block_nr(i, v);
				}
			}
			if (e) {
				buf_put(&b);
				return e;
			}
			if (*slot) {                      // somebody else was here while we slept
				free_block_nr(i, v);
				v = *slot;
			} else {
				*slot = v;
				if (b.page)
					mark(fs, &b, table);
				if (fs->j && !S_ISDIR(i->mode))
					jkeep(fs->j, i);  // its contents have to be on the disk before this counts
				inode_dirty(i);
			}
		}
		if (d + 1 == depth) {
			*out = v;
			buf_put(&b);
			return 0;
		}
		struct buf nb;
		int e = block_read(fs, v, &nb);
		buf_put(&b);
		if (e)
			return e;
		b = nb;
		table = v;
		slot = (u32 *)b.data + path[d + 1];
		goal = path[d + 1] ? slot[-1] + 1 : v + 1;
	}
}

// ---- pages of files ---------------------------------------------------------------------

static int transfer(struct mapping *m, struct page **pg, int n, bool write)
{
	struct inode *i = m->inode;
	struct ext2 *fs = FS(i);
	struct bio *b = NULL;
	u32 per_page = PAGE_SIZE / fs->bs;
	u64 next = 0;
	int err = 0;
	for (int k = 0; k < n; k++) {
		struct page *p = pg[k];
		p->inuse = 1;                             // ours, until everything is on its way
		p->flags &= ~PG_ERROR;
		if (write && i->size < (p->index + 1) << PAGE_SHIFT && i->size > p->index << PAGE_SHIFT) {
			u32 used = i->size & (PAGE_SIZE - 1);     // a program may have written behind the end through mmap
			memset((u8 *)page_virt(p) + used, 0, PAGE_SIZE - used);
		}
		for (u32 q = 0; q < per_page; q++) {
			u32 blk;
			u64 off = (p->index * per_page + q) * fs->bs;
			int e = err ? err : off >= ALIGN_UP(i->size, (u64)fs->bs) && write ? (blk = 0, 0) : bmap(i, p->index * per_page + q, false, &blk);
			if (e) {
				err = e;
				p->flags |= PG_ERROR;
				break;
			}
			if (!blk) {
				if (!write)
					memset((u8 *)page_virt(p) + q * fs->bs, 0, fs->bs);
				continue;
			}
			u64 sector = (u64)blk * (fs->bs / 512), phys = page_to_phys(p) + q * fs->bs;
			bool same_page = b && b->npages && b->pages[b->npages - 1] == p;
			if (b && (sector != next || (!same_page && b->npages == BIO_SEGS) || !bio_add(b, phys, fs->bs))) {
				bio_submit(b);
				b = NULL;
			}
			if (!b) {
				b = bio_new(fs->bdev, write ? BIO_WRITE : BIO_READ, sector);
				if (!b) {
					err = -ENOMEM;
					p->flags |= PG_ERROR;
					break;
				}
				b->end = bio_pages_done;
				bio_add(b, phys, fs->bs);
				same_page = false;
			}
			if (!same_page) {
				b->pages[b->npages++] = p;
				p->inuse++;
			}
			next = sector + fs->bs / 512;
		}
	}
	if (b)
		bio_submit(b);
	for (int k = 0; k < n; k++)
		if (--pg[k]->inuse == 0)
			pc_end_io(pg[k], pg[k]->flags & PG_ERROR ? (err ? err : -EIO) : 0, write);
	return 0;                                         // every page has its answer already
}

static int ext2_readpages(struct mapping *m, struct page **pg, int n) { return transfer(m, pg, n, false); }
static int ext2_writepages(struct mapping *m, struct page **pg, int n) { return transfer(m, pg, n, true); }

static int ext2_make_room(struct mapping *m, u64 from, u64 to)
{
	struct inode *i = m->inode;
	struct ext2 *fs = FS(i);
	u32 blk;
	if (i->sb->flags & MS_RDONLY)
		return -EROFS;
	if (to / fs->bs > 0xfffffffeull)
		return -EFBIG;
	int e = 0;
	begin(fs);
	for (u64 q = from / fs->bs; !e && q * fs->bs < to; q++)
		e = bmap(i, q, true, &blk);
	end(fs);
	return e;
}
static void ext2_begin(struct mapping *m) { begin(FS(m->inode)); }
static void ext2_end(struct mapping *m) { end(FS(m->inode)); }
static const struct mapping_ops ext2_map_ops = { .read = ext2_readpages, .write = ext2_writepages, .make_room = ext2_make_room, .begin = ext2_begin, .end = ext2_end };

// ---- cutting off ------------------------------------------------------------------------

// frees everything from position "from" (counted inside this branch) on; true: the branch is empty now
static bool cut(struct inode *i, u32 *slot, int level, u64 from)
{
	struct ext2 *fs = FS(i);
	if (!*slot)
		return true;
	if (level) {
		u64 span = 1;
		for (int k = 1; k < level; k++)
			span *= fs->per_block;
		struct buf b;
		if (block_read(fs, *slot, &b))
			return false;
		u32 *t = b.data;
		bool empty = true, changed = false;
		for (u32 k = 0; k < fs->per_block; k++) {
			u64 start = k * span;
			u32 old = t[k];
			if (start + span <= from || !old) {
				empty = empty && !old;
				continue;
			}
			if (!cut(i, &t[k], level - 1, from > start ? from - start : 0))
				empty = false;
			changed = changed || old != t[k];
		}
		if (changed && !empty)
			mark(fs, &b, *slot);
		buf_put(&b);
		if (!empty)
			return false;
	}
	free_block_nr(i, *slot);
	*slot = 0;
	return true;
}

static void free_from(struct inode *i, u64 size)
{
	struct ext2 *fs = FS(i);
	u64 first = DIV_UP(size, fs->bs), p = fs->per_block, base = 12;
	if (i->fs_flags & FL_EXTENTS)
		return;
	for (u64 k = first; k < 12; k++)
		cut(i, &i->block[k], 0, 0);
	u64 span = p;
	for (int l = 1; l <= 3; l++, span *= p) {
		if (first < base + span)
			cut(i, &i->block[11 + l], l, first > base ? first - base : 0);
		base += span;
	}
	inode_dirty(i);
}

static int ext2_truncate(struct inode *i, u64 size)
{
	if (i->sb->flags & MS_RDONLY || i->fs_flags & FL_EXTENTS)
		return -EROFS;
	if (i->fs_flags & (FL_IMMUTABLE | FL_APPEND))
		return -EPERM;
	u64 per = FS(i)->per_block;
	if (size / FS(i)->bs > MIN(12 + per + per * per + per * per * per, 0xfffffffeull))
		return -EFBIG;
	if (size < i->size) {
		u64 old = i->size;
		i->size = size;
		mapping_truncate(&i->map, size);
		if (size & (FS(i)->bs - 1)) {             // what follows the new end in its block must not come back
			struct page *p = pc_get(&i->map, size >> PAGE_SHIFT, false);
			if (IS_ERR(p)) {
				i->size = old;
				return PTR_ERR(p);
			}
			u32 at = size & (PAGE_SIZE - 1);
			memset((u8 *)page_virt(p) + at, 0, PAGE_SIZE - at);
			pc_dirty(p);
			page_put(p);
		}
		begin(FS(i));
		free_from(i, size);
		inode_dirty(i);
		end(FS(i));
	}
	i->size = size;
	inode_dirty(i);
	return 0;
}

// ---- inodes -----------------------------------------------------------------------------

static u32 inode_blk(struct ext2 *fs, u32 ino)
{
	return fs->g[(ino - 1) / fs->s.inodes_per_group].inode_table + (u64)((ino - 1) % fs->s.inodes_per_group) * fs->ino_size / fs->bs;
}

static int inode_block(struct ext2 *fs, u32 ino, struct buf *b)
{
	u32 g = (ino - 1) / fs->s.inodes_per_group, k = (ino - 1) % fs->s.inodes_per_group;
	return buf_read(fs->bdev, (u64)fs->g[g].inode_table * fs->bs + (u64)k * fs->ino_size, fs->ino_size, b);
}

static u32 extra_time(struct time t) { return t.nsec << 2 | (t.sec >> 32 & 3); }
static struct time load_time(u32 s, u32 x, bool has) { return (struct time){ (i64)(i32)s + (has ? (u64)(x & 3) << 32 : 0), has ? x >> 2 : 0 }; }

static int ext2_write_inode(struct inode *i)
{
	struct ext2 *fs = FS(i);
	struct buf b;
	begin(fs);
	int e = inode_block(fs, i->ino, &b);
	if (e) {
		end(fs);
		return e;
	}
	struct ext2_inode *d = b.data;
	d->dtime = list_empty(&i->orphan) ? 0 : orphan_next(i);
	d->mode = i->mode;
	d->uid = i->uid;
	d->uid_high = i->uid >> 16;
	d->gid = i->gid;
	d->gid_high = i->gid >> 16;
	d->links = i->nlink;
	d->size = i->size;
	if (S_ISREG(i->mode)) {
		d->size_high = i->size >> 32;
		if (i->size >> 31 && !(fs->s.ro_compat & RO_LARGE)) {
			fs->s.ro_compat |= RO_LARGE;
			fs->s_dirty = true;
		}
	}
	d->atime = i->atime.sec;
	d->mtime = i->mtime.sec;
	d->ctime = i->ctime.sec;
	d->blocks = i->blocks;
	d->flags = i->fs_flags;
	memcpy(d->block, i->block, 60);
	if (fs->ino_size > 128 && d->extra >= 28) {
		d->atime_x = extra_time(i->atime);
		d->mtime_x = extra_time(i->mtime);
		d->ctime_x = extra_time(i->ctime);
		d->crtime = i->btime.sec;
		d->crtime_x = extra_time(i->btime);
	}
	mark(fs, &b, inode_blk(fs, i->ino));
	buf_put(&b);
	end(fs);
	return 0;
}

static void set_ops(struct inode *i)
{
	i->map.ops = &ext2_map_ops;
	switch (i->mode & S_IFMT) {
	case S_IFDIR: i->ops = &ext2_dir_ops; break;
	case S_IFREG: i->ops = &ext2_file_ops; i->fops = &ext2_fops; break;
	case S_IFLNK: i->ops = &ext2_link_ops; break;
	case S_IFCHR: case S_IFBLK: {
		extern const struct file_ops blockdev_fops, *char_ops_of(u32 rdev);
		i->ops = &ext2_file_ops;
		i->rdev = i->block[0] ? MKDEV(i->block[0] >> 8 & 0xfff, i->block[0] & 0xff) : MKDEV(i->block[1] >> 8 & 0xfff, (i->block[1] & 0xff) | (i->block[1] >> 12 & 0xfff00));
		i->fops = S_ISCHR(i->mode) ? char_ops_of(i->rdev) : &blockdev_fops;
		break;
	}
	default: i->ops = &ext2_file_ops;
	}
}

static struct inode *iget_any(struct super *sb, u32 ino, bool orphan, u32 *next)
{
	struct ext2 *fs = sb->priv;
	struct inode *i = inode_find(sb, ino);
	if (i) {
		// another thread may still be reading it from the disk
		mutex_lock(&i->lock);
		mutex_unlock(&i->lock);
		if (i->mode)
			return i;
		inode_put(i);
		return ERR_PTR(-EIO);
	}
	if (ino < 1 || ino > fs->s.inodes)
		return ERR_PTR(damaged(sb, "an inode number is impossible", ino));
	i = inode_new(sb, ino);
	if (!i)
		return ERR_PTR(-ENOMEM);
	mutex_lock(&i->lock);
	struct buf b;
	int e = inode_block(fs, ino, &b);
	if (!e) {
		struct ext2_inode *d = b.data;
		bool x = fs->ino_size > 128 && d->extra >= 28;
		if (orphan)
			*next = d->dtime;
		if ((!d->links && !orphan) || !d->mode)
			e = damaged(sb, "a name leads to an inode that is not in use", ino);
		else {
			i->mode = d->mode;
			i->uid = d->uid | d->uid_high << 16;
			i->gid = d->gid | d->gid_high << 16;
			i->nlink = d->links;
			i->size = d->size | (S_ISREG(d->mode) ? (u64)d->size_high << 32 : 0);
			i->blocks = d->blocks;
			i->fs_flags = d->flags;
			i->atime = load_time(d->atime, d->atime_x, x);
			i->mtime = load_time(d->mtime, d->mtime_x, x);
			i->ctime = load_time(d->ctime, d->ctime_x, x);
			i->btime = x ? load_time(d->crtime, d->crtime_x, x) : i->ctime;
			memcpy(i->block, d->block, 60);
			set_ops(i);
		}
		buf_put(&b);
	}
	mutex_unlock(&i->lock);
	if (e) {
		i->mode = 0;
		i->map.ops = NULL;
		i->fleeting = true;
		list_del(&i->hash);
		inode_put(i);
		return ERR_PTR(e);
	}
	return i;
}

static struct inode *iget(struct super *sb, u32 ino) { return iget_any(sb, ino, false, NULL); }

static bool short_link(struct inode *i) { return S_ISLNK(i->mode) && i->size < 60 && !(i->blocks && !(i->fs_flags & FL_EXTENTS) && i->size >= 60); }

static void ext2_delete_inode(struct inode *i)
{
	struct ext2 *fs = FS(i);
	bool isdir = S_ISDIR(i->mode);
	if (!i->mode || i->sb->flags & MS_RDONLY)
		return;
	begin(fs);
	orphan_del(i);
	if (!short_link(i) && (S_ISREG(i->mode) || isdir || S_ISLNK(i->mode)))
		free_from(i, 0);
	struct buf b;
	if (!inode_block(fs, i->ino, &b)) {
		struct ext2_inode *d = b.data;
		i->size = 0;
		if (!S_ISCHR(i->mode) && !S_ISBLK(i->mode))
			memset(i->block, 0, 60);
		d->links = 0;
		d->dtime = wall_ns() / NSEC;
		d->size = d->size_high = d->blocks = 0;
		memset(d->block, 0, 60);
		mark(fs, &b, inode_blk(fs, i->ino));
		buf_put(&b);
	}
	free_inode_nr(fs, i->ino, isdir);
	end(fs);
}

static struct inode *ext2_new(struct inode *dir, u32 mode)
{
	struct ext2 *fs = FS(dir);
	u32 ino;
	int e = alloc_inode(dir, S_ISDIR(mode), &ino);
	if (e)
		return ERR_PTR(e);
	struct inode *i = inode_new(dir->sb, ino);
	struct buf b;
	if (!i || inode_block(fs, ino, &b)) {
		free_inode_nr(fs, ino, S_ISDIR(mode));
		if (i) {
			i->mode = 0;
			inode_put(i);
		}
		return ERR_PTR(-ENOMEM);
	}
	struct ext2_inode *d = b.data;
	u32 gen = d->generation + 1;
	memset(d, 0, fs->ino_size);
	d->generation = gen;
	if (fs->ino_size > 128)
		d->extra = 32;
	mark(fs, &b, inode_blk(fs, ino));
	buf_put(&b);
	i->mode = mode;
	i->uid = cur_proc()->cred.fsuid;
	i->gid = cur_proc()->cred.fsgid;
	if (dir->mode & S_ISGID) {
		i->gid = dir->gid;
		if (S_ISDIR(mode))
			i->mode |= S_ISGID;
	}
	return i;
}

// ---- directories ------------------------------------------------------------------------

static u8 file_type(u32 mode)
{
	static const u8 t[16] = { [1] = 5, [2] = 3, [4] = 2, [6] = 4, [8] = 1, [10] = 7, [12] = 6 };
	return t[mode >> 12 & 15];
}
static u32 rec_len(u32 name) { return ALIGN_UP(8 + name, 4u); }

struct slot { struct page *page; struct ext2_dirent *d, *prev; };

// Goes through the entries. fn returns true to stop there; the page then stays held.
static int each_entry(struct inode *dir, u64 from, bool (*fn)(struct ext2_dirent *d, u32 rec, void *arg), void *arg, struct slot *s)
{
	struct ext2 *fs = FS(dir);
	for (u64 at = from; at < dir->size;) {
		struct page *p = pc_get(&dir->map, at >> PAGE_SHIFT, false);
		if (IS_ERR(p))
			return PTR_ERR(p);
		u8 *base = page_virt(p);
		if (at + PAGE_SIZE < dir->size && !(at & (PAGE_SIZE - 1)))
			pc_readahead(&dir->map, (at >> PAGE_SHIFT) + 1, 4, DIV_UP(dir->size, PAGE_SIZE));
		struct ext2_dirent *prev = NULL;
		u64 page_end = MIN(ALIGN_DOWN(at, PAGE_SIZE) + PAGE_SIZE, dir->size);
		while (at < page_end) {
			struct ext2_dirent *d = (void *)(base + (at & (PAGE_SIZE - 1)));
			u32 left = fs->bs - (at & (fs->bs - 1));
			if (d->len < 8 || d->len > left || d->len & 3 || (d->ino && rec_len(d->name_len) > d->len)) {
				page_put(p);
				return damaged(dir->sb, "a directory is damaged", dir->ino);
			}
			if (left == fs->bs)
				prev = NULL;
			if (fn(d, d->len, arg)) {
				s->page = p;
				s->d = d;
				s->prev = prev;
				return 1;
			}
			prev = d;
			at += d->len;
		}
		page_put(p);
	}
	return 0;
}

struct want { const char *name; u32 len, need; };
static bool is_name(struct ext2_dirent *d, u32 rec, void *arg)
{
	struct want *w = arg;
	(void)rec;
	return d->ino && d->name_len == w->len && !memcmp(d->name, w->name, w->len);
}
static bool has_room(struct ext2_dirent *d, u32 rec, void *arg)
{
	struct want *w = arg;
	return rec - (d->ino ? rec_len(d->name_len) : 0) >= w->need;
}

static int find_name(struct inode *dir, const char *name, int len, struct slot *s)
{
	struct want w = { name, len, 0 };
	int e = each_entry(dir, 0, is_name, &w, s);
	return e < 0 ? e : e ? 0 : -ENOENT;
}

static struct inode *ext2_lookup(struct inode *dir, const char *name, int len)
{
	struct slot s;
	int e = find_name(dir, name, len, &s);
	if (e)
		return ERR_PTR(e);
	u32 ino = s.d->ino;
	page_put(s.page);
	return iget(dir->sb, ino);
}

static void touch_dir(struct inode *dir)
{
	dir->mtime = dir->ctime = time_now();
	dir->fs_flags &= ~FL_INDEX;                       // a hashed index would be out of date now
	inode_dirty(dir);
}

static int add_name(struct inode *dir, const char *name, int len, u32 ino, u32 mode)
{
	struct ext2 *fs = FS(dir);
	struct want w = { name, len, rec_len(len) };
	struct slot s;
	if (dir->fs_flags & FL_EXTENTS)
		return -EROFS;
	int e = each_entry(dir, 0, has_room, &w, &s);
	if (e < 0)
		return e;
	struct ext2_dirent *d;
	if (!e) {                                         // no gap is big enough: one block more
		u64 at = dir->size;
		if (at + fs->bs > 1ull << 31)
			return -ENOSPC;
		struct page *p = pc_get(&dir->map, at >> PAGE_SHIFT, !(at & (PAGE_SIZE - 1)));
		if (IS_ERR(p))
			return PTR_ERR(p);
		u32 blk;
		e = bmap(dir, at / fs->bs, true, &blk);
		if (e) {
			page_put(p);
			return e;
		}
		d = (void *)((u8 *)page_virt(p) + (at & (PAGE_SIZE - 1)));
		memset(d, 0, fs->bs);
		d->len = fs->bs;
		dir->size = at + fs->bs;
		s.page = p;
	} else {
		d = s.d;
		if (d->ino) {
			struct ext2_dirent *n = (void *)((u8 *)d + rec_len(d->name_len));
			n->len = d->len - rec_len(d->name_len);
			d->len = rec_len(d->name_len);
			d = n;
		}
	}
	d->name_len = len;
	d->type = fs->s.incompat & INCOMPAT_FILETYPE ? file_type(mode) : 0;
	memcpy(d->name, name, len);
	d->ino = ino;
	mark_dir(dir, s.page, d);
	page_put(s.page);
	touch_dir(dir);
	return 0;
}

static int remove_name(struct inode *dir, const char *name, int len)
{
	struct slot s;
	if (dir->fs_flags & FL_EXTENTS)
		return -EROFS;
	int e = find_name(dir, name, len, &s);
	if (e)
		return e;
	if (s.prev)
		s.prev->len += s.d->len;
	s.d->ino = 0;
	mark_dir(dir, s.page, s.d);
	page_put(s.page);
	touch_dir(dir);
	return 0;
}

static struct inode *do_create(struct inode *dir, const char *name, int len, u32 mode, u32 rdev)
{
	bool isdir = S_ISDIR(mode);
	if (dir->sb->flags & MS_RDONLY)
		return ERR_PTR(-EROFS);
	if (isdir && dir->nlink >= 32000)
		return ERR_PTR(-EMLINK);
	struct inode *i = ext2_new(dir, mode);
	if (IS_ERR(i))
		return i;
	int e = 0;
	if (S_ISCHR(mode) || S_ISBLK(mode)) {
		if (MAJOR(rdev) < 256 && MINOR(rdev) < 256)
			i->block[0] = MAJOR(rdev) << 8 | MINOR(rdev);
		else
			i->block[1] = (MINOR(rdev) & 0xff) | MAJOR(rdev) << 8 | (MINOR(rdev) & ~0xffu) << 12;
	}
	set_ops(i);
	if (isdir) {
		e = add_name(i, ".", 1, i->ino, S_IFDIR);
		if (!e)
			e = add_name(i, "..", 2, dir->ino, S_IFDIR);
		i->nlink = 2;
	}
	if (!e) {
		inode_dirty(i);
		inode_sync(i);                            // the inode first, then the name that leads to it
		e = add_name(dir, name, len, i->ino, mode);
	}
	if (e) {
		i->nlink = 0;
		inode_put(i);
		return ERR_PTR(e);
	}
	if (isdir) {
		dir->nlink++;
		inode_dirty(dir);
	}
	return i;
}

static int do_symlink(struct inode *dir, const char *name, int len, const char *target, struct inode **out)
{
	size_t n = strlen(target);
	if (dir->sb->flags & MS_RDONLY)
		return -EROFS;
	if (n >= FS(dir)->bs)
		return -ENAMETOOLONG;
	struct inode *i = ext2_new(dir, S_IFLNK | 0777);
	if (IS_ERR(i))
		return PTR_ERR(i);
	set_ops(i);
	int e = 0;
	i->size = n;
	if (n < 60) {
		memcpy(i->block, target, n);
	} else {
		struct page *p = pc_get(&i->map, 0, true);
		e = IS_ERR(p) ? PTR_ERR(p) : ext2_make_room(&i->map, 0, n);
		if (!IS_ERR(p)) {
			memcpy(page_virt(p), target, n);
			if (!e)
				pc_dirty(p);
			page_put(p);
		}
	}
	if (!e) {
		inode_dirty(i);
		inode_sync(i);
		e = add_name(dir, name, len, i->ino, S_IFLNK);
	}
	if (e) {
		i->nlink = 0;
		inode_put(i);
		return e;
	}
	*out = i;
	return 0;
}

static ssize_t ext2_readlink(struct inode *i, char *buf, size_t n)
{
	n = MIN(n, i->size);
	if (short_link(i)) {
		memcpy(buf, i->block, n);
		return n;
	}
	return kernel_read(i, 0, buf, n);
}

static int do_link(struct inode *dir, const char *name, int len, struct inode *i)
{
	if (i->nlink >= 32000)
		return -EMLINK;
	i->nlink++;
	inode_dirty(i);
	int e = add_name(dir, name, len, i->ino, i->mode);
	if (e)
		i->nlink--;
	return e;
}

static int do_unlink(struct inode *dir, const char *name, int len, struct inode *i)
{
	if (i->fs_flags & (FL_IMMUTABLE | FL_APPEND))
		return -EPERM;
	int e = remove_name(dir, name, len);
	if (!e) {
		i->nlink--;
		orphan_add(i);
		inode_dirty(i);
	}
	return e;
}

static bool not_dots(struct ext2_dirent *d, u32 rec, void *arg)
{
	(void)rec, (void)arg;
	return d->ino && !(d->name_len == 1 && d->name[0] == '.') && !(d->name_len == 2 && d->name[0] == '.' && d->name[1] == '.');
}

static int do_rmdir(struct inode *dir, const char *name, int len, struct inode *i)
{
	struct slot s;
	int e = each_entry(i, 0, not_dots, NULL, &s);
	if (e < 0)
		return e;
	if (e) {
		page_put(s.page);
		return -ENOTEMPTY;
	}
	e = remove_name(dir, name, len);
	if (!e) {
		i->nlink = 0;
		orphan_add(i);
		dir->nlink--;
		inode_dirty(i);
		inode_dirty(dir);
	}
	return e;
}

static int do_rename(struct inode *od, const char *on, int ol, struct inode *nd, const char *nn, int nl, struct inode *i, struct inode *old)
{
	bool isdir = S_ISDIR(i->mode);
	struct slot s;
	int e;
	if (isdir && od != nd && nd->nlink >= 32000)
		return -EMLINK;
	if (old) {                                        // put ourselves in its place: there is no moment without the name
		if (S_ISDIR(old->mode)) {
			e = each_entry(old, 0, not_dots, NULL, &s);
			if (e) {
				if (e > 0)
					page_put(s.page);
				return e < 0 ? e : -ENOTEMPTY;
			}
		}
		e = find_name(nd, nn, nl, &s);
		if (e)
			return e;
		s.d->ino = i->ino;
		if (FS(nd)->s.incompat & INCOMPAT_FILETYPE)
			s.d->type = file_type(i->mode);
		mark_dir(nd, s.page, s.d);
		page_put(s.page);
		touch_dir(nd);
		if (S_ISDIR(old->mode)) {
			old->nlink = 0;
			nd->nlink--;
			inode_dirty(nd);
		} else {
			old->nlink--;
		}
		orphan_add(old);
		inode_dirty(old);
	} else {
		e = add_name(nd, nn, nl, i->ino, i->mode);
		if (e)
			return e;
	}
	e = remove_name(od, on, ol);
	if (e)
		return e;
	if (isdir && od != nd) {
		e = find_name(i, "..", 2, &s);
		if (!e) {
			s.d->ino = nd->ino;
			mark_dir(i, s.page, s.d);
			page_put(s.page);
		}
		od->nlink--;
		nd->nlink++;
		inode_dirty(od);
		inode_dirty(nd);
	}
	inode_dirty(i);
	return e;
}

// Each of these is one step for the journal: after a power cut it has happened or it hasn't.
static struct inode *ext2_create(struct inode *dir, const char *name, int len, u32 mode, u32 rdev)
{
	begin(FS(dir));
	struct inode *i = do_create(dir, name, len, mode, rdev);
	end(FS(dir));
	return i;
}
#define STEP(dir, call) ({ struct ext2 *fs_ = FS(dir); begin(fs_); int e_ = (call); end(fs_); e_; })
static int ext2_symlink(struct inode *dir, const char *name, int len, const char *target, struct inode **out) { return STEP(dir, do_symlink(dir, name, len, target, out)); }
static int ext2_link(struct inode *dir, const char *name, int len, struct inode *i) { return STEP(dir, do_link(dir, name, len, i)); }
static int ext2_unlink(struct inode *dir, const char *name, int len, struct inode *i) { return STEP(dir, do_unlink(dir, name, len, i)); }
static int ext2_rmdir(struct inode *dir, const char *name, int len, struct inode *i) { return STEP(dir, do_rmdir(dir, name, len, i)); }
static int ext2_rename(struct inode *od, const char *on, int ol, struct inode *nd, const char *nn, int nl, struct inode *i, struct inode *old)
{
	return STEP(od, do_rename(od, on, ol, nd, nn, nl, i, old));
}

struct emit { dir_emit fn; void *arg; u64 *pos, at; int result; };
static bool emit_one(struct ext2_dirent *d, u32 rec, void *arg)
{
	struct emit *x = arg;
	static const u8 dt[8] = { 0, 8, 4, 2, 6, 1, 12, 10 };
	x->at += rec;
	if (not_dots(d, rec, NULL)) {
		x->result = x->fn(x->arg, d->name, d->name_len, d->ino, dt[d->type & 7], x->at + 2);
		if (x->result)
			return true;
	}
	*x->pos = x->at + 2;
	return false;
}

static int ext2_readdir(struct inode *dir, u64 *pos, dir_emit fn, void *arg)
{
	u64 from = *pos - 2;
	struct ext2 *fs = FS(dir);
	// entries may have been joined since the last call: start at the block and skip what was seen
	u64 at = ALIGN_DOWN(from, (u64)fs->bs);
	while (at < from && at < dir->size) {
		struct page *p = pc_get(&dir->map, at >> PAGE_SHIFT, false);
		if (IS_ERR(p))
			return PTR_ERR(p);
		u32 l = ((struct ext2_dirent *)((u8 *)page_virt(p) + (at & (PAGE_SIZE - 1))))->len;
		page_put(p);
		if (l < 8 || l > fs->bs)
			break;
		at += l;
	}
	struct emit x = { fn, arg, pos, at, 0 };
	struct slot s;
	int e = each_entry(dir, at, emit_one, &x, &s);
	if (e > 0)
		page_put(s.page);
	return e < 0 ? e : x.result;
}

// ---- the file system as a whole ---------------------------------------------------------

static int write_counters(struct ext2 *fs)
{
	struct buf b;
	for (u32 g = 0; g < fs->groups; g++) {
		if (!fs->g_dirty[g])
			continue;
		u64 at = (u64)g * fs->desc_size;
		if (buf_read(fs->bdev, (u64)(fs->s.first_data + 1) * fs->bs + at, sizeof fs->g[g], &b))
			return -EIO;
		fs->g_dirty[g] = false;
		memcpy(b.data, &fs->g[g], sizeof fs->g[g]);
		mark(fs, &b, fs->s.first_data + 1 + at / fs->bs);
		buf_put(&b);
	}
	if (fs->s_dirty) {
		if (buf_read(fs->bdev, 1024, 1024, &b))
			return -EIO;
		fs->s_dirty = false;
		fs->s.wtime = wall_ns() / NSEC;
		memcpy(b.data, &fs->s, sizeof fs->s);
		mark(fs, &b, fs->bs == 1024 ? 1 : 0);
		buf_put(&b);
	}
	return 0;
}

static int ext2_sync(struct super *sb)
{
	struct ext2 *fs = sb->priv;
	return fs->j ? 0 : write_counters(fs);
}

// called by the journal when no operation is under way
static void prepare_commit(struct super *sb)
{
	struct inode *i;
again:
	list_for(i, &sb->inodes, lru) {
		if (i->dirty && i->refs) {
			i->refs++;
			inode_sync(i);
			inode_put(i);
			goto again;
		}
	}
	write_counters(sb->priv);
}

static bool few_blocks(struct super *sb)
{
	struct ext2 *fs = sb->priv;
	return fs->s.free_blocks < fs->j->nheld + 256;
}

static int ext2_commit(struct super *sb)
{
	struct ext2 *fs = sb->priv;
	return fs->j ? jcommit(fs->j) : -EOPNOTSUPP;
}

// Until nothing is left: ending one step can start another, files without a name are deleted then.
static int commit_all(struct super *sb)
{
	struct ext2 *fs = sb->priv;
	int e = 0;
	for (int k = 0; !e && k < 8 && (!k || fs->j->count || sb->inodes_dirty || !list_empty(&fs->j->keep)); k++)
		e = jcommit(fs->j);
	return e;
}

static int open_journal(struct ext2 *fs)
{
	struct inode *ji = iget(fs->sb, fs->s.journal_ino);
	if (IS_ERR(ji))
		return PTR_ERR(ji);
	struct journal *j = kzalloc(sizeof *j);
	u32 len = ji->size / fs->bs;
	if (!j || len < 256 || !(j->map = kmalloc(len * 4))) {
		kfree(j);
		inode_put(ji);
		return -EINVAL;
	}
	*j = (struct journal){ .sb = fs->sb, .bdev = fs->bdev, .ino = ji, .bs = fs->bs, .len = len, .map = j->map, .prepare = prepare_commit, .low = few_blocks };
	int e = 0;
	for (u32 k = 0; !e && k < len; k++) {
		e = bmap(ji, k, false, &j->map[k]);
		if (!e && !j->map[k])
			e = -EUCLEAN;
	}
	if (!e)
		e = journal_open(j);
	if (e) {
		kfree(j->map);
		kfree(j);
		inode_put(ji);
		return e;
	}
	fs->journal = j;
	return 0;
}

static void delete_orphans(struct ext2 *fs)
{
	u32 ino = fs->s.orphan, next = 0, n = 0;
	fs->s.orphan = 0;
	fs->s_dirty = true;
	for (; ino && n < 100000; ino = next, n++) {
		struct inode *i = iget_any(fs->sb, ino, true, &next);
		if (IS_ERR(i))
			break;
		if (!i->nlink)
			inode_dirty(i);
		inode_put(i);                             // nobody else has it: this deletes it
	}
	if (n)
		kprintf("ext2 on %s: %u files that were deleted while they were open are gone now\n", fs->bdev->name, n);
}

static int ext2_remount(struct super *sb, bool writable)
{
	struct ext2 *fs = sb->priv;
	int e;
	if (writable) {
		if (fs->s.compat & COMPAT_JOURNAL) {
			if (!fs->journal && (e = open_journal(fs)))
				return e;
			fs->j = fs->journal;
			sb->journaled = true;
			fs->s.incompat |= INCOMPAT_RECOVER;       // until it is unmounted, look into the journal first
		} else {
			fs->s.state &= ~1;
		}
		fs->s.mounts++;
		fs->s.mtime = wall_ns() / NSEC;
		if ((e = super_now(fs)))
			return e;
		if (fs->j)
			delete_orphans(fs);
		return 0;
	}
	if (fs->j) {
		e = commit_all(sb);
		if (e)
			return e;
		sb->journaled = false;
		fs->j = NULL;
		fs->s.incompat &= ~INCOMPAT_RECOVER;
	} else {
		e = write_counters(fs);
		int e2 = mapping_sync(&fs->bdev->inode->map, true);
		if (e || e2)
			return e ? e : e2;
		if (fs->was_clean && !(fs->s.state & 2))
			fs->s.state |= 1;
	}
	return super_now(fs);
}

static void ext2_unmount(struct super *sb)
{
	struct ext2 *fs = sb->priv;
	if (!(sb->flags & MS_RDONLY) && ext2_remount(sb, false))
		kprintf("ext2 on %s: could not be closed properly\n", sb->bdev->name);
	sb->flags |= MS_RDONLY;
	if (fs->journal) {
		journal_close(fs->journal);
		inode_put(fs->journal->ino);
		kfree(fs->journal->map);
		kfree(fs->journal);
	}
	kfree(fs->g);
	kfree(fs->g_dirty);
	kfree(fs);
}

static int ext2_statfs(struct super *sb, u64 o[8])
{
	struct ext2 *fs = sb->priv;
	o[0] = 0xef53;
	o[1] = fs->bs;
	o[2] = fs->s.blocks - fs->s.first_data - fs->groups * (2 + fs->s.inodes_per_group * fs->ino_size / fs->bs);
	o[3] = fs->s.free_blocks;
	o[4] = fs->s.free_blocks > fs->s.reserved ? fs->s.free_blocks - fs->s.reserved : 0;
	o[5] = fs->s.inodes;
	o[6] = fs->s.free_inodes;
	o[7] = NAME_MAX;
	return 0;
}

static int ext2_mount(struct super *sb, const char *opts);
static const struct inode_ops ext2_dir_ops = {
	.lookup = ext2_lookup, .create = ext2_create, .symlink = ext2_symlink, .link = ext2_link, .unlink = ext2_unlink,
	.rmdir = ext2_rmdir, .rename = ext2_rename, .readdir = ext2_readdir,
};
static const struct inode_ops ext2_file_ops = { .truncate = ext2_truncate };
static const struct inode_ops ext2_link_ops = { .readlink = ext2_readlink };
static const struct super_ops ext2_super_ops = {
	.sync = ext2_sync, .commit = ext2_commit, .remount = ext2_remount, .write_inode = ext2_write_inode, .delete_inode = ext2_delete_inode, .unmount = ext2_unmount, .statfs = ext2_statfs,
};

static int ext2_mount(struct super *sb, const char *opts)
{
	struct ext2 *fs = kzalloc(sizeof *fs);
	struct buf b;
	int e;
	(void)opts;
	if (!fs)
		return -ENOMEM;
	fs->sb = sb;
	fs->bdev = sb->bdev;
	mutex_init(&fs->alloc);
	list_init(&fs->orphans);
start:
	if ((e = buf_read(sb->bdev, 1024, 1024, &b)))
		goto fail;
	memcpy(&fs->s, b.data, sizeof fs->s);
	buf_put(&b);
	struct ext2_super *s = &fs->s;
	e = -EINVAL;
	if (s->magic != 0xef53 || s->log_block > 2 || !s->blocks_per_group || !s->inodes_per_group || s->blocks <= s->first_data)
		goto fail;
	u32 incompat = s->rev ? s->incompat : 0, ro = s->rev ? s->ro_compat : 0;
	if (incompat & ~(INCOMPAT_FILETYPE | INCOMPAT_RECOVER | INCOMPAT_EXTENTS | INCOMPAT_64BIT | INCOMPAT_FLEX_BG)) {
		kprintf("ext2 on %s: uses features this kernel doesn't know (%x)\n", sb->bdev->name, incompat);
		goto fail;
	}
	bool ext4 = incompat & ~(INCOMPAT_FILETYPE | INCOMPAT_RECOVER) || ro & ~(RO_SPARSE | RO_LARGE);
	if (ext4 && !(sb->flags & MS_RDONLY)) {
		kprintf("ext2 on %s: this is a newer ext4 file system, so it can only be read\n", sb->bdev->name);
		sb->flags |= MS_RDONLY;
	}
	fs->bs = 1024 << s->log_block;
	fs->per_block = fs->bs / 4;
	fs->ino_size = s->rev ? s->inode_size : 128;
	if (!s->rev)
		s->first_ino = 11;
	fs->desc_size = incompat & INCOMPAT_64BIT && s->desc_size >= 32 ? s->desc_size : 32;
	fs->groups = DIV_UP(s->blocks - s->first_data, s->blocks_per_group);
	if (fs->ino_size < 128 || fs->ino_size > fs->bs || (u64)s->blocks * fs->bs > sb->bdev->sectors * 512 || fs->groups > 1 << 20) {
		kprintf("ext2 on %s: the file system is bigger than the disk, or damaged\n", sb->bdev->name);
		goto fail;
	}
	e = -ENOMEM;
	kfree(fs->g);
	kfree(fs->g_dirty);
	fs->g = kmalloc(fs->groups * sizeof *fs->g);
	fs->g_dirty = kzalloc(fs->groups);
	if (!fs->g || !fs->g_dirty)
		goto fail;
	for (u32 g = 0; g < fs->groups; g++) {
		if ((e = buf_read(sb->bdev, (u64)(s->first_data + 1) * fs->bs + (u64)g * fs->desc_size, sizeof fs->g[g], &b)))
			goto fail;
		memcpy(&fs->g[g], b.data, sizeof fs->g[g]);
		buf_put(&b);
		if (fs->g[g].block_bitmap >= s->blocks || fs->g[g].inode_bitmap >= s->blocks || fs->g[g].inode_table >= s->blocks) {
			e = -EUCLEAN;
			kprintf("ext2 on %s: a group descriptor is damaged\n", sb->bdev->name);
			goto fail;
		}
	}
	sb->priv = fs;
	sb->ops = &ext2_super_ops;
	if (incompat & INCOMPAT_RECOVER && !ext4 && !sb->bdev->read_only) {      // the last one to use it didn't get to the end
		e = open_journal(fs);
		if (e) {
			kprintf("ext2 on %s: the journal can't be read (%d)\n", sb->bdev->name, e);
			goto fail;
		}
		e = journal_replay(fs->journal);
		if (e < 0)
			goto fail;
		kprintf("ext2 on %s: was not unmounted properly, %d blocks brought up to date from the journal\n", sb->bdev->name, e);
		// everything read so far may be out of date
		journal_close(fs->journal);
		struct inode *ji = fs->journal->ino;
		kfree(fs->journal->map);
		kfree(fs->journal);
		fs->journal = NULL;
		inode_put(ji);
		blockdev_drop_cache(sb->bdev);
		if ((e = buf_read(sb->bdev, 1024, 1024, &b)))
			goto fail;
		memcpy(s, b.data, sizeof *s);
		buf_put(&b);
		s->incompat &= ~INCOMPAT_RECOVER;
		if ((e = super_now(fs)))
			goto fail;
		goto start;
	}
	fs->was_clean = s->state & 1;
	if (!fs->was_clean && !(sb->flags & MS_RDONLY))
		kprintf("ext2 on %s: was not unmounted properly, it should be checked\n", sb->bdev->name);
	struct inode *r = iget(sb, 2);
	if (IS_ERR(r)) {
		e = PTR_ERR(r);
		goto fail;
	}
	sb->root = dentry_alone(r, "/");
	if (!sb->root || !S_ISDIR(r->mode)) {
		e = -ENOMEM;
		goto fail;
	}
	sb->root->unhashed = false;
	if (!(sb->flags & MS_RDONLY) && (e = ext2_remount(sb, true))) {
		kprintf("ext2 on %s: can't be written (%d)\n", sb->bdev->name, e);
		sb->flags |= MS_RDONLY;
	}
	kdebug("ext2 on %s: %u MB, %u MB free, %u byte blocks%s\n", sb->bdev->name, (u32)((u64)s->blocks * fs->bs >> 20),
	       (u32)((u64)s->free_blocks * fs->bs >> 20), fs->bs, sb->flags & MS_RDONLY ? ", read only" : fs->j ? ", with journal" : "");
	return 0;
fail:
	kfree(fs->g);
	kfree(fs->g_dirty);
	kfree(fs);
	return e;
}

struct blockdev *ext2_find_uuid(const u8 *uuid)
{
	static const u8 none[16];
	if (!memcmp(uuid, none, 16))
		return NULL;
	for (struct blockdev *d = blockdevs; d; d = d->next) {
		struct buf b;
		if (d->sectors < 8 || buf_read(d, 1024, 1024, &b))
			continue;
		struct ext2_super *s = b.data;
		bool same = s->magic == 0xef53 && !memcmp(s->uuid, uuid, 16);
		buf_put(&b);
		if (same)
			return d;
	}
	return NULL;
}

static struct fs_type ext2_type = { .name = "ext2", .needs_disk = true, .mount = ext2_mount };
static struct fs_type ext3_type = { .name = "ext3", .needs_disk = true, .mount = ext2_mount };
static struct fs_type ext4_type = { .name = "ext4", .needs_disk = true, .mount = ext2_mount };
void ext2_init(void)
{
	fs_register(&ext4_type);
	fs_register(&ext3_type);
	fs_register(&ext2_type);
}
