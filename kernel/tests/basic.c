// Tests of the system calls. The same program runs on Linux (to check the tests) and on the
// Windi kernel (to check the kernel).  basic [NAME...] runs only the tests with that name.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <linux/openat2.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <pty.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/timerfd.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static int bad;
static char dir[64];
#define CHECK(c) do { if (!(c)) { printf("    line %d: %s (errno %d %s)\n", __LINE__, #c, errno, strerror(errno)); bad++; return; } } while (0)
#define CHECKX(c) do { if (!(c)) { printf("    line %d: %s (errno %d %s)\n", __LINE__, #c, errno, strerror(errno)); fflush(stdout); _exit(99); } } while (0)
#define FAILS(e, c) CHECK((errno = 0, (long)(c) == -1) && errno == (e))
#define PG 4096

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static int child_ok(pid_t p) { int s; return waitpid(p, &s, 0) == p && WIFEXITED(s) && WEXITSTATUS(s) == 0; }

// ---- memory -----------------------------------------------------------------------------

static void t_mmap(void)
{
	char *p = mmap(0, 100 * PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	CHECK(p != MAP_FAILED);
	for (int i = 0; i < 100 * PG; i += 511)
		CHECK(p[i] == 0);
	memset(p, 7, 100 * PG);
	CHECK(munmap(p + 10 * PG, 10 * PG) == 0);                 // a hole in the middle
	CHECK(p[10 * PG - 1] == 7 && p[20 * PG] == 7);
	char *q = mmap(p + 10 * PG, 10 * PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
	CHECK(q == p + 10 * PG && q[0] == 0);
	FAILS(EEXIST, mmap(p, PG, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0));
	FAILS(EINVAL, mmap(0, 0, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
	FAILS(EBADF, mmap(0, PG, PROT_READ, MAP_PRIVATE, 999, 0));
	CHECK(munmap(p, 100 * PG) == 0);
}

static void t_mremap(void)
{
	char *p = mmap(0, 4 * PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	strcpy(p + 3 * PG, "stay");
	char *q = mremap(p, 4 * PG, 400 * PG, MREMAP_MAYMOVE);
	CHECK(q != MAP_FAILED && !strcmp(q + 3 * PG, "stay") && q[399 * PG] == 0);
	q[399 * PG] = 1;
	CHECK(mremap(q, 400 * PG, PG, 0) == q);
	munmap(q, PG);
}

static sigjmp_buf jb;
static volatile void *fault_addr;
static volatile int fault_sig;
static void on_fault(int s, siginfo_t *si, void *u) { (void)u; fault_sig = s; fault_addr = si->si_addr; siglongjmp(jb, 1); }

static void t_protect(void)
{
	struct sigaction a = { .sa_sigaction = on_fault, .sa_flags = SA_SIGINFO }, o1, o2;
	sigaction(SIGSEGV, &a, &o1);
	sigaction(SIGBUS, &a, &o2);
	volatile char *p = mmap(0, 3 * PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	p[PG] = 5;
	CHECK(mprotect((void *)(p + PG), PG, PROT_READ) == 0);
	fault_sig = 0;
	if (!sigsetjmp(jb, 1)) p[PG + 3] = 6;
	CHECK(fault_sig == SIGSEGV && fault_addr == p + PG + 3 && p[PG] == 5);
	CHECK(mprotect((void *)(p + PG), PG, PROT_NONE) == 0);
	fault_sig = 0;
	if (!sigsetjmp(jb, 1)) (void)p[PG];
	CHECK(fault_sig == SIGSEGV);
	CHECK(mprotect((void *)(p + PG), PG, PROT_READ | PROT_WRITE) == 0 && p[PG] == 5);
	p[PG] = 9;
	fault_sig = 0;
	if (!sigsetjmp(jb, 1)) *(volatile int *)8 = 1;
	CHECK(fault_sig == SIGSEGV && fault_addr == (void *)8);
	unsigned char *code = mmap(0, PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	code[0] = 0xc3;
	fault_sig = 0;
	if (!sigsetjmp(jb, 1)) ((void (*)(void))code)();
	CHECK(fault_sig == SIGSEGV);                              // data can't be run
	CHECK(mprotect(code, PG, PROT_READ | PROT_EXEC) == 0);
	((void (*)(void))code)();
	int fd = open("bus", O_RDWR | O_CREAT | O_TRUNC, 0600);
	CHECK(ftruncate(fd, 2 * PG) == 0);
	volatile char *m = mmap(0, 2 * PG, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	m[PG] = 1;
	CHECK(ftruncate(fd, PG) == 0);
	fault_sig = 0;
	if (!sigsetjmp(jb, 1)) (void)m[PG];
	CHECK(fault_sig == SIGBUS);
	close(fd);
	sigaction(SIGSEGV, &o1, 0);
	sigaction(SIGBUS, &o2, 0);
}

static void t_cow(void)
{
	int n = 2000;
	char *p = mmap(0, n * PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	int *s = mmap(0, PG, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	for (int i = 0; i < n; i++) p[i * PG] = i;
	pid_t c[4];
	for (int k = 0; k < 4; k++) {
		if (!(c[k] = fork())) {
			for (int i = k; i < n; i += 4) p[i * PG] = k + 100;
			for (int i = 0; i < n; i++) CHECKX(p[i * PG] == (i % 4 == k ? (char)(k + 100) : (char)i));
			__sync_fetch_and_add(s, k + 1);
			_exit(0);
		}
	}
	for (int k = 0; k < 4; k++) CHECK(child_ok(c[k]));
	CHECK(*s == 10);
	for (int i = 0; i < n; i++) CHECK(p[i * PG] == (char)i);
	munmap(p, n * PG);
	munmap(s, PG);
}

static int deep(int n) { volatile char b[1000]; b[0] = n; return n ? deep(n - 1) + b[0] * 0 : 1; }
static void t_stack(void)
{
	CHECK(deep(6000) == 1);                                   // 6 MB
	pid_t p = fork();
	if (!p) { struct rlimit r = { 1 << 20, 1 << 20 }; setrlimit(RLIMIT_STACK, &r); signal(SIGSEGV, SIG_DFL); deep(6000); _exit(0); }
	int s;
	CHECK(waitpid(p, &s, 0) == p && (WIFSIGNALED(s) ? WTERMSIG(s) == SIGSEGV : 1));
}

static void t_brk(void)
{
	char *a = sbrk(0);
	CHECK(sbrk(300000) == a);
	memset(a, 1, 300000);
	CHECK(sbrk(-300000) == a + 300000 && sbrk(0) == a);
	CHECK(sbrk(5000) == a && a[4999] == (a[4999] & 1));
	sbrk(-5000);
	void *v[200];
	for (int i = 0; i < 200; i++) { v[i] = malloc(i * 997 + 1); memset(v[i], i, i * 997 + 1); }
	for (int i = 0; i < 200; i += 2) free(v[i]);
	for (int i = 1; i < 200; i += 2) { CHECK(((char *)v[i])[i * 997] == (char)i); free(v[i]); }
}

static void t_filemap(void)
{
	int fd = open("map", O_RDWR | O_CREAT | O_TRUNC, 0600);
	char buf[PG];
	for (int i = 0; i < 16; i++) { memset(buf, 'a' + i, PG); CHECK(write(fd, buf, PG) == PG); }
	char *s = mmap(0, 16 * PG, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0), *p = mmap(0, 4 * PG, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 4 * PG);
	CHECK(s != MAP_FAILED && p != MAP_FAILED);
	CHECK(s[5 * PG] == 'f' && p[PG] == 'f');
	s[5 * PG] = '!';                                          // seen through read() and the other mapping
	CHECK(pread(fd, buf, 1, 5 * PG) == 1 && buf[0] == '!' && p[PG] == '!');
	p[PG] = '?';                                              // private: seen nowhere else
	CHECK(pread(fd, buf, 1, 5 * PG) == 1 && buf[0] == '!' && s[5 * PG] == '!');
	CHECK(pwrite(fd, "xyz", 3, 9 * PG) == 3 && !memcmp(s + 9 * PG, "xyz", 3));
	CHECK(msync(s, 16 * PG, MS_SYNC) == 0);
	pid_t c = fork();
	if (!c) { s[0] = 'C'; p[0] = 'D'; _exit(0); }
	CHECK(child_ok(c) && s[0] == 'C' && p[0] == 'e');
	munmap(s, 16 * PG);
	munmap(p, 4 * PG);
	int ro = open("map", O_RDONLY);
	FAILS(EACCES, mmap(0, PG, PROT_READ | PROT_WRITE, MAP_SHARED, ro, 0));
	close(ro);
	close(fd);
}

// ---- processes --------------------------------------------------------------------------

static void t_fork(void)
{
	for (int i = 0; i < 40; i++) {
		pid_t p = fork();
		CHECK(p >= 0);
		if (!p) _exit(i);
		int s;
		CHECK(waitpid(p, &s, 0) == p && WIFEXITED(s) && WEXITSTATUS(s) == i);
	}
	FAILS(ECHILD, wait(0));
	pid_t p = fork();
	if (!p) { raise(SIGKILL); _exit(1); }
	int s;
	CHECK(waitpid(p, &s, 0) == p && WIFSIGNALED(s) && WTERMSIG(s) == SIGKILL);
	p = fork();
	if (!p) { usleep(100000); _exit(3); }
	CHECK(waitpid(p, &s, WNOHANG) == 0);
	siginfo_t si;
	CHECK(waitid(P_PID, p, &si, WEXITED | WNOWAIT) == 0 && si.si_pid == p && si.si_status == 3 && si.si_code == CLD_EXITED);
	CHECK(waitpid(p, &s, 0) == p && WEXITSTATUS(s) == 3);
}

static void t_exec(void)
{
	int pfd[2];
	CHECK(pipe(pfd) == 0);
	pid_t p = fork();
	if (!p) {
		dup2(pfd[1], 1);
		close(pfd[0]);
		char *e[] = { "WORD=seven", NULL };
		execle("/bin/sh", "sh", "-c", "echo $0 $1 $WORD; exit 5", "zero", "one", (char *)NULL, e);
		_exit(9);
	}
	close(pfd[1]);
	char b[100] = "";
	int n = 0, k, s;
	while ((k = read(pfd[0], b + n, 99 - n)) > 0) n += k;
	CHECK(waitpid(p, &s, 0) == p && WEXITSTATUS(s) == 5 && !strcmp(b, "zero one seven\n"));
	close(pfd[0]);
	int fd = open("script", O_CREAT | O_WRONLY | O_TRUNC, 0755);
	dprintf(fd, "#!/bin/sh -e\necho \"$0|$1\"\n");
	FAILS(ETXTBSY, 1 ? (execl("./script", "x", (char *)NULL), -1) : 0);
	close(fd);
	FILE *f = popen("./script arg", "r");
	CHECK(f && fgets(b, 100, f) && !strcmp(b, "./script|arg\n") && pclose(f) == 0);
	FAILS(ENOENT, execl("/no/such", "x", (char *)NULL));
	FAILS(EACCES, execl("/etc", "x", (char *)NULL));
	char *av[] = { "true", NULL };
	CHECK(posix_spawn(&p, "/bin/true", 0, 0, av, environ) == 0 && child_ok(p));
	CHECK(system("exit 7") == 7 << 8);
}

static void t_groups(void)
{
	pid_t p = fork();
	if (!p) {
		CHECKX(setsid() == getpid() && getpgrp() == getpid() && getsid(0) == getpid());
		CHECKX(setsid() == -1 && errno == EPERM);
		pid_t c = fork();
		if (!c) { setpgid(0, 0); pause(); _exit(0); }
		setpgid(c, c);
		CHECKX(getpgid(c) == c);
		pid_t d = fork();
		if (!d) { setpgid(0, c); pause(); _exit(0); }
		CHECKX(setpgid(d, c) == 0);
		CHECKX(kill(-c, SIGTERM) == 0);
		int s;
		CHECKX(waitpid(-c, &s, 0) > 0 && WTERMSIG(s) == SIGTERM);
		CHECKX(waitpid(-c, &s, 0) > 0 && WTERMSIG(s) == SIGTERM);
		CHECKX(kill(-c, 0) == -1 && errno == ESRCH);
		_exit(0);
	}
	CHECK(child_ok(p));
	FAILS(ESRCH, kill(32000, 0));
	FAILS(EINVAL, kill(getpid(), 99));
}

static void t_stop(void)
{
	int s;
	pid_t p = fork();
	if (!p) { for (;;) usleep(10000); }
	CHECK(kill(p, SIGSTOP) == 0 && waitpid(p, &s, WUNTRACED) == p && WIFSTOPPED(s) && WSTOPSIG(s) == SIGSTOP);
	CHECK(waitpid(p, &s, WNOHANG | WUNTRACED) == 0);
	CHECK(kill(p, SIGCONT) == 0 && waitpid(p, &s, WCONTINUED) == p && WIFCONTINUED(s));
	CHECK(kill(p, SIGSTOP) == 0 && kill(p, SIGKILL) == 0 && waitpid(p, &s, 0) == p && WTERMSIG(s) == SIGKILL);
}

static void t_orphan(void)
{
	int f[2];
	CHECK(pipe(f) == 0);
	pid_t p = fork();
	if (!p) {
		if (!fork()) { usleep(50000); int pp = getppid(); (void)!write(f[1], &pp, 4); _exit(0); }
		_exit(0);
	}
	int pp = 0, me = getpid();
	CHECK(child_ok(p) && read(f[0], &pp, 4) == 4 && pp != p && pp != me);
	close(f[0]);
	close(f[1]);
}

static void t_ids(void)
{
	if (getuid()) return;
	pid_t p = fork();
	if (!p) {
		int fd = open("secret", O_CREAT | O_WRONLY, 0600);
		CHECKX(fd >= 0 && write(fd, "x", 1) == 1);
		close(fd);
		CHECKX(mkdir("shared", 0777) == 0 && chmod("shared", 01777) == 0 && close(open("shared/his", O_CREAT, 0666)) == 0 && chmod(".", 0755) == 0);
		gid_t g[2] = { 100, 200 };
		CHECKX(setgroups(2, g) == 0 && getgroups(0, 0) == 2);
		CHECKX(setresgid(1000, 1000, 1000) == 0 && setresuid(1000, 1000, 1000) == 0 && getuid() == 1000 && geteuid() == 1000);
		CHECKX(open("secret", O_RDONLY) == -1 && errno == EACCES);
		CHECKX(open("newfile", O_CREAT | O_WRONLY, 0600) == -1 && errno == EACCES);
		CHECKX(setuid(0) == -1 && errno == EPERM);
		CHECKX(kill(1, SIGTERM) == -1 && errno == EPERM);
		CHECKX(chown("shared", 1000, 1000) == -1 && errno == EPERM);
		CHECKX(unlink("shared/his") == -1 && errno == EPERM);     // sticky
		CHECKX(close(open("shared/mine", O_CREAT, 0600)) == 0 && unlink("shared/mine") == 0);
		CHECKX(access("secret", R_OK) == -1 && errno == EACCES);
		_exit(0);
	}
	CHECK(child_ok(p));
}

static void t_limits(void)
{
	pid_t p = fork();
	if (!p) {
		struct rlimit r = { 10, 10 };
		CHECKX(setrlimit(RLIMIT_NOFILE, &r) == 0);
		int n = 0;
		while (dup(1) >= 0) n++;
		CHECKX(errno == EMFILE && n < 10);
		r = (struct rlimit){ 50 << 20, 50 << 20 };
		CHECKX(setrlimit(RLIMIT_AS, &r) == 0);
		CHECKX(mmap(0, 100 << 20, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == MAP_FAILED && errno == ENOMEM);
		signal(SIGXFSZ, SIG_IGN);
		close(3);
		close(4);
		int fd = open("lim", O_CREAT | O_RDWR | O_TRUNC, 0600);
		r = (struct rlimit){ 5, 5 };
		CHECKX(fd >= 0 && setrlimit(RLIMIT_FSIZE, &r) == 0 && write(fd, "123456789", 9) == 5 && write(fd, "x", 1) == -1 && errno == EFBIG);
		_exit(0);
	}
	CHECK(child_ok(p));
	struct rusage u;
	CHECK(getrusage(RUSAGE_SELF, &u) == 0 && u.ru_maxrss > 100);
}

// ---- threads ----------------------------------------------------------------------------

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static long counter;
static __thread int tls = 42;
static int turn;
static void *adder(void *a)
{
	tls += (long)a;
	for (int i = 0; i < 20000; i++) { pthread_mutex_lock(&mu); counter++; pthread_mutex_unlock(&mu); }
	return (void *)(long)(tls == 42 + (int)(long)a);
}
static void *pingpong(void *a)
{
	int me = (long)a;
	for (int i = 0; i < 1000; i++) {
		pthread_mutex_lock(&mu);
		while (turn != me) pthread_cond_wait(&cv, &mu);
		turn = !me;
		pthread_cond_broadcast(&cv);
		pthread_mutex_unlock(&mu);
	}
	return 0;
}
static void *nothing(void *a) { return a; }

static void t_threads(void)
{
	pthread_t t[8];
	void *r;
	counter = 0;
	for (long i = 0; i < 8; i++) CHECK(pthread_create(&t[i], 0, adder, (void *)i) == 0);
	for (int i = 0; i < 8; i++) CHECK(pthread_join(t[i], &r) == 0 && r == (void *)1);
	CHECK(counter == 160000 && tls == 42);
	for (long i = 0; i < 2; i++) CHECK(pthread_create(&t[i], 0, pingpong, (void *)i) == 0);
	for (int i = 0; i < 2; i++) CHECK(pthread_join(t[i], 0) == 0);
	for (long i = 0; i < 300; i++) { CHECK(pthread_create(&t[0], 0, nothing, (void *)i) == 0); CHECK(pthread_join(t[0], &r) == 0 && r == (void *)i); }
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_nsec += 50000000;
	if (ts.tv_nsec >= 1000000000) ts.tv_nsec -= 1000000000, ts.tv_sec++;
	double a = now();
	pthread_mutex_lock(&mu);
	int e = pthread_cond_timedwait(&cv, &mu, &ts);
	pthread_mutex_unlock(&mu);
	CHECK(e == ETIMEDOUT && now() - a > 0.03);
}

static void *waiter(void *a) { (void)a; for (;;) pause(); return 0; }
static void t_thread_exit(void)
{
	pid_t p = fork();
	if (!p) { pthread_t t; for (int i = 0; i < 5; i++) pthread_create(&t, 0, waiter, 0); usleep(20000); exit(4); }
	int s;
	CHECK(waitpid(p, &s, 0) == p && WIFEXITED(s) && WEXITSTATUS(s) == 4);
	p = fork();
	if (!p) { pthread_t t; for (int i = 0; i < 5; i++) pthread_create(&t, 0, waiter, 0); usleep(20000); execl("/bin/true", "true", (char *)NULL); _exit(1); }
	CHECK(child_ok(p));
	pthread_t t;
	CHECK(pthread_create(&t, 0, waiter, 0) == 0 && pthread_cancel(t) == 0);
	void *r;
	CHECK(pthread_join(t, &r) == 0 && r == PTHREAD_CANCELED);
}

static void *fpu_worker(void *a)
{
	double x = (long)a + 1, y = x;
	for (int i = 0; i < 300000; i++) { y = y * 1.0000001 + x; if (i % 50000 == 0) sched_yield(); }
	double z = x;
	for (int i = 0; i < 300000; i++) z = z * 1.0000001 + x;
	return (void *)(long)(y == z);
}
static void t_fpu(void)                                           // floating point registers survive being switched away
{
	pthread_t t[6];
	void *r;
	for (long i = 0; i < 6; i++) CHECK(pthread_create(&t[i], 0, fpu_worker, (void *)i) == 0);
	for (int i = 0; i < 6; i++) CHECK(pthread_join(t[i], &r) == 0 && r == (void *)1);
}

// ---- signals ----------------------------------------------------------------------------

static volatile int got, got_val, nested;
static void on_sig(int s, siginfo_t *si, void *u) { (void)u; got = s; got_val = si->si_value.sival_int; }
static volatile double fp_dirt;
static void on_fp(int s) { fp_dirt = sin(s) * 1e300; got++; }

static void t_signals(void)
{
	struct sigaction a = { .sa_sigaction = on_sig, .sa_flags = SA_SIGINFO };
	sigset_t m, o, pe;
	sigaction(SIGUSR1, &a, 0);
	got = 0;
	CHECK(raise(SIGUSR1) == 0 && got == SIGUSR1);
	sigemptyset(&m);
	sigaddset(&m, SIGUSR1);
	CHECK(sigprocmask(SIG_BLOCK, &m, &o) == 0);
	got = 0;
	kill(getpid(), SIGUSR1);
	kill(getpid(), SIGUSR1);
	CHECK(got == 0 && sigpending(&pe) == 0 && sigismember(&pe, SIGUSR1));
	CHECK(sigsuspend(&o) == -1 && errno == EINTR && got == SIGUSR1);
	CHECK(sigpending(&pe) == 0 && !sigismember(&pe, SIGUSR1));
	union sigval v = { .sival_int = 77 };
	got = 0;
	sigprocmask(SIG_SETMASK, &o, 0);
	CHECK(sigqueue(getpid(), SIGUSR1, v) == 0 && got_val == 77);
	sigprocmask(SIG_BLOCK, &m, 0);
	pid_t p = fork();
	if (!p) { usleep(30000); kill(getppid(), SIGUSR1); _exit(0); }
	siginfo_t si;
	struct timespec ts = { 5, 0 };
	int r;
	while ((r = sigtimedwait(&m, &si, &ts)) == -1 && errno == EINTR) ;
	CHECK(r == SIGUSR1 && si.si_pid == p && child_ok(p));
	ts = (struct timespec){ 0, 20000000 };
	FAILS(EAGAIN, sigtimedwait(&m, &si, &ts));
	sigprocmask(SIG_SETMASK, &o, 0);
	FAILS(EINVAL, sigaction(SIGKILL, &a, 0));
	signal(SIGUSR1, SIG_DFL);
}

static char altstack[65536];
static volatile int on_alt;
static void check_alt(int s) { char c; (void)s; on_alt = &c >= altstack && &c < altstack + sizeof altstack; }
static void t_altstack(void)
{
	stack_t s = { .ss_sp = altstack, .ss_size = sizeof altstack };
	CHECK(sigaltstack(&s, 0) == 0);
	struct sigaction a = { .sa_handler = check_alt, .sa_flags = SA_ONSTACK };
	sigaction(SIGUSR2, &a, 0);
	on_alt = 0;
	raise(SIGUSR2);
	CHECK(on_alt == 1);
	s.ss_flags = SS_DISABLE;
	sigaltstack(&s, 0);
	signal(SIGUSR2, SIG_DFL);
}

static void t_restart(void)                                       // a signal in the middle of a read
{
	int f[2];
	char c;
	CHECK(pipe(f) == 0);
	struct sigaction a = { .sa_handler = on_fp, .sa_flags = SA_RESTART };
	for (int k = 0; k < 2; k++) {
		a.sa_flags = k ? 0 : SA_RESTART;
		sigaction(SIGUSR1, &a, 0);
		got = 0;
		pid_t p = fork();
		if (!p) { usleep(50000); kill(getppid(), SIGUSR1); usleep(50000); (void)!write(f[1], "z", 1); _exit(0); }
		double x = 1.25;
		int r = read(f[0], &c, 1);
		int e = errno;
		if (k) {
			CHECK(r == -1 && e == EINTR && got == 1);
			CHECK(read(f[0], &c, 1) == 1);
		} else {
			CHECK(r == 1 && c == 'z' && got == 1);
		}
		CHECK(x * 4 == 5.0 && child_ok(p));
	}
	close(f[0]);
	close(f[1]);
	signal(SIGUSR1, SIG_DFL);
}

static void t_timers(void)
{
	struct sigaction a = { .sa_handler = on_fp };
	sigaction(SIGALRM, &a, 0);
	got = 0;
	struct itimerval it = { { 0, 20000 }, { 0, 20000 } };
	CHECK(setitimer(ITIMER_REAL, &it, 0) == 0);
	double s = now();
	while (got < 5 && now() - s < 5) pause();
	double d = now() - s;
	it = (struct itimerval){ 0 };
	setitimer(ITIMER_REAL, &it, 0);
	CHECK(got >= 5 && d > 0.09);
	timer_t t;
	struct sigevent ev = { .sigev_notify = SIGEV_SIGNAL, .sigev_signo = SIGALRM };
	struct itimerspec ts = { { 0, 0 }, { 0, 30000000 } };
	got = 0;
	CHECK(timer_create(CLOCK_MONOTONIC, &ev, &t) == 0 && timer_settime(t, 0, &ts, 0) == 0);
	pause();
	CHECK(got == 1 && timer_delete(t) == 0);
	signal(SIGALRM, SIG_DFL);
	s = now();
	struct timespec n = { 0, 50000000 };
	CHECK(nanosleep(&n, 0) == 0);
	d = now() - s;
	CHECK(d >= 0.05 && d < 0.5);
	double last = now();
	for (int i = 0; i < 20000; i++) { double x = now(); CHECK(x >= last); last = x; }
	time_t w = time(0);
	CHECK(w > 1700000000 && w < 4000000000);
}

// ---- files ------------------------------------------------------------------------------

static void t_files(void)
{
	char b[64] = "";
	struct stat st;
	int fd = open("f", O_CREAT | O_RDWR | O_EXCL, 0640);
	CHECK(fd >= 0 && write(fd, "hello world", 11) == 11);
	FAILS(EEXIST, open("f", O_CREAT | O_EXCL, 0600));
	CHECK(fstat(fd, &st) == 0 && st.st_size == 11 && S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0640 && st.st_nlink == 1);
	CHECK(lseek(fd, 6, SEEK_SET) == 6 && read(fd, b, 63) == 5 && !strcmp(b, "world") && read(fd, b, 1) == 0);
	CHECK(lseek(fd, -5, SEEK_END) == 6);
	FAILS(EINVAL, lseek(fd, -50, SEEK_CUR));
	CHECK(pwrite(fd, "W", 1, 6) == 1 && pread(fd, b, 5, 6) == 5 && !memcmp(b, "World", 5));
	CHECK(lseek(fd, 100000, SEEK_SET) == 100000 && write(fd, "end", 3) == 3);          // a hole
	CHECK(fstat(fd, &st) == 0 && st.st_size == 100003);
	CHECK(pread(fd, b, 4, 50000) == 4 && !memcmp(b, "\0\0\0\0", 4));
	CHECK(ftruncate(fd, 5) == 0 && ftruncate(fd, 20) == 0 && pread(fd, b, 20, 0) == 20 && !memcmp(b, "hello\0\0\0\0\0\0\0", 12));
	struct iovec v[3] = { { "ab", 2 }, { "", 0 }, { "cde", 3 } };
	CHECK(lseek(fd, 0, SEEK_SET) == 0 && writev(fd, v, 3) == 5);
	char x[3], y[3];
	struct iovec w[2] = { { x, 3 }, { y, 2 } };
	CHECK(preadv(fd, w, 2, 0) == 5 && !memcmp(x, "abc", 3) && !memcmp(y, "de", 2));
	int a = open("f", O_WRONLY | O_APPEND);
	CHECK(write(a, "XX", 2) == 2 && fstat(a, &st) == 0 && st.st_size == 22);
	FAILS(EBADF, read(a, b, 1));
	close(a);
	int d = dup(fd);
	CHECK(lseek(fd, 3, SEEK_SET) == 3 && lseek(d, 0, SEEK_CUR) == 3);
	CHECK(fcntl(d, F_SETFD, FD_CLOEXEC) == 0 && fcntl(d, F_GETFD) == FD_CLOEXEC && fcntl(fd, F_GETFD) == 0);
	CHECK((fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDWR);
	close(d);
	CHECK(unlink("f") == 0 && stat("f", &st) == -1 && errno == ENOENT);
	CHECK(pread(fd, b, 5, 0) == 5 && !memcmp(b, "abcde", 5) && fstat(fd, &st) == 0 && st.st_nlink == 0);   // still open
	close(fd);
	FAILS(EBADF, close(fd));
	FAILS(ENOENT, open("no/such", O_RDONLY));
	FAILS(EISDIR, open(".", O_WRONLY));
	char sx[256];
	CHECK(syscall(SYS_statx, AT_FDCWD, ".", 0, 0xfff, sx) == 0 && (*(unsigned short *)(sx + 28) & S_IFMT) == S_IFDIR);
}

static void t_names(void)
{
	char b[300], n[300];
	struct stat s, t;
	CHECK(mkdir("d", 0755) == 0 && mkdir("d/e", 0700) == 0);
	FAILS(EEXIST, mkdir("d", 0755));
	FAILS(ENOTEMPTY, rmdir("d"));
	close(open("d/x", O_CREAT, 0600));
	CHECK(link("d/x", "d/y") == 0 && stat("d/x", &s) == 0 && stat("d/y", &t) == 0 && s.st_ino == t.st_ino && s.st_nlink == 2);
	CHECK(rename("d/x", "d/e/z") == 0 && access("d/x", F_OK) == -1 && access("d/e/z", F_OK) == 0);
	CHECK(rename("d/e", "g") == 0 && access("g/z", F_OK) == 0 && stat("d", &s) == 0 && s.st_nlink == 2);
	CHECK(mkdir("d/h", 0700) == 0);
	FAILS(EINVAL, rename("d", "d/h/i"));
	FAILS(ENOTEMPTY, rename("d", "g"));
	FAILS(EISDIR, rename("d/y", "g"));
	CHECK(symlink("g/z", "s") == 0 && readlink("s", b, 300) == 3 && !memcmp(b, "g/z", 3));
	CHECK(lstat("s", &s) == 0 && S_ISLNK(s.st_mode) && stat("s", &t) == 0 && S_ISREG(t.st_mode));
	CHECK(symlink("loop", "loop") == 0);
	FAILS(ELOOP, open("loop", O_RDONLY));
	FAILS(ELOOP, open("s", O_RDONLY | O_NOFOLLOW));
	FAILS(ENOTDIR, open("g/z/q", O_RDONLY));
	memset(n, 'n', 299);
	n[255] = 0;
	CHECK(close(open(n, O_CREAT, 0600)) == 0 && unlink(n) == 0);
	n[255] = 'n', n[256] = 0;
	FAILS(ENAMETOOLONG, open(n, O_CREAT, 0600));
	CHECK(chdir("g") == 0 && getcwd(b, 300) && !strcmp(b + strlen(b) - 2, "/g") && chdir("..") == 0);
	int df = open("g", O_RDONLY | O_DIRECTORY), fd = openat(df, "at", O_CREAT | O_RDWR, 0600);
	CHECK(fd >= 0 && fstatat(df, "at", &s, 0) == 0 && unlinkat(df, "at", 0) == 0 && access("g/at", F_OK) == -1);
	close(fd);
	close(df);
	FAILS(ENOTDIR, rmdir("d/y"));
	FAILS(EISDIR, unlink("g"));
	CHECK(chmod("d/y", 0123) == 0 && stat("d/y", &s) == 0 && (s.st_mode & 07777) == 0123);
	struct timespec ts[2] = { { 1000, 5 }, { 2000, 6 } };
	CHECK(utimensat(AT_FDCWD, "d/y", ts, 0) == 0 && stat("d/y", &s) == 0 && s.st_mtim.tv_sec == 2000 && s.st_atim.tv_sec == 1000);
	umask(077);
	CHECK(close(open("um", O_CREAT, 0666)) == 0 && stat("um", &s) == 0 && (s.st_mode & 0777) == 0600);
	umask(022);
	CHECK(mkfifo("ff", 0600) == 0 && stat("ff", &s) == 0 && S_ISFIFO(s.st_mode));
}

static void t_dirs(void)
{
	char n[40];
	CHECK(mkdir("many", 0755) == 0);
	for (int i = 0; i < 1500; i++) {
		sprintf(n, "many/file-number-%d", i);
		int fd = open(n, O_CREAT | O_WRONLY, 0600);
		CHECK(fd >= 0 && write(fd, n, 10) == 10 && close(fd) == 0);
	}
	static char seen[1500];
	memset(seen, 0, sizeof seen);
	DIR *d = opendir("many");
	struct dirent *e;
	int c = 0, dots = 0;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') { dots++; continue; }
		int i = atoi(e->d_name + 12);
		CHECK(i >= 0 && i < 1500 && !seen[i] && e->d_type == DT_REG);
		seen[i] = 1;
		c++;
	}
	CHECK(c == 1500 && dots == 2);
	rewinddir(d);                                             // deleting while reading
	while ((e = readdir(d)))
		if (e->d_name[0] != '.') { sprintf(n, "many/%.30s", e->d_name); CHECK(unlink(n) == 0); c--; }
	closedir(d);
	CHECK(c == 0 && rmdir("many") == 0);
}

static void t_big(void)                                           // 24 MB, through all levels of the block map
{
	int fd = open("big", O_CREAT | O_RDWR | O_TRUNC, 0600), n = 96;
	unsigned *b = malloc(256 << 10);
	for (int i = 0; i < n; i++) {
		for (int k = 0; k < 65536; k++) b[k] = i * 65536 + k;
		CHECK(write(fd, b, 256 << 10) == 256 << 10);
	}
	CHECK(fsync(fd) == 0);
	posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
	CHECK(lseek(fd, 0, SEEK_SET) == 0);
	for (int i = 0; i < n; i++) {
		CHECK(read(fd, b, 256 << 10) == 256 << 10);
		for (int k = 0; k < 65536; k += 97) CHECK(b[k] == (unsigned)(i * 65536 + k));
	}
	unsigned v;
	for (int i = 0; i < 500; i++) { long at = (i * 7919L * 4093) % (n * 65536L); CHECK(pread(fd, &v, 4, at * 4) == 4 && v == at); }
	close(fd);
	free(b);
	CHECK(unlink("big") == 0);
	struct statfs s;
	CHECK(statfs(".", &s) == 0 && s.f_bsize >= 512 && s.f_bfree > 0);
}

static void t_locks(void)
{
	int fd = open("lock", O_CREAT | O_RDWR, 0600), f[2];
	struct flock l = { .l_type = F_WRLCK, .l_whence = SEEK_SET, .l_start = 10, .l_len = 10 };
	CHECK(pipe(f) == 0 && fcntl(fd, F_SETLK, &l) == 0);
	pid_t p = fork();
	if (!p) {
		struct flock q = { .l_type = F_WRLCK, .l_whence = SEEK_SET, .l_start = 15, .l_len = 1 };
		CHECKX(fcntl(fd, F_SETLK, &q) == -1 && (errno == EAGAIN || errno == EACCES));
		CHECKX(fcntl(fd, F_GETLK, &q) == 0 && q.l_type == F_WRLCK && q.l_pid == getppid() && q.l_start == 10);
		q = (struct flock){ .l_type = F_WRLCK, .l_whence = SEEK_SET, .l_start = 20, .l_len = 5 };
		CHECKX(fcntl(fd, F_SETLK, &q) == 0);
		(void)!write(f[1], "x", 1);
		q = (struct flock){ .l_type = F_RDLCK, .l_whence = SEEK_SET, .l_start = 10, .l_len = 1 };
		CHECKX(fcntl(fd, F_SETLKW, &q) == 0);
		_exit(0);
	}
	char c;
	CHECK(read(f[0], &c, 1) == 1);
	usleep(30000);
	l.l_type = F_UNLCK;
	CHECK(fcntl(fd, F_SETLK, &l) == 0 && child_ok(p));
	int g = open("lock", O_RDWR);
	CHECK(flock(fd, LOCK_EX) == 0);
	FAILS(EWOULDBLOCK, flock(g, LOCK_EX | LOCK_NB));
	CHECK(flock(fd, LOCK_UN) == 0 && flock(g, LOCK_EX | LOCK_NB) == 0);
	close(fd);
	close(g);
	close(f[0]);
	close(f[1]);
}

// ---- pipes and waiting ------------------------------------------------------------------

static void t_pipes(void)
{
	int f[2];
	char b[9000];
	CHECK(pipe2(f, O_NONBLOCK) == 0);
	FAILS(EAGAIN, read(f[0], b, 10));
	int n = 0, k;
	while ((k = write(f[1], b, 1000)) > 0) n += k;
	CHECK(errno == EAGAIN && n >= 60000);
	struct pollfd p[2] = { { f[0], POLLIN, 0 }, { f[1], POLLOUT, 0 } };
	CHECK(poll(p, 2, 0) == 1 && p[0].revents == POLLIN);
	while ((k = read(f[0], b, 9000)) > 0) n -= k;
	CHECK(n == 0);
	close(f[1]);
	CHECK(read(f[0], b, 1) == 0 && poll(p, 1, 0) == 1 && p[0].revents & POLLHUP);
	close(f[0]);
	CHECK(pipe(f) == 0);
	close(f[0]);
	signal(SIGPIPE, SIG_IGN);
	FAILS(EPIPE, write(f[1], "x", 1));
	signal(SIGPIPE, SIG_DFL);
	close(f[1]);
	CHECK(pipe(f) == 0);                                      // a lot of data between two processes
	pid_t c = fork();
	if (!c) {
		close(f[0]);
		for (int i = 0; i < 400; i++) { memset(b, i, 9000); CHECKX(write(f[1], b, 9000) == 9000); }
		_exit(0);
	}
	close(f[1]);
	long total = 0;
	while ((k = read(f[0], b, 7001)) > 0) { for (int i = 0; i < k; i += 501) CHECK(b[i] == (char)((total + i) / 9000)); total += k; }
	CHECK(total == 3600000 && child_ok(c));
	close(f[0]);
	CHECK(mkfifo("fifo", 0600) == 0);
	c = fork();
	if (!c) { int w = open("fifo", O_WRONLY); CHECKX(w >= 0 && write(w, "via fifo", 8) == 8); _exit(0); }
	int r = open("fifo", O_RDONLY);
	CHECK(r >= 0 && read(r, b, 100) == 8 && !memcmp(b, "via fifo", 8) && child_ok(c));
	close(r);
}

static void t_epoll(void)
{
	int ep = epoll_create1(0), ev = eventfd(0, EFD_NONBLOCK), tf = timerfd_create(CLOCK_MONOTONIC, 0);
	struct epoll_event e = { .events = EPOLLIN, .data.u64 = 1 }, out[4];
	uint64_t v = 3;
	CHECK(ep >= 0 && ev >= 0 && tf >= 0);
	CHECK(epoll_ctl(ep, EPOLL_CTL_ADD, ev, &e) == 0);
	FAILS(EEXIST, epoll_ctl(ep, EPOLL_CTL_ADD, ev, &e));
	CHECK(epoll_wait(ep, out, 4, 0) == 0);
	CHECK(write(ev, &v, 8) == 8 && epoll_wait(ep, out, 4, 1000) == 1 && out[0].data.u64 == 1 && out[0].events == EPOLLIN);
	CHECK(epoll_wait(ep, out, 4, 0) == 1);                    // still there
	CHECK(read(ev, &v, 8) == 8 && v == 3 && epoll_wait(ep, out, 4, 0) == 0);
	FAILS(EAGAIN, read(ev, &v, 8));
	e.events = EPOLLIN | EPOLLET;
	CHECK(epoll_ctl(ep, EPOLL_CTL_MOD, ev, &e) == 0);
	v = 1;
	CHECK(write(ev, &v, 8) == 8 && epoll_wait(ep, out, 4, 100) == 1 && epoll_wait(ep, out, 4, 0) == 0);
	CHECK(write(ev, &v, 8) == 8 && epoll_wait(ep, out, 4, 100) == 1);
	CHECK(epoll_ctl(ep, EPOLL_CTL_DEL, ev, 0) == 0);
	e = (struct epoll_event){ .events = EPOLLIN, .data.u64 = 2 };
	CHECK(epoll_ctl(ep, EPOLL_CTL_ADD, tf, &e) == 0);
	struct itimerspec it = { { 0, 0 }, { 0, 40000000 } };
	double s = now();
	CHECK(timerfd_settime(tf, 0, &it, 0) == 0 && epoll_wait(ep, out, 4, 3000) == 1 && out[0].data.u64 == 2);
	CHECK(now() - s > 0.035 && read(tf, &v, 8) == 8 && v == 1);
	s = now();
	CHECK(epoll_wait(ep, out, 4, 50) == 0 && now() - s >= 0.045);
	close(tf);
	sigset_t m, o;
	sigemptyset(&m);
	sigaddset(&m, SIGUSR2);
	sigprocmask(SIG_BLOCK, &m, &o);
	int sf = signalfd(-1, &m, 0);
	e.data.u64 = 3;
	CHECK(sf >= 0 && epoll_ctl(ep, EPOLL_CTL_ADD, sf, &e) == 0 && kill(getpid(), SIGUSR2) == 0 && epoll_wait(ep, out, 4, 1000) == 1);
	struct signalfd_siginfo si;
	CHECK(read(sf, &si, sizeof si) == sizeof si && si.ssi_signo == SIGUSR2 && (int)si.ssi_pid == getpid());
	sigprocmask(SIG_SETMASK, &o, 0);
	close(sf);
	int f[2];
	CHECK(pipe(f) == 0);
	fd_set r;
	FD_ZERO(&r);
	FD_SET(f[0], &r);
	struct timeval tv = { 0, 30000 };
	CHECK(select(f[0] + 1, &r, 0, 0, &tv) == 0 && !FD_ISSET(f[0], &r));
	(void)!write(f[1], "a", 1);
	FD_SET(f[0], &r);
	tv.tv_sec = 1;
	CHECK(select(f[0] + 1, &r, 0, 0, &tv) == 1 && FD_ISSET(f[0], &r));
	close(f[0]);
	close(f[1]);
	close(ep);
	close(ev);
}

static void t_badptr(void)                                        // wrong addresses must be answered, not crash anything
{
	void *no = (void *)16, *kern = (void *)0xffffffff80000000ul, *odd = (void *)0x8000000000000000ul;
	int fd = open("bad", O_CREAT | O_RDWR, 0600), f[2];
	for (int i = 0; i < 3; i++) {
		void *x = i == 0 ? no : i == 1 ? kern : odd;
		FAILS(EFAULT, write(fd, x, 100));
		FAILS(EFAULT, open(x, O_RDONLY));
		FAILS(EFAULT, syscall(SYS_newfstatat, AT_FDCWD, ".", x, 0));
		FAILS(EFAULT, syscall(SYS_pipe2, x, 0));
		FAILS(EFAULT, syscall(SYS_clock_gettime, 0, x));
		FAILS(EFAULT, syscall(SYS_rt_sigaction, SIGUSR1, x, 0, 8));
		FAILS(EFAULT, syscall(SYS_execve, "/bin/true", x, x));
		FAILS(EFAULT, syscall(SYS_getcwd, x, 100));
		FAILS(EFAULT, syscall(SYS_uname, x));
	}
	CHECK(write(fd, "abc", 3) == 3 && lseek(fd, 0, SEEK_SET) == 0);
	FAILS(EFAULT, read(fd, kern, 3));
	char *p = mmap(0, 2 * PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	munmap(p + PG, PG);
	CHECK(pipe(f) == 0 && write(f[1], p + PG - 10, 10) == 10);
	FAILS(EFAULT, write(f[1], p + PG - 10, 20));
	FAILS(ENOSYS, syscall(9999));
	FAILS(EINVAL, syscall(SYS_mmap, 0, PG, 3, MAP_PRIVATE, fd, 5));
	close(fd);
	close(f[0]);
	close(f[1]);
}

static void t_proc(void)
{
	char b[4096], want[64];
	int fd = open("/proc/self/stat", O_RDONLY);
	CHECK(fd >= 0 && read(fd, b, 4095) > 50 && atoi(b) == getpid());
	close(fd);
	fd = open("/proc/self/maps", O_RDONLY);
	int n = read(fd, b, 4095);
	CHECK(n > 0 && (b[n] = 0, strstr(b, " r-xp ")));
	close(fd);
	n = readlink("/proc/self/exe", b, 4095);
	CHECK(n > 0 && (b[n] = 0, strstr(b, "basic")));
	fd = open("pf", O_CREAT | O_RDWR, 0600);
	sprintf(want, "/proc/self/fd/%d", fd);
	n = readlink(want, b, 4095);
	CHECK(n > 0 && !memcmp(b + n - 3, "/pf", 3));
	int g = open(want, O_RDWR);
	CHECK(g >= 0 && write(g, "q", 1) == 1 && lseek(fd, 0, SEEK_END) == 1);
	close(fd);
	close(g);
	CHECK(prctl(PR_SET_NAME, "renamed") == 0 && prctl(PR_GET_NAME, b) == 0 && !strcmp(b, "renamed"));
	struct utsname u;
	CHECK(uname(&u) == 0 && !strcmp(u.machine, "x86_64"));
	cpu_set_t c;
	CHECK(sched_getaffinity(0, sizeof c, &c) == 0 && CPU_COUNT(&c) >= 1);
	CHECK(nice(3) == 3 && getpriority(PRIO_PROCESS, 0) == 3 && nice(-1) == 2);
	CHECK(nice(-2) == 0);
	CHECK(open("/dev/null", O_RDWR) >= 0);
	fd = open("/dev/zero", O_RDONLY);
	memset(b, 1, 100);
	CHECK(read(fd, b, 100) == 100 && b[99] == 0);
	close(fd);
	unsigned long r1 = 0, r2 = 0;
	CHECK(syscall(SYS_getrandom, &r1, 8, 0) == 8 && syscall(SYS_getrandom, &r2, 8, 0) == 8 && r1 != r2);
}

static int oa2(int d, const char *p, int fl, int rules) { struct open_how h = { .flags = fl, .resolve = rules }; return syscall(SYS_openat2, d, p, &h, sizeof h); }
static void t_openat2(void)
{
	CHECK(mkdir("in", 0755) == 0 && mkdir("in/deep", 0755) == 0 && close(open("in/deep/f", O_CREAT | O_WRONLY, 0644)) == 0 && close(open("out", O_CREAT | O_WRONLY, 0644)) == 0);
	CHECK(symlink("deep/f", "in/good") == 0 && symlink("../out", "in/bad") == 0 && symlink("/deep/f", "in/abs") == 0);
	int d = open("in", O_PATH | O_DIRECTORY), f;
	CHECK(d >= 0 && (f = oa2(d, "bad", O_RDONLY, 0)) >= 0 && close(f) == 0);
	CHECK((f = oa2(d, "good", O_RDONLY, RESOLVE_BENEATH)) >= 0 && close(f) == 0);
	CHECK((f = oa2(d, "deep/../deep/f", O_RDONLY, RESOLVE_BENEATH)) >= 0 && close(f) == 0);
	FAILS(EXDEV, oa2(d, "bad", O_RDONLY, RESOLVE_BENEATH));
	FAILS(EXDEV, oa2(d, "deep/../../out", O_RDONLY, RESOLVE_BENEATH));
	FAILS(EXDEV, oa2(d, "/etc/passwd", O_RDONLY, RESOLVE_BENEATH));
	FAILS(EXDEV, oa2(d, "abs", O_RDONLY, RESOLVE_BENEATH));
	CHECK((f = oa2(d, "abs", O_RDONLY, RESOLVE_IN_ROOT)) >= 0 && close(f) == 0);
	CHECK((f = oa2(d, "/../../deep/f", O_RDONLY, RESOLVE_IN_ROOT)) >= 0 && close(f) == 0);
	FAILS(ENOENT, oa2(d, "bad", O_RDONLY, RESOLVE_IN_ROOT));
	FAILS(ELOOP, oa2(d, "good", O_RDONLY, RESOLVE_NO_SYMLINKS));
	FAILS(ELOOP, oa2(AT_FDCWD, "/proc/self/fd/0", O_PATH, RESOLVE_NO_MAGICLINKS));
	FAILS(EXDEV, oa2(AT_FDCWD, "/proc/version", O_RDONLY, RESOLVE_NO_XDEV));
	FAILS(EINVAL, oa2(d, "good", O_RDONLY, 1 << 20));
	close(d);
}

// ---- sockets and pseudo terminals ----------------------------------------------------------

static int un(struct sockaddr_un *a, const char *name, int abstract)
{
	memset(a, 0, sizeof *a);
	a->sun_family = AF_UNIX;
	if (abstract)
		return 2 + 1 + snprintf(a->sun_path + 1, 100, "%s", name);
	snprintf(a->sun_path, sizeof a->sun_path, "%s", name);
	return sizeof *a;
}

static void t_socketpair(void)
{
	int s[2], v;
	char b[100];
	struct ucred c;
	socklen_t n = sizeof c;
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0);
	CHECK(write(s[0], "hello", 5) == 5 && write(s[0], " you", 4) == 4);
	CHECK(ioctl(s[1], FIONREAD, &v) == 0 && v == 9);
	CHECK(recv(s[1], b, 3, MSG_PEEK) == 3 && !memcmp(b, "hel", 3));
	CHECK(read(s[1], b, 7) == 7 && !memcmp(b, "hello y", 7) && read(s[1], b, 100) == 2);
	FAILS(EAGAIN, recv(s[1], b, 1, MSG_DONTWAIT));
	CHECK(getsockopt(s[0], SOL_SOCKET, SO_PEERCRED, &c, &n) == 0 && c.pid == getpid() && c.uid == geteuid());
	struct pollfd p = { s[1], POLLIN | POLLOUT, 0 };
	CHECK(poll(&p, 1, 0) == 1 && p.revents == POLLOUT);
	pid_t pid = fork();
	if (!pid) {                                               // much more than fits at once
		close(s[1]);
		char *big = malloc(3000000);
		for (int i = 0; i < 3000000; i++)
			big[i] = i * 7 % 251;
		CHECKX(write(s[0], big, 3000000) == 3000000);
		shutdown(s[0], SHUT_WR);
		CHECKX(read(s[0], b, 1) == 1 && b[0] == '!');
		_exit(0);
	}
	close(s[0]);
	int at = 0, k;
	char buf[7001];
	while ((k = read(s[1], buf, sizeof buf)) > 0)
		for (int i = 0; i < k; i++, at++)
			CHECK(buf[i] == (char)(at * 7 % 251));
	CHECK(k == 0 && at == 3000000 && write(s[1], "!", 1) == 1 && child_ok(pid));
	signal(SIGPIPE, SIG_IGN);
	FAILS(EPIPE, write(s[1], "x", 1));
	CHECK(poll(&p, 1, 0) == 1 && p.revents & POLLHUP && p.revents & POLLIN);
	close(s[1]);

	CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, s) == 0 && fcntl(s[0], F_GETFD) == FD_CLOEXEC);
	struct iovec io[2] = { { "ab", 2 }, { "cde", 3 } };
	CHECK(writev(s[0], io, 2) == 5 && send(s[0], "second", 6, 0) == 6);
	CHECK(read(s[1], b, 100) == 5 && !memcmp(b, "abcde", 5));     // packets stay packets
	CHECK(recv(s[1], b, 2, MSG_TRUNC) == 6 && !memcmp(b, "se", 2));
	struct timeval tv = { 0, 50000 };
	CHECK(setsockopt(s[1], SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) == 0);
	double t0 = now();
	FAILS(EAGAIN, read(s[1], b, 1));
	CHECK(now() - t0 > .045 && now() - t0 < 2);
	close(s[0]);
	CHECK(read(s[1], b, 1) == 0);
	close(s[1]);
}

static void t_fdpass(void)
{
	int s[2], p[2];
	char b[16], ctl[CMSG_SPACE(sizeof(int)) + CMSG_SPACE(sizeof(struct ucred))];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0 && pipe(p) == 0);
	struct iovec io = { "f", 1 };
	struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = ctl, .msg_controllen = CMSG_SPACE(sizeof(int)) };
	struct cmsghdr *c = CMSG_FIRSTHDR(&m);
	*c = (struct cmsghdr){ .cmsg_len = CMSG_LEN(sizeof(int)), .cmsg_level = SOL_SOCKET, .cmsg_type = SCM_RIGHTS };
	memcpy(CMSG_DATA(c), &p[1], sizeof(int));
	pid_t pid = fork();
	if (!pid) {
		CHECKX(sendmsg(s[0], &m, 0) == 1);
		_exit(0);
	}
	int fd = -1;
	CHECK(child_ok(pid) && close(p[1]) == 0);                 // now the only writing end is under way in the socket
	memset(ctl, 0, sizeof ctl);
	io.iov_base = b;
	io.iov_len = sizeof b;
	m.msg_controllen = sizeof ctl;
	CHECK(recvmsg(s[1], &m, MSG_CMSG_CLOEXEC) == 1 && b[0] == 'f' && !(m.msg_flags & MSG_CTRUNC));
	c = CMSG_FIRSTHDR(&m);
	CHECK(c && c->cmsg_type == SCM_RIGHTS);
	memcpy(&fd, CMSG_DATA(c), sizeof fd);
	CHECK(fd >= 0 && fcntl(fd, F_GETFD) == FD_CLOEXEC && write(fd, "through", 7) == 7 && close(fd) == 0);
	CHECK(read(p[0], b, 16) == 7 && read(p[0], b, 16) == 0);  // and then it is closed
	int on = 1;                                               // who sent it?
	CHECK(setsockopt(s[1], SOL_SOCKET, SO_PASSCRED, &on, sizeof on) == 0 && write(s[0], "w", 1) == 1);
	m.msg_controllen = sizeof ctl;
	CHECK(recvmsg(s[1], &m, 0) == 1 && (c = CMSG_FIRSTHDR(&m)) && c->cmsg_type == SCM_CREDENTIALS);
	CHECK(((struct ucred *)CMSG_DATA(c))->pid == getpid() && ((struct ucred *)CMSG_DATA(c))->uid == geteuid());
	// sockets inside sockets inside sockets, closed in one go
	int last = p[0];
	for (int i = 0; i < 200; i++) {
		int q[2];
		CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, q) == 0);
		io = (struct iovec){ "n", 1 };
		m.msg_control = ctl;
		m.msg_controllen = CMSG_SPACE(sizeof(int));
		c = CMSG_FIRSTHDR(&m);
		*c = (struct cmsghdr){ .cmsg_len = CMSG_LEN(sizeof(int)), .cmsg_level = SOL_SOCKET, .cmsg_type = SCM_RIGHTS };
		memcpy(CMSG_DATA(c), &last, sizeof last);
		if (sendmsg(q[0], &m, 0) != 1) {
			CHECK(errno == ETOOMANYREFS);             // Linux allows only a few levels
			close(q[0]);
			close(q[1]);
			break;
		}
		close(last);
		close(q[0]);
		last = q[1];
	}
	close(last);
	close(s[0]);
	close(s[1]);
}

static void t_sockets(void)
{
	struct sockaddr_un a, x;
	char name[80], b[64];
	socklen_t n;
	snprintf(name, sizeof name, "sock-%d", getpid());
	for (int abstract = 0; abstract < 2; abstract++) {
		int len = un(&a, name, abstract), l = socket(AF_UNIX, SOCK_STREAM, 0), c = socket(AF_UNIX, SOCK_STREAM, 0), v;
		FAILS(abstract ? ECONNREFUSED : ENOENT, connect(c, (void *)&a, len));
		CHECK(bind(l, (void *)&a, len) == 0);
		FAILS(ECONNREFUSED, connect(c, (void *)&a, len));     // nobody listens yet
		CHECK(listen(l, 5) == 0);
		int second = socket(AF_UNIX, SOCK_STREAM, 0);
		FAILS(EADDRINUSE, bind(second, (void *)&a, len));
		close(second);
		pid_t pid = fork();
		if (!pid) {
			close(l);
			usleep(20000);
			CHECKX(connect(c, (void *)&a, len) == 0 && write(c, "ping", 4) == 4 && read(c, b, 64) == 4 && !memcmp(b, "pong", 4));
			_exit(0);
		}
		close(c);
		struct pollfd p = { l, POLLIN, 0 };
		CHECK(poll(&p, 1, 3000) == 1 && p.revents == POLLIN);
		n = sizeof x;
		int s = accept(l, (void *)&x, &n);
		CHECK(s >= 0 && n == 2 && read(s, b, 64) == 4 && !memcmp(b, "ping", 4) && write(s, "pong", 4) == 4);
		CHECK(child_ok(pid) && read(s, b, 64) == 0);
		n = sizeof x;
		CHECK(getsockname(s, (void *)&x, &n) == 0 && n >= 7 && !memcmp(&x, &a, 7));
		n = sizeof v;
		CHECK(getsockopt(l, SOL_SOCKET, SO_ACCEPTCONN, &v, &n) == 0 && v == 1);
		c = socket(AF_UNIX, SOCK_STREAM, 0);
		CHECK(connect(c, (void *)&a, len) == 0);
		FAILS(EISCONN, connect(c, (void *)&a, len));
		close(l);                                             // with a connection nobody accepted
		CHECK(recv(c, b, 1, 0) <= 0);
		close(c);
		close(s);
		struct stat st;
		if (!abstract)
			CHECK(stat(name, &st) == 0 && S_ISSOCK(st.st_mode) && unlink(name) == 0);
	}
	// datagrams tell who sent them
	struct sockaddr_un d1, d2;
	int l1 = un(&d1, "one", 0), l2 = un(&d2, "two", 0), s1 = socket(AF_UNIX, SOCK_DGRAM, 0), s2 = socket(AF_UNIX, SOCK_DGRAM, 0);
	CHECK(bind(s1, (void *)&d1, l1) == 0 && bind(s2, (void *)&d2, l2) == 0);
	CHECK(sendto(s1, "abc", 3, 0, (void *)&d2, l2) == 3 && sendto(s1, "", 0, 0, (void *)&d2, l2) == 0);
	n = sizeof x;
	CHECK(recvfrom(s2, b, 64, 0, (void *)&x, &n) == 3 && !strcmp(x.sun_path, "one"));
	CHECK(recv(s2, b, 64, 0) == 0);
	CHECK(connect(s2, (void *)&d1, l1) == 0 && send(s2, "back", 4, 0) == 4 && recv(s1, b, 64, 0) == 4);
	close(s1);
	FAILS(ECONNREFUSED, send(s2, "x", 1, 0));
	close(s2);
	unlink("one");
	unlink("two");
	int pi[2];
	CHECK(pipe(pi) == 0);
	FAILS(ENOTSOCK, listen(pi[0], 1));
	close(pi[0]);
	close(pi[1]);
}

static void t_pty(void)
{
	int m, s, st;
	char b[256], name[64];
	struct winsize w = { 33, 99, 0, 0 };
	CHECK(openpty(&m, &s, name, NULL, &w) == 0 && !strncmp(name, "/dev/pts/", 9) && isatty(s) && !strcmp(ttyname(s), name));
	CHECK(write(m, "abx\177c\n", 6) == 6 && read(s, b, 99) == 4 && !memcmp(b, "abc\n", 4));      // with correcting
	usleep(20000);
	CHECK(read(m, b, 99) == 9 && !memcmp(b, "abx\b \bc\r\n", 9));
	CHECK(write(s, "out\n", 4) == 4 && read(m, b, 99) == 5 && !memcmp(b, "out\r\n", 5));
	close(s);
	FAILS(EIO, read(m, b, 1));
	close(m);
	struct stat sb;
	CHECK(stat(name, &sb) == -1);

	pid_t p = forkpty(&m, NULL, NULL, &w);                    // a program with a terminal of its own
	if (!p) {
		struct winsize x;
		int t = open("/dev/tty", O_RDWR);
		signal(SIGINT, SIG_DFL);
		if (t < 0 || ioctl(0, TIOCGWINSZ, &x) || x.ws_col != 99 || tcgetpgrp(0) != getpid())
			_exit(1);
		dprintf(t, "ready\n");
		for (;;)
			pause();
	}
	CHECK(p > 0 && read(m, b, 99) == 7 && !memcmp(b, "ready\r\n", 7));
	CHECK(write(m, "\3", 1) == 1 && waitpid(p, &st, 0) == p && WIFSIGNALED(st) && WTERMSIG(st) == SIGINT);     // Ctrl-C
	close(m);
	p = forkpty(&m, NULL, NULL, NULL);
	if (!p) {
		signal(SIGHUP, SIG_DFL);
		(void)!write(1, "x", 1);
		for (;;)
			pause();
	}
	CHECK(read(m, b, 99) == 1 && close(m) == 0 && waitpid(p, &st, 0) == p && WIFSIGNALED(st) && WTERMSIG(st) == SIGHUP);
	p = forkpty(&m, NULL, NULL, NULL);                        // a lot of output arrives completely
	if (!p) {
		char line[80];
		memset(line, 'l', 79);
		line[79] = '\n';
		for (int i = 0; i < 2000; i++)
			for (int k = 0, r; k < 80; k += r)
				if ((r = write(1, line + k, 80 - k)) <= 0)
					_exit(1);
		_exit(0);
	}
	long sum = 0, k;
	while ((k = read(m, b, sizeof b)) > 0)
		sum += k;
	CHECK(sum == 2000 * 81 && errno == EIO && child_ok(p));
	close(m);
}

#define T(n) { #n, t_##n }
static const struct { const char *name; void (*fn)(void); } tests[] = {
	T(mmap), T(mremap), T(protect), T(cow), T(stack), T(brk), T(filemap), T(fork), T(exec), T(groups), T(stop), T(orphan), T(ids), T(limits),
	T(threads), T(thread_exit), T(fpu), T(signals), T(altstack), T(restart), T(timers), T(files), T(names), T(openat2), T(dirs), T(big), T(locks), T(pipes), T(socketpair), T(fdpass), T(sockets), T(pty),
	T(epoll), T(badptr), T(proc),
};

int main(int argc, char **argv)
{
	int fails = 0, n = 0;
	char start[256];
	setvbuf(stdout, 0, _IONBF, 0);
	const char *base = getenv("TEST_DIR") ?: "/tmp";
	(void)!getcwd(start, sizeof start);
	for (unsigned i = 0; i < sizeof tests / sizeof tests[0]; i++) {
		int want = argc < 2;
		for (int k = 1; k < argc; k++) want |= !strcmp(argv[k], tests[i].name);
		if (!want) continue;
		snprintf(dir, sizeof dir, "%s/t-%d-%s", base, getpid(), tests[i].name);
		char cmd[128];
		double s = now();
		pid_t p = fork();                                 // each on its own, so one can't spoil the next
		if (!p) {
			if (mkdir(dir, 0755) || chdir(dir)) { printf("    no folder %s: %s\n", dir, strerror(errno)); _exit(98); }
			alarm(60);
			tests[i].fn();
			_exit(bad ? 1 : 0);
		}
		int st = 0;
		waitpid(p, &st, 0);
		int ok = WIFEXITED(st) && !WEXITSTATUS(st);
		printf("%s %-12s %5.0f ms", ok ? "ok  " : "FAIL", tests[i].name, (now() - s) * 1000);
		if (!ok) printf("  status %x", st);
		printf("\n");
		fails += !ok;
		n++;
		snprintf(cmd, sizeof cmd, "rm -rf %s", dir);
		(void)!system(cmd);
	}
	printf("%d tests, %d failed\n", n, fails);
	return fails;
}
