// /proc: what the kernel knows, as text. ps, top, free, mount and many others read it.
#include "dev.h"
#include "fs.h"

// Each file is made when it is opened and then stays as it was, so a reader never sees two
// different states mixed up.
struct text { size_t n, max; char *buf; };

static void add(struct text *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void add(struct text *t, const char *fmt, ...)
{
	va_list ap;
	for (;;) {
		va_start(ap, fmt);
		size_t n = vsnprintf(t->buf + t->n, t->max - t->n, fmt, ap);
		va_end(ap);
		if (t->n + n < t->max) {
			t->n += n;
			return;
		}
		char *b = kmalloc(t->max * 2 + n);
		if (!b)
			return;
		memcpy(b, t->buf, t->n);
		kfree(t->buf);
		t->buf = b;
		t->max = t->max * 2 + n;
	}
}

struct entry {
	const char *name;
	u32 mode;
	void (*show)(struct text *t, struct proc *p, struct thread *th);
	ssize_t (*store)(struct proc *p, const char *s, size_t n);
	int kind;                                         // of links and directories
};
enum { K_FILE, K_CWD, K_ROOT, K_EXE, K_SELF, K_THREAD_SELF, K_MOUNTS, K_FD_DIR, K_FD, K_TASK_DIR, K_DIR, K_PID, K_TASK, K_FDINFO_DIR, K_FDINFO };

// what an inode stands for: kind in fs_flags, pid in block[0], fd or tid in block[1], entry in priv
static struct inode *make(struct super *sb, u32 mode, int kind, int pid, int sub, const struct entry *e);

// ---- the whole system -------------------------------------------------------------------

static void show_version(struct text *t, struct proc *p, struct thread *th)
{
	(void)p, (void)th;
	add(t, "Windi version %s (own kernel, not Linux) %s\n", WINDI_KERNEL_VERSION, __DATE__);
}

static void show_uptime(struct text *t, struct proc *p, struct thread *th)
{
	(void)p, (void)th;
	u64 up = now_ns() / 10000000, idle = 0;
	for (int i = 0; i < cpu_count; i++)
		idle += cpus[i].idle_ns;
	idle /= 10000000;
	add(t, "%lu.%02lu %lu.%02lu\n", up / 100, up % 100, idle / 100, idle % 100);
}

static void show_loadavg(struct text *t, struct proc *p, struct thread *th)
{
	(void)p, (void)th;
	u64 l[3];
	int n = 0, run = 0;
	struct thread *x;
	load_average(l);
	list_for(x, &all_threads, all) {
		n++;
		run += x->state <= T_RUNNING;
	}
	for (int i = 0; i < 3; i++)
		add(t, "%lu.%02lu ", l[i] >> 16, ((l[i] & 0xffff) * 100) >> 16);
	add(t, "%d/%d %d\n", run, n, current_thread()->tid);
}

static void show_meminfo(struct text *t, struct proc *p, struct thread *th)
{
	(void)p, (void)th;
	u64 blk = 0;
	for (struct blockdev *b = blockdevs; b; b = b->next)
		blk += b->inode ? b->inode->map.pages : 0;
	add(t, "MemTotal:       %8lu kB\nMemFree:        %8lu kB\nMemAvailable:   %8lu kB\nBuffers:        %8lu kB\nCached:         %8lu kB\n"
	       "SwapCached:            0 kB\nActive:         %8lu kB\nInactive:       %8lu kB\nSwapTotal:             0 kB\nSwapFree:              0 kB\n"
	       "Dirty:          %8lu kB\nAnonPages:      %8lu kB\nShmem:                 0 kB\nSlab:           %8lu kB\nSReclaimable:          0 kB\n"
	       "KernelStack:    %8lu kB\nPageTables:     %8lu kB\n",
	    mem.total * 4, mem.free * 4, (mem.free + mem.cached * 3 / 4) * 4, blk * 4, (mem.cached - MIN(blk, mem.cached)) * 4, mem.anon * 4,
	    mem.cached * 4, mem.dirty * 4, mem.anon * 4, mem.slab * 4, mem.stacks * 4, mem.tables * 4);
}

static void show_cpuinfo(struct text *t, struct proc *p, struct thread *th)
{
	(void)p, (void)th;
	u32 r[4], v[4];
	cpuid(0, 0, v);
	cpuid(1, 0, r);
	u32 fam = (r[0] >> 8 & 15) + (r[0] >> 20 & 255), model = (r[0] >> 4 & 15) | (r[0] >> 12 & 0xf0);
	static const char *const f1d[] = { "fpu", "vme", "de", "pse", "tsc", "msr", "pae", "mce", "cx8", "apic", 0, "sep", "mtrr", "pge", "mca", "cmov", "pat", "pse36", 0, "clflush", 0, 0, 0, "mmx", "fxsr", "sse", "sse2", "ss", "ht" };
	static const char *const f1c[] = { "pni", "pclmulqdq", 0, 0, 0, 0, 0, 0, 0, "ssse3", 0, 0, "fma", "cx16", 0, 0, 0, 0, 0, "sse4_1", "sse4_2", "x2apic", "movbe", "popcnt", 0, "aes", "xsave", 0, "avx", "f16c", "rdrand", "hypervisor" };
	for (int i = 0; i < cpu_count; i++) {
		add(t, "processor\t: %d\nvendor_id\t: %.4s%.4s%.4s\ncpu family\t: %u\nmodel\t\t: %u\nmodel name\t: %s\nstepping\t: %u\napicid\t\t: %u\ncpu cores\t: %d\nflags\t\t:",
		    i, (char *)&v[1], (char *)&v[3], (char *)&v[2], fam, model, cpu_name(), r[0] & 15, cpus[i].apic_id, cpu_count);
		for (u32 b = 0; b < ARRAY_LEN(f1d); b++)
			if (f1d[b] && r[3] >> b & 1)
				add(t, " %s", f1d[b]);
		for (u32 b = 0; b < ARRAY_LEN(f1c); b++)
			if (f1c[b] && r[2] >> b & 1)
				add(t, " %s", f1c[b]);
		add(t, "\naddress sizes\t: %u bits physical, 48 bits virtual\n\n", cpu_features.phys_bits);
	}
}

static void show_stat(struct text *t, struct proc *p, struct thread *th)
{
	(void)p, (void)th;
	u64 user = 0, sys = 0, idle = 0, irqs = 0, sw = 0;
	int run = 0;
	struct thread *x;
	list_for(x, &all_threads, all) {
		user += x->utime;
		sys += x->stime;
		sw += x->switches;
		run += x->state <= T_RUNNING;
	}
	struct proc *q;
	list_for(q, &all_procs, all) {
		user += q->utime + (q == init_proc ? q->cutime : 0);
		sys += q->stime + (q == init_proc ? q->cstime : 0);
	}
	for (int i = 0; i < cpu_count; i++) {
		idle += cpus[i].idle_ns;
		irqs += cpus[i].irqs;
	}
	u64 h = 10000000, busy = now_ns() * cpu_count - idle;
	add(t, "cpu  %lu 0 %lu %lu 0 0 0 0 0 0\n", user / h, sys / h, idle / h);
	for (int i = 0; i < cpu_count; i++) {
		u64 b = now_ns() - MIN(now_ns(), cpus[i].idle_ns), u = busy ? b * (user / 1000) / (busy / 1000 + 1) : 0;
		add(t, "cpu%d %lu 0 %lu %lu 0 0 0 0 0 0\n", i, u / h, (b - MIN(u, b)) / h, cpus[i].idle_ns / h);
	}
	add(t, "intr %lu\nctxt %lu\nbtime %lu\nprocesses %d\nprocs_running %d\nprocs_blocked 0\n", irqs, sw, (u64)((wall_ns() - now_ns()) / NSEC), proc_count, run);
}

static void show_mounts(struct text *t, struct proc *p, struct thread *th)
{
	(void)p, (void)th;
	char *b = kmalloc(8192);
	if (b) {
		mounts_text(b, 8192);
		add(t, "%s", b);
	}
	kfree(b);
}

static void show_filesystems(struct text *t, struct proc *p, struct thread *th)
{
	extern int filesystems_text(char *buf, size_t n);
	char b[256];
	(void)p, (void)th;
	filesystems_text(b, sizeof b);
	add(t, "%s", b);
}

static void show_partitions(struct text *t, struct proc *p, struct thread *th)
{
	(void)p, (void)th;
	add(t, "major minor  #blocks  name\n\n");
	for (struct blockdev *b = blockdevs; b; b = b->next)
		add(t, "%4u %7u %10lu %s\n", MAJOR(b->rdev), MINOR(b->rdev), b->sectors / 2, b->name);
}

static void show_disks(struct text *t, struct proc *p, struct thread *th)
{
	(void)p, (void)th;
	for (struct blockdev *b = blockdevs; b; b = b->next)
		if (!b->parent)
			add(t, "%s\t%lu\t%s\t%s\n", b->name, b->sectors >> 11, b->read_only ? "readonly" : b->removable ? "removable" : "fixed", b->model);
}

static void show_diskstats(struct text *t, struct proc *p, struct thread *th)
{
	(void)p, (void)th;
	for (struct blockdev *b = blockdevs; b; b = b->next)
		add(t, "%4u %7u %s %lu 0 %lu 0 %lu 0 %lu 0 0 0 0\n", MAJOR(b->rdev), MINOR(b->rdev), b->name, b->reads, b->read_sectors, b->writes, b->write_sectors);
}

static void show_vmstat(struct text *t, struct proc *p, struct thread *th)
{
	(void)p, (void)th;
	u64 in = 0, out = 0, faults = 0;
	for (struct blockdev *b = blockdevs; b; b = b->next) {
		if (!b->parent) {
			in += b->read_sectors / 2;
			out += b->write_sectors / 2;
		}
	}
	struct proc *q;
	list_for(q, &all_procs, all)
		faults += q->min_faults;
	add(t, "nr_free_pages %lu\nnr_anon_pages %lu\nnr_file_pages %lu\nnr_dirty %lu\nnr_slab_unreclaimable %lu\nnr_page_table_pages %lu\n"
	       "pgpgin %lu\npgpgout %lu\npswpin 0\npswpout 0\npgfault %lu\n",
	    mem.free, mem.anon, mem.cached, mem.dirty, mem.slab, mem.tables, in, out, faults);
}

static void show_cmdline(struct text *t, struct proc *p, struct thread *th)
{
	extern const char *boot_cmdline(void);
	(void)p, (void)th;
	add(t, "%s\n", boot_cmdline());
}

static void show_pci(struct text *t, struct proc *p, struct thread *th)
{
	(void)p, (void)th;
	for (struct pci_dev *d = pci_devices; d; d = d->next)
		add(t, "%02x:%02x.%x %04x:%04x class %02x%02x%02x %s\n", d->bus, d->slot, d->fn, d->vendor, d->device, d->class, d->subclass, d->prog,
		    d->driver ? d->driver->name : "-");
}

static void show_osrelease(struct text *t, struct proc *p, struct thread *th)
{
	extern const char *os_release(void);
	(void)p, (void)th;
	add(t, "%s\n", os_release());
}
static char hostname[65] = "windi";
char *get_hostname(void) { return hostname; }
static void show_hostname(struct text *t, struct proc *p, struct thread *th) { (void)p, (void)th; add(t, "%s\n", hostname); }
static ssize_t store_hostname(struct proc *p, const char *s, size_t n)
{
	(void)p;
	size_t k = 0;
	while (k < n && k < 64 && s[k] != '\n')
		k++;
	memcpy(hostname, s, k);
	hostname[k] = 0;
	return n;
}
static void show_32768(struct text *t, struct proc *p, struct thread *th) { (void)p, (void)th; add(t, "32768\n"); }
static void show_1(struct text *t, struct proc *p, struct thread *th) { (void)p, (void)th; add(t, "1\n"); }
static void show_0(struct text *t, struct proc *p, struct thread *th) { (void)p, (void)th; add(t, "0\n"); }
static void show_filemax(struct text *t, struct proc *p, struct thread *th) { (void)p, (void)th; add(t, "1048576\n"); }
static void show_uuid(struct text *t, struct proc *p, struct thread *th)
{
	(void)p, (void)th;
	static u64 a, b;
	if (!a)
		a = random_u64(), b = random_u64();
	add(t, "%08lx-%04lx-4%03lx-%04lx-%012lx\n", a >> 32, a >> 16 & 0xffff, a & 0xfff, (b >> 48 & 0x3fff) | 0x8000, b & 0xffffffffffff);
}
static ssize_t store_sysrq(struct proc *p, const char *s, size_t n)
{
	(void)p;
	if (!is_root())
		return -EPERM;
	switch (n ? *s : 0) {
	case 'c': *(volatile int *)16 = 1; break;         // a deliberate bug, to test what happens after one
	case 'p': panic("asked for by a program");
	case 'b': machine_reboot();
	case 's': sync_everything(); break;
	case 'm': kprintf("memory: %lu free of %lu MB\n", mem.free >> 8, mem.total >> 8); break;
	case 't': {
		struct thread *t;
		list_for(t, &all_threads, all)
			kprintf("%5d %-15s state %d\n", t->tid, t->name, t->state);
		break;
	}
	}
	return n;
}

// ---- processes --------------------------------------------------------------------------

static char state_char(struct proc *p, struct thread *th)
{
	if (p->zombie || !th)
		return 'Z';
	if (p->stopped)
		return 'T';
	bool run = th->state <= T_RUNNING;
	return run ? 'R' : th->state == T_WAITING ? 'D' : 'S';
}

static void show_pstat(struct text *t, struct proc *p, struct thread *th)
{
	u64 ut = p->utime, st = p->stime, mi = p->min_faults, ma = p->maj_faults, h = 10000000;
	struct thread *x;
	struct regs *r = th ? th->regs : NULL;
	list_for(x, &p->threads, in_proc)
		ut += x->utime, st += x->stime, mi += x->min_faults, ma += x->maj_faults;
	struct mm *m = p->mm;
	add(t, "%d (%s) %c %d %d %d %u %d 0 %lu 0 %lu 0 %lu %lu %lu %lu %d %d %d 0 %lu %lu %lu %lu 0 0 %lu %lx %lx 0 %lu 0 0 0 0 0 17 %d 0 0 0 0 0 0 0 %lu %lu %lu %lu 0 %d\n",
	    p->pid, p->comm, state_char(p, th), p->parent ? p->parent->pid : 0, p->pgid, p->sid, tty_dev(p->tty), p->tty ? tty_pgrp(p->tty) : -1,
	    mi, ma, ut / h, st / h, p->cutime / h, p->cstime / h, th ? 20 + th->nice : 20, th ? th->nice : 0, p->nthreads,
	    p->start / h, m ? m->total << 12 : 0, m ? m->rss : 0, ~0ul, m ? m->stack_top : 0, r ? r->rsp : 0, r ? r->rip : 0,
	    p->sig.set, th ? th->cpu : 0, m ? m->arg_start : 0, m ? m->arg_end : 0, m ? m->env_start : 0, m ? m->env_end : 0, p->exit_status);
}

static void show_statm(struct text *t, struct proc *p, struct thread *th)
{
	(void)th;
	struct mm *m = p->mm;
	add(t, "%lu %lu 0 0 0 %lu 0\n", m ? m->total : 0, m ? m->rss : 0, m ? m->total : 0);
}

static void show_status(struct text *t, struct proc *p, struct thread *th)
{
	struct mm *m = p->mm;
	char c = state_char(p, th);
	u64 ign = 0, cgt = 0;
	for (int i = 0; p->sighand && i < NSIG; i++) {
		if (p->sighand->act[i].handler == 1)
			ign |= 1ull << i;
		else if (p->sighand->act[i].handler)
			cgt |= 1ull << i;
	}
	add(t, "Name:\t%s\nUmask:\t%04o\nState:\t%c (%s)\nTgid:\t%d\nPid:\t%d\nPPid:\t%d\nTracerPid:\t0\nUid:\t%u\t%u\t%u\t%u\nGid:\t%u\t%u\t%u\t%u\nFDSize:\t%d\nGroups:\t",
	    th ? th->name : p->comm, p->fs ? p->fs->umask : 0, c, c == 'R' ? "running" : c == 'Z' ? "zombie" : c == 'T' ? "stopped" : c == 'D' ? "disk sleep" : "sleeping",
	    p->pid, th ? th->tid : p->pid, p->parent ? p->parent->pid : 0, p->cred.uid, p->cred.euid, p->cred.suid, p->cred.fsuid, p->cred.gid,
	    p->cred.egid, p->cred.sgid, p->cred.fsgid, p->files ? p->files->max : 0);
	for (int i = 0; i < p->cred.ngroups; i++)
		add(t, "%u ", p->cred.groups[i]);
	if (m) {
		u64 stk = 0, exe = 0, data = 0, lib = 0;
		struct vma *v;
		list_for(v, &m->vmas, node) {
			u64 k = (v->end - v->start) >> 10;
			if (v->flags & VM_STACK) stk += k;
			else if (v->flags & VM_EXEC) lib += k;
			else if (v->flags & VM_WRITE && !(v->flags & VM_SHARED)) data += k;
		}
		add(t, "\nVmPeak:\t%8lu kB\nVmSize:\t%8lu kB\nVmLck:\t       0 kB\nVmHWM:\t%8lu kB\nVmRSS:\t%8lu kB\nVmData:\t%8lu kB\nVmStk:\t%8lu kB\nVmExe:\t%8lu kB\nVmLib:\t%8lu kB\nVmSwap:\t       0 kB",
		    m->total * 4, m->total * 4, m->peak * 4, m->rss * 4, data, stk, exe, lib);
	}
	add(t, "\nThreads:\t%d\nSigQ:\t0/8192\nSigPnd:\t%016lx\nShdPnd:\t%016lx\nSigBlk:\t%016lx\nSigIgn:\t%016lx\nSigCgt:\t%016lx\nCapInh:\t0000000000000000\nCapPrm:\t%016lx\nCapEff:\t%016lx\nCapBnd:\t000001ffffffffff\nCapAmb:\t0000000000000000\nNoNewPrivs:\t%d\nSeccomp:\t0\nCpus_allowed:\t%lx\nCpus_allowed_list:\t0-%d\nvoluntary_ctxt_switches:\t%lu\nnonvoluntary_ctxt_switches:\t%lu\n",
	    p->nthreads, th ? th->sig.set : 0, p->sig.set, th ? th->blocked : 0, ign, cgt, p->cred.euid ? 0 : 0x1fffffffffful, p->cred.euid ? 0 : 0x1fffffffffful,
	    p->no_new_privs, th ? th->affinity & ((1ul << cpu_count) - 1) : 0, cpu_count - 1, th ? th->switches : 0, th ? th->preempted : 0);
}

static void show_comm(struct text *t, struct proc *p, struct thread *th) { add(t, "%s\n", th ? th->name : p->comm); }
static ssize_t store_comm(struct proc *p, const char *s, size_t n)
{
	if (p != cur_proc())
		return -EINVAL;
	size_t k = MIN(n, sizeof p->comm - 1);
	if (k && s[k - 1] == '\n')
		k--;
	memcpy(p->comm, s, k);
	p->comm[k] = 0;
	if (p->leader)
		memcpy(p->leader->name, p->comm, sizeof p->comm);
	return n;
}

static void add_memory(struct text *t, struct mm *m, u64 from, u64 to)
{
	// reads another program's memory: only pages that are there
	for (u64 a = from; a < to;) {
		u64 part = MIN(to - a, PAGE_SIZE - (a & (PAGE_SIZE - 1))), *e = pte_walk(m->cr3, a, false);
		if (e && *e & PTE_P && !(*e & PTE_SPECIAL)) {
			const char *s = (char *)phys_to_virt(*e & PTE_ADDR) + (a & (PAGE_SIZE - 1));
			add(t, "%*s", (int)part, "");
			memcpy(t->buf + t->n - part, s, part);
		}
		a += part;
	}
}
static void show_pcmdline(struct text *t, struct proc *p, struct thread *th) { (void)th; if (p->mm) add_memory(t, p->mm, p->mm->arg_start, p->mm->arg_end); }
static void show_environ(struct text *t, struct proc *p, struct thread *th)
{
	(void)th;
	if (p->mm && (is_root() || cur_proc()->cred.uid == p->cred.uid))
		add_memory(t, p->mm, p->mm->env_start, p->mm->env_end);
}

static void show_maps(struct text *t, struct proc *p, struct thread *th)
{
	(void)th;
	struct vma *v;
	char *path = kmalloc(PATH_MAX);
	if (p->mm && path && (is_root() || cur_proc()->cred.uid == p->cred.uid))
		list_for(v, &p->mm->vmas, node) {
			struct inode *i = v->file ? v->file->inode : NULL;
			add(t, "%lx-%lx %c%c%c%c %08lx %02x:%02x %lu ", v->start, v->end, v->flags & VM_READ ? 'r' : '-', v->flags & VM_WRITE ? 'w' : '-',
			    v->flags & VM_EXEC ? 'x' : '-', v->flags & VM_SHARED ? 's' : 'p', v->map ? v->offset : 0, i && i->sb ? MAJOR(i->sb->dev) : 0,
			    i && i->sb ? MINOR(i->sb->dev) : 0, i ? i->ino : 0);
			if (v->file && v->file->dentry)
				add(t, "%*s%s", 20, "", dentry_path(v->file->dentry, path, PATH_MAX));
			else if (v->flags & VM_STACK)
				add(t, "%*s[stack]", 20, "");
			else if (v->flags & VM_HEAP)
				add(t, "%*s[heap]", 20, "");
			add(t, "\n");
		}
	kfree(path);
}

static void show_limits(struct text *t, struct proc *p, struct thread *th)
{
	static const char *const n[] = { "Max cpu time", "Max file size", "Max data size", "Max stack size", "Max core file size", "Max resident set", "Max processes", "Max open files",
	                                 "Max locked memory", "Max address space", "Max file locks", "Max pending signals", "Max msgqueue size", "Max nice priority", "Max realtime priority", "Max realtime timeout" };
	(void)th;
	add(t, "%-26s%-21s%-21s%-10s\n", "Limit", "Soft Limit", "Hard Limit", "Units");
	for (int i = 0; i < RLIM_COUNT; i++) {
		char a[24] = "unlimited", b[24] = "unlimited";
		if (~p->limits[i].cur)
			snprintf(a, sizeof a, "%lu", p->limits[i].cur);
		if (~p->limits[i].max)
			snprintf(b, sizeof b, "%lu", p->limits[i].max);
		add(t, "%-26s%-21s%-21s\n", n[i], a, b);
	}
}

static void show_oom(struct text *t, struct proc *p, struct thread *th) { (void)th; add(t, "%d\n", p->oom_adj); }
static ssize_t store_oom(struct proc *p, const char *s, size_t n)
{
	bool neg = *s == '-';
	int v = strtou(s + neg, NULL, 10);
	v = neg ? -v : v;
	if (v < -1000 || v > 1000)
		return -EINVAL;
	if (v < p->oom_adj && !is_root())
		return -EACCES;
	p->oom_adj = v;
	return n;
}

static const struct entry root_entries[] = {
	{ "version", 0444, show_version, 0, 0 }, { "uptime", 0444, show_uptime, 0, 0 }, { "loadavg", 0444, show_loadavg, 0, 0 },
	{ "meminfo", 0444, show_meminfo, 0, 0 }, { "cpuinfo", 0444, show_cpuinfo, 0, 0 }, { "stat", 0444, show_stat, 0, 0 },
	{ "filesystems", 0444, show_filesystems, 0, 0 }, { "partitions", 0444, show_partitions, 0, 0 }, { "diskstats", 0444, show_diskstats, 0, 0 }, { "disks", 0444, show_disks, 0, 0 }, { "vmstat", 0444, show_vmstat, 0, 0 },
	{ "cmdline", 0444, show_cmdline, 0, 0 }, { "pci", 0444, show_pci, 0, 0 }, { "sysrq-trigger", 0200, 0, store_sysrq, 0 },
	{ "self", 0777, 0, 0, K_SELF }, { "thread-self", 0777, 0, 0, K_THREAD_SELF }, { "mounts", 0777, 0, 0, K_MOUNTS }, { "sys", 0555, 0, 0, K_DIR }, { 0 },
};
static const struct entry sys_entries[] = { { "kernel", 0555, 0, 0, K_DIR }, { "vm", 0555, 0, 0, K_DIR }, { "fs", 0555, 0, 0, K_DIR }, { 0 } };
static const struct entry kernel_entries[] = {
	{ "osrelease", 0444, show_osrelease, 0, 0 }, { "hostname", 0644, show_hostname, store_hostname, 0 }, { "pid_max", 0444, show_32768, 0, 0 },
	{ "threads-max", 0444, show_32768, 0, 0 }, { "ngroups_max", 0444, show_32768, 0, 0 }, { "cap_last_cap", 0444, show_1, 0, 0 },
	{ "random", 0555, 0, 0, K_DIR }, { 0 } };
static const struct entry random_entries[] = { { "boot_id", 0444, show_uuid, 0, 0 }, { "uuid", 0444, show_uuid, 0, 0 }, { 0 } };
static const struct entry vm_entries[] = { { "overcommit_memory", 0444, show_1, 0, 0 }, { "max_map_count", 0444, show_filemax, 0, 0 }, { "swappiness", 0444, show_0, 0, 0 }, { 0 } };
static const struct entry fs_entries[] = { { "file-max", 0444, show_filemax, 0, 0 }, { "pipe-max-size", 0444, show_filemax, 0, 0 }, { 0 } };
static const struct entry pid_entries[] = {
	{ "stat", 0444, show_pstat, 0, 0 }, { "statm", 0444, show_statm, 0, 0 }, { "status", 0444, show_status, 0, 0 }, { "comm", 0644, show_comm, store_comm, 0 },
	{ "cmdline", 0444, show_pcmdline, 0, 0 }, { "environ", 0400, show_environ, 0, 0 }, { "maps", 0444, show_maps, 0, 0 }, { "limits", 0444, show_limits, 0, 0 },
	{ "mounts", 0444, show_mounts, 0, 0 }, { "oom_score_adj", 0644, show_oom, store_oom, 0 }, { "cwd", 0777, 0, 0, K_CWD }, { "root", 0777, 0, 0, K_ROOT },
	{ "exe", 0777, 0, 0, K_EXE }, { "fd", 0500, 0, 0, K_FD_DIR }, { "task", 0555, 0, 0, K_TASK_DIR }, { 0 },
};

static const struct entry *entries_of(const struct entry *e)
{
	return !e ? root_entries : !strcmp(e->name, "sys") ? sys_entries : !strcmp(e->name, "kernel") ? kernel_entries : !strcmp(e->name, "vm") ? vm_entries :
	       !strcmp(e->name, "random") ? random_entries : fs_entries;
}

// ---- files ------------------------------------------------------------------------------

static struct proc *owner(struct inode *i, struct thread **th)
{
	struct proc *p = i->block[0] ? proc_find(i->block[0]) : NULL;
	if (th) {
		*th = p ? p->leader : NULL;
		if (p && i->block[1]) {
			struct thread *t = thread_find(i->block[1]);
			*th = t && t->proc == p ? t : NULL;
		}
	}
	return p;
}

static int text_open(struct inode *i, struct file *f)
{
	const struct entry *e = i->priv;
	struct thread *th;
	struct proc *p = owner(i, &th);
	if (i->block[0] && !p)
		return -ESRCH;
	if (!e->show)
		return 0;
	struct text *t = kmalloc(sizeof *t);
	if (!t)
		return -ENOMEM;
	*t = (struct text){ .max = 2048, .buf = kmalloc(2048) };
	if (!t->buf) {
		kfree(t);
		return -ENOMEM;
	}
	e->show(t, p, th);
	f->priv = t;
	return 0;
}

static void text_release(struct file *f)
{
	struct text *t = f->priv;
	if (t)
		kfree(t->buf);
	kfree(t);
}

static ssize_t text_read(struct file *f, void *user, size_t n, u64 *pos)
{
	struct text *t = f->priv;
	if (!*pos && t && t->n) {                         // read again from the start: show what is true now
		text_release(f);
		f->priv = NULL;
		int e = text_open(f->inode, f);
		if (e)
			return e;
		t = f->priv;
	}
	if (!t || *pos >= t->n)
		return 0;
	n = MIN(n, t->n - *pos);
	if (copy_to_user(user, t->buf + *pos, n))
		return -EFAULT;
	*pos += n;
	return n;
}

static ssize_t text_write(struct file *f, const void *user, size_t n, u64 *pos)
{
	const struct entry *e = f->inode->priv;
	char b[256];
	(void)pos;
	if (!e->store)
		return -EACCES;
	size_t k = MIN(n, sizeof b - 1);
	if (copy_from_user(b, user, k))
		return -EFAULT;
	b[k] = 0;
	struct proc *p = owner(f->inode, NULL);
	if (f->inode->block[0] && !p)
		return -ESRCH;
	return e->store(p, b, k);
}

static i64 text_seek(struct file *f, i64 off, int whence)
{
	i64 to = whence == 0 ? off : whence == 1 ? (i64)f->pos + off : -1;
	return to < 0 ? -EINVAL : (i64)(f->pos = to);
}

static const struct file_ops text_fops = { .open = text_open, .release = text_release, .read = text_read, .write = text_write, .seek = text_seek };

// ---- directories and links --------------------------------------------------------------

static struct dentry *follow(struct inode *i)
{
	struct proc *p = owner(i, NULL);
	if (!p)
		return ERR_PTR(-ENOENT);
	if (!is_root() && cur_proc()->cred.uid != p->cred.uid)
		return ERR_PTR(-EACCES);
	struct dentry *d = NULL;
	if (i->fs_flags == K_CWD && p->fs)
		d = p->fs->cwd;
	else if (i->fs_flags == K_ROOT && p->fs)
		d = p->fs->root;
	else if (i->fs_flags == K_EXE)
		d = p->exe;
	else if (i->fs_flags == K_FD && p->files && (int)i->block[2] < p->files->max && p->files->fd[i->block[2]])
		d = p->files->fd[i->block[2]]->dentry;
	return d ? dget(d) : ERR_PTR(-ENOENT);
}

static ssize_t follow_text(struct inode *i, char *buf, size_t n)
{
	struct dentry *d = follow(i);
	if (IS_ERR(d))
		return PTR_ERR(d);
	char *b = kmalloc(PATH_MAX);
	ssize_t l = -ENOMEM;
	if (b) {
		char *s = dentry_path(d, b, PATH_MAX);
		l = MIN(strlen(s), n);
		memcpy(buf, s, l);
	}
	kfree(b);
	dput(d);
	return l;
}

static ssize_t self_text(struct inode *i, char *buf, size_t n)
{
	char b[40];
	int l = i->fs_flags == K_MOUNTS ? snprintf(b, sizeof b, "self/mounts") : i->fs_flags == K_SELF ? snprintf(b, sizeof b, "%d", cur_proc()->pid) : snprintf(b, sizeof b, "%d/task/%d", cur_proc()->pid, current_thread()->tid);
	l = MIN((size_t)l, n);
	memcpy(buf, b, l);
	return l;
}

static int number(const char *s, int len)
{
	int v = 0;
	for (int i = 0; i < len; i++) {
		if (s[i] < '0' || s[i] > '9' || v > 10000000)
			return -1;
		v = v * 10 + s[i] - '0';
	}
	return len ? v : -1;
}

static struct inode *proc_lookup(struct inode *dir, const char *name, int len)
{
	int kind = dir->fs_flags, pid = dir->block[0], tid = dir->block[1], n = number(name, len);
	const struct entry *e = NULL;
	if (kind == K_DIR) {
		if (!dir->priv && n > 0 && proc_find(n))
			return make(dir->sb, S_IFDIR | 0555, K_PID, n, 0, NULL);
		e = entries_of(dir->priv);
	} else if (kind == K_PID || kind == K_TASK) {
		if (!proc_find(pid))
			return ERR_PTR(-ENOENT);
		e = pid_entries;
	} else if (kind == K_FD_DIR) {
		struct proc *p = proc_find(pid);
		if (!p || !p->files || n < 0 || n >= p->files->max || !p->files->fd[n])
			return ERR_PTR(-ENOENT);
		struct inode *i = make(dir->sb, S_IFLNK | 0700, K_FD, pid, tid, NULL);
		if (!IS_ERR(i))
			i->block[2] = n;
		return i;
	} else if (kind == K_TASK_DIR) {
		struct thread *t = n > 0 ? thread_find(n) : NULL;
		return t && t->proc && t->proc->pid == pid ? make(dir->sb, S_IFDIR | 0555, K_TASK, pid, n, NULL) : ERR_PTR(-ENOENT);
	}
	for (; e && e->name; e++) {
		if ((int)strlen(e->name) != len || memcmp(e->name, name, len))
			continue;
		if (kind == K_TASK && e->kind == K_TASK_DIR)
			break;
		bool isdir = e->kind == K_DIR || e->kind == K_FD_DIR || e->kind == K_TASK_DIR;
		return make(dir->sb, (isdir ? S_IFDIR : e->kind ? S_IFLNK : S_IFREG) | e->mode, e->kind, pid, tid, e);
	}
	return ERR_PTR(-ENOENT);
}

static int proc_readdir(struct inode *dir, u64 *pos, dir_emit fn, void *arg)
{
	int kind = dir->fs_flags, pid = dir->block[0];
	const struct entry *e = kind == K_DIR ? entries_of(dir->priv) : kind == K_PID || kind == K_TASK ? pid_entries : NULL;
	char b[16];
	u64 base = 2;
	for (u64 k = 0; e && e[k].name; k++, base++) {
		if (base < *pos || (kind == K_TASK && e[k].kind == K_TASK_DIR))
			continue;
		bool isdir = e[k].kind == K_DIR || e[k].kind == K_FD_DIR || e[k].kind == K_TASK_DIR;
		int r = fn(arg, e[k].name, strlen(e[k].name), base + 100, isdir ? 4 : e[k].kind ? 10 : 8, base + 1);
		if (r)
			return r;
		*pos = base + 1;
	}
	base = 100;
	if (kind == K_DIR && !dir->priv) {                // by number: processes may come and go while we read
		for (;;) {
			int from = *pos > base ? *pos - base : 0, best = 0;
			struct proc *p;
			list_for(p, &all_procs, all)
				if (p->pid > from && (!best || p->pid < best))
					best = p->pid;
			if (!best)
				break;
			int r = fn(arg, b, snprintf(b, sizeof b, "%d", best), 100000 + best, 4, base + best);
			if (r)
				return r;
			*pos = base + best;
		}
	} else if (kind == K_FD_DIR) {
		for (int i = *pos > base ? *pos - base : 0;; i++) {
			struct proc *p = proc_find(pid);
			if (!p || !p->files || i >= p->files->max)
				break;
			if (!is_root() && cur_proc()->cred.uid != p->cred.uid)
				return -EACCES;
			if (!p->files->fd[i])
				continue;
			int r = fn(arg, b, snprintf(b, sizeof b, "%d", i), 200000 + i, 10, base + i + 1);
			if (r)
				return r;
			*pos = base + i + 1;
		}
	} else if (kind == K_TASK_DIR) {
		for (;;) {                                // handing out a name may sleep, so look again every time
			struct proc *p = proc_find(pid);
			struct thread *t;
			int from = *pos > base ? *pos - base : 0, best = 0;
			if (p)
				list_for(t, &p->threads, in_proc)
					if (t->tid > from && (!best || t->tid < best))
						best = t->tid;
			if (!best)
				break;
			int r = fn(arg, b, snprintf(b, sizeof b, "%d", best), 300000 + best, 4, base + best);
			if (r)
				return r;
			*pos = base + best;
		}
	}
	return 0;
}

static int proc_getattr(struct inode *i)
{
	struct proc *p = owner(i, NULL);
	if (p) {
		i->uid = p->cred.euid;
		i->gid = p->cred.egid;
	}
	return 0;
}

static const struct inode_ops proc_dir_ops = { .lookup = proc_lookup, .readdir = proc_readdir, .getattr = proc_getattr };
static const struct inode_ops proc_link_ops = { .readlink = follow_text, .follow = follow, .getattr = proc_getattr };
static const struct inode_ops proc_self_ops = { .readlink = self_text };
static const struct inode_ops proc_file_ops = { .getattr = proc_getattr };

static struct inode *make(struct super *sb, u32 mode, int kind, int pid, int sub, const struct entry *e)
{
	static u64 ino = 1000000;
	struct inode *i = inode_new(sb, ino++);
	if (!i)
		return ERR_PTR(-ENOMEM);
	i->mode = mode;
	i->fs_flags = kind;
	i->block[0] = pid;
	i->block[1] = sub;
	i->priv = (void *)e;
	i->fleeting = kind != K_DIR && pid;               // processes change, so the name is not remembered
	if (pid)
		proc_getattr(i);
	if (S_ISDIR(mode)) {
		i->ops = &proc_dir_ops;
		i->nlink = 2;
	} else if (S_ISLNK(mode)) {
		i->ops = kind == K_SELF || kind == K_THREAD_SELF || kind == K_MOUNTS ? &proc_self_ops : &proc_link_ops;
	} else {
		i->ops = &proc_file_ops;
		i->fops = &text_fops;
	}
	return i;
}

static int proc_statfs(struct super *sb, u64 o[8])
{
	(void)sb;
	memset(o, 0, 64);
	o[0] = 0x9fa0;
	o[1] = PAGE_SIZE;
	o[7] = NAME_MAX;
	return 0;
}
static const struct super_ops proc_super = { .statfs = proc_statfs };

static int proc_mount(struct super *sb, const char *opts)
{
	(void)opts;
	sb->ops = &proc_super;
	struct inode *i = make(sb, S_IFDIR | 0555, K_DIR, 0, 0, NULL);
	if (IS_ERR(i))
		return PTR_ERR(i);
	sb->root = dentry_alone(i, "/");
	if (!sb->root)
		return -ENOMEM;
	sb->root->unhashed = false;
	return 0;
}

static struct fs_type proc_type = { .name = "proc", .mount = proc_mount };
void procfs_init(void) { fs_register(&proc_type); }
