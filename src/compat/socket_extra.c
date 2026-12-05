// The POSIX socket calls Boost.Asio and libtorrent use that xsdk hasn't got (src/compat/include). Each is built on
// xsdk's own calls: scatter/gather as one buffer, ioctl as fcntl or XAM's ioctlsocket, one interface "eth0".
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

enum { STACK_GATHER_BYTES = 2048 };

static size_t total_length(const struct iovec *iov, int count)
{
	size_t n = 0;
	for (int i = 0; i < count; i++)
		n += iov[i].iov_len;
	return n;
}

static void gather(char *out, const struct iovec *iov, int count)
{
	for (int i = 0; i < count; i++) {
		memcpy(out, iov[i].iov_base, iov[i].iov_len);
		out += iov[i].iov_len;
	}
}

static void scatter(const char *in, size_t length, const struct iovec *iov, int count)
{
	for (int i = 0; i < count && length > 0; i++) {
		const size_t n = iov[i].iov_len < length ? iov[i].iov_len : length;
		memcpy(iov[i].iov_base, in, n);
		in += n;
		length -= n;
	}
}

// Sends the buffers as one: a datagram must go in one sendto, and a stream does better with one send.
static ssize_t send_gathered(int fd, const struct iovec *iov, int count, int flags, const struct sockaddr *to,
	socklen_t to_length)
{
	if (count < 0 || count > IOV_MAX) {
		errno = EINVAL;
		return -1;
	}
	if (count == 1)
		return to ? sendto(fd, iov[0].iov_base, iov[0].iov_len, flags, to, to_length)
				  : send(fd, iov[0].iov_base, iov[0].iov_len, flags);
	const size_t length = total_length(iov, count);
	char stack[STACK_GATHER_BYTES];
	char *buffer = length <= sizeof stack ? stack : malloc(length);
	if (!buffer) {
		errno = ENOBUFS;
		return -1;
	}
	gather(buffer, iov, count);
	const ssize_t sent = to ? sendto(fd, buffer, length, flags, to, to_length) : send(fd, buffer, length, flags);
	if (buffer != stack)
		free(buffer);
	return sent;
}

static ssize_t receive_scattered(int fd, const struct iovec *iov, int count, int flags, struct sockaddr *from,
	socklen_t *from_length)
{
	if (count < 0 || count > IOV_MAX) {
		errno = EINVAL;
		return -1;
	}
	if (count == 1)
		return from ? recvfrom(fd, iov[0].iov_base, iov[0].iov_len, flags, from, from_length)
					: recv(fd, iov[0].iov_base, iov[0].iov_len, flags);
	const size_t length = total_length(iov, count);
	char stack[STACK_GATHER_BYTES];
	char *buffer = length <= sizeof stack ? stack : malloc(length);
	if (!buffer) {
		errno = ENOBUFS;
		return -1;
	}
	const ssize_t received =
		from ? recvfrom(fd, buffer, length, flags, from, from_length) : recv(fd, buffer, length, flags);
	if (received > 0)
		scatter(buffer, (size_t)received, iov, count);
	if (buffer != stack)
		free(buffer);
	return received;
}

ssize_t sendmsg(int fd, const struct msghdr *message, int flags)
{
	return send_gathered(fd, message->msg_iov, message->msg_iovlen, flags, (const struct sockaddr *)message->msg_name,
		message->msg_name ? message->msg_namelen : 0);
}

ssize_t recvmsg(int fd, struct msghdr *message, int flags)
{
	message->msg_flags = 0;
	message->msg_controllen = 0;
	return receive_scattered(fd, message->msg_iov, message->msg_iovlen, flags, (struct sockaddr *)message->msg_name,
		message->msg_name ? &message->msg_namelen : NULL);
}

// Files as well as sockets: each buffer in turn, stopping at a short transfer.
ssize_t writev(int fd, const struct iovec *iov, int count)
{
	ssize_t total = 0;
	for (int i = 0; i < count; i++) {
		const ssize_t n = write(fd, iov[i].iov_base, iov[i].iov_len);
		if (n < 0)
			return total > 0 ? total : -1;
		total += n;
		if ((size_t)n < iov[i].iov_len)
			break;
	}
	return total;
}

ssize_t readv(int fd, const struct iovec *iov, int count)
{
	ssize_t total = 0;
	for (int i = 0; i < count; i++) {
		const ssize_t n = read(fd, iov[i].iov_base, iov[i].iov_len);
		if (n < 0)
			return total > 0 ? total : -1;
		total += n;
		if ((size_t)n < iov[i].iov_len)
			break;
	}
	return total;
}

int ioctl(int fd, unsigned long request, ...)
{
	va_list arguments;
	va_start(arguments, request);
	void *argument = va_arg(arguments, void *);
	va_end(arguments);
	switch (request) {
	case FIONBIO: {
		const int flags = fcntl(fd, F_GETFL, 0);
		if (flags < 0)
			return -1;
		const int on = *(const int *)argument != 0;
		return fcntl(fd, F_SETFL, on ? flags | O_NONBLOCK : flags & ~O_NONBLOCK);
	}
	case FIONREAD: {
		// Peek as much as is there without blocking; XAM's socket handle isn't reachable from here.
		const int flags = fcntl(fd, F_GETFL, 0);
		if (flags < 0)
			return -1;
		if (!(flags & O_NONBLOCK))
			fcntl(fd, F_SETFL, flags | O_NONBLOCK);
		static char peek[65536];
		static int peek_lock;
		while (__atomic_exchange_n(&peek_lock, 1, __ATOMIC_ACQUIRE))
			;
		const ssize_t n = recv(fd, peek, sizeof peek, MSG_PEEK);
		const int saved = errno;
		__atomic_store_n(&peek_lock, 0, __ATOMIC_RELEASE);
		if (!(flags & O_NONBLOCK))
			fcntl(fd, F_SETFL, flags);
		if (n < 0 && saved != EAGAIN && saved != EWOULDBLOCK) {
			errno = saved;
			return -1;
		}
		*(int *)argument = n > 0 ? (int)n : 0;
		return 0;
	}
	default:
		errno = ENOTTY;
		return -1;
	}
}

int socketpair(int domain, int type, int protocol, int fds[2])
{
	(void)domain;
	(void)type;
	(void)protocol;
	(void)fds;
	errno = EOPNOTSUPP;
	return -1;
}

int sockatmark(int fd)
{
	(void)fd;
	return 0;
}

unsigned int if_nametoindex(const char *name)
{
	return name && strcmp(name, "eth0") == 0 ? 1 : 0;
}

char *if_indextoname(unsigned int index, char *name)
{
	if (index != 1) {
		errno = ENXIO;
		return NULL;
	}
	strcpy(name, "eth0");
	return name;
}

int getnameinfo(const struct sockaddr *address, socklen_t length, char *host, socklen_t host_length, char *service,
	socklen_t service_length, int flags)
{
	(void)length;
	if (!address || address->sa_family != AF_INET)
		return EAI_FAMILY;
	if ((flags & NI_NAMEREQD) && host)
		return EAI_NONAME;
	const struct sockaddr_in *in = (const struct sockaddr_in *)address;
	if (host && host_length > 0 && !inet_ntop(AF_INET, &in->sin_addr, host, host_length))
		return EAI_OVERFLOW;
	if (service && service_length > 0 &&
		snprintf(service, service_length, "%u", (unsigned)ntohs(in->sin_port)) >= (int)service_length)
		return EAI_OVERFLOW;
	return 0;
}

int gethostname(char *name, size_t length)
{
	static const char host[] = "xbox360";
	if (length < sizeof host) {
		errno = ENAMETOOLONG;
		return -1;
	}
	memcpy(name, host, sizeof host);
	return 0;
}

// Boost.Asio's null_event waits with pause() where there are no threads; there are, so it's never reached.
int pause(void)
{
	for (;;)
		sleep(3600);
}
