#ifndef XQB_COMPAT_SYS_UN_H
#define XQB_COMPAT_SYS_UN_H
// The console has no local sockets; the type exists for code that names it (Boost.Asio's socket_types.hpp).
#include <sys/socket.h>
struct sockaddr_un {
	sa_family_t sun_family;
	char sun_path[108];
};
#endif
