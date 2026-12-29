// Interrupt controllers: the local APIC in each processor and the I/O APICs on the board.
#include "arch.h"

enum { LAPIC_ID = 0x20, LAPIC_TPR = 0x80, LAPIC_EOI = 0xb0, LAPIC_SPUR = 0xf0, LAPIC_ICR = 0x300, LAPIC_ICR2 = 0x310,
       LAPIC_LVT_TIMER = 0x320, LAPIC_LINT0 = 0x350, LAPIC_LINT1 = 0x360, LAPIC_LVT_ERR = 0x370,
       LAPIC_INIT = 0x380, LAPIC_CUR = 0x390, LAPIC_DIV = 0x3e0 };

static volatile u8 *lapic;
static bool x2;
static u64 timer_hz;                                      // ticks per second of the local timer

void irq_set(int vec, irq_fn fn, void *arg);

static u32 lread(int r) { return x2 ? (u32)rdmsr(0x800 + (r >> 4)) : mmio32(lapic + r); }
static void lwrite(int r, u32 v)
{
	if (x2)
		wrmsr(0x800 + (r >> 4), v);
	else
		mmio_write32(lapic + r, v);
}

void lapic_eoi(void) { lwrite(LAPIC_EOI, 0); }

static void send_icr(u32 to, u32 low)
{
	if (x2) {
		__asm__ volatile("mfence; lfence");
		wrmsr(0x830, (u64)to << 32 | low);
		return;
	}
	mmio_write32(lapic + LAPIC_ICR2, to << 24);
	mmio_write32(lapic + LAPIC_ICR, low);
	while (mmio32(lapic + LAPIC_ICR) & 1 << 12)
		cpu_pause();
}

void lapic_send(u32 apic_id, u32 vec) { send_icr(apic_id, 0x4000 | vec); }
void lapic_init_ipi(u32 apic_id) { send_icr(apic_id, 0x4500); }
void lapic_start_ipi(u32 apic_id, u32 page) { send_icr(apic_id, 0x4600 | page); }
void send_wake(struct cpu *c) { lapic_send(c->apic_id, VEC_WAKE); }
u64 msi_address(void) { return 0xfee00000ull | (u64)(cpus[0].apic_id & 0xff) << 12; }

void stop_other_cpus(void)
{
	if (lapic || x2)
		for (int i = 0; i < cpu_count; i++)
			if (cpus[i].online && i != (int)this_cpu()->id)
				lapic_send(cpus[i].apic_id, VEC_STOP);
}

// called on each processor
void lapic_enable(void)
{
	u64 base = rdmsr(0x1b);
	bool was_x2 = base & 1 << 10;
	if (!lapic && !x2) {
		x2 = cpu_features.x2apic && (was_x2 || !cmdline_has("nox2apic"));
		if (!x2)
			lapic = ioremap(base & PTE_ADDR, 4096, PTE_UC);
	}
	wrmsr(0x1b, base | 1 << 11 | (x2 ? 1 << 10 : 0));
	lwrite(LAPIC_SPUR, 0x100 | VEC_SPURIOUS);
	lwrite(LAPIC_TPR, 0);
	lwrite(LAPIC_LVT_TIMER, 0x10000);
	lwrite(LAPIC_LINT0, 0x10000);
	lwrite(LAPIC_LINT1, 0x400);                       // NMI
	lwrite(LAPIC_LVT_ERR, 0x10000);
	lwrite(LAPIC_DIV, 0xb);                           // full speed
	this_cpu()->apic_id = x2 ? lread(LAPIC_ID) : lread(LAPIC_ID) >> 24;
	lapic_eoi();
	if (timer_hz)
		lwrite(LAPIC_LVT_TIMER, VEC_TIMER);
}

void lapic_timer_calibrate(void)
{
	u64 best = ~0ull;
	for (int i = 0; i < 3; i++) {                     // the shortest of three: nothing got in between
		lwrite(LAPIC_INIT, 0xffffffff);
		u64 t = now_ns();
		udelay(5000);
		u32 left = lread(LAPIC_CUR);
		t = now_ns() - t;
		best = MIN(best, (0xffffffffull - left) * NSEC / t);
	}
	timer_hz = best;
	lwrite(LAPIC_INIT, 0);
	lwrite(LAPIC_LVT_TIMER, VEC_TIMER);
	kdebug("apic: local timer runs at %lu MHz%s\n", timer_hz / 1000000, x2 ? ", x2apic" : "");
}

void lapic_timer(u64 when)
{
	u64 now = now_ns(), d = when > now ? when - now : 0;
	d = MIN(d, 1 * NSEC);                             // comes back once a second at least
	u64 n = d / 1000 * timer_hz / 1000000;
	lwrite(LAPIC_INIT, MAX(MIN(n, 0xffffffffull), 1ull));
}

// ---- I/O APIC ---------------------------------------------------------------------------

static struct ioapic { volatile u8 *regs; u32 base, count; } ioapics[8];
static int ioapic_count;

static u32 io_read(struct ioapic *a, u32 r) { mmio_write32(a->regs, r); return mmio32(a->regs + 16); }
static void io_write(struct ioapic *a, u32 r, u32 v) { mmio_write32(a->regs, r); mmio_write32(a->regs + 16, v); }

static void add_ioapic(u32 addr, u32 base)
{
	if (ioapic_count == ARRAY_LEN(ioapics))
		return;
	struct ioapic *a = &ioapics[ioapic_count++];
	a->regs = ioremap(addr, 4096, PTE_UC);
	a->base = base;
	a->count = (io_read(a, 1) >> 16 & 0xff) + 1;
	for (u32 i = 0; i < a->count; i++)
		io_write(a, 0x10 + i * 2, 0x10000);       // masked
}

int irq_isa(int irq, irq_fn fn, void *arg)
{
	bool low, level;
	u32 gsi = acpi_isa_gsi(irq, &low, &level);
	for (int i = 0; i < ioapic_count; i++) {
		struct ioapic *a = &ioapics[i];
		if (gsi < a->base || gsi >= a->base + a->count)
			continue;
		u32 pin = gsi - a->base;
		irq_set(VEC_IRQ + irq, fn, arg);
		io_write(a, 0x11 + pin * 2, cpus[0].apic_id << 24);
		io_write(a, 0x10 + pin * 2, (VEC_IRQ + irq) | (low ? 1 << 13 : 0) | (level ? 1 << 15 : 0));
		return 0;
	}
	return -ENODEV;
}

void apic_init(void)
{
	u32 r[4];
	cpuid(1, 0, r);
	if (!(r[3] >> 9 & 1))
		panic("this computer has no local APIC");
	// move the old interrupt controllers out of the way and silence them
	outb(0x20, 0x11);
	outb(0xa0, 0x11);
	outb(0x21, 0x20);
	outb(0xa1, 0x28);
	outb(0x21, 4);
	outb(0xa1, 2);
	outb(0x21, 1);
	outb(0xa1, 1);
	outb(0x21, 0xff);
	outb(0xa1, 0xff);
	lapic_enable();
	acpi_ioapics(add_ioapic);
	if (!ioapic_count)
		add_ioapic(0xfec00000, 0);                // where it has always been
}
