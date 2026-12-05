// src/compat/inet.c (the console's inet_pton/inet_ntop for both families) against the host C library's.
#include "test.hpp"

#include <arpa/inet.h>
#include <cstring>
#include <string>

extern "C" {
int xqb_inet_pton(int family, const char *text, void *address);
const char *xqb_inet_ntop(int family, const void *address, char *text, socklen_t size);
}

TEST(compat_inet_matches_libc)
{
	const char *v6[] = { "::", "::1", "ff15::efc0:988f", "2001:db8::1", "1::", "fe80::1:2:3:4", "1:2:3:4:5:6:7:8",
		"::ffff:192.168.1.1", "2001:db8:0:0:1:0:0:1", "1:0:0:2::3" };
	for (const char *s : v6) {
		unsigned char a[16], b[16];
		CHECK_EQ(xqb_inet_pton(AF_INET6, s, a), inet_pton(AF_INET6, s, b));
		CHECK(std::memcmp(a, b, 16) == 0);
		char x[64], y[64];
		CHECK(xqb_inet_ntop(AF_INET6, a, x, sizeof x) != nullptr);
		inet_ntop(AF_INET6, b, y, sizeof y);
		CHECK_EQ(std::string(x), std::string(y));
	}
	const char *bad[] = { ":", ":::", "1:2", "1::2::3", "12345::", "g::", "1:2:3:4:5:6:7:8:9" };
	for (const char *s : bad) {
		unsigned char a[16];
		CHECK_EQ(xqb_inet_pton(AF_INET6, s, a), 0);
	}
	unsigned char v4[4];
	CHECK_EQ(xqb_inet_pton(AF_INET, "239.192.152.143", v4), 1);
	char t[32];
	CHECK_EQ(std::string(xqb_inet_ntop(AF_INET, v4, t, sizeof t)), "239.192.152.143");
	CHECK_EQ(xqb_inet_pton(AF_INET, "256.1.1.1", v4), 0);
}
