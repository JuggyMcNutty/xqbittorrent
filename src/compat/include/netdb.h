#ifndef XQB_COMPAT_NETDB_H
#define XQB_COMPAT_NETDB_H
// xsdk's getaddrinfo, plus getnameinfo (numeric only: the console has no reverse lookups) and the flags POSIX code
// names.
#include_next <netdb.h>
#ifdef __cplusplus
extern "C" {
#endif
#define NI_MAXHOST 1025
#define NI_MAXSERV 32
#define NI_NUMERICHOST 0x01
#define NI_NUMERICSERV 0x02
#define NI_NOFQDN 0x04
#define NI_NAMEREQD 0x08
#define NI_DGRAM 0x10
// h_errno's values, which Boost.Asio maps getaddrinfo failures onto.
#define HOST_NOT_FOUND 1
#define TRY_AGAIN 2
#define NO_RECOVERY 3
#define NO_DATA 4
#define NO_ADDRESS NO_DATA
#define EAI_NODATA (-5)
#define EAI_ADDRFAMILY (-9)
#define EAI_OVERFLOW (-12)
int getnameinfo(const struct sockaddr *address, socklen_t length, char *host, socklen_t host_length, char *service,
	socklen_t service_length, int flags);
#ifdef __cplusplus
}
#endif
#endif
