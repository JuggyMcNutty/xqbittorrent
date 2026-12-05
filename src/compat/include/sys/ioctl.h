#ifndef XQB_COMPAT_SYS_IOCTL_H
#define XQB_COMPAT_SYS_IOCTL_H
// ioctl for sockets on xsdk (src/compat/socket_extra.c): FIONBIO through fcntl, FIONREAD through XAM's ioctlsocket.
// Winsock's request numbers, which XAM takes.
#ifdef __cplusplus
extern "C" {
#endif
#define FIONBIO 0x8004667E
#define FIONREAD 0x4004667F
int ioctl(int fd, unsigned long request, ...);
#ifdef __cplusplus
}
#endif
#endif
