// The part of the boot loader that is the same for BIOS and UEFI: finding the kernel on an
// ISO 9660 or ext2 file system, the menu, and putting the kernel in memory.
#pragma once
#include "../../include/bootinfo.h"

struct disk {
	int id;                                   // meaning is up to the firmware side
	u64 size;                                 // bytes, 0 = unknown
	int (*read)(struct disk *d, u64 offset, void *buf, u32 len);
};

struct volume {
	struct disk *disk;
	u64 start;                                // bytes from the start of the disk
	int type;                                 // VOL_ISO or VOL_EXT2
	u8 uuid[16];
	u32 block_size, inodes_per_group, inode_size, first_data_block;
	u32 root_lba, root_len;
};
enum { VOL_ISO = 1, VOL_EXT2 };

struct file {
	struct volume *vol;
	u64 size;
	u32 lba;                                  // ISO: start sector
	u32 block[15];                            // ext2: block map
	u32 flags;
};

// provided by the BIOS or UEFI side
void fw_putc(char c);
int fw_getkey(int ms);                        // key, or -1 after ms milliseconds
void *fw_alloc(u64 size, u64 align);          // memory below 4 GB that survives until the kernel runs
void fw_halt(void) NORETURN;

// provided by the common part
void puts_(const char *s);
void putn(u64 v, int base);
void fail(const char *why) NORETURN;
int find_kernel_volume(struct disk *d, struct volume *v);
int file_open(struct volume *v, const char *path, struct file *f);
int file_read(struct file *f, u64 offset, void *buf, u32 len);
u64 load_kernel(struct volume *v, struct boot_info *bi);   // returns the entry point
u64 make_page_tables(struct boot_info *bi);                // returns the value for CR3

void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
