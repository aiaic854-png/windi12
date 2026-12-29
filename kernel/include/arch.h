// The processor layer (x86-64). The rest of the kernel only uses what is declared here.
#pragma once
#include "bootinfo.h"
#include "kernel.h"

#define PAGE_SIZE 4096ull
#define PAGE_SHIFT 12
#define VMALLOC_BASE 0xffffc00000000000ull    // kernel stacks and device registers
#define USER_TOP 0x00007ffffffff000ull
#define KSTACK_SIZE (16 * KB)
#define MAX_CPUS 32

#define SEL_KCODE 0x10
#define SEL_KDATA 0x18
#define SEL_UDATA 0x2b
#define SEL_UCODE 0x33
#define SEL_TSS 0x40

#define VEC_IRQ 0x20                          // 0x20-0x37: legacy and I/O APIC lines
#define VEC_MSI 0x40                          // 0x40-0xdf: given out to devices
#define VEC_TIMER 0xf0
#define VEC_WAKE 0xf1
#define VEC_TLB 0xf2
#define VEC_STOP 0xf3
#define VEC_SPURIOUS 0xff

#define FLAG_IF 0x200u
#define FLAG_DF 0x400u
#define FLAG_TF 0x100u
#define FLAGS_USER 0x240dd5u                  // the bits a program may change itself (and AC, ID)

struct regs {                                 // everything saved on the way into the kernel
	u64 r15, r14, r13, r12, rbp, rbx, r11, r10, r9, r8, rax, rcx, rdx, rsi, rdi;
	u64 vec, err;                         // vector, or the number of the system call
	u64 rip, cs, rflags, rsp, ss;
};
static inline bool from_user(const struct regs *r) { return r->cs & 3; }

struct tss {
	u32 res0;
	u64 rsp[3], res1, ist[7], res2;
	u16 res3, iomap;
} PACKED;

struct cpu {
	struct cpu *self;                     // offsets 0-24 are used by entry.S
	u64 kstack;
	u64 user_rsp;
	struct thread *cur;

	u32 id, apic_id;
	bool online, idle_wait, need_resched, locked;
	volatile bool tlb_pending;
	struct thread *idle;
	struct mm *mm;                        // whose page tables are loaded, NULL = the kernel's
	u64 timer_at;                         // when the timer of this processor goes off
	u64 slice_start;
	u64 idle_ns;
	struct tss tss;
	u64 gdt[10];
	u64 irqs;
};
extern struct cpu cpus[MAX_CPUS];
extern int cpu_count;

static inline struct cpu *this_cpu(void)
{
	struct cpu *c;
	__asm__ volatile("mov %%gs:0, %0" : "=r"(c));
	return c;
}
static inline struct thread *current_thread(void)
{
	struct thread *t;
	__asm__ volatile("mov %%gs:24, %0" : "=r"(t));
	return t;
}

// ---- instructions -----------------------------------------------------------------------
static inline void outb(u16 p, u8 v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static inline void outw(u16 p, u16 v) { __asm__ volatile("outw %0, %1" : : "a"(v), "Nd"(p)); }
static inline void outl(u16 p, u32 v) { __asm__ volatile("outl %0, %1" : : "a"(v), "Nd"(p)); }
static inline u8 inb(u16 p) { u8 v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline u16 inw(u16 p) { u16 v; __asm__ volatile("inw %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline u32 inl(u16 p) { u32 v; __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline u64 rdmsr(u32 m) { u32 a, d; __asm__ volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(m)); return a | (u64)d << 32; }
static inline void wrmsr(u32 m, u64 v) { __asm__ volatile("wrmsr" : : "c"(m), "a"((u32)v), "d"((u32)(v >> 32))); }
static inline u64 rdtsc(void) { u32 a, d; __asm__ volatile("lfence; rdtsc" : "=a"(a), "=d"(d)); return a | (u64)d << 32; }
static inline u64 read_cr0(void) { u64 v; __asm__ volatile("mov %%cr0, %0" : "=r"(v)); return v; }
static inline u64 read_cr2(void) { u64 v; __asm__ volatile("mov %%cr2, %0" : "=r"(v)); return v; }
static inline u64 read_cr3(void) { u64 v; __asm__ volatile("mov %%cr3, %0" : "=r"(v)); return v; }
static inline u64 read_cr4(void) { u64 v; __asm__ volatile("mov %%cr4, %0" : "=r"(v)); return v; }
static inline void write_cr0(u64 v) { __asm__ volatile("mov %0, %%cr0" : : "r"(v) : "memory"); }
static inline void write_cr3(u64 v) { __asm__ volatile("mov %0, %%cr3" : : "r"(v) : "memory"); }
static inline void write_cr4(u64 v) { __asm__ volatile("mov %0, %%cr4" : : "r"(v) : "memory"); }
static inline void invlpg(u64 a) { __asm__ volatile("invlpg (%0)" : : "r"(a) : "memory"); }
static inline void cpu_pause(void) { __asm__ volatile("pause"); }
static inline void cli(void) { __asm__ volatile("cli" : : : "memory"); }
static inline void sti(void) { __asm__ volatile("sti" : : : "memory"); }
static inline void cpuid(u32 leaf, u32 sub, u32 r[4])
{
	__asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(sub));
}
static inline u32 mmio32(const volatile void *p) { return *(const volatile u32 *)p; }
static inline void mmio_write32(volatile void *p, u32 v) { *(volatile u32 *)p = v; }

// ---- the kernel lock --------------------------------------------------------------------
// One processor at a time runs kernel code; programs run on all of them at once. The lock
// is given up whenever a thread sleeps, and interrupts are off while it is held. That keeps
// the kernel free of whole classes of races, at the price of system calls not overlapping.
void klock(void);
void kunlock(void);
void kernel_breather(void);                   // in long loops: let interrupts and others in

// ---- set-up -----------------------------------------------------------------------------
void cpu_init(int id);                        // descriptor tables and features of this processor
void traps_init(void);
void acpi_init(u64 rsdp);
void apic_init(void);
void lapic_enable(void);
void time_init(void);
void smp_start(void);
void syscall_init(void);
const char *cpu_name(void);

extern struct cpu_features {
	bool smap, smep, umip, nx, xsave, invariant_tsc, hypervisor, x2apic, gb_pages, tsc_deadline;
	u64 xcr0;
	u32 xsave_size, hwcap, hwcap2, phys_bits;
} cpu_features;

// ---- page tables ------------------------------------------------------------------------
#define PTE_P 0x001ull
#define PTE_W 0x002ull
#define PTE_U 0x004ull
#define PTE_PWT 0x008ull                      // with our PAT set-up: write combining
#define PTE_PCD 0x010ull
#define PTE_A 0x020ull
#define PTE_D 0x040ull
#define PTE_PS 0x080ull
#define PTE_G 0x100ull
#define PTE_COW 0x200ull                      // ours: copy before writing
#define PTE_SPECIAL 0x400ull                  // ours: device memory, has no struct page
#define PTE_NX (1ull << 63)
#define PTE_ADDR 0x000ffffffffff000ull
#define PTE_WC PTE_PWT
#define PTE_UC (PTE_PCD | PTE_PWT)

static inline void *phys_to_virt(u64 p) { return (void *)(p + PHYS_BASE); }
u64 virt_to_phys(const void *v);              // for the direct map and the kernel image
extern u64 kernel_cr3;
void paging_init(struct boot_info *bi);
u64 *pte_walk(u64 cr3, u64 va, bool create);  // NULL if missing (or out of memory)
void *vmap_pages(size_t bytes);               // fresh memory with an unmapped page in front
void vunmap_pages(void *p, size_t bytes);
void *ioremap(u64 phys, size_t bytes, u64 cache);  // cache: PTE_UC or PTE_WC
u64 new_page_tables(void);                    // top level table with the kernel half filled in
void free_page_tables(u64 cr3);               // the tables only, not the pages they point to
void tlb_flush(struct mm *mm, u64 from, u64 to);   // on every processor that uses mm (NULL = kernel)
void tlb_handle(void);

// ---- interrupts -------------------------------------------------------------------------
typedef void (*irq_fn)(void *arg);
int irq_vector(irq_fn fn, void *arg);         // a free vector for MSI, or -ENOSPC
int irq_isa(int irq, irq_fn fn, void *arg);   // old PC interrupt line through the I/O APIC
u64 msi_address(void);
void lapic_eoi(void);
void lapic_timer(u64 when);                   // one shot, absolute time
void lapic_send(u32 apic_id, u32 vec);
void send_wake(struct cpu *c);
void stop_other_cpus(void);
bool irq_dispatch(int vec);                   // true if somebody handled it

// ---- threads ----------------------------------------------------------------------------
void switch_stacks(u64 *save_rsp, u64 new_rsp);
void enter_user(struct regs *r) NORETURN;
void thread_entry(void);
void fpu_init_state(void *area);
void fpu_save(void *area);
void fpu_restore(const void *area);
void set_kernel_stack(u64 top);
void load_user_segments(u64 fsbase, u64 gsbase);
void read_user_segments(u64 *fsbase, u64 *gsbase);

// ---- everything else --------------------------------------------------------------------
void backtrace(u64 rbp, u64 rip);
const char *ksym(u64 addr, u64 *offset);
void machine_reboot(void) NORETURN;
void machine_poweroff(void) NORETURN;
void *acpi_table(const char *sig);
u64 rtc_read(void);                           // seconds since 1970 from the battery clock
void rtc_write(u64 t);
int madt_cpus(u32 *ids, int max);
void acpi_ioapics(void (*fn)(u32 addr, u32 gsi_base));
int acpi_isa_gsi(int irq, bool *low, bool *level);
void serial_early_init(void);
void serial_write(const char *s, size_t n);
