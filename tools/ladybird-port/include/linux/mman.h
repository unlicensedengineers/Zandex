/* What a port takes from here, over mlibc's sys/mman.h. */
#ifndef _INSTANTOS_LINUX_MMAN_H
#define _INSTANTOS_LINUX_MMAN_H
#include <sys/mman.h>
#ifndef MLOCK_ONFAULT
#define MLOCK_ONFAULT 1
#endif
#endif
