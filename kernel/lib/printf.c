#include "kernel.h"

struct out { char *buf; size_t size, n; };

static void put(struct out *o, char c)
{
	if (o->n + 1 < o->size)
		o->buf[o->n] = c;
	o->n++;
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
	struct out o = { buf, size, 0 };
	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			put(&o, *fmt);
			continue;
		}
		bool left = false, zero = false, plus = false, alt = false;
		for (fmt++;; fmt++) {
			if (*fmt == '-') left = true;
			else if (*fmt == '0') zero = true;
			else if (*fmt == '+') plus = true;
			else if (*fmt == '#') alt = true;
			else break;
		}
		int width = 0, prec = -1, lng = 0;
		if (*fmt == '*') {
			width = va_arg(ap, int);
			fmt++;
		} else {
			while (*fmt >= '0' && *fmt <= '9')
				width = width * 10 + *fmt++ - '0';
		}
		if (*fmt == '.') {
			fmt++;
			prec = 0;
			if (*fmt == '*') {
				prec = va_arg(ap, int);
				fmt++;
			}
			while (*fmt >= '0' && *fmt <= '9')
				prec = prec * 10 + *fmt++ - '0';
		}
		while (*fmt == 'l' || *fmt == 'z' || *fmt == 'h') {
			lng += *fmt != 'h';
			fmt++;
		}
		char tmp[24];
		const char *s = tmp, *digits = "0123456789abcdef";
		int len = 0;
		char sign = 0;
		switch (*fmt) {
		case 'c':
			tmp[0] = va_arg(ap, int);
			len = 1;
			zero = false;
			break;
		case 's':
			s = va_arg(ap, const char *);
			if (!s)
				s = "(null)";
			len = prec >= 0 ? strnlen(s, prec) : strlen(s);
			zero = false;
			break;
		case 'p':
			alt = lng = true;
			__attribute__((fallthrough));
		case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': {
			u64 v;
			int base = *fmt == 'x' || *fmt == 'X' || *fmt == 'p' ? 16 : *fmt == 'o' ? 8 : 10;
			if (*fmt == 'd' || *fmt == 'i') {
				i64 i = lng ? va_arg(ap, i64) : va_arg(ap, int);
				sign = i < 0 ? '-' : plus ? '+' : 0;
				v = i < 0 ? -(u64)i : (u64)i;
			} else {
				v = lng ? va_arg(ap, u64) : va_arg(ap, u32);
			}
			if (*fmt == 'X')
				digits = "0123456789ABCDEF";
			char *p = tmp + sizeof tmp;
			do
				*--p = digits[v % base];
			while (v /= base);
			s = p;
			len = tmp + sizeof tmp - p;
			break;
		}
		case '%':
			tmp[0] = '%';
			len = 1;
			break;
		default:
			put(&o, '%');
			if (!*fmt)
				goto done;
			put(&o, *fmt);
			continue;
		}
		int pad = width - len - !!sign - (alt ? 2 : 0);
		if (!left && !zero)
			while (pad-- > 0)
				put(&o, ' ');
		if (sign)
			put(&o, sign);
		if (alt) {
			put(&o, '0');
			put(&o, 'x');
		}
		if (!left && zero)
			while (pad-- > 0)
				put(&o, '0');
		for (int i = 0; i < len; i++)
			put(&o, s[i]);
		if (left)
			while (pad-- > 0)
				put(&o, ' ');
	}
done:
	if (size)
		buf[MIN(o.n, size - 1)] = 0;
	return o.n;
}

int snprintf(char *buf, size_t size, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf, size, fmt, ap);
	va_end(ap);
	return n;
}
