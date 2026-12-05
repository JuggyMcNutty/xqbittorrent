#ifndef XQB_COMPAT_ARPA_INET_H
#define XQB_COMPAT_ARPA_INET_H
// xsdk's inet_pton/inet_ntop take AF_INET only, but libtorrent and Boost.Asio parse and print IPv6 addresses as text
// even where no IPv6 socket is ever made (libtorrent's LSD parses ff15::efc0:988f at start-up; DHT and PeX messages
// carry IPv6 peers). These take both families (src/compat/inet.c); the sockets stay IPv4.
#include_next <arpa/inet.h>
#ifdef __cplusplus
extern "C" {
#endif
int xqb_inet_pton(int family, const char *text, void *address);
const char *xqb_inet_ntop(int family, const void *address, char *text, socklen_t size);
#ifdef __cplusplus
}
#endif
#define inet_pton xqb_inet_pton
#define inet_ntop xqb_inet_ntop
#endif
