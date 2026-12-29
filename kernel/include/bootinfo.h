// What the boot loader hands to the kernel. Both loaders (BIOS and UEFI) fill in the same
// structure, so nothing after this point needs to know how the computer was started.
#pragma once
#include "types.h"

#define BOOT_MAGIC 0x544f4f4249444e57ull      // "WNDIBOOT"
#define BOOT_VERSION 1

#define KERNEL_BASE 0xffffffff80000000ull     // where the kernel is linked
#define PHYS_BASE 0xffff800000000000ull       // all physical memory is visible from here

enum { BOOT_MEM_USABLE = 1, BOOT_MEM_RESERVED, BOOT_MEM_ACPI, BOOT_MEM_NVS, BOOT_MEM_LOADER };
enum { BOOT_FW_BIOS = 1, BOOT_FW_UEFI = 2 };

struct boot_mem {
	u64 base, len;
	u32 type, pad;
};

struct boot_fb {
	u64 addr;                                 // 0 = no picture, text goes to the serial port only
	u32 width, height, pitch, bpp;
	u8 red_pos, red_size, green_pos, green_size, blue_pos, blue_size, pad[2];
};

struct boot_info {
	u64 magic;
	u32 version, firmware;
	u64 rsdp;                                 // ACPI tables, 0 = the kernel has to look
	u64 kernel_phys, kernel_size;
	u64 initrd_phys, initrd_size;
	struct boot_fb fb;
	u8 boot_uuid[16];                         // file system the kernel was loaded from
	char cmdline[512];
	u32 mem_count, pad;
	struct boot_mem mem[256];
};
