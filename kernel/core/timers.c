// Clocks and timers for programs.
#include "fs.h"
#include "mm.h"
#include "sched.h"

struct ts { i64 s, ns; };
struct its { struct ts every, value; };

static u64 cpu_time(struct proc *p)
{
	struct thread *t;
	u64 n = p->utime + p->stime;
	list_for(t, &p->threads, in_proc)
		n += t->utime + t->stime;
	return n;
}

static i64 clock_now(int c, u64 *out)
{
	switch (c) {
	case 0: case 5: case 11: *out = wall_ns(); return 0;
	case 1: case 4: case 6: case 7: case 9: *out = now_ns(); return 0;
	case 2: *out = cpu_time(cur_proc()); return 0;
	case 3: *out = current_thread()->utime + current_thread()->stime; return 0;
	}
	if (c < 0) {                                      // another process or thread
		int id = ~(c >> 3);
		if (c & 4) {
			struct thread *t = id ? thread_find(id) : current_thread();
			if (!t || t->proc != cur_proc())
				return -EINVAL;
			*out = t->utime + t->stime;
		} else {
			struct proc *p = id ? proc_find(id) : cur_proc();
			if (!p)
				return -EINVAL;
			*out = cpu_time(p);
		}
		return 0;
	}
	return -EINVAL;
}

i64 sys_clock_gettime(int c, struct ts *u)
{
	u64 t = 0;
	i64 e = clock_now(c, &t);
	struct ts r = { t / NSEC, t % NSEC };
	return e ? e : copy_to_user(u, &r, sizeof r);
}

i64 sys_clock_getres(int c, struct ts *u)
{
	u64 t = 0;
	i64 e = clock_now(c, &t);
	struct ts r = { 0, 1 };
	return e ? e : u ? copy_to_user(u, &r, sizeof r) : 0;
}

i64 sys_clock_settime(int c, const struct ts *u)
{
	struct ts t;
	if (c)
		return -EINVAL;
	if (!is_root())
		return -EPERM;
	if (copy_from_user(&t, u, sizeof t))
		return -EFAULT;
	if (t.s < 0 || (u64)t.ns >= NSEC)
		return -EINVAL;
	set_wall_ns((u64)t.s * NSEC + t.ns);
	return 0;
}

static i64 sleep_to(u64 until, bool rel, struct ts *rem)
{
	struct thread *t = current_thread();
	while (now_ns() < until) {
		if (signal_pending(t)) {
			if (!rel)
				return -ERESTART_NOHAND;
			u64 now = now_ns(), left = until > now ? until - now : 0;
			struct ts r = { left / NSEC, left % NSEC };
			if (rem && copy_to_user(rem, &r, sizeof r))
				return -EFAULT;
			t->restart.until = until;
			t->restart.fn = 1;
			t->restart.a = (u64)rem;
			return -ERESTART_BLOCK;
		}
		sleep_until(T_SLEEPING, until);
	}
	return 0;
}

i64 sys_clock_nanosleep(int c, int flags, const struct ts *u, struct ts *rem)
{
	struct ts t;
	if (copy_from_user(&t, u, sizeof t))
		return -EFAULT;
	if (t.s < 0 || (u64)t.ns >= NSEC)
		return -EINVAL;
	u64 n = MIN((u64)t.s, 1ull << 33) * NSEC + t.ns, now = now_ns();
	if (!(flags & 1))
		return sleep_to(now + n, true, rem);
	if (c == 0 || c == 11)
		n = n > wall_ns() ? now + n - wall_ns() : now;
	return sleep_to(n, false, NULL);
}

i64 sys_nanosleep(const struct ts *u, struct ts *rem) { return sys_clock_nanosleep(1, 0, u, rem); }

// after a stop signal, a sleep goes on until the time it was meant to end
i64 sys_restart_syscall(void)
{
	struct thread *t = current_thread();
	if (t->restart.fn != 1)
		return -EINTR;
	return sleep_to(t->restart.until, true, (struct ts *)t->restart.a);
}

// ---- alarm() and setitimer() ------------------------------------------------------------

static void alarm_fire(struct timer *t)
{
	struct proc *p = container_of(t, struct proc, alarm);
	send_signal(p, SIGALRM, NULL);
	if (p->alarm_every)
		timer_start(t, MAX(t->when + p->alarm_every, now_ns() + 1000));
}

static struct its alarm_state(struct proc *p)
{
	u64 now = now_ns(), left = p->alarm.active ? MAX(p->alarm.when, now + 1000) - now : 0;
	return (struct its){ { p->alarm_every / NSEC, p->alarm_every % NSEC }, { left / NSEC, left % NSEC } };
}

static void alarm_set(struct proc *p, u64 value, u64 every)
{
	p->alarm.fn = alarm_fire;
	timer_stop(&p->alarm);
	p->alarm_every = every;
	if (value)
		timer_start(&p->alarm, now_ns() + value);
}

i64 sys_alarm(u32 s)
{
	struct proc *p = cur_proc();
	struct its o = alarm_state(p);
	alarm_set(p, s * NSEC, 0);
	return o.value.s + (o.value.ns > 0);
}

i64 sys_getitimer(int which, struct its *u)
{
	if (which)
		return -EINVAL;
	struct its o = alarm_state(cur_proc());
	o.every.ns /= 1000;
	o.value.ns /= 1000;
	return copy_to_user(u, &o, sizeof o);
}

i64 sys_setitimer(int which, const struct its *un, struct its *uo)
{
	struct its n = { 0 };
	if (which)
		return -EINVAL;
	if (un && copy_from_user(&n, un, sizeof n))
		return -EFAULT;
	if ((u64)n.value.ns >= 1000000 || (u64)n.every.ns >= 1000000 || n.value.s < 0 || n.every.s < 0)
		return -EINVAL;
	if (uo) {
		i64 e = sys_getitimer(0, uo);
		if (e)
			return e;
	}
	alarm_set(cur_proc(), n.value.s * NSEC + n.value.ns * 1000, n.every.s * NSEC + n.every.ns * 1000);
	return 0;
}

// ---- timer_create() ---------------------------------------------------------------------

struct ptimer { struct list node; struct timer t; struct proc *p; int id, clock, how, sig, tid; u64 value, every; int overrun; };

static void ptimer_fire(struct timer *t)
{
	struct ptimer *x = container_of(t, struct ptimer, t);
	if (x->how != 1) {
		struct siginfo si = { .signo = x->sig, .code = -2 };
		si.timer.id = x->id;
		si.timer.value = x->value;
		struct thread *th = x->how == 4 ? thread_find(x->tid) : NULL;
		if (th && th->proc == x->p)
			send_signal_thread(th, x->sig, &si);
		else
			send_signal(x->p, x->sig, &si);
	}
	if (x->every) {
		u64 next = t->when + x->every, now = now_ns();
		x->overrun = next <= now ? (now - next) / x->every + 1 : 0;
		timer_start(t, next + x->overrun * x->every);
	}
}

static struct ptimer *find_timer(int id)
{
	struct ptimer *x;
	list_for(x, &cur_proc()->posix_timers, node)
		if (x->id == id)
			return x;
	return NULL;
}

void posix_timers_free(struct proc *p)
{
	while (!list_empty(&p->posix_timers)) {
		struct ptimer *x = list_first(&p->posix_timers, struct ptimer, node);
		timer_stop(&x->t);
		list_del(&x->node);
		kfree(x);
	}
}

i64 sys_timer_create(int clock, const void *usev, int *uid)
{
	struct { u64 value; int sig, how, tid, pad[11]; } sev = { 0, SIGALRM, 0, 0, { 0 } };
	u64 now;
	if (clock_now(clock, &now))
		return -EINVAL;
	if (usev && copy_from_user(&sev, usev, sizeof sev))
		return -EFAULT;
	if (sev.how != 1 && (sev.sig < 1 || sev.sig > NSIG))
		return -EINVAL;
	struct ptimer *x = kzalloc(sizeof *x);
	if (!x)
		return -EAGAIN;
	while (find_timer(x->id))
		x->id++;
	x->clock = clock;
	x->how = sev.how;
	x->sig = sev.sig;
	x->tid = sev.tid;
	x->value = usev ? sev.value : (u64)x->id;
	x->p = cur_proc();
	x->t.fn = ptimer_fire;
	list_add(&x->p->posix_timers, &x->node);
	return put_user(x->id, uid);
}

static struct its ptimer_state(struct ptimer *x)
{
	u64 now = now_ns(), left = x->t.active ? MAX(x->t.when, now + 1) - now : 0;
	return (struct its){ { x->every / NSEC, x->every % NSEC }, { left / NSEC, left % NSEC } };
}

i64 sys_timer_settime(int id, int flags, const struct its *un, struct its *uo)
{
	struct ptimer *x = find_timer(id);
	struct its n, o;
	if (!x)
		return -EINVAL;
	if (copy_from_user(&n, un, sizeof n))
		return -EFAULT;
	if ((u64)n.value.ns >= NSEC || (u64)n.every.ns >= NSEC || n.value.s < 0)
		return -EINVAL;
	o = ptimer_state(x);
	timer_stop(&x->t);
	x->every = (u64)n.every.s * NSEC + n.every.ns;
	x->overrun = 0;
	u64 v = MIN((u64)n.value.s, 1ull << 33) * NSEC + n.value.ns, now = now_ns();
	if (v) {
		if (!(flags & 1))
			v += now;
		else if (x->clock == 0)
			v = v > wall_ns() ? now + v - wall_ns() : now;
		timer_start(&x->t, v);
	}
	return uo && copy_to_user(uo, &o, sizeof o) ? -EFAULT : 0;
}

i64 sys_timer_gettime(int id, struct its *u)
{
	struct ptimer *x = find_timer(id);
	if (!x)
		return -EINVAL;
	struct its o = ptimer_state(x);
	return copy_to_user(u, &o, sizeof o);
}

i64 sys_timer_getoverrun(int id)
{
	struct ptimer *x = find_timer(id);
	return x ? x->overrun : -EINVAL;
}

i64 sys_timer_delete(int id)
{
	struct ptimer *x = find_timer(id);
	if (!x)
		return -EINVAL;
	timer_stop(&x->t);
	list_del(&x->node);
	kfree(x);
	return 0;
}
