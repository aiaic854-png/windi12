// Which thread runs on which processor, sleeping, and timers.
//
// Every thread collects "virtual time": the time it ran, divided by its weight. The one with
// the least goes next, so everybody gets a share that fits their priority and a thread that
// mostly sleeps (somebody typing) is served at once. Real-time threads come before all that.
#include "mm.h"
#include "sched.h"

#define SLICE (6 * MSEC)
#define CREDIT (6 * MSEC)                                 // advantage of a thread that has slept

static struct list runq = LIST_INIT(runq);
static int runnable;
static u64 min_vtime;
static struct thread *corpse;                             // ended on this very stack a moment ago
static struct list timers = LIST_INIT(timers);
struct list all_threads = LIST_INIT(all_threads);
static struct thread boot_thread;
struct proc kernel_proc;

static const u32 weights[40] = {
	88761, 71755, 56483, 46273, 36291, 29154, 23254, 18705, 14949, 11916, 9548, 7620, 6100, 4904, 3906, 3121, 2501, 1991, 1586, 1277,
	1024, 820, 655, 526, 423, 335, 272, 215, 172, 137, 110, 87, 70, 56, 45, 36, 29, 23, 18, 15,
};
static u32 weight(struct thread *t) { return t->policy == 5 ? 3 : weights[t->nice + 20]; }

// ---- timers -----------------------------------------------------------------------------

static void program_timer(struct cpu *c)
{
	u64 when = now_ns() + NSEC;
	if (!list_empty(&timers))
		when = MIN(when, list_first(&timers, struct timer, node)->when);
	if (c->cur != c->idle)
		when = MIN(when, now_ns() + SLICE);
	when = MAX(when, now_ns() + 100000);              // a timer that wants to go off all the time must not get all the time
	c->timer_at = when;
	lapic_timer(when);
}

void timer_start(struct timer *t, u64 when)
{
	struct timer *at;
	if (t->active)
		timer_stop(t);
	t->when = when;
	t->active = true;
	list_for(at, &timers, node)
		if (at->when > when)
			break;
	list_add_tail(&at->node, &t->node);
	struct cpu *c = this_cpu();
	if (when < c->timer_at)                           // one processor that comes back in time is enough
		program_timer(c);
}

void timer_stop(struct timer *t)
{
	if (t->active)
		list_del(&t->node);
	t->active = false;
}

static void account(struct thread *t, u64 now)
{
	u64 d = now - t->ran_at;
	t->ran_at = now;
	t->slice_used += d;
	t->vtime += d * 1024 / weight(t);
}

void sched_timer(void)
{
	struct cpu *c = this_cpu();
	u64 now = now_ns();
	while (!list_empty(&timers)) {
		struct timer *t = list_first(&timers, struct timer, node);
		if (t->when > now)
			break;
		timer_stop(t);
		t->fn(t);
	}
	struct thread *t = c->cur;
	if (t != c->idle) {
		account(t, now);
		if (runnable && t->slice_used >= SLICE * 9 / 10 && t->policy != 1)
			c->need_resched = true;
	}
	program_timer(c);
}

// ---- the queue --------------------------------------------------------------------------

static bool allowed(struct thread *t, struct cpu *c) { return t->affinity >> c->id & 1; }

static bool before(struct thread *a, struct thread *b)
{
	return a->rt_prio != b->rt_prio ? a->rt_prio > b->rt_prio : a->vtime < b->vtime;
}

static void find_processor(struct thread *t)
{
	struct cpu *me = this_cpu(), *best = NULL;
	if (cpus[t->cpu].idle_wait && allowed(t, &cpus[t->cpu]))      // its old data may still be cached there
		best = &cpus[t->cpu];
	for (int i = 0; i < cpu_count && !best; i++)
		if (cpus[i].online && cpus[i].idle_wait && allowed(t, &cpus[i]))
			best = &cpus[i];
	if (best) {
		best->idle_wait = false;
		if (best != me)
			send_wake(best);
		return;
	}
	for (int i = 0; i < cpu_count; i++) {             // nobody idle: replace whoever has had the most
		struct cpu *c = &cpus[i];
		if (!c->online || !allowed(t, c) || c->need_resched)
			continue;
		if (c->cur == c->idle) {
			best = c;
			break;
		}
		if (!best || before(best->cur, c->cur))
			best = c;
	}
	if (!best || (best->cur != best->idle && t->rt_prio <= best->cur->rt_prio &&
	              (best->cur->rt_prio || t->vtime + 2 * MSEC >= best->cur->vtime)))
		return;
	best->need_resched = true;
	if (best != me)
		send_wake(best);
}

static void enqueue(struct thread *t)
{
	ASSERT(!t->on_queue);
	t->state = T_RUNNABLE;
	t->on_queue = true;
	list_add_tail(&runq, &t->run);
	runnable++;
}

static struct thread *pick(struct cpu *c)
{
	struct thread *t, *best = NULL;
	list_for(t, &runq, run)
		if (allowed(t, c) && (!best || before(t, best)))
			best = t;
	return best;
}

void wake_thread(struct thread *t, int max_state)
{
	if (t->state != T_SLEEPING && t->state != T_WAITING && t->state != T_STOPPED)
		return;
	if (t->state == T_WAITING && max_state == T_SLEEPING)
		return;
	if (t->state == T_STOPPED && max_state != T_STOPPED)
		return;
	if (t->vtime + CREDIT < min_vtime)
		t->vtime = min_vtime - MIN(min_vtime, CREDIT);
	enqueue(t);
	find_processor(t);
}

static void bury(void)
{
	struct thread *t = corpse;
	corpse = NULL;
	if (!t)
		return;
	if (t->kstack)
		vunmap_pages(t->kstack, KSTACK_SIZE);
	kfree(t->fpu);
	if (t != &boot_thread)
		kfree(t);
}

void schedule(void)
{
	struct cpu *c = this_cpu();
	struct thread *prev = c->cur, *next;
	u64 now = now_ns();
	ASSERT(c->locked && !prev->in_irq);
	prev->stime += now - prev->stamp;                 // only while running, not while waiting
	prev->stamp = now;
	if (prev != c->idle) {
		account(prev, now);
		if (prev->state == T_RUNNING)
			enqueue(prev);
	} else {
		c->idle_ns += now - prev->ran_at;
	}
	next = pick(c);
	if (next) {
		list_del(&next->run);
		next->on_queue = false;
		runnable--;
		if (next->vtime > min_vtime && !next->rt_prio)
			min_vtime = next->vtime;
	} else {
		next = c->idle;
	}
	c->need_resched = false;
	next->state = T_RUNNING;
	next->cpu = c->id;
	next->ran_at = next->stamp = now;
	next->slice_used = 0;
	if (next == prev) {
		program_timer(c);
		return;
	}
	next->switches++;
	if (prev->fpu && prev->state != T_DEAD)
		fpu_save(prev->fpu);
	struct mm *mm = next->proc ? next->proc->mm : NULL;
	if (mm != c->mm) {
		c->mm = mm;
		write_cr3(mm ? mm->cr3 : kernel_cr3);
	}
	c->cur = next;
	set_kernel_stack(next->kstack_top);
	if (next->fpu) {
		fpu_restore(next->fpu);
		load_user_segments(next->fsbase, next->gsbase);
	}
	program_timer(c);
	if (prev->state == T_DEAD)
		corpse = prev;
	switch_stacks(&prev->rsp, next->rsp);
	bury();                                           // running again, maybe on another processor
}

void thread_main(void (*fn)(void *), void *arg)
{
	bury();
	fn(arg);
	thread_exit(0);
}

// ---- sleeping ---------------------------------------------------------------------------

static void sleep_over(struct timer *t) { wake_thread(container_of(t, struct thread, sleep_timer), T_WAITING); }

void sleep_until(int state, u64 until)
{
	struct thread *t = current_thread();
	t->state = state;
	if (until) {
		t->sleep_timer.fn = sleep_over;
		timer_start(&t->sleep_timer, until);
	}
	schedule();
	timer_stop(&t->sleep_timer);
}

void sleep_ms(u64 ms) { sleep_until(T_WAITING, now_ns() + ms * MSEC); }

void waiter_add(struct waitq *q, struct waiter *w)
{
	if (w->exclusive)
		list_add_tail(&q->waiters, &w->node);
	else
		list_add(&q->waiters, &w->node);
}

void waiter_del(struct waiter *w) { list_del(&w->node); }

static void wake(struct waitq *q, bool all)
{
	struct waiter *w, *tmp;
	list_for_safe(w, tmp, &q->waiters, node) {
		w->woken = true;
		bool last = w->exclusive && !all;
		if (w->fn)
			w->fn(w);
		else
			wake_thread(w->thread, T_WAITING);
		if (last)
			break;
	}
}
void wake_up(struct waitq *q) { wake(q, false); }
void wake_all(struct waitq *q) { wake(q, true); }

void mutex_lock(struct mutex *m)
{
	struct thread *t = current_thread();
	if (m->owner) {
		ASSERT(m->owner != t);
		struct waiter w = { .thread = t, .exclusive = true };
		waiter_add(&m->wait, &w);
		while (m->owner != t)
			sleep_until(T_WAITING, 0);
		waiter_del(&w);
	} else {
		m->owner = t;
	}
	t->mutexes++;
}

void mutex_unlock(struct mutex *m)
{
	ASSERT(m->owner == current_thread());
	current_thread()->mutexes--;
	if (list_empty(&m->wait.waiters)) {
		m->owner = NULL;
		return;
	}
	struct waiter *w = list_first(&m->wait.waiters, struct waiter, node);
	m->owner = w->thread;                             // handed over, so nobody can starve
	list_del(&w->node);
	wake_thread(w->thread, T_WAITING);
}

// ---- priorities and statistics ----------------------------------------------------------

void sched_nice(struct thread *t, int nice) { t->nice = MAX(-20, MIN(19, nice)); }

void sched_affinity(struct thread *t, u64 mask)
{
	t->affinity = mask;
	if (t->state == T_RUNNING && !allowed(t, &cpus[t->cpu])) {
		cpus[t->cpu].need_resched = true;
		if (t->cpu != (int)this_cpu()->id)
			send_wake(&cpus[t->cpu]);
	}
}

static u64 load[3];
static struct timer load_timer;

static void load_tick(struct timer *t)
{
	static const u32 keep[3] = { 1884, 2014, 2037 };       // of 2048, every 5 seconds: 1, 5 and 15 minutes
	u64 n = runnable;
	for (int i = 0; i < cpu_count; i++)
		n += cpus[i].cur != cpus[i].idle;
	for (int i = 0; i < 3; i++)
		load[i] = (load[i] * keep[i] + (n << 16) * (2048 - keep[i])) / 2048;
	timer_start(t, now_ns() + 5 * NSEC);
}

void load_average(u64 out[3]) { memcpy(out, load, sizeof load); }

// ---- start ------------------------------------------------------------------------------

struct thread *idle_thread(int cpu)
{
	struct thread *t = kzalloc(sizeof *t);
	ASSERT(t);
	snprintf(t->name, sizeof t->name, "idle/%d", cpu);
	t->kstack = vmap_pages(KSTACK_SIZE);
	ASSERT(t->kstack);
	t->kstack_top = (u64)t->kstack + KSTACK_SIZE;
	t->cpu = cpu;
	t->nice = 19;
	t->state = T_RUNNING;
	t->affinity = 1ull << cpu;
	t->kernel_only = true;
	return t;
}

static void idle_loop(void)
{
	struct cpu *c = this_cpu();
	for (;;) {
		if (runnable && pick(c)) {
			schedule();
			continue;
		}
		c->idle_wait = true;
		c->need_resched = false;
		program_timer(c);
		kunlock();
		__asm__ volatile("sti; hlt; cli" : : : "memory");
		klock();
		c->idle_wait = false;
	}
}

void sched_start_cpu(void)
{
	struct cpu *c = this_cpu();
	c->cur = c->idle;
	c->idle->ran_at = now_ns();
	set_kernel_stack(c->idle->kstack_top);
	idle_loop();
	__builtin_unreachable();
}

static void idle_first(void *arg)
{
	(void)arg;
	idle_loop();
}

// Makes the code that is running right now (kmain) a thread like any other.
void sched_init(void)
{
	struct cpu *c = this_cpu();
	struct proc *k = &kernel_proc;
	strlcpy(k->comm, "kernel", sizeof k->comm);
	k->refs = 1;
	list_init(&k->threads);
	list_init(&k->children);
	list_init(&k->sig.queue);
	waitq_init(&k->child_wait);
	c->idle = idle_thread(0);
	u64 *sp = (u64 *)c->idle->kstack_top - 2;
	*--sp = (u64)thread_entry;
	*--sp = 0, *--sp = 0;                             // rbp rbx
	*--sp = (u64)idle_first, *--sp = 0;               // r12 r13
	*--sp = 0, *--sp = 0;
	c->idle->rsp = (u64)sp;

	struct thread *t = &boot_thread;
	strlcpy(t->name, "start-up", sizeof t->name);
	t->proc = k;
	t->affinity = ~0ull;
	t->state = T_RUNNING;
	t->kernel_only = true;
	t->ran_at = now_ns();
	list_init(&t->sig.queue);
	list_add_tail(&k->threads, &t->in_proc);
	list_init(&t->in_hash);
	list_add_tail(&all_threads, &t->all);
	k->nthreads = 1;
	extern u8 boot_stack_top[];
	t->kstack_top = (u64)boot_stack_top;
	c->cur = t;
	set_kernel_stack(t->kstack_top);
	load_timer.fn = load_tick;
	timer_start(&load_timer, now_ns() + 5 * NSEC);
	program_timer(c);
}
