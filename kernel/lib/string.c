#include "kernel.h"

void *memcpy(void *d, const void *s, size_t n)
{
	void *r = d;
	size_t q = n >> 3;
	__asm__ volatile("rep movsq; mov %3, %%rcx; rep movsb" : "+D"(d), "+S"(s), "+c"(q) : "r"(n & 7) : "memory");
	return r;
}

void *memmove(void *d, const void *s, size_t n)
{
	if (d <= s || (u8 *)d >= (u8 *)s + n)
		return memcpy(d, s, n);
	u8 *x = (u8 *)d + n;
	const u8 *y = (const u8 *)s + n;
	for (; n >= 8; n -= 8) {
		x -= 8;
		y -= 8;
		*(u64 *)x = *(const u64 *)y;
	}
	while (n--)
		*--x = *--y;
	return d;
}

void *memset(void *d, int c, size_t n)
{
	void *r = d;
	size_t q = n >> 3;
	__asm__ volatile("rep stosq; mov %3, %%rcx; rep stosb" : "+D"(d), "+c"(q)
	                 : "a"((u8)c * 0x0101010101010101ull), "r"(n & 7) : "memory");
	return r;
}

int memcmp(const void *a, const void *b, size_t n)
{
	const u8 *x = a, *y = b;
	for (; n; n--, x++, y++)
		if (*x != *y)
			return *x - *y;
	return 0;
}

size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
size_t strnlen(const char *s, size_t m) { size_t n = 0; while (n < m && s[n]) n++; return n; }

int strncmp(const char *a, const char *b, size_t n)
{
	for (; n; n--, a++, b++)
		if (*a != *b || !*a)
			return (u8)*a - (u8)*b;
	return 0;
}
int strcmp(const char *a, const char *b) { return strncmp(a, b, SIZE_MAX); }

char *strchr(const char *s, int c)
{
	for (;; s++) {
		if (*s == (char)c)
			return (char *)s;
		if (!*s)
			return NULL;
	}
}

char *strrchr(const char *s, int c)
{
	char *r = NULL;
	for (;; s++) {
		if (*s == (char)c)
			r = (char *)s;
		if (!*s)
			return r;
	}
}

char *strstr(const char *s, const char *t)
{
	size_t n = strlen(t);
	for (; *s; s++)
		if (!strncmp(s, t, n))
			return (char *)s;
	return n ? NULL : (char *)s;
}

size_t strlcpy(char *d, const char *s, size_t n)
{
	size_t l = strlen(s);
	if (n) {
		size_t c = MIN(l, n - 1);
		memcpy(d, s, c);
		d[c] = 0;
	}
	return l;
}

u64 strtou(const char *s, const char **end, int base)
{
	u64 v = 0;
	if (base == 0) {
		base = 10;
		if (s[0] == '0' && (s[1] | 32) == 'x') {
			base = 16;
			s += 2;
		}
	}
	for (;; s++) {
		int d = *s >= '0' && *s <= '9' ? *s - '0' : (*s | 32) >= 'a' && (*s | 32) <= 'z' ? (*s | 32) - 'a' + 10 : 99;
		if (d >= base)
			break;
		v = v * base + d;
	}
	if (end)
		*end = s;
	return v;
}

static const u32 *crc_table(void)
{
	static u32 t[256];
	if (!t[1])
		for (u32 i = 0; i < 256; i++) {
			u32 c = i;
			for (int k = 0; k < 8; k++)
				c = c & 1 ? c >> 1 ^ 0x82f63b78 : c >> 1;
			t[i] = c;
		}
	return t;
}

u32 crc32c(u32 crc, const void *p, size_t n)
{
	const u32 *t = crc_table();
	const u8 *b = p;
	while (n--)
		crc = t[(crc ^ *b++) & 255] ^ crc >> 8;
	return crc;
}

// One LZ4 block. Checks every length, so a damaged file can't write outside the target.
int lz4_unpack(const u8 *b, size_t n, u8 *dst, size_t max, size_t *out)
{
	const u8 *be = b + n;
	u8 *d = dst, *dend = dst + max;
	while (b < be) {
		u8 tok = *b++;
		size_t lit = tok >> 4, m = tok & 15;
		if (lit == 15)
			do {
				if (b >= be)
					return -EINVAL;
				lit += *b;
			} while (*b++ == 255);
		if (lit > (size_t)(be - b) || lit > (size_t)(dend - d))
			return -EINVAL;
		memcpy(d, b, lit);
		d += lit;
		b += lit;
		if (b == be)
			break;
		if (be - b < 2)
			return -EINVAL;
		size_t back = b[0] | b[1] << 8;
		b += 2;
		if (m == 15)
			do {
				if (b >= be)
					return -EINVAL;
				m += *b;
			} while (*b++ == 255);
		m += 4;
		if (!back || back > (size_t)(d - dst) || m > (size_t)(dend - d))
			return -EINVAL;
		if (back >= 8)
			for (; m >= 8; m -= 8, d += 8)
				*(u64 *)d = *(const u64 *)(d - back);
		for (; m; m--, d++)
			*d = *(d - back);
	}
	*out = d - dst;
	return 0;
}
