// SPDX-License-Identifier: GPL-2.0
/*
 * Linked into hostapd and wpa_supplicant (tools/linux-port/build-hostap.sh):
 * if_nametoindex and if_indextoname over SIOCGIFINDEX/SIOCGIFNAME, which
 * mlibc's InstantOS sysdeps do not have yet. The program's definitions win
 * over libc's.
 */
#include <errno.h>
#include <net/if.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

struct compat_ifreq {
    char name[16];
    int value;
    char pad[20];
};

static int ask(unsigned long request, struct compat_ifreq* ifr) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    int r = ioctl(s, request, ifr);
    int e = errno;
    close(s);
    errno = e;
    return r;
}

unsigned int if_nametoindex(const char* name) {
    struct compat_ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.name, name, sizeof(ifr.name) - 1);
    if (ask(0x8933 /* SIOCGIFINDEX */, &ifr) < 0) return 0;
    return (unsigned int)ifr.value;
}

char* if_indextoname(unsigned int index, char* name) {
    struct compat_ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    ifr.value = (int)index;
    if (ask(0x8910 /* SIOCGIFNAME */, &ifr) < 0) {
        errno = ENXIO;
        return NULL;
    }
    memcpy(name, ifr.name, IF_NAMESIZE);
    name[IF_NAMESIZE - 1] = 0;
    return name;
}
