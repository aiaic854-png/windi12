// Processes and threads: starting, ending, waiting for them.
#include "dev.h"
#include "fs.h"
#include "mm.h"
#include "sched.h"

struct list all_procs = LIST_INIT(all_procs);
struct proc *init_proc;
int proc_count;
extern struct proc kernel_proc;

static struct list tids[256];
static int last_tid = 1;                                  // 1 is for init

static struct list *tid_list(int tid)
{
	if (!tids[0].next)
		for (int i = 0; i < 256; i++)
			list_init(&tids[i]);
	return &tids[tid & 255];
}

struct thread *thread_find(int tid)
{
	struct thread *t;
	list_for(t, tid_list(tid), in_hash)
		if (t->tid == tid)
			return t;
	return NULL;
}

struct proc *proc_find(int pid)
{
	struct proc *p;
	list_for(p, &all_procs, all)
		if (p->pid == pid)
			return p;
	return NULL;
}

static bool tid_used(int tid)
{
	struct proc *p;
	if (thread_find(tid))
		return true;
	list_for(p, &all_procs, all)
		if (p->pid == tid || p->pgid == tid || p->sid == tid)
			return true;
	return false;
}

static int new_tid(void)
{
	do
		last_tid = last_tid >= 32767 ? 300 : last_tid + 1;
	while (tid_used(last_tid));
	return last_tid;
}

void thread_become(struct thread *t, int tid)              // exec in a thread that was not the first
{
	struct thread *o = thread_find(tid);
	ASSERT(!o || o == t);
	t->tid = tid;
	list_add(tid_list(tid), &t->in_hash);
}

static struct thread *thread_new(struct proc *p, const char *name, void (*fn)(void *), void *arg)
{
	struct thread *t = kzalloc(sizeof *t);
	if (!t)
		return NULL;
	t->kstack = vmap_pages(KSTACK_SIZE);
	if (!t->kstack) {
		kfree(t);
		return NULL;
	}
	t->kstack_top = (u64)t->kstack + KSTACK_SIZE;
	strlcpy(t->name, name, sizeof t->name);
	t->proc = p;
	t->affinity = ~0ull;
	t->state = T_STOPPED;
	t->stamp = now_ns();
	list_init(&t->sig.queue);
	list_init(&t->in_hash);
	u64 *sp = (u64 *)(t->kstack_top - ALIGN_UP(sizeof(struct regs), 16)) - 2;
	*--sp = (u64)thread_entry;
	*--sp = 0, *--sp = 0;
	*--sp = (u64)fn, *--sp = (u64)arg;
	*--sp = 0, *--sp = 0;
	t->rsp = (u64)sp;
	list_add_tail(&p->threads, &t->in_proc);
	list_add_tail(&all_threads, &t->all);
	p->nthreads++;
	return t;
}

struct thread *kthread(const char *name, void (*fn)(void *), void *arg)
{
	struct thread *t = thread_new(&kernel_proc, name, fn, arg);
	ASSERT(t);
	t->kernel_only = true;
	t->tid = new_tid();
	list_add(tid_list(t->tid), &t->in_hash);
	wake_thread(t, T_STOPPED);
	return t;
}

// ---- starting ---------------------------------------------------------------------------

enum { CLONE_VM = 0x100, CLONE_FS = 0x200, CLONE_FILES = 0x400, CLONE_SIGHAND = 0x800, CLONE_VFORK = 0x4000, CLONE_PARENT = 0x8000,
       CLONE_THREAD = 0x10000, CLONE_NEWNS = 0x20000, CLONE_SETTLS = 0x80000, CLONE_PARENT_SETTID = 0x100000,
       CLONE_CHILD_CLEARTID = 0x200000, CLONE_CHILD_SETTID = 0x1000000, CLONE_NEWANY = 0x7e000000 };
#define CLONE_CLEAR_SIGHAND 0x100000000ull

static void child_first(void *arg)
{
	struct thread *t = current_thread();
	if (arg)
		put_user(t->tid, (u32 *)arg);
	exit_to_user(t->regs);
	kunlock();
	enter_user(t->regs);
}

static struct proc *proc_new(struct proc *old)
{
	struct proc *p = kzalloc(sizeof *p);
	if (!p)
		return NULL;
	p->refs = 1;
	list_init(&p->threads);
	list_init(&p->children);
	list_init(&p->sibling);
	list_init(&p->sig.queue);
	list_init(&p->posix_timers);
	waitq_init(&p->child_wait);
	p->start = now_ns();
	p->dumpable = 1;
	if (old) {
		p->pgid = old->pgid;
		p->sid = old->sid;
		p->tty = old->tty;
		p->cred = old->cred;
		memcpy(p->limits, old->limits, sizeof p->limits);
		p->exe = old->exe ? dget(old->exe) : NULL;
		p->oom_adj = old->oom_adj;
		p->no_new_privs = old->no_new_privs;
		memcpy(p->comm, old->comm, sizeof p->comm);
	}
	return p;
}

void fs_info_put(struct fs_info *f)
{
	if (f && !--f->refs) {
		dput(f->root);
		dput(f->cwd);
		kfree(f);
	}
}

static void sighand_put(struct sighand *s)
{
	if (s && !--s->refs)
		kfree(s);
}

i64 do_clone(struct regs *r, u64 flags, u64 stack, u32 *ptid, u32 *ctid, u64 tls, int exit_signal)
{
	struct thread *me = current_thread(), *t;
	struct proc *old = me->proc, *p = old;
	bool thread = flags & CLONE_THREAD;
	if ((thread && !(flags & CLONE_SIGHAND)) || (flags & CLONE_SIGHAND && !(flags & CLONE_VM)) || flags & CLONE_NEWNS)
		return -EINVAL;
	if (flags & CLONE_NEWANY)
		return -EPERM;                            // name spaces do not exist here
	int mine = 0;
	list_for(t, &all_threads, all)
		mine += t->proc && t->proc != &kernel_proc && t->proc->cred.uid == old->cred.uid;
	if ((u64)mine >= old->limits[RLIMIT_NPROC].cur && old->cred.euid)
		return -EAGAIN;

	if (!thread) {
		p = proc_new(old);
		if (!p)
			return -ENOMEM;
		if (flags & CLONE_VM) {
			p->mm = old->mm;
			p->mm->refs++;
		} else {
			p->mm = mm_fork(old->mm);
		}
		if (flags & CLONE_FS) {
			p->fs = old->fs;
			p->fs->refs++;
		} else if ((p->fs = kmalloc(sizeof *p->fs))) {
			*p->fs = *old->fs;
			p->fs->refs = 1;
			dget(p->fs->root);
			dget(p->fs->cwd);
		}
		if (flags & CLONE_FILES) {
			p->files = old->files;
			p->files->refs++;
		} else {
			p->files = files_fork(old->files);
		}
		if (flags & CLONE_SIGHAND) {
			p->sighand = old->sighand;
			p->sighand->refs++;
		} else if ((p->sighand = kmalloc(sizeof *p->sighand))) {
			*p->sighand = *old->sighand;
			p->sighand->refs = 1;
			for (int i = 0; flags & CLONE_CLEAR_SIGHAND && i < NSIG; i++)
				if (p->sighand->act[i].handler > 1)
					p->sighand->act[i] = (struct sigaction){ 0 };
		}
		if (!p->mm || !p->fs || !p->files || !p->sighand)
			goto fail;
	}
	void *fpu = kmalloc(cpu_features.xsave_size);
	t = fpu ? thread_new(p, me->name, child_first, flags & CLONE_CHILD_SETTID ? ctid : NULL) : NULL;
	if (!t) {
		kfree(fpu);
		if (thread)
			return -ENOMEM;
		goto fail;
	}
	t->fpu = fpu;
	fpu_init_state(fpu);                              // xsave leaves parts of the area alone
	fpu_save(fpu);
	t->regs = (struct regs *)(t->kstack_top - sizeof(struct regs));
	*t->regs = *r;
	t->regs->rax = 0;
	if (stack)
		t->regs->rsp = stack;
	t->fsbase = flags & CLONE_SETTLS ? tls : me->fsbase;
	t->gsbase = me->gsbase;
	t->nice = me->nice;
	t->policy = me->policy;
	t->rt_prio = me->rt_prio;
	t->affinity = me->affinity;
	t->vtime = me->vtime;
	t->blocked = me->blocked;
	if (!thread && !(flags & CLONE_VM)) {             // a new thread or a vfork child has no signal stack yet
		t->alt_sp = me->alt_sp;
		t->alt_size = me->alt_size;
		t->alt_flags = me->alt_flags;
	}
	t->tid = new_tid();
	list_add(tid_list(t->tid), &t->in_hash);
	if (flags & CLONE_CHILD_CLEARTID)
		t->clear_tid = ctid;
	if (!thread) {
		p->pid = t->tid;
		p->leader = t;
		p->exit_signal = exit_signal;
		p->parent = flags & CLONE_PARENT ? old->parent : old;
		list_add_tail(&p->parent->children, &p->sibling);
		list_add_tail(&all_procs, &p->all);
		proc_count++;
	}
	int tid = t->tid;
	if (flags & CLONE_PARENT_SETTID)
		put_user(tid, ptid);
	struct completion done = { .wait = WAITQ_INIT(done.wait) };
	if (flags & CLONE_VFORK)
		t->vfork_done = &done;
	wake_thread(t, T_STOPPED);
	if (flags & CLONE_VFORK)                          // the child borrows our memory, so stay out of its way
		wait_event(&done.wait, done.done);
	return tid;
fail:
	if (p->mm)
		mm_put(p->mm);
	fs_info_put(p->fs);
	if (p->files)
		files_put(p->files);
	sighand_put(p->sighand);
	if (p->exe)
		dput(p->exe);
	kfree(p);
	return -ENOMEM;
}

// ---- ending -----------------------------------------------------------------------------

static void vfork_over(struct thread *t)
{
	if (t->vfork_done) {
		t->vfork_done->done = true;
		wake_all(&t->vfork_done->wait);
		t->vfork_done = NULL;
	}
}

static void proc_free(struct proc *p)                     // its parent knows; nothing is left to tell
{
	p->parent->cutime += p->utime + p->cutime;
	p->parent->cstime += p->stime + p->cstime;
	list_del(&p->sibling);
	list_del(&p->all);
	proc_count--;
	kfree(p);
}

static bool tell_parent(struct proc *p)                   // true: nobody wants the exit status
{
	struct proc *par = p->parent;
	struct sigaction *a = &par->sighand->act[SIGCHLD - 1];
	bool ignore = p->exit_signal == SIGCHLD && (a->handler == 1 || a->flags & SA_NOCLDWAIT);
	if (p->exit_signal && !(p->exit_signal == SIGCHLD && a->handler == 1)) {
		int st = p->exit_status;
		struct siginfo si = { .signo = p->exit_signal, .code = st & 127 ? (st & 128 ? 3 : 2) : 1 };
		si.from.pid = p->pid;
		si.from.uid = p->cred.uid;
		si.from.chld.status = st & 127 ? st & 127 : st >> 8 & 255;
		si.from.chld.utime = p->utime / 10000000;
		si.from.chld.stime = p->stime / 10000000;
		send_signal(par, p->exit_signal, &si);
	}
	wake_all(&par->child_wait);
	return ignore;
}

// a group of processes that nobody can bring back to the foreground must not stay stopped
static void orphan_check(int pgid, int sid, struct proc *leaving)
{
	struct proc *p;
	bool stopped = false;
	list_for(p, &all_procs, all) {
		if (p->pgid != pgid || p == leaving || p->zombie)
			continue;
		if (p->parent && p->parent != leaving && p->parent->pgid != pgid && p->parent->sid == sid)
			return;
		stopped = stopped || p->stopped;
	}
	if (stopped) {
		kill_pgrp(pgid, SIGHUP, NULL);
		kill_pgrp(pgid, SIGCONT, NULL);
	}
}

static void proc_exit(struct proc *p)
{
	struct proc *c, *tmp;
	if (p == init_proc)
		panic("init ended with status %x", p->exit_status);
	timer_stop(&p->alarm);
	extern void posix_timers_free(struct proc *p);
	posix_timers_free(p);
	locks_release(NULL, p);
	files_put(p->files);
	p->files = NULL;
	fs_info_put(p->fs);
	p->fs = NULL;
	if (p->exe)
		dput(p->exe);
	p->exe = NULL;
	if (p->sid == p->pid)
		tty_hangup_session(p);
	orphan_check(p->pgid, p->sid, p);
	list_for_safe(c, tmp, &p->children, sibling) {
		list_del(&c->sibling);
		c->parent = init_proc;
		c->exit_signal = SIGCHLD;
		list_add_tail(&init_proc->children, &c->sibling);
		if (c->pgid != p->pgid)
			orphan_check(c->pgid, c->sid, p);
		if (c->zombie && tell_parent(c))
			proc_free(c);
	}
	sigpending_free(&p->sig);
	p->zombie = true;
	bool forget = tell_parent(p);
	sighand_put(p->sighand);
	p->sighand = NULL;
	if (forget)
		proc_free(p);
}

void thread_exit(int code)
{
	struct thread *t = current_thread();
	struct proc *p = t->proc;
	if (p != &kernel_proc) {
		if (p->mm) {
			futex_exit(t);
			// tell pthread_join, unless the memory is about to go anyway
			if (t->clear_tid && p->mm->refs + p->nthreads > 2) {
				put_user(0u, t->clear_tid);
				futex_wake(t->clear_tid, 1, ~0u);
			}
		}
		bool last = p->nthreads == 1;
		if (last && !p->exiting) {
			p->exiting = true;
			p->exit_status = code;
		}
		if (last) {
			struct mm *mm = p->mm;
			p->mm = NULL;
			struct cpu *c = this_cpu();
			c->mm = NULL;
			write_cr3(kernel_cr3);
			mm_put(mm);
		}
		vfork_over(t);
		p->utime += thread_time(t, true);
		p->stime += thread_time(t, false);
		p->min_faults += t->min_faults;
		p->maj_faults += t->maj_faults;
		t->utime = t->stime = 0;
		if (last) {
			list_del(&t->in_proc);            // "p" may be gone after this
			p->nthreads = 0;
			p->leader = NULL;
			proc_exit(p);
			p = NULL;
		}
	}
	sigpending_free(&t->sig);
	timer_stop(&t->sleep_timer);
	list_del(&t->in_proc);
	list_del(&t->in_hash);
	list_del(&t->all);
	if (p) {
		p->nthreads--;
		if (p->leader == t && p->nthreads && p != &kernel_proc)
			p->leader = list_first(&p->threads, struct thread, in_proc);
		wake_all(&p->child_wait);                 // exec may be waiting for us to be gone
	}
	t->proc = NULL;
	t->state = T_DEAD;
	schedule();
	panic("a thread that ended was run again");
}

void kill_other_threads(struct proc *p)
{
	struct thread *t;
	list_for(t, &p->threads, in_proc) {
		if (t == current_thread())
			continue;
		t->pending_kill = true;
		wake_thread(t, t->state == T_STOPPED ? T_STOPPED : T_SLEEPING);
		if (t->state == T_RUNNING && t->cpu != (int)this_cpu()->id)
			send_wake(&cpus[t->cpu]);
	}
}

void exit_group(int status)
{
	struct proc *p = cur_proc();
	if (!p->exiting) {
		p->exiting = true;
		p->exit_status = status;
		kill_other_threads(p);
	}
	thread_exit(status);
}

// ---- waiting ----------------------------------------------------------------------------

enum { WNOHANG = 1, WUNTRACED = 2, WEXITED = 4, WCONTINUED = 8, WNOWAIT = 0x1000000 };

static struct proc *wait_check(struct proc *me, int which, int id, int opt, int *status, bool *any)
{
	struct proc *c;
	*any = false;
	list_for(c, &me->children, sibling) {
		if ((which == 1 && c->pid != id) || (which == 2 && c->pgid != id))
			continue;
		if (!(opt & 0x40000000) && (c->exit_signal == SIGCHLD) == !!(opt & (int)0x80000000))
			continue;
		*any = true;
		if (c->zombie && opt & WEXITED) {
			*status = c->exit_status;
			return c;
		}
		if (c->stopped && c->stop_report && opt & WUNTRACED) {
			*status = c->stop_sig << 8 | 0x7f;
			if (!(opt & WNOWAIT))
				c->stop_report = false;
			return c;
		}
		if (c->cont_report && opt & WCONTINUED) {
			*status = 0xffff;
			if (!(opt & WNOWAIT))
				c->cont_report = false;
			return c;
		}
	}
	return NULL;
}

i64 do_wait(int which, int id, int opt, int *status, struct siginfo *si, u64 *ru)
{
	struct proc *me = cur_proc(), *c = NULL;
	bool any;
	int e = wait_event_intr(&me->child_wait, (c = wait_check(me, which, id, opt, status, &any)) || !any || opt & WNOHANG);
	if (e)
		return e;
	if (!any)
		return -ECHILD;
	if (!c)
		return 0;
	int pid = c->pid;
	if (si) {
		int st = *status;
		memset(si, 0, sizeof *si);
		si->signo = SIGCHLD;
		si->from.pid = pid;
		si->from.uid = c->cred.uid;
		si->code = c->zombie ? (st & 127 ? (st & 128 ? 3 : 2) : 1) : st == 0xffff ? 6 : 5;
		si->from.chld.status = c->zombie ? (st & 127 ? st & 127 : st >> 8 & 255) : st == 0xffff ? SIGCONT : st >> 8;
	}
	if (ru) {
		ru[0] = c->utime + c->cutime;
		ru[1] = c->stime + c->cstime;
		ru[2] = c->min_faults;
		ru[3] = c->maj_faults;
	}
	if (c->zombie && !(opt & WNOWAIT))
		proc_free(c);
	return pid;
}

// ---- time used --------------------------------------------------------------------------

void thread_enter_kernel(struct thread *t, struct regs *r)
{
	u64 now = now_ns();
	t->utime += now - t->stamp;
	t->stamp = now;
	t->regs = r;
}

u64 thread_time(struct thread *t, bool user) { return user ? t->utime : t->stime; }

// The last stop before a program goes on: signals, and giving others a turn.
void exit_to_user(struct regs *r)
{
	struct thread *t = current_thread();
	for (;;) {
		if (t->pending_kill)
			thread_exit(t->proc->exiting ? t->proc->exit_status : SIGKILL);
		if (this_cpu()->need_resched) {
			schedule();
			continue;
		}
		if (t->proc->stopped) {
			proc_stop_check(r);
			continue;
		}
		if (signal_pending(t)) {
			deliver_signals(r);
			continue;
		}
		break;
	}
	syscall_restart(t, r, NULL);
	if (t->restore_blocked) {                         // sigsuspend and friends without a handler
		t->restore_blocked = false;
		set_blocked(t->saved_blocked);
	}
	if (r->rip >= USER_TOP + PAGE_SIZE) {             // iret would stumble over it inside the kernel
		signal_fault(t, SIGSEGV, 1, r->rip, r);
		deliver_signals(r);
	}
	r->rflags = (r->rflags & FLAGS_USER) | FLAG_IF | 2;
	u64 now = now_ns();
	t->stime += now - t->stamp;
	t->stamp = now;
}

// ---- the first program ------------------------------------------------------------------

static void init_first(void *arg)
{
	static const char *const tries[] = { "/sbin/init", "/etc/init", "/bin/init", "/bin/sh" };
	static char *envp[] = { "HOME=/", "TERM=linux", "PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL };
	struct thread *t = current_thread();
	char path[128];
	(void)arg;
	extern void open_console(void);
	open_console();
	int e = -ENOENT;
	if (cmdline_get("init", path, sizeof path)) {
		char *argv[] = { path, NULL };
		e = do_exec(path, argv, envp);
	}
	for (u32 i = 0; e && i < ARRAY_LEN(tries); i++) {
		char *argv[] = { (char *)tries[i], cmdline_has("recovery") ? "recovery" : NULL, NULL };
		e = do_exec(tries[i], argv, envp);
	}
	if (e)
		panic("no init program could be started (%d)", e);
	exit_to_user(t->regs);
	kunlock();
	enter_user(t->regs);
}

void start_init(void)
{
	struct proc *p = proc_new(NULL);
	ASSERT(p);
	init_proc = p;
	p->pid = p->pgid = p->sid = 1;
	strlcpy(p->comm, "init", sizeof p->comm);
	p->parent = &kernel_proc;
	kernel_proc.sighand = kzalloc(sizeof(struct sighand));
	list_add_tail(&kernel_proc.children, &p->sibling);
	list_add_tail(&all_procs, &p->all);
	proc_count++;
	p->files = files_new();
	p->fs = kzalloc(sizeof *p->fs);
	p->sighand = kzalloc(sizeof *p->sighand);
	ASSERT(p->files && p->fs && p->sighand);
	p->sighand->refs = 1;
	p->fs->refs = 1;
	p->fs->umask = 022;
	p->fs->root = dget(root_dentry);
	p->fs->cwd = dget(root_dentry);
	for (int i = 0; i < RLIM_COUNT; i++)
		p->limits[i] = (struct rlimit){ ~0ull, ~0ull };
	p->limits[RLIMIT_STACK].cur = 8 * MB;
	p->limits[RLIMIT_CORE].cur = 0;
	p->limits[RLIMIT_NOFILE] = (struct rlimit){ 1024, 65536 };
	p->limits[RLIMIT_NPROC].cur = p->limits[RLIMIT_NPROC].max = MIN(mem.total / 32, 30000ull);
	p->limits[RLIMIT_MEMLOCK] = (struct rlimit){ 8 * MB, 8 * MB };
	p->limits[RLIMIT_SIGPENDING] = (struct rlimit){ 8192, 8192 };
	p->limits[RLIMIT_MSGQUEUE] = (struct rlimit){ 819200, 819200 };
	p->limits[RLIMIT_NICE] = p->limits[RLIMIT_RTPRIO] = (struct rlimit){ 0, 0 };
	struct thread *t = thread_new(p, "init", init_first, NULL);
	ASSERT(t);
	t->fpu = kmalloc(cpu_features.xsave_size);
	ASSERT(t->fpu);
	fpu_init_state(t->fpu);
	t->regs = (struct regs *)(t->kstack_top - sizeof(struct regs));
	t->tid = 1;
	p->leader = t;
	list_add(tid_list(1), &t->in_hash);
	wake_thread(t, T_STOPPED);
}
