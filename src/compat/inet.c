// inet_pton and inet_ntop for IPv4 and IPv6 (src/compat/include/arpa/inet.h). Portable: the host's unit tests compare
// them with the C library's.
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef __XSDK__
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#undef inet_pton
#undef inet_ntop
#define XQB_AF_INET AF_INET
#define XQB_AF_INET6 AF_INET6
typedef socklen_t xqb_socklen;
#else
#include <sys/socket.h>
#define XQB_AF_INET AF_INET
#define XQB_AF_INET6 AF_INET6
typedef socklen_t xqb_socklen;
int xqb_inet_pton(int family, const char *text, void *address);
const char *xqb_inet_ntop(int family, const void *address, char *text, xqb_socklen size);
#endif

static int pton4(const char *text, uint8_t out[4])
{
	for (int part = 0; part < 4; part++) {
		if (part > 0 && *text++ != '.')
			return 0;
		unsigned number = 0;
		int digits = 0;
		while (*text >= '0' && *text <= '9' && digits < 3) {
			number = number * 10 + (unsigned)(*text++ - '0');
			digits++;
		}
		if (digits == 0 || number > 255)
			return 0;
		out[part] = (uint8_t)number;
	}
	return *text == 0;
}

static int hex(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

// RFC 4291 text: up to 8 groups of 1-4 hex digits, one "::" for a run of zeros, an IPv4 tail in the last 32 bits.
static int pton6(const char *text, uint8_t out[16])
{
	uint8_t bytes[16] = { 0 };
	int n = 0;      // bytes written
	int gap = -1;   // where "::" was, in bytes
	const char *p = text;
	if (p[0] == ':') {
		if (p[1] != ':')
			return 0;
		p += 2;
		gap = 0;
		if (*p == 0)
			goto done;
	}
	for (;;) {
		// An IPv4 tail?
		const char *dot = p;
		while (*dot && *dot != ':' && *dot != '.')
			dot++;
		if (*dot == '.') {
			if (n > 12 || !pton4(p, bytes + n))
				return 0;
			n += 4;
			break;
		}
		unsigned value = 0;
		int digits = 0;
		while (digits < 5) {
			const int h = hex(*p);
			if (h < 0)
				break;
			value = value << 4 | (unsigned)h;
			p++;
			digits++;
		}
		if (digits == 0 || digits > 4 || n > 14)
			return 0;
		bytes[n++] = (uint8_t)(value >> 8);
		bytes[n++] = (uint8_t)value;
		if (*p == 0)
			break;
		if (*p != ':')
			return 0;
		p++;
		if (*p == ':') {
			if (gap >= 0)
				return 0;
			gap = n;
			p++;
			if (*p == 0)
				break;
		}
	}
done:
	if (gap >= 0) {
		if (n == 16)
			return 0;
		const int tail = n - gap;
		memmove(bytes + 16 - tail, bytes + gap, (size_t)tail);
		memset(bytes + gap, 0, (size_t)(16 - n));
	} else if (n != 16) {
		return 0;
	}
	memcpy(out, bytes, 16);
	return 1;
}

int xqb_inet_pton(int family, const char *text, void *address)
{
	if (family == XQB_AF_INET)
		return pton4(text, (uint8_t *)address);
	if (family == XQB_AF_INET6)
		return pton6(text, (uint8_t *)address);
	errno = EAFNOSUPPORT;
	return -1;
}

const char *xqb_inet_ntop(int family, const void *address, char *text, xqb_socklen size)
{
	const uint8_t *b = (const uint8_t *)address;
	char out[48];
	if (family == XQB_AF_INET) {
		snprintf(out, sizeof out, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
	} else if (family == XQB_AF_INET6) {
		uint16_t g[8];
		for (int i = 0; i < 8; i++)
			g[i] = (uint16_t)(b[2 * i] << 8 | b[2 * i + 1]);
		// The longest run of two or more zero groups becomes "::" (RFC 5952).
		int best = -1, best_len = 0;
		for (int i = 0; i < 8;) {
			if (g[i] != 0) {
				i++;
				continue;
			}
			int j = i;
			while (j < 8 && g[j] == 0)
				j++;
			if (j - i > best_len && j - i >= 2)
				best = i, best_len = j - i;
			i = j;
		}
		char *o = out;
		// IPv4-mapped (::ffff:a.b.c.d) and IPv4-compatible forms print the tail dotted, as glibc does.
		const int v4tail = best == 0 && (best_len == 6 || (best_len == 5 && g[5] == 0xFFFF));
		for (int i = 0; i < 8; i++) {
			if (i == best) {
				*o++ = ':';
				if (i == 0)
					*o++ = ':';
				i += best_len - 1;
				continue;
			}
			if (v4tail && i == 6) {
				o += sprintf(o, "%u.%u.%u.%u", b[12], b[13], b[14], b[15]);
				break;
			}
			o += sprintf(o, "%x", g[i]);
			if (i < 7)
				*o++ = ':';
		}
		*o = 0;
	} else {
		errno = EAFNOSUPPORT;
		return NULL;
	}
	if (strlen(out) + 1 > (size_t)size) {
		errno = ENOSPC;
		return NULL;
	}
	strcpy(text, out);
	return text;
}
