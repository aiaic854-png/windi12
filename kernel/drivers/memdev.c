// The small devices: null, zero, full, random, the kernel log.
#include "dev.h"
#include "fs.h"

static ssize_t null_read(struct file *f, void *u, size_t n, u64 *p) { (void)f, (void)u, (void)n, (void)p; return 0; }
static ssize_t null_write(struct file *f, const void *u, size_t n, u64 *p) { (void)f, (void)u, (void)p; return n; }
static ssize_t full_write(struct file *f, const void *u, size_t n, u64 *p) { (void)f, (void)u, (void)n, (void)p; return -ENOSPC; }
static i64 null_seek(struct file *f, i64 o, int w) { (void)f, (void)o, (void)w; return 0; }

static ssize_t zero_read(struct file *f, void *u, size_t n, u64 *p)
{
	(void)f, (void)p;
	for (size_t at = 0; at < n; at += 64 * KB) {
		if (zero_user((u8 *)u + at, MIN(n - at, 64 * KB)))
			return -EFAULT;
		kernel_breather();
		if (signal_pending(current_thread()))
			return MIN(at + 64 * KB, n);
	}
	return n;
}

static i64 zero_mmap(struct file *f, struct mm *mm, u64 addr, u64 len, u32 fl, u64 off, bool fixed)
{
	(void)f, (void)off;
	return vm_map(mm, addr, len, fl & ~VM_SHARED, NULL, NULL, 0, fixed);
}

static ssize_t random_read(struct file *f, void *u, size_t n, u64 *p)
{
	u8 b[256];
	(void)f, (void)p;
	for (size_t at = 0; at < n; at += sizeof b) {
		size_t k = MIN(n - at, sizeof b);
		random_bytes(b, k);
		if (copy_to_user((u8 *)u + at, b, k))
			return -EFAULT;
		if (!(at & 0xffff)) {
			kernel_breather();
			if (at && signal_pending(current_thread()))
				return at;
		}
	}
	return n;
}

extern struct waitq klog_wait;

// One message per read, as "priority,number,microseconds,-;text", which is what dmesg expects.
static ssize_t kmsg_read(struct file *f, void *u, size_t n, u64 *p)
{
	for (;;) {
		char b[512], out[600];
		u64 next;
		if (*p >= klog_end()) {
			if (f->flags & O_NONBLOCK)
				return -EAGAIN;
			int e = wait_event_intr(&klog_wait, *p < klog_end());
			if (e)
				return e;
		}
		size_t k = klog_read(b, *p, sizeof b - 1, &next);
		u64 from = next - k;
		b[k] = 0;
		char *nl = strchr(b, '\n');
		size_t len = nl ? (size_t)(nl - b) : k;
		*p = from + len + (nl != NULL);
		b[len] = 0;
		const char *s = b;
		if (*s != '[')
			continue;                         // the rest of a line whose start is gone, or an empty one
		for (s++; *s == ' '; s++)
			;
		u64 t = strtou(s, &s, 10) * 1000000;
		if (*s == '.')
			t += strtou(s + 1, &s, 10);
		if (*s == ']')
			s += 2;
		size_t l = snprintf(out, sizeof out, "6,%lu,%lu,-;%s\n", from, t, s);
		if (l > n)
			return -EINVAL;
		return copy_to_user(u, out, l) ? -EFAULT : (ssize_t)l;
	}
}

static i64 kmsg_seek(struct file *f, i64 o, int w)
{
	(void)o;
	return w == 0 ? (i64)(f->pos = 0) : (f->pos = klog_end(), 0);
}

static u32 kmsg_poll(struct file *f, struct polltable *pt)
{
	poll_wait(pt, &klog_wait);
	return f->pos < klog_end() ? POLLIN | POLLRDNORM : 0;
}

static ssize_t kmsg_write(struct file *f, const void *u, size_t n, u64 *p)
{
	char b[256];
	(void)f, (void)p;
	size_t k = MIN(n, sizeof b - 1);
	if (copy_from_user(b, u, k))
		return -EFAULT;
	b[k] = 0;
	const char *s = b;
	if (*s == '<' && strchr(s, '>'))
		s = strchr(s, '>') + 1;
	kdebug("%s%s", s, k && b[k - 1] == '\n' ? "" : "\n");
	return n;
}

static const struct file_ops null_fops = { .read = null_read, .write = null_write, .seek = null_seek };
static const struct file_ops zero_fops = { .read = zero_read, .write = null_write, .seek = null_seek, .mmap = zero_mmap };
static const struct file_ops full_fops = { .read = zero_read, .write = full_write, .seek = null_seek };
static const struct file_ops random_fops = { .read = random_read, .write = null_write, .seek = null_seek };
static const struct file_ops kmsg_fops = { .read = kmsg_read, .write = kmsg_write, .seek = kmsg_seek, .poll = kmsg_poll };

void mem_devices_init(void)
{
	dev_register_char(MKDEV(1, 3), "null", 0666, &null_fops);
	dev_register_char(MKDEV(1, 5), "zero", 0666, &zero_fops);
	dev_register_char(MKDEV(1, 7), "full", 0666, &full_fops);
	dev_register_char(MKDEV(1, 8), "random", 0666, &random_fops);
	dev_register_char(MKDEV(1, 9), "urandom", 0666, &random_fops);
	dev_register_char(MKDEV(1, 11), "kmsg", 0640, &kmsg_fops);
}
