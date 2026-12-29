// Signals.
#include "fs.h"
#include "mm.h"
#include "sched.h"

#define UNBLOCKABLE (SIGBIT(SIGKILL) | SIGBIT(SIGSTOP))
#define STOPS (SIGBIT(SIGSTOP) | SIGBIT(SIGTSTP) | SIGBIT(SIGTTIN) | SIGBIT(SIGTTOU))
#define IGNORED (SIGBIT(SIGCHLD) | SIGBIT(SIGURG) | SIGBIT(SIGWINCH) | SIGBIT(SIGCONT))

extern struct proc kernel_proc;

bool signal_pending(struct thread *t)
{
	struct proc *p = t->proc;
	if (!p || p == &kernel_proc)
		return false;
	return t->pending_kill || p->stopped || (t->sig.set | p->sig.set) & ~t->blocked;
}

void set_blocked(u64 mask) { current_thread()->blocked = mask & ~UNBLOCKABLE; }

void sigpending_free(struct sigpending *s)
{
	while (s->queue.next && !list_empty(&s->queue)) {
		struct sigqueue *q = list_first(&s->queue, struct sigqueue, node);
		list_del(&q->node);
		kfree(q);
	}
	s->set = 0;
}

static void drop(struct sigpending *s, u64 set)
{
	struct sigqueue *q, *n;
	list_for_safe(q, n, &s->queue, node) {
		if (SIGBIT(q->info.signo) & set) {
			list_del(&q->node);
			kfree(q);
		}
	}
	s->set &= ~set;
}

static void add(struct sigpending *s, int sig, struct siginfo *si)
{
	if (sig < 32 && s->set & SIGBIT(sig))
		return;                                   // the old signals are not counted
	s->set |= SIGBIT(sig);
	struct sigqueue *q = kzalloc(sizeof *q);
	if (!q)
		return;                                   // arrives without details
	if (si)
		q->info = *si;
	q->info.signo = sig;
	list_add_tail(&s->queue, &q->node);
}

static bool ignored(struct proc *p, int sig)
{
	u64 h = p->sighand ? p->sighand->act[sig - 1].handler : 1;
	if (p == init_proc && !h)
		return true;                              // init only gets what it asks for
	return h == 1 || (!h && SIGBIT(sig) & IGNORED);
}

static void proc_continue(struct proc *p)
{
	struct thread *t;
	if (!p->stopped)
		return;
	p->stopped = false;
	p->stop_report = false;
	p->cont_report = true;
	list_for(t, &p->threads, in_proc)
		wake_thread(t, T_STOPPED);
	wake_all(&p->parent->child_wait);
}

static void prepare(struct proc *p, int sig)
{
	struct thread *t;
	if (sig == SIGCONT) {
		drop(&p->sig, STOPS);
		list_for(t, &p->threads, in_proc)
			drop(&t->sig, STOPS);
		proc_continue(p);
	} else if (SIGBIT(sig) & STOPS) {
		drop(&p->sig, SIGBIT(SIGCONT));
		list_for(t, &p->threads, in_proc)
			drop(&t->sig, SIGBIT(SIGCONT));
	}
}

static void poke(struct thread *t)
{
	wake_thread(t, T_SLEEPING);
	if (t->state == T_RUNNING && t->cpu != (int)this_cpu()->id)
		send_wake(&cpus[t->cpu]);                 // it is busy in the program: interrupt it
}

static int kill_proc(struct proc *p)
{
	struct thread *t;
	if (p == init_proc)
		return 0;
	if (!p->exiting) {
		p->exiting = true;
		p->exit_status = SIGKILL;
	}
	list_for(t, &p->threads, in_proc) {
		t->pending_kill = true;
		wake_thread(t, t->state == T_STOPPED ? T_STOPPED : T_SLEEPING);
		poke(t);
	}
	return 0;
}

int send_signal(struct proc *p, int sig, struct siginfo *si)
{
	struct thread *t, *best = NULL;
	if (p == &kernel_proc || p->zombie)
		return 0;
	if (sig == SIGKILL)
		return kill_proc(p);
	prepare(p, sig);
	bool wanted = false;                              // blocked signals wait, even ignored ones
	list_for(t, &p->threads, in_proc) {
		if (t->blocked & SIGBIT(sig))
			wanted = true;
		else if (!best || (best->state != T_SLEEPING && t->state == T_SLEEPING))
			best = t;
	}
	if (ignored(p, sig) && !(wanted && !best))
		return 0;
	add(&p->sig, sig, si);
	extern struct waitq signalfd_wait;
	wake_all(&signalfd_wait);
	if (best)
		poke(best);
	return 0;
}

int send_signal_thread(struct thread *t, int sig, struct siginfo *si)
{
	struct proc *p = t->proc;
	if (!p || p == &kernel_proc || p->zombie)
		return -ESRCH;
	if (sig == SIGKILL)
		return kill_proc(p);
	prepare(p, sig);
	if (ignored(p, sig) && !(t->blocked & SIGBIT(sig)))
		return 0;
	add(&t->sig, sig, si);
	extern struct waitq signalfd_wait;
	wake_all(&signalfd_wait);
	if (!(t->blocked & SIGBIT(sig)))
		poke(t);
	return 0;
}

int kill_pgrp(int pgid, int sig, struct siginfo *si)
{
	struct proc *p;
	int n = 0;
	list_for(p, &all_procs, all) {
		if (p->pgid == pgid && !p->zombie) {
			n++;
			if (sig)
				send_signal(p, sig, si);
		}
	}
	return n ? 0 : -ESRCH;
}

// A program did something that can't go on. Blocking or ignoring the signal is no way out.
void signal_fault(struct thread *t, int sig, int code, u64 addr, struct regs *r)
{
	struct siginfo si = { .signo = sig, .code = code };
	struct sigaction *a = &t->proc->sighand->act[sig - 1];
	(void)r;
	si.fault.addr = addr;
	if (a->handler == 1 || t->blocked & SIGBIT(sig)) {
		a->handler = 0;
		t->blocked &= ~SIGBIT(sig);
	}
	if (t->proc == init_proc && !a->handler)
		panic("init crashed: signal %d at %lx (rip %lx)", sig, addr, r->rip);
	add(&t->sig, sig, &si);
}

int dequeue_signal(struct thread *t, u64 mask, struct siginfo *si)
{
	struct sigpending *from[2] = { &t->sig, &t->proc->sig };
	for (int i = 0; i < 2; i++) {
		u64 set = from[i]->set & mask;
		if (!set)
			continue;
		// faults first, then by number
		u64 sync = set & (SIGBIT(SIGSEGV) | SIGBIT(SIGBUS) | SIGBIT(SIGILL) | SIGBIT(SIGFPE) | SIGBIT(SIGTRAP));
		int sig = __builtin_ctzll(sync ? sync : set) + 1;
		struct sigqueue *q, *found = NULL;
		bool more = false;
		list_for(q, &from[i]->queue, node) {
			if (q->info.signo != sig)
				continue;
			if (found) {
				more = true;
				break;
			}
			found = q;
		}
		if (!more)
			from[i]->set &= ~SIGBIT(sig);
		memset(si, 0, sizeof *si);
		si->signo = sig;
		if (found) {
			*si = found->info;
			list_del(&found->node);
			kfree(found);
		}
		return sig;
	}
	return 0;
}

// ---- system calls that were interrupted -------------------------------------------------

void syscall_restart(struct thread *t, struct regs *r, struct sigaction *a)
{
	if (t->syscall_nr < 0)
		return;
	i64 e = -(i64)r->rax;
	t->syscall_nr = -1;
	if (e != ERESTART && e != ERESTART_NOHAND && e != ERESTART_BLOCK)
		return;
	if (a && !(e == ERESTART && a->flags & SA_RESTART)) {
		r->rax = -EINTR;
		return;
	}
	r->rax = r->vec;                                  // do the "syscall" instruction once more
	r->rip -= 2;
}

// ---- running handlers -------------------------------------------------------------------

struct sigcontext {
	u64 r8, r9, r10, r11, r12, r13, r14, r15, rdi, rsi, rbp, rbx, rdx, rax, rcx, rsp, rip, rflags;
	u16 cs, gs, fs, ss;
	u64 err, trapno, oldmask, cr2, fpstate, reserved[8];
};
struct sigframe {
	u64 restorer;
	u64 flags, link, stack_sp;
	int stack_flags, pad;
	u64 stack_size;
	struct sigcontext c;
	u64 mask;
	struct siginfo info;
};

static bool on_alt(struct thread *t, u64 sp) { return t->alt_size && sp > t->alt_sp && sp - t->alt_sp <= t->alt_size; }

static int run_handler(struct thread *t, struct regs *r, int sig, struct siginfo *si, struct sigaction *a)
{
	u64 sp = r->rsp - 128;                            // the red zone belongs to the program
	if (a->flags & SA_ONSTACK && t->alt_size && !on_alt(t, r->rsp))
		sp = t->alt_sp + t->alt_size;
	u32 size = cpu_features.xsave_size;
	u64 fp = ALIGN_DOWN(sp - size - 4, 64), at = ALIGN_DOWN(fp - sizeof(struct sigframe), 16) - 8;
	struct sigframe f = { .restorer = a->restorer, .flags = cpu_features.xsave ? 7 : 6, .stack_sp = t->alt_sp, .stack_size = t->alt_size,
	                      .stack_flags = !t->alt_size ? 2 : on_alt(t, r->rsp), .info = *si };
	f.mask = t->restore_blocked ? t->saved_blocked : t->blocked;
	f.c = (struct sigcontext){ r->r8, r->r9, r->r10, r->r11, r->r12, r->r13, r->r14, r->r15, r->rdi, r->rsi, r->rbp, r->rbx, r->rdx,
	                           r->rax, r->rcx, r->rsp, r->rip, r->rflags, SEL_UCODE, 0, 0, SEL_UDATA, r->err, r->vec < 32 ? r->vec : 0,
	                           f.mask, si->signo == SIGSEGV ? si->fault.addr : 0, fp, { 0 } };
	fpu_save(t->fpu);
	u32 *sw = (u32 *)((u8 *)t->fpu + 464);            // lets programs find the wide registers
	memset(sw, 0, 48);
	if (cpu_features.xsave) {
		sw[0] = 0x46505853;
		sw[1] = size + 4;
		*(u64 *)(sw + 2) = cpu_features.xcr0;
		sw[4] = size;
	}
	u32 magic = 0x46505845;
	if (copy_to_user((void *)fp, t->fpu, size) || copy_to_user((void *)(fp + size), &magic, 4) || copy_to_user((void *)at, &f, sizeof f))
		return -EFAULT;
	t->restore_blocked = false;
	r->rdi = sig;
	r->rsi = at + offsetof(struct sigframe, info);
	r->rdx = at + offsetof(struct sigframe, flags);
	r->rax = 0;
	r->rsp = at;
	r->rip = a->handler;
	r->rflags &= ~(u64)(FLAG_DF | FLAG_TF);
	u64 mask = t->blocked | a->mask;
	if (!(a->flags & SA_NODEFER))
		mask |= SIGBIT(sig);
	set_blocked(mask);
	if (a->flags & SA_RESETHAND)
		a->handler = 0;
	return 0;
}

i64 sys_rt_sigreturn(struct regs *r)
{
	struct thread *t = current_thread();
	struct sigframe f;
	if (copy_from_user(&f, (void *)(r->rsp - 8), sizeof f))
		goto bad;
	struct sigcontext *c = &f.c;
	if (c->fpstate) {
		u8 *a = t->fpu;
		if (copy_from_user(a, (void *)c->fpstate, cpu_features.xsave_size))
			goto bad;
		*(u32 *)(a + 24) &= 0xffbf;               // anything unknown in here would stop the kernel
		if (cpu_features.xsave) {
			u64 *h = (u64 *)(a + 512);
			h[0] &= cpu_features.xcr0;
			memset(h + 1, 0, 56);
		}
	} else {
		fpu_init_state(t->fpu);
	}
	fpu_restore(t->fpu);
	r->r8 = c->r8, r->r9 = c->r9, r->r10 = c->r10, r->r11 = c->r11, r->r12 = c->r12, r->r13 = c->r13, r->r14 = c->r14, r->r15 = c->r15;
	r->rdi = c->rdi, r->rsi = c->rsi, r->rbp = c->rbp, r->rbx = c->rbx, r->rdx = c->rdx, r->rax = c->rax, r->rcx = c->rcx;
	r->rsp = c->rsp, r->rip = c->rip, r->rflags = c->rflags;
	set_blocked(f.mask);
	t->syscall_nr = -1;
	if (f.stack_flags != 1 || true) {
		t->alt_sp = f.stack_sp;
		t->alt_size = f.stack_size;
	}
	return r->rax;
bad:
	signal_fault(t, SIGSEGV, 1, r->rsp, r);
	return 0;
}

static void stop_proc(struct proc *p, int sig)
{
	struct thread *t;
	p->stopped = true;
	p->stop_sig = sig;
	p->stop_report = true;
	p->cont_report = false;
	list_for(t, &p->threads, in_proc)
		if (t != current_thread())
			poke(t);
	struct sigaction *a = &p->parent->sighand->act[SIGCHLD - 1];
	if (!(a->flags & SA_NOCLDSTOP)) {
		struct siginfo si = { .signo = SIGCHLD, .code = 5 };
		si.from.pid = p->pid;
		si.from.uid = p->cred.uid;
		si.from.chld.status = sig;
		send_signal(p->parent, SIGCHLD, &si);
	}
	wake_all(&p->parent->child_wait);
}

void proc_stop_check(struct regs *r)
{
	struct thread *t = current_thread();
	(void)r;
	while (t->proc->stopped && !t->pending_kill) {
		t->state = T_STOPPED;
		schedule();
	}
}

void deliver_signals(struct regs *r)
{
	struct thread *t = current_thread();
	struct proc *p = t->proc;
	struct siginfo si;
	int sig;
	while (!t->pending_kill && !p->stopped && (sig = dequeue_signal(t, ~t->blocked, &si))) {
		struct sigaction *a = &p->sighand->act[sig - 1];
		if (a->handler == 1)
			continue;
		if (a->handler) {
			struct sigaction act = *a;
			syscall_restart(t, r, &act);
			if (run_handler(t, r, sig, &si, a)) {
				kdebug("%s[%d]: no room for a signal handler\n", t->name, t->tid);
				a->handler = 0;
				exit_group(SIGSEGV);
			}
			continue;
		}
		if (SIGBIT(sig) & IGNORED || p == init_proc)
			continue;
		if (SIGBIT(sig) & STOPS) {
			stop_proc(p, sig);
			return;
		}
		if (sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGFPE)
			kdebug("%s[%d] ended by signal %d, address %lx, rip %lx\n", t->name, t->tid, sig, si.fault.addr, r->rip);
		exit_group(sig);
	}
}

// ---- who may do what --------------------------------------------------------------------

bool is_root(void) { return cur_proc()->cred.euid == 0; }

bool may_kill(struct proc *target)
{
	struct cred *me = &cur_proc()->cred, *to = &target->cred;
	return !me->euid || me->euid == to->uid || me->euid == to->suid || me->uid == to->uid || me->uid == to->suid;
}
