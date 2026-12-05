#ifndef XQB_COMPAT_SYS_SOCKET_H
#define XQB_COMPAT_SYS_SOCKET_H
// xsdk's sockets (IPv4, XAM's), plus the names and calls POSIX code expects that it hasn't got. The constants are
// Winsock's, as xsdk's are, so options XAM doesn't know fail at setsockopt rather than meaning something else.
#include_next <sys/socket.h>
#include <errno.h>
#include <sys/uio.h>
#ifndef ESHUTDOWN
#define ESHUTDOWN 158 /* not in newlib; outside its numbers */
#endif
#ifdef __cplusplus
extern "C" {
#endif
#define AF_INET6 23
#define PF_INET6 AF_INET6
#define AF_UNIX 1
#define AF_LOCAL AF_UNIX
#define PF_UNIX AF_UNIX
#define SOCK_RAW 3
#define SOCK_SEQPACKET 5
#define SO_DEBUG 0x0001
#define SO_ACCEPTCONN 0x0002
#define SO_DONTROUTE 0x0010
#define SO_OOBINLINE 0x0100
#define SO_SNDLOWAT 0x1003
#define SO_RCVLOWAT 0x1004
#define MSG_DONTROUTE 0x4
#define MSG_TRUNC 0x0100
#define MSG_CTRUNC 0x0200
#define MSG_WAITALL 0x8
#define MSG_NOSIGNAL 0
#define MSG_EOR 0
struct msghdr {
	void *msg_name;
	socklen_t msg_namelen;
	struct iovec *msg_iov;
	int msg_iovlen;
	void *msg_control;
	socklen_t msg_controllen;
	int msg_flags;
};
struct cmsghdr {
	socklen_t cmsg_len;
	int cmsg_level;
	int cmsg_type;
};
#define CMSG_FIRSTHDR(m) ((struct cmsghdr *)0)
#define CMSG_NXTHDR(m, c) ((struct cmsghdr *)0)
#define CMSG_DATA(c) ((unsigned char *)((c) + 1))
#define CMSG_LEN(n) (sizeof(struct cmsghdr) + (n))
#define CMSG_SPACE(n) (sizeof(struct cmsghdr) + (n))
// One datagram or stream read/write gathering the buffers; the control data is always empty.
ssize_t sendmsg(int fd, const struct msghdr *message, int flags);
ssize_t recvmsg(int fd, struct msghdr *message, int flags);
// The console has no socket pairs (and no pipes): -1 with EOPNOTSUPP.
int socketpair(int domain, int type, int protocol, int fds[2]);
// Never at the out-of-band mark: XAM has no urgent data.
int sockatmark(int fd);
#ifdef __cplusplus
}
#endif
#endif
