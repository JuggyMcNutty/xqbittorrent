#ifndef XQB_COMPAT_SYS_UIO_H
#define XQB_COMPAT_SYS_UIO_H
// Scatter/gather I/O on xsdk, which has none (src/compat/socket_extra.c): each buffer in turn.
#include <stddef.h>
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
struct iovec {
	void *iov_base;
	size_t iov_len;
};
#define IOV_MAX 64
#define UIO_MAXIOV IOV_MAX
ssize_t readv(int fd, const struct iovec *iov, int count);
ssize_t writev(int fd, const struct iovec *iov, int count);
#ifdef __cplusplus
}
#endif
#endif
