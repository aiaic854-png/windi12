// The first program. It mounts what is needed, checks and repairs the disk, starts a shell on
// the screen and on the serial line, looks after processes whose parent has ended, and shuts
// everything down in order. Called as "poweroff", "reboot" or "halt" it asks process 1 for that.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static sigset_t news;
static int wanted;                      // what to do at the end: a reboot() command
static char cmdline[1024];
static char *const env[] = { "HOME=/root", "PATH=/usr/sbin:/usr/bin:/sbin:/bin", "TERM=linux", "LANG=C.UTF-8", NULL };

static void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	fflush(stdout);
}

static int option(const char *word)
{
	size_t n = strlen(word);
	for (char *s = cmdline; (s = strstr(s, word)); s += n)
		if ((s == cmdline || s[-1] == ' ') && (!s[n] || s[n] == ' ' || s[n] == '\n' || s[n - 1] == '='))
			return s - cmdline + n;
	return 0;
}

static void nothing(int sig) { (void)sig; }

// Sleeps until a program has ended or somebody wants to switch off, but not longer than "ms".
// All these signals are blocked otherwise, so none can come at the wrong moment and get lost.
static void wait_for_news(int ms)
{
	struct timespec t = { ms / 1000, ms % 1000 * 1000000l };
	int sig = sigtimedwait(&news, NULL, &t);
	if (sig > 0 && sig != SIGCHLD)
		wanted = sig == SIGUSR2 || sig == SIGTERM ? RB_POWER_OFF : sig == SIGUSR1 ? RB_HALT_SYSTEM : RB_AUTOBOOT;
}

static pid_t start(char *const argv[], const char *tty)
{
	pid_t pid = fork();
	if (pid)
		return pid;
	setsid();
	for (int s = 1; s < 32; s++)
		signal(s, SIG_DFL);
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	if (tty) {
		int fd = open(tty, O_RDWR);
		if (fd < 0)
			_exit(1);
		ioctl(fd, TIOCSCTTY, 0);
		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, 2);
		if (fd > 2)
			close(fd);
	}
	if (chdir(getenv("HOME") ?: "/root"))
		(void)!chdir("/");
	execve(argv[0], argv, env);
	say("init: %s: %s\n", argv[0], strerror(errno));
	_exit(127);
}

static int run(char *const argv[])
{
	int st = -1;
	pid_t p = start(argv, NULL), q;
	while ((q = waitpid(-1, &st, 0)) != p)
		if (q < 0 && errno != EINTR)
			return -1;
	return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

// The kernel mounts the root disk read only. It becomes writable once it is known to be in order.
static void check_root(void)
{
	char dev[64] = "", type[32] = "", mnt[64], line[256];
	FILE *f = fopen("/proc/mounts", "r");
	while (f && fgets(line, sizeof line, f))
		if (sscanf(line, "%63s %63s %31s", dev, mnt, type) == 3 && !strcmp(mnt, "/"))
			break;
	if (f)
		fclose(f);
	if (strncmp(type, "ext", 3))
		return;                                   // the live system runs from memory
	say("Checking the disk %s\n", dev);
	char *argv[] = { "/usr/sbin/e2fsck", "-p", dev, NULL };
	int r = run(argv);
	if (r >= 0 && r & 2) {
		say("The disk was repaired. Starting again.\n");
		sync();
		reboot(RB_AUTOBOOT);
	}
	if (r < 0 || r > 1) {
		say("\nThe disk %s needs your attention. It stays read only. Repair it with\n\n   e2fsck %s\n\nand then type: reboot\n\n", dev, dev);
		char *sh[] = { "/usr/bin/bash", "--norc", NULL };
		waitpid(start(sh, "/dev/console"), NULL, 0);
		reboot(RB_AUTOBOOT);
	}
	if (mount(NULL, "/", NULL, MS_REMOUNT | MS_NOATIME, NULL))
		say("init: the disk can't be made writable: %s\n", strerror(errno));
}

static void shut_down(int how)
{
	say("\nEnding all programs\n");
	kill(-1, SIGCONT);
	kill(-1, SIGTERM);
	for (int i = 0; i < 50; i++) {
		while (waitpid(-1, NULL, WNOHANG) > 0)
			;
		if (kill(-1, 0) && errno == ESRCH)
			break;
		usleep(100000);
	}
	kill(-1, SIGKILL);
	usleep(100000);
	while (waitpid(-1, NULL, WNOHANG) > 0)
		;
	sync();
	char *point[64], line[256], dev[128], mnt[128];
	int n = 0;
	FILE *f = fopen("/proc/mounts", "r");
	while (f && n < 64 && fgets(line, sizeof line, f))
		if (sscanf(line, "%127s %127s", dev, mnt) == 2 && strcmp(mnt, "/") && strcmp(mnt, "/dev") && strcmp(mnt, "/proc"))
			point[n++] = strdup(mnt);
	if (f)
		fclose(f);
	while (n--)
		if (umount(point[n]))
			say("%s is still in use\n", point[n]);
	if (mount(NULL, "/", NULL, MS_REMOUNT | MS_RDONLY, NULL))
		say("/ can't be made read only: %s\n", strerror(errno));
	sync();
	reboot(how);
}

static int ask_init(const char *me)
{
	int sig = !strcmp(me, "poweroff") ? SIGUSR2 : !strcmp(me, "reboot") ? SIGINT : SIGUSR1;
	if (kill(1, sig)) {
		fprintf(stderr, "%s: %s\n", me, strerror(errno));
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *me = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
	if (getpid() != 1)
		return ask_init(argc > 1 ? argv[1] : me);
	umask(022);
	int sigs[] = { SIGCHLD, SIGINT, SIGTERM, SIGUSR1, SIGUSR2 };      // SIGINT is also Ctrl+Alt+Del
	sigemptyset(&news);
	for (int i = 0; i < 5; i++) {
		signal(sigs[i], nothing);                 // so that nothing is thrown away
		sigaddset(&news, sigs[i]);
	}
	sigprocmask(SIG_BLOCK, &news, NULL);
	setsid();
	mount("proc", "/proc", "proc", MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL);
	int fd = open("/proc/cmdline", O_RDONLY);
	if (fd >= 0) {
		(void)!read(fd, cmdline, sizeof cmdline - 1);
		close(fd);
	}
	int recovery = option("recovery");
	if (!recovery)
		check_root();
	mount("tmpfs", "/run", "tmpfs", MS_NOSUID | MS_NODEV, "mode=755");
	mount("tmpfs", "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
	close(open("/run/utmp", O_CREAT | O_WRONLY, 0644));
	char name[65] = "windi";
	FILE *f = fopen("/etc/hostname", "r");
	if (f) {
		if (fscanf(f, "%64s", name) == 1)
			sethostname(name, strlen(name));
		fclose(f);
	}

	int at = option("run=");                          // run one command and switch off: for tests
	if (at) {
		char *cmd = strdup(cmdline + at);
		cmd[strcspn(cmd, " \n")] = 0;
		char *a[] = { "/usr/bin/bash", cmd, NULL };
		pid_t p = start(a, "/dev/console"), q;
		int st = 0;
		while (!wanted && (q = waitpid(-1, &st, WNOHANG)) != p && q >= 0)
			if (!q)
				wait_for_news(10000);
		if (wanted)
			shut_down(wanted);
		say("init: %s ended with %d\n", cmd, WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st));
		shut_down(RB_POWER_OFF);
	}

	struct { const char *tty; pid_t pid; time_t since; } line[2] = { { "/dev/tty1", 0, 0 }, { "/dev/ttyS0", 0, 0 } };
	char *login[] = { "/usr/bin/login", NULL }, *sh[] = { "/usr/bin/bash", "--login", NULL };
	char *rescue[] = { "/usr/sbin/sulogin", NULL };   // asks for the password of root, without PAM
	int installed = !access("/etc/windi-installed", F_OK);
	while (!wanted) {
		for (int i = 0; i < 2; i++) {
			if (line[i].pid || access(line[i].tty, F_OK))
				continue;
			if (time(NULL) - line[i].since < 1)
				usleep(1000000);          // don't spin if it can't start
			line[i].since = time(NULL);
			line[i].pid = start(!installed ? sh : recovery ? rescue : login, line[i].tty);
		}
		wait_for_news(60000);
		pid_t p;
		while ((p = waitpid(-1, NULL, WNOHANG)) > 0)
			for (int i = 0; i < 2; i++)
				if (line[i].pid == p)
					line[i].pid = 0;
	}
	shut_down(wanted);
	for (;;)
		pause();
}
