#include "journal.h"

#define MAGIC 0xc03b3998u
enum { J_DESC = 1, J_COMMIT, J_SUPER1, J_SUPER2, J_REVOKE };
enum { TAG_ESCAPE = 1, TAG_SAME_UUID = 2, TAG_LAST = 8 };

struct jhead { u32 magic, type, seq; };                   // everything in the journal is big endian
struct jsuper { struct jhead h; u32 bs, maxlen, first, seq, start, err, compat, incompat, ro_compat; u8 uuid[16]; };
struct jtag { u32 blk; u16 sum, flags; };

struct entry { struct list node, hash; struct page *page; u32 at, blk; };
struct kept { struct list node; struct inode *ino; };
struct run { struct list node; u32 from, n; };

static u32 be(u32 v) { return __builtin_bswap32(v); }
static u16 be16(u16 v) { return __builtin_bswap16(v); }

// ---- writing many blocks at once --------------------------------------------------------

struct batch { struct blockdev *d; struct bio *b; u64 next; int left, err; struct waitq wait; };

static void batch_end(struct bio *b)
{
	struct batch *x = b->priv;
	if (b->status)
		x->err = b->status;
	x->left--;
	wake_all(&x->wait);
	kfree(b);
}

static void batch_send(struct batch *x)
{
	if (x->b) {
		x->left++;
		bio_submit(x->b);
		x->b = NULL;
	}
}

static void batch_add(struct batch *x, int op, u64 sector, u64 phys, u32 len)
{
	if (x->b && (sector != x->next || !bio_add(x->b, phys, len)))
		batch_send(x);
	else if (x->b) {
		x->next = sector + len / 512;
		return;
	}
	x->b = bio_new(x->d, op, sector);
	if (!x->b) {
		x->err = -ENOMEM;
		return;
	}
	x->b->end = batch_end;
	x->b->priv = x;
	bio_add(x->b, phys, len);
	x->next = sector + len / 512;
}

static int batch_wait(struct batch *x)
{
	batch_send(x);
	wait_event(&x->wait, !x->left);
	return x->err;
}
#define BATCH(j) { .d = (j)->bdev, .wait = WAITQ_INIT(x.wait) }

static u64 sector_of(struct journal *j, u32 blk) { return (u64)blk * (j->bs / 512); }

static int put_super(struct journal *j, u32 start, bool flush)
{
	struct page *p = page_alloc(0, GFP_ZERO);
	if (!p)
		return -ENOMEM;
	struct jsuper *s = page_virt(p);
	int e = blockdev_rw(j->bdev, BIO_READ, sector_of(j, j->map[0]), s, j->bs);
	if (!e) {
		s->seq = be(j->seq);
		s->start = be(start);
		e = blockdev_rw(j->bdev, BIO_WRITE, sector_of(j, j->map[0]), s, j->bs);
	}
	page_put(p);
	return e ? e : flush ? blockdev_flush(j->bdev) : 0;
}

// ---- the gate ---------------------------------------------------------------------------
// A commit needs a moment in which no operation is half done.

static int handles;
static bool committing;
static struct waitq gate = WAITQ_INIT(gate);
static struct journal *journals;

void jbegin(void)
{
	struct thread *t = current_thread();
	if (t->jdepth++)
		return;
	for (;;) {
		struct journal *full = NULL;
		for (struct journal *j = journals; j && !full; j = j->next)
			if (j->count > (int)(j->len - j->first) / 4 || (j->nheld && j->low(j->sb)))
				full = j;
		if (!full)
			break;
		t->jdepth = 0;
		int e = jcommit(full);
		t->jdepth = 1;
		if (e)
			break;
	}
	wait_event(&gate, !committing);
	handles++;
}

void jend(void)
{
	struct thread *t = current_thread();
	ASSERT(t->jdepth > 0);
	if (--t->jdepth)
		return;
	if (!--handles)
		wake_all(&gate);
}

// ---- what has changed -------------------------------------------------------------------

static struct entry *find(struct journal *j, u32 blk)
{
	struct entry *e;
	list_for(e, &j->hash[blk & 63], hash)
		if (e->blk == blk)
			return e;
	return NULL;
}

void jdirty(struct journal *j, struct page *p, u32 at, u32 blk)
{
	struct entry *e = find(j, blk);
	ASSERT(current_thread()->jdepth);
	if (e && e->page == p)
		return;
	if (!e) {
		e = kmalloc(sizeof *e);
		if (!e)
			panic("no memory for the journal");   // going on would damage the file system
		e->blk = blk;
		list_add_tail(&j->entries, &e->node);
		list_add(&j->hash[blk & 63], &e->hash);
		j->count++;
	} else {
		page_put(e->page);
	}
	e->page = p;
	e->at = at;
	page_get(p);
}

static void drop(struct journal *j, struct entry *e)
{
	list_del(&e->node);
	list_del(&e->hash);
	page_put(e->page);
	kfree(e);
	j->count--;
}

void jkeep(struct journal *j, struct inode *i)
{
	if (i->in_journal)
		return;
	struct kept *k = kmalloc(sizeof *k);
	if (!k)
		panic("no memory for the journal");
	i->in_journal = true;
	inode_get(i);
	k->ino = i;
	list_add_tail(&j->keep, &k->node);
}

void jfree(struct journal *j, u32 blk)
{
	struct entry *e = find(j, blk);
	if (e)
		drop(j, e);
	struct run *r;
	j->nheld++;
	list_for(r, &j->held, node) {                     // files are freed in order, so this mostly hits at once
		if (r->from + r->n == blk) {
			r->n++;
			return;
		}
		if (r->from == blk + 1) {
			r->from--;
			r->n++;
			return;
		}
	}
	r = kmalloc(sizeof *r);
	if (!r)
		panic("no memory for the journal");
	r->from = blk;
	r->n = 1;
	list_add(&j->held, &r->node);
}

bool jheld(struct journal *j, u32 blk)
{
	struct run *r;
	if (j->nheld)
		list_for(r, &j->held, node)
			if (blk >= r->from && blk - r->from < r->n)
				return true;
	return false;
}

// ---- commit -----------------------------------------------------------------------------

static int write_log(struct journal *j, u32 *end)
{
	struct batch x = BATCH(j);
	struct list pages, *n = j->entries.next;          // pages: ours, given back at the end
	// The commit before this one must stay complete until this one is: should the super block
	// of the journal not have arrived yet, the next start repeats the old one.
	u32 size = (j->len - j->first) / 2, at = j->first + (j->half ? size : 0), limit = at + size;
	u32 per = 1 + (j->bs - sizeof(struct jhead) - 24) / 8;
	int err = put_super(j, at, false);
	j->half = !j->half;
	list_init(&pages);
	while (!err && n != &j->entries) {
		struct page *desc = page_alloc(0, GFP_ZERO);      // says where the blocks after it belong
		struct list *group = n;
		if (!desc) {
			err = -ENOMEM;
			break;
		}
		list_add(&pages, &desc->lru);
		struct jhead *h = page_virt(desc);
		*h = (struct jhead){ be(MAGIC), be(J_DESC), be(j->seq) };
		u8 *w = (u8 *)(h + 1);
		u32 k = 0;
		for (; k < per && n != &j->entries; k++, n = n->next) {
			struct entry *e = list_entry(n, struct entry, node);
			bool escape = *(u32 *)((u8 *)page_virt(e->page) + e->at) == be(MAGIC);
			bool last = k + 1 == per || n->next == &j->entries;
			struct jtag tag = { be(e->blk), 0, be16((k ? TAG_SAME_UUID : 0) | (escape ? TAG_ESCAPE : 0) | (last ? TAG_LAST : 0)) };
			memcpy(w, &tag, sizeof tag);
			w += sizeof tag;
			if (!k) {
				memcpy(w, j->uuid, 16);
				w += 16;
			}
		}
		if (at + k + 2 > limit) {
			err = -ENOSPC;
			break;
		}
		batch_add(&x, BIO_WRITE, sector_of(j, j->map[at++]), page_to_phys(desc), j->bs);
		for (; k; k--, group = group->next) {
			struct entry *e = list_entry(group, struct entry, node);
			u8 *data = (u8 *)page_virt(e->page) + e->at;
			u64 phys = page_to_phys(e->page) + e->at;
			if (*(u32 *)data == be(MAGIC)) {  // must not look like a part of the journal
				struct page *c = page_alloc(0, 0);
				if (!c) {
					err = -ENOMEM;
					break;
				}
				list_add(&pages, &c->lru);
				memcpy(page_virt(c), data, j->bs);
				*(u32 *)page_virt(c) = 0;
				phys = page_to_phys(c);
			}
			batch_add(&x, BIO_WRITE, sector_of(j, j->map[at++]), phys, j->bs);
		}
	}
	int e2 = batch_wait(&x);
	while (!list_empty(&pages)) {
		struct page *p = list_first(&pages, struct page, lru);
		list_del(&p->lru);
		page_put(p);
	}
	*end = at;
	return err ? err : e2;
}

static int write_places(struct journal *j)
{
	struct batch x = BATCH(j);
	struct entry *e;
	list_for(e, &j->entries, node)
		batch_add(&x, BIO_WRITE, sector_of(j, e->blk), page_to_phys(e->page) + e->at, j->bs);
	return batch_wait(&x);
}

static int write_commit(struct journal *j, u32 at)
{
	struct page *p = page_alloc(0, GFP_ZERO);
	if (!p)
		return -ENOMEM;
	struct jhead *h = page_virt(p);
	*h = (struct jhead){ be(MAGIC), be(J_COMMIT), be(j->seq) };
	u64 now = wall_ns(), sec = __builtin_bswap64(now / NSEC);
	u32 ns = be(now % NSEC);
	memcpy((u8 *)h + 48, &sec, 8);
	memcpy((u8 *)h + 56, &ns, 4);
	int e = blockdev_rw(j->bdev, BIO_WRITE, sector_of(j, j->map[at]), h, j->bs);
	page_put(p);
	return e;
}

// The changes are in their places, or they never will be. The inodes are only collected in
// "keep": letting them go may delete files, and that is an operation of its own.
static void forget_all(struct journal *j, struct list *keep)
{
	list_init(keep);
	while (!list_empty(&j->entries))
		drop(j, list_first(&j->entries, struct entry, node));
	while (!list_empty(&j->held)) {
		struct run *r = list_first(&j->held, struct run, node);
		list_del(&r->node);
		kfree(r);
	}
	j->nheld = 0;
	while (!list_empty(&j->keep)) {
		struct kept *k = list_first(&j->keep, struct kept, node);
		list_del(&k->node);
		list_add_tail(keep, &k->node);
		k->ino->in_journal = false;
	}
}

static void let_go(struct list *keep)
{
	while (!list_empty(keep)) {
		struct kept *k = list_first(keep, struct kept, node);
		list_del(&k->node);
		inode_put(k->ino);
		kfree(k);
	}
}

// Afterwards everything that was done before the call is on the disk for good.
int jcommit(struct journal *j)
{
	struct thread *t = current_thread();
	struct kept *k;
	ASSERT(!t->jdepth);
	j->busy++;
	u64 enough = j->begun + 1;                        // a commit that begins from now on contains all we want
	wait_event(&gate, !committing || j->finished >= enough);
	if (j->finished >= enough) {                      // somebody else did it while we waited
		j->busy--;
		return j->result;
	}
	committing = true;
	wait_event(&gate, !handles);
	j->begun++;
	t->jdepth = 1;                                    // what we call may pass the gate

	// contents of files first: the structure must never point to blocks with old garbage
	int err = 0, e;
	if (j->sb->flags & MS_RDONLY) {                   // damage was found: better nothing than half of something
		err = -EROFS;
		goto forget;
	}
	list_for(k, &j->keep, node)
		if (S_ISREG(k->ino->mode) || S_ISLNK(k->ino->mode)) {
			e = mapping_sync(&k->ino->map, true);
			err = err ? err : e;
		}
	j->prepare(j->sb);
	if (j->count) {
		u32 end = 0;
		e = write_log(j, &end);
		if (!e)
			e = blockdev_flush(j->bdev);
		if (!e)
			e = write_commit(j, end);         // from here on it counts
		if (!e)
			e = blockdev_flush(j->bdev);
		if (!e)
			e = write_places(j);
		if (!e)
			e = blockdev_flush(j->bdev);
		j->seq++;
		// The journal is empty again. If the power fails before that is certain, the same
		// blocks are written to the same places once more. That's harmless, as long as the
		// next commit doesn't overwrite this one: see write_log.
		if (!e)
			e = put_super(j, 0, false);
		if (e) {
			kprintf("journal on %s: can't be written (%d), the file system is only read from now on\n", j->bdev->name, e);
			j->sb->flags |= MS_RDONLY;
			err = e;
		}
		j->commits++;
	}
forget:;
	struct list keep;
	forget_all(j, &keep);
	t->jdepth = 0;
	committing = false;
	j->finished = j->begun;
	j->result = err;
	wake_all(&gate);
	let_go(&keep);
	j->busy--;
	return err;
}

// ---- after a crash ----------------------------------------------------------------------

static bool log_read(struct journal *j, u32 at, void *buf)
{
	return !blockdev_rw(j->bdev, BIO_READ, sector_of(j, j->map[at]), buf, j->bs);
}
static u32 next_at(struct journal *j, u32 at) { return at + 1 >= j->len ? j->first : at + 1; }

struct revoked { struct list node; u32 blk, seq; };

// Three rounds, as Linux does it: find the end, collect blocks that must not be brought back,
// bring back the rest.
int journal_replay(struct journal *j)
{
	struct page *pd = page_alloc(0, 0), *pb = page_alloc(0, 0);
	int done = 0, err = pd && pb ? 0 : -ENOMEM;
	struct list rev = LIST_INIT(rev);
	u32 end = 0;
	if (err)
		return err;
	struct jsuper *s = page_virt(pd);
	if (!log_read(j, 0, s)) {
		page_put(pd);
		page_put(pb);
		return -EIO;
	}
	u32 start = be(s->start), seq0 = be(s->seq);
	if (!start) {
		page_put(pd);
		page_put(pb);
		return 0;
	}
	for (int round = 0; round < 3 && !err; round++) {
		u32 at = start, seq = seq0;
		for (u32 steps = 0; steps < j->len && (!round || seq != end); steps++) {
			struct jhead *h = page_virt(pd);
			if (!log_read(j, at, h) || h->magic != be(MAGIC) || h->seq != be(seq))
				break;
			at = next_at(j, at);
			if (h->type == be(J_COMMIT)) {
				seq++;
				continue;
			}
			if (h->type == be(J_REVOKE)) {
				u32 n = MIN(be(*(u32 *)(h + 1)), j->bs);
				for (u32 o = 16; round == 1 && o + 4 <= n; o += 4) {
					struct revoked *r = kmalloc(sizeof *r);
					if (!r)
						break;
					*r = (struct revoked){ .blk = be(*(u32 *)((u8 *)h + o)), .seq = seq };
					list_add(&rev, &r->node);
				}
				continue;
			}
			if (h->type != be(J_DESC))
				break;
			u8 *w = (u8 *)(h + 1);
			for (bool last = false; !last && w + 8 <= (u8 *)h + j->bs; at = next_at(j, at)) {
				struct jtag tag;
				memcpy(&tag, w, sizeof tag);
				u16 fl = be16(tag.flags);
				w += sizeof tag + (fl & TAG_SAME_UUID ? 0 : 16);
				last = fl & TAG_LAST;
				if (round < 2)
					continue;
				u32 blk = be(tag.blk);
				bool skip = false;
				struct revoked *r;
				list_for(r, &rev, node)
					skip = skip || (r->blk == blk && (i32)(r->seq - seq) >= 0);
				if (skip)
					continue;
				u8 *data = page_virt(pb);
				if (!log_read(j, at, data)) {
					err = -EIO;
					break;
				}
				if (fl & TAG_ESCAPE)
					*(u32 *)data = be(MAGIC);
				err = blockdev_rw(j->bdev, BIO_WRITE, sector_of(j, blk), data, j->bs);
				if (err)
					break;
				done++;
			}
		}
		if (!round)
			end = seq;                        // only complete transactions count
	}
	while (!list_empty(&rev)) {
		struct revoked *r = list_first(&rev, struct revoked, node);
		list_del(&r->node);
		kfree(r);
	}
	page_put(pd);
	page_put(pb);
	if (!err)
		err = blockdev_flush(j->bdev);
	j->seq = end + 1;
	if (!err)
		err = put_super(j, 0, true);
	return err ? err : done;
}

// ---- opening ----------------------------------------------------------------------------

static void every_5_seconds(void *arg)
{
	(void)arg;
	for (u64 round = 1;; round++) {
		sleep_ms(5000);
		struct journal *j = journals;
		while (j) {                               // the list may be another one after each commit
			if (j->round != round && (j->count || !list_empty(&j->keep) || (j->sb->inodes_dirty && !(j->sb->flags & MS_RDONLY)))) {
				j->round = round;
				jcommit(j);
				j = journals;
			} else {
				j = j->next;
			}
		}
	}
}

int journal_open(struct journal *j)
{
	struct page *p = page_alloc(0, 0);
	if (!p)
		return -ENOMEM;
	struct jsuper *s = page_virt(p);
	int e = blockdev_rw(j->bdev, BIO_READ, sector_of(j, j->map[0]), s, j->bs);
	if (!e && (s->h.magic != be(MAGIC) || (s->h.type != be(J_SUPER1) && s->h.type != be(J_SUPER2)) || be(s->bs) != j->bs || be(s->maxlen) > j->len))
		e = -EUCLEAN;
	if (!e && s->h.type == be(J_SUPER2) && be(s->incompat) & ~1u)     // checksums, 64 bit ... belong to ext4
		e = -EOPNOTSUPP;
	if (!e) {
		j->len = be(s->maxlen);
		j->first = be(s->first);
		j->seq = be(s->seq);
		memcpy(j->uuid, s->h.type == be(J_SUPER2) ? s->uuid : (u8[16]){ 0 }, 16);
		list_init(&j->entries);
		list_init(&j->keep);
		list_init(&j->held);
		for (int i = 0; i < 64; i++)
			list_init(&j->hash[i]);
		j->next = journals;
		journals = j;
		static bool started;
		if (!started)
			kthread("journal", every_5_seconds, NULL);
		started = true;
	}
	page_put(p);
	return e;
}

void journal_close(struct journal *j)
{
	struct journal **p = &journals;
	while (*p && *p != j)
		p = &(*p)->next;
	if (*p)
		*p = j->next;
	while (j->busy)
		sleep_ms(1);
	struct list keep;
	forget_all(j, &keep);                             // normally there is nothing left
	let_go(&keep);
}
