// Futexes: the one primitive that locks and conditions in programs are built from.
#include "mm.h"
#include "sched.h"

struct key { u64 a, b; };                                 // private: address space + address, shared: file + position
struct fwaiter { struct list node; struct thread *thread; struct key key; u32 bits; bool woken; };
static struct list table[64];

static struct list *bucket(struct key k)
{
	if (!table[0].next)
		for (int i = 0; i < 64; i++)
			list_init(&table[i]);
	return &table[(k.a >> 4 ^ k.b >> 2 ^ k.b >> 12) & 63];
}

static int get_key(u32 *uaddr, struct key *k)
{
	struct mm *mm = cur_proc()->mm;
	u64 a = (u64)uaddr;
	if (a & 3)
		return -EINVAL;
	struct vma *v = vma_find(mm, a);
	if (!v || v->start > a)
		return -EFAULT;
	if (v->flags & VM_SHARED && v->map)
		*k = (struct key){ (u64)v->map, a - v->start + v->offset };
	else
		*k = (struct key){ (u64)mm, a };
	return 0;
}

static int wake_key(struct key k, int n, u32 bits)
{
	int done = 0;
	struct fwaiter *w, *t;
	list_for_safe(w, t, bucket(k), node) {
		if (done >= n)
			break;
		if (w->key.a == k.a && w->key.b == k.b && w->bits & bits) {
			w->woken = true;
			list_del(&w->node);
			wake_thread(w->thread, T_WAITING);
			done++;
		}
	}
	return done;
}

int futex_wake(u32 *uaddr, int n, u32 bits)
{
	struct key k;
	int e = get_key(uaddr, &k);
	return e ? e : wake_key(k, n, bits);
}

static int futex_wait(u32 *uaddr, u32 val, u64 until, u32 bits)
{
	struct fwaiter w = { .thread = current_thread(), .bits = bits };
	u32 now;
	if (!bits)
		return -EINVAL;
	if (get_user(now, uaddr))                         // may sleep, everything after it does not
		return -EFAULT;
	int e = get_key(uaddr, &w.key);
	if (e)
		return e;
	if (get_user(now, uaddr))
		return -EFAULT;
	if (now != val)
		return -EAGAIN;
	list_add_tail(bucket(w.key), &w.node);
	while (!w.woken) {
		if (signal_pending(w.thread)) {
			e = until ? -ERESTART_BLOCK : -ERESTART;
			break;
		}
		if (until && now_ns() >= until) {
			e = -ETIMEDOUT;
			break;
		}
		sleep_until(T_SLEEPING, until);
	}
	list_del(&w.node);
	return w.woken ? 0 : e;
}

static int futex_requeue(u32 *from, u32 *to, int nwake, int nmove, bool compare, u32 val)
{
	struct key a, b;
	u32 now;
	if (get_user(now, from))
		return -EFAULT;
	int e = get_key(from, &a);
	if (!e)
		e = get_key(to, &b);
	if (e)
		return e;
	if (compare) {
		if (get_user(now, from))
			return -EFAULT;
		if (now != val)
			return -EAGAIN;
	}
	int n = wake_key(a, nwake, ~0u), moved = 0;
	struct fwaiter *w, *t;
	list_for_safe(w, t, bucket(a), node) {
		if (moved >= nmove)
			break;
		if (w->key.a != a.a || w->key.b != a.b)
			continue;
		list_del(&w->node);
		w->key = b;
		list_add_tail(bucket(b), &w->node);
		moved++;
	}
	return n + moved;
}

static int futex_wake_op(u32 *a, u32 *b, int n1, int n2, u32 op)
{
	u32 old, arg = (i32)(op << 8) >> 20, cmp = (i32)(op << 20) >> 20, new;
	if (op >> 28 & 8)
		arg = 1u << (arg & 31);
	if (get_user(old, b))
		return -EFAULT;
	switch (op >> 28 & 7) {
	case 0: new = arg; break;
	case 1: new = old + arg; break;
	case 2: new = old | arg; break;
	case 3: new = old & ~arg; break;
	case 4: new = old ^ arg; break;
	default: return -ENOSYS;
	}
	// other processors run programs while we are here, so this has to be one step
	u32 *phys = NULL;
	u64 *e = pte_walk(cur_proc()->mm->cr3, (u64)b, false);
	if (!e || !(*e & PTE_W)) {
		if (put_user(old, b))
			return -EFAULT;
		e = pte_walk(cur_proc()->mm->cr3, (u64)b, false);
	}
	if (!e || !(*e & PTE_W))
		return -EFAULT;
	phys = (u32 *)((u8 *)phys_to_virt(*e & PTE_ADDR) + ((u64)b & (PAGE_SIZE - 1)));
	if (!__atomic_compare_exchange_n(phys, &old, new, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
		return -ERESTART;                         // changed in between: once more from the start
	int r = futex_wake(a, n1, ~0u);
	i32 o = old, c = cmp;
	bool yes;
	switch (op >> 24 & 15) {
	case 0: yes = o == c; break;
	case 1: yes = o != c; break;
	case 2: yes = o < c; break;
	case 3: yes = o <= c; break;
	case 4: yes = o > c; break;
	case 5: yes = o >= c; break;
	default: return -ENOSYS;
	}
	return r < 0 || !yes ? r : r + futex_wake(b, n2, ~0u);
}

i64 sys_futex(u32 *uaddr, int op, u32 val, u64 timeout, u32 *uaddr2, u32 val3)
{
	u64 until = 0;
	int cmd = op & 127;
	if (timeout && (cmd == 0 || cmd == 9)) {
		struct { i64 s, ns; } ts;
		if (copy_from_user(&ts, (void *)timeout, sizeof ts))
			return -EFAULT;
		if (ts.s < 0 || (u64)ts.ns >= NSEC)
			return -EINVAL;
		u64 t = MIN((u64)ts.s, 1ull << 32) * NSEC + ts.ns, now = now_ns();
		if (cmd == 0)
			until = now + t;
		else if (op & 256)
			until = t > wall_ns() ? now + (t - wall_ns()) : now;
		else
			until = t;
		until = MAX(until, 1ull);
	}
	switch (cmd) {
	case 0: return futex_wait(uaddr, val, until, ~0u);
	case 1: return futex_wake(uaddr, val, ~0u);
	case 3: return futex_requeue(uaddr, uaddr2, val, timeout, false, 0);
	case 4: return futex_requeue(uaddr, uaddr2, val, timeout, true, val3);
	case 5: return futex_wake_op(uaddr, uaddr2, val, timeout, val3);
	case 9: return futex_wait(uaddr, val, until, val3);
	case 10: return futex_wake(uaddr, val, val3);
	}
	return -ENOSYS;
}

// Locks that a thread still holds when it ends are marked, so others don't wait for ever.
void futex_exit(struct thread *t)
{
	struct { u64 next; i64 off; u64 pending; } head;
	if (!t->robust_list || copy_from_user(&head, (void *)t->robust_list, sizeof head))
		return;
	u64 e = head.next, pending = head.pending;
	for (int n = 0; n < 2048 && e && e != t->robust_list; n++) {
		u64 next;
		if (copy_from_user(&next, (void *)(e & ~1ull), 8))
			break;
		for (int pass = 0; pass < 2; pass++) {
			u32 *u = (u32 *)((pass ? pending : e & ~1ull) + head.off), v;
			if (pass && (n || !pending))
				break;
			if (!get_user(v, u) && (v & 0x3fffffff) == (u32)t->tid) {
				put_user((v & 0x80000000) | 0x40000000, u);
				if (v & 0x80000000)
					futex_wake(u, 1, ~0u);
			}
		}
		e = next;
	}
	t->robust_list = 0;
}
