#ifndef XQB_COMPAT_NET_IF_H
#define XQB_COMPAT_NET_IF_H
// xsdk's interface flags, plus the names and index calls POSIX code expects. The console has one interface, "eth0",
// index 1 (src/compat/socket_extra.c).
#include_next <net/if.h>
#ifdef __cplusplus
extern "C" {
#endif
#define IF_NAMESIZE 16
#define IFNAMSIZ IF_NAMESIZE
#define IFF_BROADCAST 0x2
#define IFF_POINTOPOINT 0x10
#define IFF_MULTICAST 0x1000
unsigned int if_nametoindex(const char *name);
char *if_indextoname(unsigned int index, char *name);
#ifdef __cplusplus
}
#endif
#endif
