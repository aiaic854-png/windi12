// Load and abuse: stress SECONDS [files|memory|procs|threads|fuzz|oom ...]
// Every part checks its own results; the machine has to stay alive and correct.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pthread.h>
#include <pty.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static double until;
static unsigned long seed;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static unsigned rnd(void) { seed = seed * 6364136223846793005ul + 1442695040888963407ul; return seed >> 33; }
#define DIE(...) do { printf("    "); printf(__VA_ARGS__); printf(" (errno %d)\n", errno); fflush(stdout); _exit(1); } while (0)

// random operations on files; a model in memory says what must be there
static void files(int id)
{
	enum { N = 12, MAX = 300000 };
	static unsigned char *want[N];
	int size[N];
	char name[64], dir[32];
	sprintf(dir, "s%d", id);
	if (mkdir(dir, 0755) || chdir(dir)) DIE("mkdir %s", dir);
	for (int i = 0; i < N; i++) { want[i] = calloc(1, MAX); size[i] = -1; }
	unsigned char *b = malloc(MAX);
	long ops = 0;
	while (now() < until) {
		int i = rnd() % N, op = rnd() % 100, fd;
		sprintf(name, "f%d", i);
		ops++;
		if (size[i] < 0) {
			if ((fd = open(name, O_CREAT | O_EXCL | O_RDWR, 0600)) < 0) DIE("create %s", name);
			close(fd);
			size[i] = 0;
			memset(want[i], 0, MAX);
		} else if (op < 45) {
			int at = rnd() % (MAX - 70000), n = rnd() % (op < 5 ? 70000 : 3000) + 1, c = rnd();
			for (int k = 0; k < n; k++) b[k] = c + k * 7;
			if ((fd = open(name, O_RDWR)) < 0) DIE("open %s", name);
			if (op & 1) {
				if (pwrite(fd, b, n, at) != n) DIE("write");
			} else {
				if (at + n > size[i] && ftruncate(fd, at + n)) DIE("extend");
				unsigned char *m = mmap(0, at + n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
				if (m == MAP_FAILED) DIE("mmap");
				memcpy(m + at, b, n);
				munmap(m, at + n);
			}
			close(fd);
			memcpy(want[i] + at, b, n);
			if (at + n > size[i]) size[i] = at + n;
		} else if (op < 75) {
			struct stat st;
			if ((fd = open(name, O_RDONLY)) < 0) DIE("open %s", name);
			if (fstat(fd, &st) || st.st_size != size[i]) DIE("%s has %ld bytes, not %d", name, (long)st.st_size, size[i]);
			int at = size[i] ? rnd() % size[i] : 0, n = read(lseek(fd, at, SEEK_SET) >= 0 ? fd : -1, b, 65536);
			if (n != (size[i] - at < 65536 ? size[i] - at : 65536)) DIE("read %d", n);
			for (int k = 0; k < n; k++) if (b[k] != want[i][at + k]) DIE("%s/%s: byte %d is %02x, not %02x", dir, name, at + k, b[k], want[i][at + k]);
			close(fd);
		} else if (op < 85) {
			int n = rnd() % MAX;
			if (truncate(name, n)) DIE("truncate");
			if (n < size[i]) memset(want[i] + n, 0, size[i] - n);
			size[i] = n;
		} else if (op < 92) {
			if (unlink(name)) DIE("unlink");
			size[i] = -1;
		} else if (op < 98) {
			int j = rnd() % N;
			char other[64];
			sprintf(other, "f%d", j);
			if (i == j) continue;
			if (rename(name, other)) DIE("rename");
			unsigned char *t = want[j];
			want[j] = want[i];
			want[i] = t;
			size[j] = size[i];
			size[i] = -1;
		} else if ((fd = open(name, O_RDWR)) >= 0) {
			if (fsync(fd)) DIE("fsync");
			close(fd);
		}
	}
	for (int i = 0; i < N; i++) {
		sprintf(name, "f%d", i);
		if (size[i] < 0) continue;
		int fd = open(name, O_RDONLY), n = read(fd, b, MAX);
		if (n != size[i] || memcmp(b, want[i], n)) DIE("%s/%s is wrong at the end", dir, name);
		close(fd);
		unlink(name);
	}
	if (chdir("..") || rmdir(dir)) DIE("rmdir");
	(void)ops;
}

static void memory(int id)
{
	(void)id;
	while (now() < until) {
		int n = rnd() % 3000 + 1;
		unsigned *p = mmap(0, n * 4096l, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (p == MAP_FAILED) DIE("mmap");
		for (int i = 0; i < n; i++) p[i * 1024] = i ^ n;
		pid_t c = fork();
		if (c < 0) DIE("fork");
		if (!c) {
			for (int i = 0; i < n; i++) { if (p[i * 1024] != (unsigned)(i ^ n)) DIE("the child sees something else"); p[i * 1024] = 0; }
			_exit(0);
		}
		int a = rnd() % n;
		munmap(p + a * 1024, 4096);
		int s;
		waitpid(c, &s, 0);
		if (s) DIE("child %x", s);
		for (int i = 0; i < n; i++) if (i != a && p[i * 1024] != (unsigned)(i ^ n)) DIE("page %d of %d changed", i, n);
		munmap(p, n * 4096l);
	}
}

static void procs(int id)
{
	(void)id;
	while (now() < until) {
		int f[2], n = rnd() % 8 + 1, s;
		if (pipe(f)) DIE("pipe");
		for (int i = 0; i < n; i++) {
			pid_t c = fork();
			if (c < 0) DIE("fork");
			if (!c) {
				if (rnd() % 4 == 0) { dup2(f[1], 1); execl("/bin/echo", "echo", "-n", "x", (char *)0); _exit(1); }
				if (rnd() % 4 == 0) { if (write(f[1], "x", 1) != 1) _exit(1); raise(SIGKILL); }
				_exit(write(f[1], "x", 1) != 1);
			}
			seed += i;
		}
		close(f[1]);
		char b[16];
		int got = 0, k;
		while ((k = read(f[0], b, 16)) > 0) got += k;
		close(f[0]);
		if (got != n) DIE("%d of %d answers", got, n);
		for (int i = 0; i < n; i++) if (wait(&s) < 0 || (s && s != SIGKILL)) DIE("wait %x", s);
	}
}

static pthread_mutex_t mu[4];
static long sum[4];
static void *worker(void *a)
{
	unsigned long r = (long)a;
	long n = 0;
	while (now() < until) {
		for (int i = 0; i < 200; i++) {
			r = r * 1103515245 + 12345;
			int k = r >> 20 & 3;
			pthread_mutex_lock(&mu[k]);
			sum[k]++;
			pthread_mutex_unlock(&mu[k]);
			n++;
		}
		free(malloc(r >> 16 & 0xffff));
	}
	return (void *)n;
}
static void threads(int id)
{
	(void)id;
	pthread_t t[12];
	long total = 0;
	void *r;
	for (int i = 0; i < 4; i++) pthread_mutex_init(&mu[i], 0);
	for (long i = 0; i < 12; i++) if (pthread_create(&t[i], 0, worker, (void *)(i + 1))) DIE("thread");
	for (int i = 0; i < 12; i++) { pthread_join(t[i], &r); total += (long)r; }
	if (total != sum[0] + sum[1] + sum[2] + sum[3]) DIE("%ld counted, %ld expected", sum[0] + sum[1] + sum[2] + sum[3], total);
}

// an ordinary user calls the kernel with nonsense
static void fuzz(int id)
{
	(void)id;
	while (now() < until) {
		pid_t c = fork();
		if (!c) {
			char d[40];
			sprintf(d, "/tmp/fuzz%d", getpid());
			if (mkdir(d, 0777) == 0) (void)!chown(d, 65534, 65534), (void)!chdir(d);
			setgroups(0, 0);
			if (setresgid(65534, 65534, 65534) || setresuid(65534, 65534, 65534)) _exit(0);
			struct rlimit l = { 200 << 20, 200 << 20 }, np = { 60, 60 }, fs = { 4 << 20, 4 << 20 };
			setrlimit(RLIMIT_AS, &l);
			setrlimit(RLIMIT_NPROC, &np);
			setrlimit(RLIMIT_FSIZE, &fs);
			for (int s = 1; s < 32; s++) signal(s, SIG_DFL);
			setsid();
			struct itimerval it = { { 0, 0 }, { 1, 0 } };
			setitimer(ITIMER_REAL, &it, 0);
			int null = open("/dev/null", O_RDWR);
			dup2(null, 0), dup2(null, 1), dup2(null, 2);
			char *m = mmap(0, 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
			for (int i = 0; i < 65536; i++) m[i] = rnd();
			int sp[2];                        // something to call them on: numbers 3 to about 20
			for (int k = 1; k < 6; k++) if (k < 3 || k == 5) (void)!socketpair(AF_UNIX, k | SOCK_NONBLOCK * (rnd() & 1), 0, sp);
			int ls = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
			bind(ls, (void *)&(struct sockaddr_un){ AF_UNIX, "sock" }, sizeof(struct sockaddr_un));
			listen(ls, 3);
			connect(socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0), (void *)&(struct sockaddr_un){ AF_UNIX, "sock" }, sizeof(struct sockaddr_un));
			int ptm = open("/dev/ptmx", O_RDWR | O_NONBLOCK), zero = 0;
			ioctl(ptm, TIOCSPTLCK, &zero);
			ioctl(ptm, TIOCGPTPEER, O_RDWR | O_NONBLOCK);
			(void)!pipe2(sp, O_NONBLOCK), epoll_create1(0), eventfd(1, EFD_NONBLOCK), open("f", O_RDWR | O_CREAT, 0600);
			strcpy(m, "f");
			for (int k = 0; k < 8; k++) {     // some of it looks like buffers and headers of messages
				struct iovec *v = (void *)(m + 12288 + k * 512);
				for (int j = 0; j < 4; j++) v[j] = (struct iovec){ m + rnd() % 65536, rnd() % 3000 };
				struct msghdr *h = (void *)(m + 20480 + k * 4096);
				*h = (struct msghdr){ .msg_iov = v, .msg_iovlen = rnd() % 5, .msg_control = m + 16384, .msg_controllen = rnd() % 64 };
			}
			struct cmsghdr *ch = (void *)(m + 16384);
			*ch = (struct cmsghdr){ .cmsg_len = CMSG_LEN(8), .cmsg_level = SOL_SOCKET, .cmsg_type = SCM_RIGHTS };
			((int *)CMSG_DATA(ch))[0] = 3, ((int *)CMSG_DATA(ch))[1] = 4;
			strcpy(m + 4096, "/proc/self/fd/0");
			strcpy(m + 8192, ".");
			for (int i = 0; i < 4000; i++) {
				long a[6];
				int nr = rnd() % 4 ? rnd() % 460 : 41 + rnd() % 15;
				if (nr == SYS_exit || nr == SYS_exit_group || nr == SYS_pause || nr == SYS_rt_sigreturn || nr == SYS_vfork) continue;
				for (int k = 0; k < 6; k++)
					switch (rnd() % 12) {
					case 0: a[k] = 0; break;
					case 1: a[k] = -1; break;
					case 2: a[k] = rnd() % 24; break;
					case 3: a[k] = 1ul << rnd() % 64; break;
					case 4: a[k] = (long)m; break;
					case 5: a[k] = (long)m + 4096 * (rnd() % 16); break;
					case 6: a[k] = (long)m + rnd() % 65536; break;
					case 7: a[k] = 0xffffffff80000000ul + rnd(); break;
					case 8: a[k] = (long)m + 65536 - rnd() % 64; break;
					case 9: a[k] = rnd(); break;
					case 10: a[k] = (long)rnd() << 32 | rnd(); break;
					default: a[k] = rnd() % 4096;
					}
				if (rnd() % 2) a[0] = 3 + rnd() % 20;
				if ((nr == SYS_kill || nr == SYS_tkill || nr == SYS_tgkill) && (int)a[0] <= 1) continue;
				syscall(nr, a[0], a[1], a[2], a[3], a[4], a[5]);
			}
			_exit(0);
		}
		if (c < 0) DIE("fork");
		int s;
		double t = now();
		while (waitpid(c, &s, WNOHANG) == 0) { usleep(2000); if (now() - t > 20) DIE("process %d can't be ended", c); if (now() - t > 3) kill(c, SIGKILL); }
		kill(-c, SIGKILL);
		seed += c;
	}
}

// two programs and a socket, or a terminal, between them
static void ipc(int id)
{
	static char out[70000], in[70000];
	while (now() < until) {
		int s[2], type = (int[]){ SOCK_STREAM, SOCK_SEQPACKET, SOCK_DGRAM }[rnd() % 3], total = 1 + rnd() % 60;
		unsigned long start = seed;
		if (id % 2) {
			if (openpty(&s[0], &s[1], 0, 0, 0)) DIE("openpty");
			struct termios t;
			tcgetattr(s[1], &t);
			cfmakeraw(&t);
			tcsetattr(s[1], TCSANOW, &t);
			type = SOCK_STREAM;
		} else if (socketpair(AF_UNIX, type, 0, s)) DIE("socketpair");
		pid_t c = fork();
		if (c < 0) DIE("fork");
		if (!c) {                                 // sends pieces of random length
			close(s[0]);
			for (int i = 0; i < total; i++) {
				int n = 1 + rnd() % (id % 2 ? 9000 : 60000);
				for (int k = 0; k < n; k++) out[k] = i + k;
				for (int k = 0, r; k < n; k += r) if ((r = write(s[1], out + k, n - k)) <= 0) DIE("write %d", n);
			}
			if (id % 2 && read(s[1], in, 1) != 1) DIE("the end");       // a terminal forgets what is unread
			_exit(0);
		}
		close(s[1]);
		seed = start;
		for (int i = 0; i < total; i++) {
			int n = 1 + rnd() % (id % 2 ? 9000 : 60000), k = 0, r;
			while (k < n && (r = read(s[0], in + k, type == SOCK_STREAM ? n - k : (int)sizeof in)) > 0) k += r;
			if (k != n) DIE("%d instead of %d bytes", k, n);
			for (k = 0; k < n; k++) if (in[k] != (char)(i + k)) DIE("wrong byte");
		}
		if (id % 2 && write(s[0], "x", 1) != 1) DIE("the end");
		int st;
		if (waitpid(c, &st, 0) != c || st) DIE("status %x", st);
		close(s[0]);
	}
}

static void oom(int id)                                           // takes all memory there is; only the greedy one may die
{
	(void)id;
	for (int i = 0; i < 3 && now() < until + 30; i++) {
		pid_t c = fork();
		if (!c) { for (;;) { char *p = malloc(1 << 20); if (!p) _exit(0); memset(p, 1, 1 << 20); } }
		int s;
		if (waitpid(c, &s, 0) != c || (s && !WIFSIGNALED(s))) DIE("status %x", s);
	}
}

static const struct { const char *name; void (*fn)(int); int copies; } parts[] = {
	{ "files", files, 4 }, { "memory", memory, 3 }, { "procs", procs, 3 }, { "threads", threads, 2 }, { "fuzz", fuzz, 3 }, { "ipc", ipc, 4 }, { "oom", oom, 1 },
};

int main(int argc, char **argv)
{
	double secs = argc > 1 ? atof(argv[1]) : 10;
	int bad = 0, n = 0;
	pid_t who[64];
	const char *name[64];
	setvbuf(stdout, 0, _IONBF, 0);
	until = now() + secs;
	for (unsigned i = 0; i < sizeof parts / sizeof parts[0]; i++) {
		int want = argc < 3 && strcmp(parts[i].name, "oom");
		for (int k = 2; k < argc; k++) want |= !strcmp(argv[k], parts[i].name);
		for (int k = 0; want && k < parts[i].copies; k++) {
			seed = i * 1000 + k + time(0) * 77777;
			pid_t p = fork();
			if (!p) { parts[i].fn(k); _exit(0); }
			name[n] = parts[i].name;
			who[n++] = p;
		}
	}
	for (int i = 0; i < n; i++) {
		int s;
		waitpid(who[i], &s, 0);
		if (s) { printf("FAIL stress %s, status %x\n", name[i], s); bad++; }
	}
	printf("%s stress, %d programs for %.0f s\n", bad ? "FAIL" : "ok  ", n, secs);
	return bad;
}
