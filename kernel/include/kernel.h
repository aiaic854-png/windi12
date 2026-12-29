// Things every part of the kernel uses.
#pragma once
#include "errno.h"
#include "list.h"
#include "types.h"

#define WINDI_KERNEL_VERSION "0.1"
#define NSEC 1000000000ull
#define MSEC 1000000ull

// ---- text -------------------------------------------------------------------------------
int snprintf(char *buf, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));     // to the log and the screen
void kdebug(const char *fmt, ...) __attribute__((format(printf, 1, 2)));      // to the log only
void panic(const char *fmt, ...) NORETURN __attribute__((format(printf, 1, 2)));
size_t klog_read(char *buf, u64 from, size_t n, u64 *next);                    // kernel log ring
u64 klog_end(void);
extern bool in_panic;
#define ASSERT(c) do { if (unlikely(!(c))) panic("%s:%d: check failed: %s", __FILE__, __LINE__, #c); } while (0)

// ---- memory and strings -----------------------------------------------------------------
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
size_t strnlen(const char *s, size_t n);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
char *strstr(const char *s, const char *t);
size_t strlcpy(char *d, const char *s, size_t n);
u64 strtou(const char *s, const char **end, int base);

// ---- allocation -------------------------------------------------------------------------
void *kmalloc(size_t n);                      // may return NULL
void *kzalloc(size_t n);
void kfree(void *p);
char *kstrdup(const char *s);

// ---- memory of programs: every access from the kernel goes through these ------------------
int copy_from_user(void *d, const void *user, size_t n);                       // 0 or -EFAULT
int copy_to_user(void *user, const void *s, size_t n);
int zero_user(void *user, size_t n);
ssize_t strncpy_from_user(char *d, const char *user, size_t n);                // length, -EFAULT or -ENAMETOOLONG
#define get_user(v, p) copy_from_user(&(v), (p), sizeof(v))
#define put_user(v, p) ({ __typeof__(*(p)) _v = (v); copy_to_user((p), &_v, sizeof _v); })

// ---- time -------------------------------------------------------------------------------
u64 now_ns(void);                             // since the start, never goes back
u64 wall_ns(void);                            // since 1970
void set_wall_ns(u64 t);
void udelay(u64 us);                          // busy waiting, for drivers

struct timer {
	struct list node;
	u64 when;
	void (*fn)(struct timer *t);
	bool active;
};
void timer_start(struct timer *t, u64 when);
void timer_stop(struct timer *t);

// ---- start-up options -------------------------------------------------------------------
bool cmdline_has(const char *word);
bool cmdline_get(const char *key, char *buf, size_t n);                        // key=value

u64 random_u64(void);
void random_bytes(void *p, size_t n);
int lz4_unpack(const u8 *src, size_t n, u8 *dst, size_t max, size_t *out);     // one LZ4 block
u32 crc32c(u32 crc, const void *p, size_t n);
