/*
 * Minimal libc pieces: the test links with -nostdlib.
 */
#include <stdarg.h>
#include "util.h"

void *memset(void *s, int v, unsigned int n)
{
	u8 *p = s;
	while (n--)
		*p++ = v;
	return s;
}

void *memcpy(void *to, const void *from, unsigned int n)
{
	u8 *d = to;
	const u8 *s = from;
	while (n--)
		*d++ = *s++;
	return to;
}

int strlen(const char *s)
{
	int n = 0;
	while (s[n])
		n++;
	return n;
}

/* 32-bit copy for the cart SDRAM window, which dislikes byte writes. */
void copy32(volatile u32 *dst, const u32 *src, unsigned int words)
{
	while (words--)
		*dst++ = *src++;
}

static int put_num(char *buf, int pos, int size, u32 v, int base,
		   int width, int zero, int left, int neg)
{
	char tmp[12];
	int n = 0, len;

	do {
		int d = v % base;
		tmp[n++] = d < 10 ? '0' + d : 'a' + d - 10;
		v /= base;
	} while (v);
	if (neg)
		tmp[n++] = '-';

	len = n;
	if (!left)
		for (; width > len; width--)
			if (pos < size - 1)
				buf[pos++] = zero ? '0' : ' ';
	while (n--)
		if (pos < size - 1)
			buf[pos++] = tmp[n];
	if (left)
		for (; width > len; width--)
			if (pos < size - 1)
				buf[pos++] = ' ';
	return pos;
}

/* Supports %d %u %x %s %c %% with optional '-', '0' and a width. */
int vsnprintf(char *buf, int size, const char *fmt, va_list ap)
{
	int pos = 0;

	for (; *fmt; fmt++) {
		int width = 0, zero = 0, left = 0;

		if (*fmt != '%') {
			if (pos < size - 1)
				buf[pos++] = *fmt;
			continue;
		}
		fmt++;
		if (*fmt == '-') {
			left = 1;
			fmt++;
		}
		if (*fmt == '0') {
			zero = 1;
			fmt++;
		}
		while (*fmt >= '0' && *fmt <= '9')
			width = width * 10 + (*fmt++ - '0');

		switch (*fmt) {
		case 'd': {
			int v = va_arg(ap, int);
			pos = put_num(buf, pos, size, v < 0 ? -v : v, 10,
				      width, zero, left, v < 0);
			break;
		}
		case 'u':
			pos = put_num(buf, pos, size, va_arg(ap, u32), 10,
				      width, zero, left, 0);
			break;
		case 'x':
			pos = put_num(buf, pos, size, va_arg(ap, u32), 16,
				      width, zero, left, 0);
			break;
		case 's': {
			const char *s = va_arg(ap, const char *);
			int len = strlen(s);
			if (!left)
				for (; width > len; width--)
					if (pos < size - 1)
						buf[pos++] = ' ';
			while (*s)
				if (pos < size - 1)
					buf[pos++] = *s++;
				else
					s++;
			if (left)
				for (; width > len; width--)
					if (pos < size - 1)
						buf[pos++] = ' ';
			break;
		}
		case 'c':
			if (pos < size - 1)
				buf[pos++] = va_arg(ap, int);
			break;
		case '%':
			if (pos < size - 1)
				buf[pos++] = '%';
			break;
		default:
			fmt--;
			break;
		}
	}
	if (size > 0)
		buf[pos] = 0;
	return pos;
}

int snprintf(char *buf, int size, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, size, fmt, ap);
	va_end(ap);
	return n;
}
