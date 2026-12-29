// Clocks. The processor's time stamp counter is used when it can be trusted, otherwise the
// HPET. Both are measured once against a clock with a known speed.
#include "arch.h"
#include "mm.h"

u32 acpi_pm_timer(void);
void lapic_timer_calibrate(void);

static volatile u8 *hpet;
static u64 hpet_fs;                                       // femtoseconds per tick
static bool use_tsc;
static u64 mult, base_ticks, base_ns;                     // ns = ticks * mult >> 32
static u64 wall_offset;

static u64 hpet_read(void)
{
	return *(volatile u64 *)(hpet + 0xf0);
}

// waits about 20 ms on a clock whose speed is known; returns the nanoseconds that passed
static u64 reference_wait(void)
{
	if (hpet) {
		u64 a = hpet_read(), b;
		while ((b = hpet_read()) - a < 20 * 1000000000000ull / hpet_fs)
			cpu_pause();
		return (b - a) * hpet_fs / 1000000;
	}
	u32 pm = acpi_pm_timer();
	if (pm) {
		u32 a = inl(pm) & 0xffffff, b;
		while ((((b = inl(pm)) - a) & 0xffffff) < 71590)
			cpu_pause();
		return (u64)((b - a) & 0xffffff) * NSEC / 3579545;
	}
	u8 p = (inb(0x61) & ~2) | 1;                      // channel 2 of the old interval timer
	outb(0x61, p);
	outb(0x43, 0xb0);
	outb(0x42, 23864 & 255);
	outb(0x42, 23864 >> 8);
	while (!(inb(0x61) & 0x20))
		cpu_pause();
	return 20000152;
}

u64 now_ns(void)
{
	if (!mult)
		return 0;
	u64 t = (use_tsc ? rdtsc() : hpet_read()) - base_ticks;
	return base_ns + (u64)((unsigned __int128)t * mult >> 32);
}

u64 wall_ns(void) { return wall_offset + now_ns(); }

void set_wall_ns(u64 t)
{
	wall_offset = t - now_ns();
	rtc_write(t / NSEC);
}

void udelay(u64 us)
{
	u64 end = now_ns() + us * 1000;
	if (!mult) {                                      // too early for a clock: port 0x80 takes about 1 us
		while (us--)
			outb(0x80, 0);
		return;
	}
	while (now_ns() < end)
		cpu_pause();
}

// ---- battery clock ----------------------------------------------------------------------

static u8 cmos(u8 r) { outb(0x70, r); return inb(0x71); }
static u32 bcd(u32 v) { return (v >> 4) * 10 + (v & 15); }

static i64 days(i64 y, u32 m, u32 d)                     // days since 1970-01-01
{
	y -= m <= 2;
	i64 era = (y >= 0 ? y : y - 399) / 400;
	u32 yoe = y - era * 400, doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
	return era * 146097 + (i64)(yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
}

u64 rtc_read(void)
{
	u8 a[6], b[6];
	static const u8 reg[6] = { 0, 2, 4, 7, 8, 9 };
	for (int tries = 0; tries < 100; tries++) {
		for (int i = 0; i < 10000 && cmos(10) & 0x80; i++)
			;
		for (int i = 0; i < 6; i++)
			a[i] = cmos(reg[i]);
		for (int i = 0; i < 6; i++)
			b[i] = cmos(reg[i]);
		if (!memcmp(a, b, 6))
			break;
	}
	u8 mode = cmos(11);
	bool pm = a[2] & 0x80;
	a[2] &= 0x7f;
	if (!(mode & 4))
		for (int i = 0; i < 6; i++)
			a[i] = bcd(a[i]);
	if (!(mode & 2))
		a[2] = a[2] % 12 + (pm ? 12 : 0);
	return days(2000 + a[5], a[4], a[3]) * 86400 + a[2] * 3600 + a[1] * 60 + a[0];
}

void rtc_write(u64 t)
{
	u32 secs = t % 86400, left = t / 86400;
	u32 y = 1970, m = 1;
	while (left >= (u32)(days(y + 1, 1, 1) - days(y, 1, 1)))
		left -= days(y + 1, 1, 1) - days(y, 1, 1), y++;
	while (left >= (u32)(days(m == 12 ? y + 1 : y, m == 12 ? 1 : m + 1, 1) - days(y, m, 1)))
		left -= days(m == 12 ? y + 1 : y, m == 12 ? 1 : m + 1, 1) - days(y, m, 1), m++;
	u8 v[6] = { secs % 60, secs / 60 % 60, secs / 3600, left + 1, m, y % 100 };
	static const u8 reg[6] = { 0, 2, 4, 7, 8, 9 };
	u8 mode = cmos(11);
	outb(0x70, 11);
	outb(0x71, mode | 0x80 | 2);                      // stop the clock while it is being set, 24 hours
	for (int i = 0; i < 6; i++) {
		outb(0x70, reg[i]);
		outb(0x71, mode & 4 ? v[i] : v[i] / 10 << 4 | v[i] % 10);
	}
	outb(0x70, 11);
	outb(0x71, (mode & 0x7f) | 2);
}

void time_init(void)
{
	struct { u8 h[36]; u32 id; u8 space, w, o, a; u64 addr; } PACKED *t = acpi_table("HPET");
	if (t && !t->space) {
		hpet = ioremap(t->addr, 4096, PTE_UC);
		u64 cap = *(volatile u64 *)hpet;
		hpet_fs = cap >> 32;
		if (hpet_fs < 100000 || hpet_fs > 100000000 || !(cap & 1 << 13))
			hpet = NULL;                      // broken, or only 32 bits wide
		else
			*(volatile u64 *)(hpet + 0x10) |= 1;
	}
	u64 khz = 0;
	for (int i = 0; i < 3; i++) {
		u64 a = rdtsc(), ns = reference_wait(), b = rdtsc();
		khz = MAX(khz, (b - a) * 1000000 / ns);
	}
	use_tsc = cpu_features.invariant_tsc || cpu_features.hypervisor || !hpet;
	if (use_tsc) {
		base_ticks = rdtsc();
		mult = ((u64)1000000 << 32) / khz;
	} else {
		base_ticks = hpet_read();
		mult = (hpet_fs << 32) / 1000000;
	}
	wall_offset = rtc_read() * NSEC - now_ns();
	kdebug("time: processor counter %lu.%03lu MHz, clock is the %s, battery clock %lu\n", khz / 1000, khz % 1000,
	       use_tsc ? "processor counter" : "HPET", (u64)(wall_ns() / NSEC));
	lapic_timer_calibrate();
}
