#ifndef XQB_COMPAT_SIGNAL_H
#define XQB_COMPAT_SIGNAL_H
// newlib's signal.h, plus the sigaction flag names POSIX code expects. The console delivers no signals.
#include_next <signal.h>
#ifndef SA_RESTART
#define SA_RESTART 0x10000000
#endif
#ifndef SA_NOCLDWAIT
#define SA_NOCLDWAIT 0x20000000
#endif
#endif
