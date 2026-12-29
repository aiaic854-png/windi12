// One processor: descriptor tables, features, floating point state.
#include "arch.h"

struct cpu cpus[MAX_CPUS];
int cpu_count = 1;
struct cpu_features cpu_features;

static u8 ist_stacks[MAX_CPUS][3][4096] ALIGNED(16);
static u8 fpu_clean[4096] ALIGNED(64);

static bool has(u32 leaf, u32 sub, int reg, int bit)
{
	u32 r[4];
	cpuid(leaf & 0x80000000, 0, r);
	if (r[0] < leaf)
		return false;
	cpuid(leaf, sub, r);
	return r[reg] >> bit & 1;
}

static void find_features(void)
{
	struct cpu_features *f = &cpu_features;
	u32 r[4];
	cpuid(1, 0, r);
	f->hwcap = r[3];
	f->xsave = r[2] >> 26 & 1;
	f->x2apic = r[2] >> 21 & 1;
	f->tsc_deadline = r[2] >> 24 & 1;
	f->hypervisor = r[2] >> 31;
	f->smep = has(7, 0, 1, 7);
	f->smap = has(7, 0, 1, 20);
	f->umip = has(7, 0, 2, 2);
	f->nx = has(0x80000001, 0, 3, 20);
	f->gb_pages = has(0x80000001, 0, 3, 26);
	f->invariant_tsc = has(0x80000007, 0, 3, 8);
	f->phys_bits = 36;
	cpuid(0x80000000, 0, r);
	if (r[0] >= 0x80000008) {
		cpuid(0x80000008, 0, r);
		f->phys_bits = r[0] & 0xff;
	}
	f->xsave_size = 512;
	if (f->xsave) {
		cpuid(13, 0, r);
		f->xcr0 = r[0] & 0x7;                         // x87, SSE, AVX
		if ((r[0] & 0xe0) == 0xe0 && f->xcr0 & 4)
			f->xcr0 |= 0xe0;                      // AVX-512
	}
}

const char *cpu_name(void)
{
	static u32 n[13];
	for (u32 i = 0; i < 3; i++)
		cpuid(0x80000002 + i, 0, n + i * 4);
	const char *s = (char *)n;
	while (*s == ' ')
		s++;
	return s;
}

static u64 segment(u64 access, u64 flags) { return 0xffff | access << 40 | 0xfull << 48 | flags << 52; }

void cpu_init(int id)
{
	struct cpu *c = &cpus[id];
	c->self = c;
	c->id = id;
	if (!id)
		find_features();

	u64 t = (u64)&c->tss;
	c->gdt[2] = segment(0x9b, 0xa);                   // 10 kernel code
	c->gdt[3] = segment(0x93, 0xc);                   // 18 kernel data
	c->gdt[4] = segment(0xfb, 0xc);                   // 20 32-bit user code, only there for sysret
	c->gdt[5] = segment(0xf3, 0xc);                   // 28 user data
	c->gdt[6] = segment(0xfb, 0xa);                   // 30 user code
	c->gdt[8] = (sizeof(struct tss) - 1) | (t & 0xffffff) << 16 | 0x89ull << 40 | (t >> 24 & 0xff) << 56;
	c->gdt[9] = t >> 32;
	for (int i = 0; i < 3; i++)
		c->tss.ist[i] = (u64)ist_stacks[id][i] + 4096;
	c->tss.iomap = sizeof(struct tss);

	struct { u16 size; u64 base; } PACKED d = { sizeof c->gdt - 1, (u64)c->gdt };
	__asm__ volatile("lgdt %0\n"
	                 "pushq $0x10; leaq 1f(%%rip), %%rax; pushq %%rax; lretq\n"
	                 "1: mov %1, %%ds; mov %1, %%es; mov %1, %%ss; mov %2, %%fs; mov %2, %%gs\n"
	                 "ltr %w3" : : "m"(d), "r"(SEL_KDATA), "r"(0), "r"(SEL_TSS) : "rax", "memory");
	wrmsr(0xc0000101, (u64)c);                        // gs now points at this processor
	wrmsr(0xc0000102, 0);

	struct cpu_features *f = &cpu_features;
	write_cr0((read_cr0() & ~0x6000000cull) | 0x10022);     // caches on, WP, NE, MP; no EM, no TS
	u64 cr4 = read_cr4() | 0x20 | 0x80 | 0x600;             // PAE, global pages, SSE
	if (f->xsave) cr4 |= 1 << 18;
	if (f->smep) cr4 |= 1 << 20;
	if (f->smap) cr4 |= 1 << 21;
	if (f->umip) cr4 |= 1 << 11;
	cr4 &= ~(1ull << 16 | 1ull << 17);                      // no user rdfsbase, no PCID
	write_cr4(cr4);
	wrmsr(0xc0000080, rdmsr(0xc0000080) | 1 | (f->nx ? 0x800 : 0));     // syscall, no-execute
	wrmsr(0x277, 0x0007010600070106ull);                    // PAT: 0 WB, 1 WC, 2 UC-, 3 UC

	if (f->xsave) {
		u32 r[4];
		__asm__ volatile("xsetbv" : : "c"(0), "a"((u32)f->xcr0), "d"((u32)(f->xcr0 >> 32)));
		cpuid(13, 0, r);
		f->xsave_size = r[1];
	}
	if (!id) {
		ASSERT(f->xsave_size <= sizeof fpu_clean);
		u32 mxcsr = 0x1f80;
		__asm__ volatile("fninit; ldmxcsr %0" : : "m"(mxcsr));
		fpu_save(fpu_clean);
		// registers a program hasn't used yet must read as zero, not as firmware leftovers
		memset(fpu_clean + 32, 0, 512 - 32);
		if (f->xsave)
			memset(fpu_clean + 512, 0, f->xsave_size - 512), *(u64 *)(fpu_clean + 512) = 3;
	}
}

void fpu_init_state(void *area) { memcpy(area, fpu_clean, cpu_features.xsave_size); }

void fpu_save(void *area)
{
	if (cpu_features.xsave)
		__asm__ volatile("xsave64 (%0)" : : "r"(area), "a"(-1), "d"(-1) : "memory");
	else
		__asm__ volatile("fxsave64 (%0)" : : "r"(area) : "memory");
}

void fpu_restore(const void *area)
{
	if (cpu_features.xsave)
		__asm__ volatile("xrstor64 (%0)" : : "r"(area), "a"(-1), "d"(-1) : "memory");
	else
		__asm__ volatile("fxrstor64 (%0)" : : "r"(area) : "memory");
}

void set_kernel_stack(u64 top)
{
	struct cpu *c = this_cpu();
	c->kstack = top;
	c->tss.rsp[0] = top;
}

void load_user_segments(u64 fsbase, u64 gsbase)
{
	wrmsr(0xc0000100, fsbase);
	wrmsr(0xc0000102, gsbase);                        // becomes gs at the next swapgs
}

void read_user_segments(u64 *fsbase, u64 *gsbase)
{
	*fsbase = rdmsr(0xc0000100);
	*gsbase = rdmsr(0xc0000102);
}

void syscall_init(void)
{
	extern void syscall_entry(void);
	wrmsr(0xc0000081, 0x23ull << 48 | (u64)SEL_KCODE << 32);
	wrmsr(0xc0000082, (u64)syscall_entry);
	wrmsr(0xc0000084, 0x47700);                       // interrupts, direction, trap, AC off on entry
}
