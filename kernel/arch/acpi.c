// The firmware's description of the computer: processors, interrupt controllers, timers,
// and how to switch it off. Only fixed tables are read, there is no AML interpreter.
#include "arch.h"
#include "mm.h"

struct sdt { char sig[4]; u32 len; u8 rev, sum; char oem[6], table[8]; u32 oem_rev, creator, creator_rev; } PACKED;
struct gas { u8 space, width, off, access; u64 addr; } PACKED;
struct fadt {
	struct sdt h;
	u32 facs, dsdt;
	u8 res0, profile;
	u16 sci;
	u32 smi_cmd;
	u8 acpi_enable, acpi_disable, s4, pstate;
	u32 pm1a_evt, pm1b_evt, pm1a_cnt, pm1b_cnt, pm2_cnt, pm_tmr, gpe0, gpe1;
	u8 lens[8];
	u8 skip[16];
	u32 flags;
	struct gas reset_reg;
	u8 reset_value, skip2[3];
	u64 x_facs, x_dsdt;
} PACKED;

static struct sdt *tables[64];
static int table_count;
static struct fadt *fadt;
static u16 s5a, s5b;
static bool have_s5;

static bool sum_ok(const void *p, u32 n)
{
	u8 s = 0;
	for (u32 i = 0; i < n; i++)
		s += ((const u8 *)p)[i];
	return !s;
}

static struct sdt *map_table(u64 phys)
{
	if (!phys)
		return NULL;
	// tables are ordinary memory, but not always covered by the memory map
	struct sdt *s = ioremap(phys, sizeof *s, 0);
	u32 len = s ? s->len : 0;
	if (len < sizeof *s || len > 4 * MB)
		return NULL;
	s = ioremap(phys, len, 0);
	return s && sum_ok(s, len) ? s : NULL;
}

void *acpi_table(const char *sig)
{
	for (int i = 0; i < table_count; i++)
		if (!memcmp(tables[i]->sig, sig, 4))
			return tables[i];
	return NULL;
}

// Switching off needs two numbers from the AML object \_S5: Name(_S5_, Package{a, b, ...})
static void find_s5(void)
{
	struct sdt *d = map_table(fadt->h.len >= offsetof(struct fadt, x_dsdt) + 8 && fadt->x_dsdt ? fadt->x_dsdt : fadt->dsdt);
	if (!d)
		return;
	const u8 *p = (u8 *)(d + 1), *end = (u8 *)d + d->len - 16;
	for (; p < end; p++) {
		if (memcmp(p, "_S5_", 4) || p[4] != 0x12)
			continue;
		p += 5;
		p += (*p >> 6) + 2;                       // package length and number of elements
		u16 v[2];
		for (int i = 0; i < 2; i++) {
			if (*p == 0x0a)
				p++;
			v[i] = *p == 1 ? 1 : *p;
			p++;
		}
		s5a = v[0] & 7;
		s5b = v[1] & 7;
		have_s5 = true;
		return;
	}
}

void acpi_init(u64 rsdp)
{
	const u8 *r = rsdp ? ioremap(rsdp, 36, 0) : NULL;
	if (!r || memcmp(r, "RSD PTR ", 8) || !sum_ok(r, 20)) {
		kprintf("acpi: no tables\n");
		return;
	}
	u32 rsdt;
	u64 xsdt = 0;
	memcpy(&rsdt, r + 16, 4);
	if (r[15] >= 2)
		memcpy(&xsdt, r + 24, 8);
	struct sdt *root = map_table(xsdt);
	int size = 8;
	if (!root) {
		root = map_table(rsdt);
		size = 4;
	}
	if (!root)
		return;
	for (u32 at = sizeof *root; at + size <= root->len && table_count < 64; at += size) {
		u64 a = 0;
		memcpy(&a, (u8 *)root + at, size);
		struct sdt *t = map_table(a);
		if (t)
			tables[table_count++] = t;
	}
	fadt = acpi_table("FACP");
	if (fadt)
		find_s5();
	char list[256] = "";
	for (int i = 0, n = 0; i < table_count; i++)
		n += snprintf(list + n, sizeof list - n, " %.4s", tables[i]->sig);
	kdebug("acpi: tables%s\n", list);
}

// ---- processors and interrupt controllers (MADT) -----------------------------------------

struct madt { struct sdt h; u32 lapic, flags; u8 entries[]; } PACKED;

#define for_madt(p) \
	for (struct madt *m_ = acpi_table("APIC"); m_; m_ = NULL) \
		for (u8 *p = m_->entries; p + 2 <= (u8 *)m_ + m_->h.len && p[1] >= 2; p += p[1])

int madt_cpus(u32 *ids, int max)
{
	int n = 0;
	for_madt(p) {
		u32 id, flags;
		if (p[0] == 0) {
			id = p[3];
			memcpy(&flags, p + 4, 4);
			if (id == 0xff)
				continue;
		} else if (p[0] == 9) {
			memcpy(&id, p + 4, 4);
			memcpy(&flags, p + 8, 4);
		} else {
			continue;
		}
		bool dup = false;
		for (int i = 0; i < n; i++)
			dup = dup || ids[i] == id;
		if (flags & 1 && !dup && n < max)
			ids[n++] = id;
	}
	return n;
}

void acpi_ioapics(void (*fn)(u32 addr, u32 gsi_base))
{
	for_madt(p) {
		if (p[0] == 1) {
			u32 a, g;
			memcpy(&a, p + 4, 4);
			memcpy(&g, p + 8, 4);
			fn(a, g);
		}
	}
}

int acpi_isa_gsi(int irq, bool *low, bool *level)
{
	*low = *level = false;
	for_madt(p) {
		if (p[0] == 2 && p[3] == irq) {
			u32 gsi;
			u16 flags;
			memcpy(&gsi, p + 4, 4);
			memcpy(&flags, p + 8, 2);
			*low = (flags & 3) == 3;
			*level = (flags >> 2 & 3) == 3;
			return gsi;
		}
	}
	return irq;
}

// ---- off and restart --------------------------------------------------------------------

void machine_reboot(void)
{
	cli();
	if (fadt && fadt->h.len >= 129 && fadt->flags & 1 << 10) {
		if (fadt->reset_reg.space == 1)
			outb(fadt->reset_reg.addr, fadt->reset_value);
		else if (fadt->reset_reg.space == 0)
			*(volatile u8 *)ioremap(fadt->reset_reg.addr, 1, PTE_UC) = fadt->reset_value;
		udelay(100000);
	}
	outb(0xcf9, 2);
	udelay(50);
	outb(0xcf9, 6);                                   // chipset reset
	udelay(100000);
	for (int i = 0; i < 100 && inb(0x64) & 2; i++)
		udelay(100);
	outb(0x64, 0xfe);                                 // keyboard controller reset
	udelay(100000);
	struct { u16 size; u64 base; } PACKED none = { 0, 0 };
	__asm__ volatile("lidt %0; int3" : : "m"(none));  // no way out but a reset
	for (;;)
		__asm__ volatile("cli; hlt");
}

void machine_poweroff(void)
{
	cli();
	if (fadt && have_s5) {
		if (fadt->smi_cmd && fadt->acpi_enable && !(inw(fadt->pm1a_cnt) & 1)) {
			outb(fadt->smi_cmd, fadt->acpi_enable);
			for (int i = 0; i < 300 && !(inw(fadt->pm1a_cnt) & 1); i++)
				udelay(10000);
		}
		outw(fadt->pm1a_cnt, s5a << 10 | 1 << 13);
		if (fadt->pm1b_cnt)
			outw(fadt->pm1b_cnt, s5b << 10 | 1 << 13);
		udelay(500000);
	}
	kprintf("It is now safe to switch off the computer.\n");
	for (;;)
		__asm__ volatile("cli; hlt");
}

u32 acpi_pm_timer(void) { return fadt ? fadt->pm_tmr : 0; }
