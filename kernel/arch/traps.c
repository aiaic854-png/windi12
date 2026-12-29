// Exceptions and interrupts.
#include "arch.h"
#include "mm.h"
#include "sched.h"

struct gate { u16 off0, sel; u8 ist, type; u16 off1; u32 off2, zero; } PACKED;
static struct gate idt[256] ALIGNED(16);
extern u8 trap_stubs[];

static struct handler { irq_fn fn; void *arg; } handlers[256];

static const char *const names[] = {
	"divide error", "debug", "NMI", "breakpoint", "overflow", "bound range", "invalid instruction", "no FPU",
	"double fault", "", "bad TSS", "segment missing", "stack fault", "general protection fault", "page fault", "",
	"x87 error", "misaligned access", "machine check", "SIMD error",
};

void traps_init(void)
{
	static bool filled;
	for (int i = 0; !filled && i < 256; i++) {
		u64 a = (u64)trap_stubs + i * 16;
		// NMI, double fault and machine check get stacks of their own
		u8 ist = i == 2 ? 1 : i == 8 ? 2 : i == 18 ? 3 : 0;
		idt[i] = (struct gate){ a, SEL_KCODE, ist, i == 3 || i == 4 ? 0xee : 0x8e, a >> 16, a >> 32, 0 };
	}
	filled = true;
	struct { u16 size; u64 base; } PACKED d = { sizeof idt - 1, (u64)idt };
	__asm__ volatile("lidt %0" : : "m"(d));
}

int irq_vector(irq_fn fn, void *arg)
{
	for (int v = VEC_MSI; v < VEC_TIMER; v++) {
		if (!handlers[v].fn) {
			handlers[v] = (struct handler){ fn, arg };
			return v;
		}
	}
	return -ENOSPC;
}

void irq_set(int vec, irq_fn fn, void *arg) { handlers[vec] = (struct handler){ fn, arg }; }

bool irq_dispatch(int vec)
{
	if (!handlers[vec].fn)
		return false;
	handlers[vec].fn(handlers[vec].arg);
	return true;
}

static void dump(struct regs *r, const char *what)
{
	struct thread *t = current_thread();
	u64 off;
	kprintf("\n%s (error %lx) on processor %u in %s[%d]\n", what, r->err, this_cpu()->id, t ? t->name : "start-up", t ? t->tid : 0);
	const char *s = from_user(r) ? NULL : ksym(r->rip, &off);
	kprintf("rip %016lx %s%s%lx  cs %lx  flags %lx  cr2 %lx\n", r->rip, s ? s : "", s ? "+" : "", s ? off : 0, r->cs, r->rflags, read_cr2());
	kprintf("rax %016lx rbx %016lx rcx %016lx rdx %016lx\n", r->rax, r->rbx, r->rcx, r->rdx);
	kprintf("rsi %016lx rdi %016lx rbp %016lx rsp %016lx\n", r->rsi, r->rdi, r->rbp, r->rsp);
	kprintf("r8  %016lx r9  %016lx r10 %016lx r11 %016lx\n", r->r8, r->r9, r->r10, r->r11);
	kprintf("r12 %016lx r13 %016lx r14 %016lx r15 %016lx\n", r->r12, r->r13, r->r14, r->r15);
}

struct fixup { u64 at, to; };
extern const struct fixup __extable_start[], __extable_end[];

static bool fix(struct regs *r)
{
	for (const struct fixup *f = __extable_start; f < __extable_end; f++) {
		if (f->at == r->rip) {
			r->rip = f->to;
			return true;
		}
	}
	return false;
}

// A bug in the kernel. If it happened on behalf of a program and that program holds no
// kernel locks, only the program has to go; everything else can carry on.
static void kernel_bug(struct regs *r, const char *what)
{
	dump(r, what);
	backtrace(r->rbp, r->rip);
	struct thread *t = current_thread();
	if (r->vec != 8 && r->vec != 2 && r->vec != 18 && t && t->proc && t->proc->pid != 1 && !t->mutexes && !t->in_irq) {
		kprintf("ending %s[%d], the rest of the system goes on\n", t->name, t->tid);
		exit_group(SIGSEGV);
	}
	panic("%s in the kernel", what);
}

static void page_fault(struct regs *r)
{
	u64 addr = read_cr2();
	struct thread *t = current_thread();
	int how = (r->err & 2 ? FAULT_WRITE : 0) | (r->err & 16 ? FAULT_EXEC : 0) | (r->err & 4 ? FAULT_USER : 0);
	if (addr < USER_TOP + PAGE_SIZE && t && t->proc && t->proc->mm && !t->in_irq) {
		int sig = vm_fault(t->proc->mm, addr, how, r->rsp);
		if (!sig)
			return;
		if (!from_user(r)) {
			if (fix(r))
				return;
		} else {
			kdebug("%s[%d]: %s at %lx, rip %lx, rsp %lx\n", t->name, t->tid,
			       how & FAULT_EXEC ? "can't run code" : how & FAULT_WRITE ? "can't write" : "can't read", addr, r->rip, r->rsp);
			signal_fault(t, sig, r->err & 1 ? 2 : 1, addr, r);
			return;
		}
	} else if (from_user(r)) {
		signal_fault(t, SIGSEGV, 1, addr, r);
		return;
	}
	kernel_bug(r, addr < 4096 ? "null pointer" : "page fault");
}

static void exception(struct regs *r)
{
	int vec = r->vec;
	if (vec == 14) {
		page_fault(r);
		return;
	}
	if (vec == 2) {
		if (in_panic)
			for (;;)
				__asm__ volatile("cli; hlt");
		extern void show_state(struct regs *r);
		show_state(r);                            // somebody asks what is going on
		return;
	}
	const char *name = vec < (int)ARRAY_LEN(names) ? names[vec] : "unknown exception";
	if (vec == 18)
		panic("the processor reports a hardware error (machine check)");
	if (!from_user(r)) {
		if (vec == 13 && fix(r))
			return;
		if (vec == 8)
			dump(r, "double fault, probably the kernel stack is full");
		kernel_bug(r, name);
		return;
	}
	struct thread *t = current_thread();
	int sig = SIGSEGV, code = 128;
	if (vec == 0) sig = SIGFPE, code = 1;
	else if (vec == 1 || vec == 3) sig = SIGTRAP, code = 1;
	else if (vec == 6) sig = SIGILL, code = 2;
	else if (vec == 16 || vec == 19) sig = SIGFPE, code = 7;
	else if (vec == 17) sig = SIGBUS, code = 1;
	kdebug("%s[%d]: %s at %lx (error %lx)\n", t->name, t->tid, name, r->rip, r->err);
	signal_fault(t, sig, code, r->rip, r);
}

// Called for everything that is not a system call.
void trap(struct regs *r)
{
	struct cpu *c = this_cpu();
	if (cpu_features.smap)
		__asm__ volatile("clac");
	if (r->vec == VEC_TLB) {                          // must work without the kernel lock
		tlb_handle();
		lapic_eoi();
		return;
	}
	if (r->vec == VEC_STOP)
		for (;;)
			__asm__ volatile("cli; hlt");
	if (r->vec == 2 || r->vec == 8 || r->vec == 18) { // on a stack of their own: never sleep here
		exception(r);
		return;
	}
	bool took = !c->locked;
	if (took)
		klock();
	struct thread *t = current_thread();
	if (from_user(r)) {
		thread_enter_kernel(t, r);
		t->syscall_nr = -1;
	}
	if (r->vec < 32) {
		exception(r);
	} else {
		c->irqs++;
		if (t)
			t->in_irq++;
		if (r->vec == VEC_TIMER)
			sched_timer();
		else if (r->vec == VEC_WAKE)
			c->need_resched = c->need_resched || c->idle_wait;
		else if (r->vec != VEC_SPURIOUS && !irq_dispatch(r->vec))
			kdebug("unexpected interrupt %lx\n", r->vec);
		if (r->vec != VEC_SPURIOUS)
			lapic_eoi();
		if (t)
			t->in_irq--;
	}
	if (from_user(r))
		exit_to_user(r);
	if (took)
		kunlock();
}

int copy_from_user(void *d, const void *user, size_t n)
{
	extern u64 user_copy(void *to, const void *from, u64 n);
	if (n > USER_TOP || (u64)user > USER_TOP - n)
		return -EFAULT;
	return user_copy(d, user, n) ? -EFAULT : 0;
}

int copy_to_user(void *user, const void *s, size_t n)
{
	extern u64 user_copy(void *to, const void *from, u64 n);
	if (n > USER_TOP || (u64)user > USER_TOP - n)
		return -EFAULT;
	return user_copy(user, s, n) ? -EFAULT : 0;
}

int zero_user(void *user, size_t n)
{
	extern u64 user_clear(void *to, u64 n);
	if (n > USER_TOP || (u64)user > USER_TOP - n)
		return -EFAULT;
	return user_clear(user, n) ? -EFAULT : 0;
}

ssize_t strncpy_from_user(char *d, const char *user, size_t n)
{
	size_t done = 0;
	while (done < n) {
		// up to the end of a page at a time: what follows the string may not be mapped
		size_t part = MIN(n - done, PAGE_SIZE - ((u64)(user + done) & (PAGE_SIZE - 1)));
		if (copy_from_user(d + done, user + done, part))
			return -EFAULT;
		size_t l = strnlen(d + done, part);
		if (l < part)
			return done + l;
		done += part;
	}
	return -ENAMETOOLONG;
}

// the instructions that open and close access to program memory exist only with SMAP
void smap_patch(void)
{
	extern u8 stac_patch[], stac_patch2[], clac_patch[], clac_patch2[], clac_ret[];
	if (!cpu_features.smap)
		return;
	memcpy(stac_patch, "\x0f\x01\xcb", 3);
	memcpy(stac_patch2, "\x0f\x01\xcb", 3);
	memcpy(clac_patch, "\x0f\x01\xca", 3);
	memcpy(clac_patch2, "\x0f\x01\xca", 3);
	memcpy(clac_ret, "\x0f\x01\xca", 3);
}
