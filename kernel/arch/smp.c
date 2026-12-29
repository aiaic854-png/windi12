// The kernel lock, starting the other processors, and keeping their address caches right.
#include "arch.h"
#include "mm.h"
#include "sched.h"

static volatile u32 lock_next, lock_now;

void klock(void)
{
	struct cpu *c = this_cpu();
	u32 mine = __atomic_fetch_add(&lock_next, 1, __ATOMIC_RELAXED);
	while (__atomic_load_n(&lock_now, __ATOMIC_ACQUIRE) != mine) {
		// whoever has the lock may be waiting for us to forget old addresses
		if (c->tlb_pending)
			tlb_handle();
		cpu_pause();
	}
	c->locked = true;
}

void kunlock(void)
{
	this_cpu()->locked = false;
	__atomic_store_n(&lock_now, lock_now + 1, __ATOMIC_RELEASE);
}

void kernel_breather(void)
{
	struct cpu *c = this_cpu();
	if (c->need_resched && current_thread() != c->idle) {
		schedule();
		return;
	}
	kunlock();
	sti();
	cpu_pause();
	cli();
	klock();
}

// ---- address caches ---------------------------------------------------------------------

static struct { u64 from, to; volatile int left; } tlb_job;

static void flush_local(u64 from, u64 to)
{
	if (to - from > 64 * PAGE_SIZE) {
		u64 cr4 = read_cr4();                     // switching global pages off and on empties everything
		write_cr4(cr4 & ~0x80ull);
		write_cr4(cr4);
	} else {
		for (u64 a = from; a < to; a += PAGE_SIZE)
			invlpg(a);
	}
}

void tlb_handle(void)
{
	struct cpu *c = this_cpu();
	if (!c->tlb_pending)
		return;
	flush_local(tlb_job.from, tlb_job.to);
	c->tlb_pending = false;
	__atomic_fetch_sub(&tlb_job.left, 1, __ATOMIC_RELEASE);
}

// The caller holds the kernel lock, so there is never more than one of these at a time.
void tlb_flush(struct mm *mm, u64 from, u64 to)
{
	struct cpu *me = this_cpu();
	int n = 0;
	from = ALIGN_DOWN(from, PAGE_SIZE);
	to = ALIGN_UP(to, PAGE_SIZE);
	if (!mm || me->mm == mm)
		flush_local(from, to);
	if (cpu_count == 1)
		return;
	for (int i = 0; i < cpu_count; i++)
		n += &cpus[i] != me && cpus[i].online && (!mm || cpus[i].mm == mm);
	if (!n)
		return;
	tlb_job.from = from;
	tlb_job.to = to;
	__atomic_store_n(&tlb_job.left, n, __ATOMIC_RELEASE);
	for (int i = 0; i < cpu_count; i++) {
		struct cpu *c = &cpus[i];
		if (c != me && c->online && (!mm || c->mm == mm)) {
			c->tlb_pending = true;
			lapic_send(c->apic_id, VEC_TLB);
		}
	}
	while (__atomic_load_n(&tlb_job.left, __ATOMIC_ACQUIRE))
		cpu_pause();
}

// ---- starting processors ----------------------------------------------------------------

void lapic_init_ipi(u32 apic_id);
void lapic_start_ipi(u32 apic_id, u32 page);
extern u8 smp_code[], smp_code_end[], smp_args[];

static void ap_main(u32 id)
{
	cpu_init(id);
	traps_init();
	lapic_enable();
	syscall_init();
	klock();
	struct cpu *c = this_cpu();
	c->online = true;
	sched_start_cpu();                                // becomes the idle thread, never returns
}

void smp_start(void)
{
	u32 ids[MAX_CPUS];
	int n = madt_cpus(ids, MAX_CPUS);
	cpus[0].online = true;
	if (n < 2 || cmdline_has("nosmp") || cmdline_has("safe"))
		return;

	u8 *code = phys_to_virt(0x8000);
	struct { u64 cr3, stack, entry, id; } *args = (void *)(code + (smp_args - smp_code));
	memcpy(code, smp_code, smp_code_end - smp_code);
	// they start with physical addresses, so the first 2 MB have to be there for a moment
	static u64 pdpt[512] ALIGNED(4096), pd[512] ALIGNED(4096);
	u64 *pml4 = phys_to_virt(kernel_cr3);
	pd[0] = PTE_P | PTE_W | PTE_PS;
	pdpt[0] = virt_to_phys(pd) | PTE_P | PTE_W;
	pml4[0] = virt_to_phys(pdpt) | PTE_P | PTE_W;
	for (int i = 0; i < n; i++) {
		if (ids[i] == cpus[0].apic_id)
			continue;
		int id = cpu_count;
		struct cpu *c = &cpus[id];
		c->idle = idle_thread(id);
		args->cr3 = kernel_cr3;
		args->stack = c->idle->kstack_top;
		args->entry = (u64)ap_main;
		args->id = id;
		c->apic_id = ids[i];
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		lapic_init_ipi(ids[i]);
		udelay(10000);
		for (int tries = 0; tries < 2 && !c->online; tries++) {
			lapic_start_ipi(ids[i], 0x8);
			kunlock();                        // it needs the lock to say hello
			for (int w = 0; w < 2000 && !*(volatile bool *)&c->online; w++)
				udelay(100);
			klock();
		}
		if (c->online)
			cpu_count++;
		else
			kprintf("processor %u does not answer\n", ids[i]);
	}
	pml4[0] = 0;
	tlb_flush(NULL, 0, 1ull << 30);
}
