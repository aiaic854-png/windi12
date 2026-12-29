// Where the kernel begins, and its log.
#include "dev.h"
#include "fs.h"
#include "mm.h"
#include "sched.h"

static struct boot_info boot;
bool in_panic;

// ---- log --------------------------------------------------------------------------------

#define LOG_SIZE (256 * 1024)
static char log_ring[LOG_SIZE];
static u64 log_end;
static bool line_start = true;
extern struct waitq klog_wait;
struct waitq klog_wait = WAITQ_INIT(klog_wait);
static bool screen_on, serial_quiet;

static void emit(const char *s, size_t n, bool show)
{
	for (size_t i = 0; i < n; i++)
		log_ring[log_end++ % LOG_SIZE] = s[i];
	if (show || !serial_quiet || in_panic)
		serial_write(s, n);
	if (show && screen_on) {
		bool nl = n && s[n - 1] == '\n';
		console_write(s, n - nl);
		if (nl)
			console_write("\r\n", 2);
	}
}

static void vlog(bool show, const char *fmt, va_list ap)
{
	static char buf[1024];                            // the kernel lock (or being alone) protects it
	int n = MIN(vsnprintf(buf, sizeof buf, fmt, ap), (int)sizeof buf - 1);
	for (int i = 0; i < n;) {
		int e = i;
		while (e < n && buf[e] != '\n')
			e++;
		if (line_start) {
			char stamp[24];
			u64 t = now_ns() / 1000;
			emit(stamp, snprintf(stamp, sizeof stamp, "[%5lu.%06lu] ", t / 1000000, t % 1000000), show && !in_panic);
		}
		line_start = e < n;
		e = MIN(e + 1, n);
		emit(buf + i, e - i, show);
		i = e;
	}
	if (!in_panic)
		wake_all(&klog_wait);
}

void kprintf(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vlog(true, fmt, ap);
	va_end(ap);
}

void kdebug(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vlog(false, fmt, ap);
	va_end(ap);
}

u64 klog_end(void) { return log_end; }

size_t klog_read(char *buf, u64 from, size_t n, u64 *next)
{
	if (log_end > LOG_SIZE && from < log_end - LOG_SIZE)
		from = log_end - LOG_SIZE;
	size_t k = 0;
	while (k < n && from < log_end)
		buf[k++] = log_ring[from++ % LOG_SIZE];
	*next = from;
	return k;
}

// ---- when nothing works any more --------------------------------------------------------

extern const struct ksym { u64 addr; const char *name; } ksyms[] __attribute__((weak));
extern const u32 ksym_count __attribute__((weak));

const char *ksym(u64 a, u64 *off)
{
	extern u8 __text_end[];
	if (!&ksym_count || a < KERNEL_BASE || a >= (u64)__text_end)
		return NULL;
	u32 lo = 0, hi = ksym_count;
	while (hi - lo > 1) {
		u32 m = (lo + hi) / 2;
		if (ksyms[m].addr <= a)
			lo = m;
		else
			hi = m;
	}
	*off = a - ksyms[lo].addr;
	return ksyms[lo].name;
}

void backtrace(u64 rbp, u64 rip)
{
	u64 off;
	kprintf("called from:\n");
	for (int i = 0; i < 24; i++) {
		const char *s = ksym(rip, &off);
		if (s)
			kprintf("  %s+%lx\n", s, off);
		if (rbp < PHYS_BASE || rbp & 7)
			break;
		u64 *f = (u64 *)rbp;
		u64 *e = pte_walk(kernel_cr3, rbp, false);
		if (rbp >= VMALLOC_BASE && (!e || !(*e & PTE_P)))
			break;
		if (f[0] && (f[0] <= rbp || f[0] - rbp > KSTACK_SIZE))
			break;
		rip = f[1];
		rbp = f[0];
	}
}

void panic(const char *fmt, ...)
{
	va_list ap;
	cli();
	bool again = in_panic;
	in_panic = true;
	if (!again) {
		stop_other_cpus();
		udelay(10000);
		console_blank(false);
		kprintf("\n*** Windi has stopped: ");
		va_start(ap, fmt);
		vlog(true, fmt, ap);
		va_end(ap);
		kprintf(" ***\n");
		backtrace((u64)__builtin_frame_address(0), (u64)__builtin_return_address(0));
		kprintf("\nNothing more is written to the disks. Please note the lines above.\n");
		if (cmdline_has("panic=reboot")) {
			udelay(5000000);
			machine_reboot();
		}
		if (cmdline_has("panic=off"))
			machine_poweroff();
		kprintf("Switch the computer off and on again.\n");
	}
	for (;;)
		__asm__ volatile("cli; hlt");
}

// Without the kernel lock, because whoever has it may be the problem.
void show_state(struct regs *r)
{
	static volatile u32 turn;
	static const char *const states[] = { "waits for a processor", "runs", "sleeps", "waits", "is stopped", "has ended" };
	struct cpu *c = this_cpu();
	while (turn % cpu_count != c->id)
		cpu_pause();
	u64 off;
	kprintf("--- processor %u: %s[%d]%s%s\n", c->id, c->cur->name, c->cur->tid, c->locked ? ", has the kernel lock" : "", from_user(r) ? ", in the program" : "");
	if (!from_user(r))
		backtrace(r->rbp, r->rip);
	if (c->id == (u32)cpu_count - 1) {
		struct thread *t;
		extern struct list all_threads;
		list_for(t, &all_threads, all) {
			kprintf("%5d %-15s %s, cpu %d%s\n", t->tid, t->name, states[t->state], t->cpu, t->pending_kill ? ", to be ended" : "");
			if (t->state == T_RUNNING)
				continue;
			u64 *f = (u64 *)((u64 *)t->rsp)[5];     // the frame pointer that switch_stacks saved
			for (int i = 0; i < 7 && (u64)f > VMALLOC_BASE && (u64)f < t->kstack_top; i++) {
				const char *s = ksym(f[1], &off);
				kprintf(" %s", s ? s : "?");
				f = (u64 *)f[0];
			}
			kprintf("\n");
		}
		kprintf("memory: %lu pages free, %lu cached, %lu dirty, %lu anonymous\n", mem.free, mem.cached, mem.dirty, mem.anon);
		for (struct blockdev *d = blockdevs; d; d = d->next)
			if (!d->parent)
				kprintf("%s: %s waiting, %s active\n", d->name, list_empty(&d->queue) ? "nothing" : "requests", list_empty(&d->active) ? "nothing" : "requests");
	}
	__atomic_fetch_add(&turn, 1, __ATOMIC_SEQ_CST);
}

// ---- start-up options -------------------------------------------------------------------

bool cmdline_has(const char *w)
{
	size_t n = strlen(w);
	for (const char *s = boot.cmdline; *s;) {
		while (*s == ' ')
			s++;
		const char *e = s;
		while (*e && *e != ' ')
			e++;
		if ((size_t)(e - s) == n && !memcmp(s, w, n))
			return true;
		s = e;
	}
	return false;
}

bool cmdline_get(const char *key, char *buf, size_t max)
{
	size_t n = strlen(key);
	for (const char *s = boot.cmdline; *s;) {
		while (*s == ' ')
			s++;
		const char *e = s;
		while (*e && *e != ' ')
			e++;
		if ((size_t)(e - s) > n && !memcmp(s, key, n) && s[n] == '=') {
			size_t l = MIN((size_t)(e - s) - n - 1, max - 1);
			memcpy(buf, s + n + 1, l);
			buf[l] = 0;
			return true;
		}
		s = e;
	}
	return false;
}

const char *boot_cmdline(void) { return boot.cmdline; }

// ---- random numbers ---------------------------------------------------------------------
// xoshiro256**, started from the processor's own source where there is one, and stirred with
// the time of interrupts. Good for hash seeds and address layout.

static u64 rs[4];

static bool hw_random(u64 *v)
{
	u32 r[4];
	bool ok = false;
	cpuid(1, 0, r);
	if (!(r[2] >> 30 & 1))
		return false;
	for (int i = 0; i < 10 && !ok; i++)
		__asm__ volatile("rdrand %0; setc %1" : "=r"(*v), "=qm"(ok));
	return ok;
}

u64 random_u64(void)
{
	u64 hw;
	if (!rs[0] && !rs[1])
		for (int i = 0; i < 4; i++)
			rs[i] = (rdtsc() * 0x9e3779b97f4a7c15ull) ^ (wall_ns() << i * 7) ^ (hw_random(&hw) ? hw : 0) ^ (i + 1);
	rs[1] ^= rdtsc();
	if (hw_random(&hw))
		rs[2] ^= hw;
	u64 r = rs[1] * 5, t = rs[1] << 17;
	r = (r << 7 | r >> 57) * 9;
	rs[2] ^= rs[0];
	rs[3] ^= rs[1];
	rs[1] ^= rs[2];
	rs[0] ^= rs[3];
	rs[2] ^= t;
	rs[3] = rs[3] << 45 | rs[3] >> 19;
	return r;
}

void random_bytes(void *p, size_t n)
{
	u8 *b = p;
	while (n) {
		u64 v = random_u64();
		size_t k = MIN(n, sizeof v);
		memcpy(b, &v, k);
		b += k;
		n -= k;
	}
}

// ---- start ------------------------------------------------------------------------------

static void mount_root(void)
{
	char name[64];
	if (boot.initrd_size) {
		const u8 *img = phys_to_virt(boot.initrd_phys);
		int e = do_mount("tmpfs", NULL, "tmpfs", 0, "");
		if (!e)
			e = unpack_initrd(img, boot.initrd_size);
		if (e)
			panic("the start-up archive is damaged (%d)", e);
		pmm_add(boot.initrd_phys, boot.initrd_phys + ALIGN_UP(boot.initrd_size, PAGE_SIZE));
	} else {
		struct blockdev *b = NULL;
		int e = -ENODEV;
		// disks may take a moment to show up
		for (int tries = 0; tries < 100 && !b; tries++) {
			if (cmdline_get("root", name, sizeof name))
				b = blockdev_find(name);
			if (!b)
				b = ext2_find_uuid(boot.boot_uuid);
			if (!b)
				sleep_ms(100);
		}
		if (!b)
			panic("the disk Windi was started from has disappeared (no driver for it?)");
		// read only: init checks it first and then makes it writable
		e = do_mount(b->name, NULL, "ext2", MS_RDONLY, "");
		if (e)
			panic("the file system on %s can't be used (%d)", b->name, e);
	}
	struct dentry *dev;
	if (!path_lookup(root_dentry, "/dev", 0, &dev)) {
		do_mount("devfs", dev, "devfs", 0, "");
		dput(dev);
	}
}

void kmain(struct boot_info *bi)
{
	extern void smap_patch(void);
	if (bi->magic != BOOT_MAGIC || bi->version != BOOT_VERSION)
		for (;;)
			__asm__ volatile("cli; hlt");
	boot = *bi;
	serial_early_init();
	cpu_init(0);
	traps_init();
	klock();
	smap_patch();
	paging_init(&boot);
	fb_early(&boot.fb);
	screen_on = boot.fb.addr;
	acpi_init(boot.rsdp);
	apic_init();
	time_init();
	syscall_init();
	kprintf("Windi kernel %s, started by %s\n", WINDI_KERNEL_VERSION, boot.firmware == BOOT_FW_UEFI ? "UEFI" : "BIOS");
	kdebug("options: %s\n", boot.cmdline);
	for (u32 i = 0; i < boot.mem_count; i++)
		kdebug("memory %016lx-%016lx %s\n", boot.mem[i].base, boot.mem[i].base + boot.mem[i].len,
		       (const char *[]){ "?", "free", "reserved", "acpi", "nvs", "loader" }[boot.mem[i].type]);
	sched_init();
	smp_start();
	kprintf("%s, %d processor%s, %lu MB of memory\n", cpu_name(), cpu_count, cpu_count > 1 ? "s" : "", mem.total >> 8);

	pc_init();
	vfs_init();
	block_init();
	input_init();
	tty_init();
	fb_init();
	serial_init();
	ps2_init();
	pci_init();
	usb_init();
	pci_probe();
	extern void usb_settle(void);
	if (!boot.initrd_size || cmdline_has("testdisk"))
		usb_settle();                             // the disk we need may be a stick
	mount_root();
	kprintf("%lu MB of memory are free, starting the first program\n", mem.free >> 8);
	serial_quiet = !cmdline_has("debug");            // the line belongs to a terminal from now on
	start_init();
	thread_exit(0);
}
