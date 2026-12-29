// Devices: buses, disks, input, screen, terminals.
#pragma once
#include "fs.h"

// ---- PCI --------------------------------------------------------------------------------
struct pci_dev {
	struct pci_dev *next;
	u8 bus, slot, fn, irq;
	u16 vendor, device;
	u8 class, subclass, prog, rev;
	const struct pci_driver *driver;
};
struct pci_driver {
	const char *name;
	bool (*match)(struct pci_dev *d);
	int (*probe)(struct pci_dev *d);
	struct pci_driver *next;
};
u32 pci_read(struct pci_dev *d, int reg, int size);
void pci_write(struct pci_dev *d, int reg, int size, u32 v);
int pci_cap(struct pci_dev *d, int id, int after);        // offset or 0
void *pci_map_bar(struct pci_dev *d, int bar, u64 *size); // registers
u64 pci_bar(struct pci_dev *d, int bar, u64 *size, bool *io);
void pci_enable(struct pci_dev *d);                       // memory, I/O and bus mastering
int pci_irq(struct pci_dev *d, irq_fn fn, void *arg);     // MSI or MSI-X; negative: the driver has to poll
void pci_init(void);
void pci_probe(void);
void pci_register(struct pci_driver *drv);
extern struct pci_dev *pci_devices;

// ---- disks ------------------------------------------------------------------------------
#define BIO_SEGS 33
struct bio {
	struct list node;
	struct blockdev *bdev;
	u64 sector;                           // of 512 bytes, always
	u32 bytes;
	enum { BIO_READ, BIO_WRITE, BIO_FLUSH } op;
	int nseg, status, tries;
	bool done;
	u64 deadline;
	void (*end)(struct bio *b);           // may run in an interrupt
	void *priv;
	struct { u64 phys; u32 len; } seg[BIO_SEGS];
	struct page *pages[BIO_SEGS];         // page cache pages this belongs to
	int npages;
};
struct blockdev {
	struct blockdev *next, *parent;       // parent: this is a partition
	char name[16], model[48];
	u64 start, sectors;                   // of 512 bytes
	u32 sector_size, max_bytes, rdev;
	bool read_only, removable, gone;
	bool whole_pages;                     // pieces of a request have to meet at page boundaries (NVMe)
	int (*issue)(struct blockdev *d, struct bio *b);        // hand it to the hardware; -EBUSY: queue is full
	void (*timeout)(struct blockdev *d);                    // no answer for a long time: reset
	void *priv;
	struct list queue, active;            // waiting, being worked on
	struct inode *inode;                  // its contents as a file, also the cache of file system data
	int opens;
	int part_no;
	u8 part_type[16], part_uuid[16];
	u64 reads, writes, read_sectors, write_sectors;
};
void blockdev_add(struct blockdev *d);                    // also looks for partitions
void blockdev_remove(struct blockdev *d);
int blockdev_rescan(struct blockdev *d);
struct blockdev *blockdev_find(const char *name);
struct blockdev *blockdev_by_rdev(u32 rdev);
extern struct blockdev *blockdevs;
struct bio *bio_new(struct blockdev *d, int op, u64 sector);
bool bio_add(struct bio *b, u64 phys, u32 len);           // false: full, or the device can't take it
void bio_submit(struct bio *b);
int bio_wait(struct bio *b);                              // for bios without end(); frees it
void bio_done(struct bio *b, int status);                 // called by drivers
int blockdev_rw(struct blockdev *d, int op, u64 sector, void *buf, u32 bytes);   // buf in the direct map
int blockdev_flush(struct blockdev *d);
int blockdev_flush_all(void);
void block_init(void);

// file system data through the cache of the disk
struct buf { struct page *page; void *data; u32 size; };
int buf_read(struct blockdev *d, u64 byte, u32 size, struct buf *b);    // must not cross a page
int buf_fresh(struct blockdev *d, u64 byte, u32 size, struct buf *b);   // about to be overwritten completely
static inline void buf_dirty(struct buf *b) { pc_dirty_range(b->page, (u64)b->data & (PAGE_SIZE - 1), b->size); }
void buf_forget(struct blockdev *d, u64 byte, u32 size);                // the block is about to hold something else
void blockdev_drop_cache(struct blockdev *d);
bool blockdev_mounted(struct blockdev *d);
void bio_pages_done(struct bio *b);                                     // end() for pages counted in "inuse"
static inline void buf_put(struct buf *b) { if (b->page) page_put(b->page); b->page = NULL; }

// ---- input ------------------------------------------------------------------------------
enum { EV_SYN, EV_KEY, EV_REL, EV_ABS };
enum { REL_X, REL_Y, REL_WHEEL = 8 };
struct input_dev { const char *name; int id; bool keyboard, mouse; void (*leds)(struct input_dev *d, int leds); struct input_dev *next; };
void input_register(struct input_dev *d);
void input_event(struct input_dev *d, int type, int code, int value);   // code as in Linux input-event-codes.h
void input_sync(struct input_dev *d);
void input_init(void);
void ps2_init(void);
void usb_init(void);

// ---- screen and terminals ---------------------------------------------------------------
void fb_early(struct boot_fb *fb);
void fb_init(void);
void console_write(const char *s, size_t n);              // letters and escape sequences to the screen
void console_size(int *cols, int *rows);
void console_blank(bool blank);
void console_key(int code, bool down, bool repeat);
extern struct tty *console_tty, *screen_tty;    // /dev/console can be the serial line; the keyboard always belongs to the screen
struct tty;
struct tty *tty_new(const char *name, int minor, void (*out)(struct tty *t, const char *s, size_t n));
void tty_input(struct tty *t, const char *s, size_t n);   // from a keyboard or a line, also in interrupts
void tty_winsize(struct tty *t, int cols, int rows);
void tty_init(void);
void serial_init(void);
void tty_hangup_session(struct proc *p);
u32 tty_dev(struct tty *t);
int tty_pgrp(struct tty *t);
bool tty_app_cursor(void);
void mem_devices_init(void);
void fb_dev_init(void);
