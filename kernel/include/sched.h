// Threads, processes, waiting and signals.
#pragma once
#include "arch.h"

struct proc;
struct dentry;
struct tty;

// ---- waiting ----------------------------------------------------------------------------
struct waitq { struct list waiters; };
#define WAITQ_INIT(q) { LIST_INIT((q).waiters) }
struct waiter {
	struct list node;
	struct thread *thread;
	bool exclusive, woken;
	void (*fn)(struct waiter *w);         // instead of waking a thread (epoll)
};
static inline void waitq_init(struct waitq *q) { list_init(&q->waiters); }
void waiter_add(struct waitq *q, struct waiter *w);
void waiter_del(struct waiter *w);
void wake_up(struct waitq *q);                // everybody (and the first exclusive one)
void wake_all(struct waitq *q);               // exclusive ones too

enum { T_RUNNABLE, T_RUNNING, T_SLEEPING, T_WAITING, T_STOPPED, T_DEAD };      // sleeping: a signal ends it, waiting: only wake

// Sleeps until cond is true. Results: 0, -ERESTART after a signal, -ETIMEDOUT.
#define wait_event_state(q, cond, state, until) ({ \
	struct waiter w_ = { .thread = current_thread() }; \
	int r_ = 0; \
	waiter_add((q), &w_); \
	for (;;) { \
		w_.woken = false; \
		if (cond) break; \
		if ((state) == T_SLEEPING && signal_pending(current_thread())) { r_ = -ERESTART; break; } \
		if ((until) && now_ns() >= (until)) { r_ = -ETIMEDOUT; break; } \
		if (!w_.woken) sleep_until((state), (until)); \
	} \
	waiter_del(&w_); \
	r_; })
#define wait_event(q, cond) ((void)wait_event_state(q, cond, T_WAITING, 0ull))
#define wait_event_intr(q, cond) wait_event_state(q, cond, T_SLEEPING, 0ull)
#define wait_event_until(q, cond, until) wait_event_state(q, cond, T_SLEEPING, until)

struct mutex { struct thread *owner; struct waitq wait; };
static inline void mutex_init(struct mutex *m) { m->owner = NULL; waitq_init(&m->wait); }
void mutex_lock(struct mutex *m);
void mutex_unlock(struct mutex *m);

// ---- signals ----------------------------------------------------------------------------
enum {
	SIGHUP = 1, SIGINT, SIGQUIT, SIGILL, SIGTRAP, SIGABRT, SIGBUS, SIGFPE, SIGKILL, SIGUSR1, SIGSEGV, SIGUSR2,
	SIGPIPE, SIGALRM, SIGTERM, SIGSTKFLT, SIGCHLD, SIGCONT, SIGSTOP, SIGTSTP, SIGTTIN, SIGTTOU, SIGURG,
	SIGXCPU, SIGXFSZ, SIGVTALRM, SIGPROF, SIGWINCH, SIGIO, SIGPWR, SIGSYS, NSIG = 64,
};
#define SIGBIT(s) (1ull << ((s) - 1))
enum { SA_NOCLDSTOP = 1, SA_NOCLDWAIT = 2, SA_SIGINFO = 4, SA_RESTORER = 0x04000000, SA_ONSTACK = 0x08000000,
       SA_RESTART = 0x10000000, SA_NODEFER = 0x40000000, SA_RESETHAND = 0x80000000 };

struct siginfo {                              // as programs see it, 128 bytes
	int signo, err, code, pad;
	union {
		struct { int pid; u32 uid; union { u64 value; struct { int status, pad1; u64 utime, stime; } chld; }; } from;
		struct { u64 addr; } fault;
		struct { int id, overrun; u64 value; } timer;
		u8 space[112];
	};
};
struct sigaction { u64 handler, flags, restorer, mask; };
struct sigqueue { struct list node; struct siginfo info; };
struct sigpending { u64 set; struct list queue; };
struct sighand { int refs; struct sigaction act[NSIG]; };

// ---- threads and processes --------------------------------------------------------------
struct thread {
	struct list run;                      // in the queue of runnable threads
	int state;
	bool pending_kill, on_queue, kernel_only;
	int tid, cpu, in_irq, mutexes, jdepth;
	u32 resolve;                          // rules for paths during openat2 (RESOLVE_...)
	struct dentry *resolve_top;
	struct proc *proc;                    // NULL for idle threads
	struct list in_proc, in_hash, all;
	char name[16];

	u64 rsp, kstack_top;
	void *kstack, *fpu;
	struct regs *regs;                    // state of the program at the last entry into the kernel
	u64 fsbase, gsbase;
	void (*fn)(void *arg);
	void *arg;

	int nice, policy, rt_prio;
	u64 affinity;
	u64 vtime, ran_at, slice_used;        // weighted run time decides who is next
	u64 utime, stime, stamp;              // ns
	u64 switches, preempted;
	struct timer sleep_timer;

	u64 blocked, saved_blocked, suspend_blocked;
	bool restore_blocked;
	struct sigpending sig;
	u64 alt_sp, alt_size;
	u32 alt_flags;

	u32 *clear_tid;                       // user address: set to 0 and wake at the end
	u64 robust_list, robust_len;
	struct { u64 fn, a, b, until; } restart;
	struct completion *vfork_done;
	u64 min_faults, maj_faults;
	int syscall_nr;                       // the call we are in, -1 = none
};

struct rlimit { u64 cur, max; };
enum { RLIMIT_CPU, RLIMIT_FSIZE, RLIMIT_DATA, RLIMIT_STACK, RLIMIT_CORE, RLIMIT_RSS, RLIMIT_NPROC, RLIMIT_NOFILE,
       RLIMIT_MEMLOCK, RLIMIT_AS, RLIMIT_LOCKS, RLIMIT_SIGPENDING, RLIMIT_MSGQUEUE, RLIMIT_NICE, RLIMIT_RTPRIO, RLIMIT_RTTIME, RLIM_COUNT };

struct cred { u32 uid, euid, suid, fsuid, gid, egid, sgid, fsgid; int ngroups; u32 groups[32]; };
struct fs_info { int refs; struct dentry *root, *cwd; u32 umask; };

struct proc {
	int pid, pgid, sid;
	char comm[16];
	struct proc *parent;
	struct list children, sibling, all;
	struct list threads;
	int nthreads;
	bool zombie, exiting, stopped, stop_report, cont_report, did_exec;
	int exit_status, stop_sig, exit_signal;
	struct thread *leader;
	struct mm *mm;
	struct files *files;
	struct fs_info *fs;
	struct sighand *sighand;
	struct sigpending sig;                // sent to the whole process
	struct cred cred;
	struct rlimit limits[RLIM_COUNT];
	struct waitq child_wait;
	struct tty *tty;
	struct dentry *exe;
	u64 start, utime, stime, cutime, cstime;     // of threads and children that have ended
	u64 min_faults, maj_faults;
	int oom_adj;
	struct timer alarm;                   // ITIMER_REAL
	u64 alarm_every;
	struct list posix_timers;
	bool no_new_privs;
	int dumpable;
	int refs;
};

struct completion { bool done; struct waitq wait; };

extern struct list all_procs, all_threads;
extern struct proc *init_proc;
extern int proc_count;
#define cur_proc() (current_thread()->proc)

void sched_init(void);
void sched_start_cpu(void) NORETURN;
struct thread *idle_thread(int cpu);
void schedule(void);
void sleep_until(int state, u64 until);       // until = 0: no time limit
void sleep_ms(u64 ms);
void wake_thread(struct thread *t, int max_state);
void sched_timer(void);
void sched_nice(struct thread *t, int nice);
void sched_affinity(struct thread *t, u64 mask);
u64 thread_time(struct thread *t, bool user);
void thread_enter_kernel(struct thread *t, struct regs *r);
void exit_to_user(struct regs *r);            // signals, a turn for others; still holds the kernel lock
void thread_main(void (*fn)(void *), void *arg);
void load_average(u64 out[3]);

struct thread *thread_find(int tid);
struct proc *proc_find(int pid);
struct thread *kthread(const char *name, void (*fn)(void *), void *arg);
i64 do_clone(struct regs *r, u64 flags, u64 stack, u32 *ptid, u32 *ctid, u64 tls, int exit_signal);
int do_exec(const char *path, char **argv, char **envp);                // arrays in kernel memory
void thread_exit(int code) NORETURN;
void exit_group(int status) NORETURN;         // status as wait() reports it
i64 do_wait(int which, int id, int options, int *status, struct siginfo *si, u64 *ru);
void start_init(void);
void fs_info_put(struct fs_info *f);

int futex_wake(u32 *uaddr, int n, u32 bits);
void futex_exit(struct thread *t);

bool signal_pending(struct thread *t);
void signal_fault(struct thread *t, int sig, int code, u64 addr, struct regs *r);
int send_signal(struct proc *p, int sig, struct siginfo *si);           // to the process
int send_signal_thread(struct thread *t, int sig, struct siginfo *si);
int kill_pgrp(int pgid, int sig, struct siginfo *si);
void deliver_signals(struct regs *r);
i64 sys_rt_sigreturn(struct regs *r);
void sigpending_free(struct sigpending *p);
void set_blocked(u64 mask);
void kill_other_threads(struct proc *p);
bool may_kill(struct proc *target);
bool is_root(void);
void proc_stop_check(struct regs *r);
int dequeue_signal(struct thread *t, u64 mask, struct siginfo *si);
void syscall_restart(struct thread *t, struct regs *r, struct sigaction *a);
