// SPDX-License-Identifier: GPL-2.0
/*
 * Looks at the Wi-Fi stack through nl80211 (plans/linux-drivers.md step 3):
 * resolves the family, dumps the radios (wiphys) and interfaces and prints
 * them, with "[hwsim] PASS|FAIL name" lines for the thread suite's runner.
 *   hwsim-probe [EXPECTED_RADIOS]
 *   hwsim-probe wpa   also: hostapd on wlan0, wpa_supplicant on wlan1 (WPA2-PSK),
 *                     until the access point reports the station authorized;
 *                     then DHCP, ping, UDP and TCP across the radios
 */
#include <fcntl.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/time.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../../outside/iUserApps/net-tools/src/instantos_net.h"

#define NETLINK_GENERIC 16
#define NLMSG_ERROR 2
#define NLMSG_DONE 3
#define NLM_F_REQUEST 1
#define NLM_F_ACK 4
#define NLM_F_DUMP 0x300
#define GENL_ID_CTRL 16
#define CTRL_CMD_GETFAMILY 3
#define CTRL_ATTR_FAMILY_ID 1
#define CTRL_ATTR_FAMILY_NAME 2
#define NL80211_CMD_GET_WIPHY 1
#define NL80211_CMD_GET_INTERFACE 5
#define NL80211_ATTR_WIPHY 1
#define NL80211_ATTR_WIPHY_NAME 2
#define NL80211_ATTR_IFINDEX 3
#define NL80211_ATTR_IFNAME 4
#define NL80211_ATTR_IFTYPE 5
#define NL80211_ATTR_MAC 6
#define NL80211_ATTR_SPLIT_WIPHY_DUMP 0xae
#define NL80211_CMD_GET_STATION 17
#define NL80211_ATTR_STA_INFO 21
#define NL80211_STA_INFO_RX_PACKETS 9
#define NL80211_STA_INFO_TX_PACKETS 10
#define NL80211_STA_INFO_STA_FLAGS 17
#define NL80211_STA_FLAG_AUTHORIZED 1

struct nlmsghdr { uint32_t len; uint16_t type, flags; uint32_t seq, pid; };
struct genlmsghdr { uint8_t cmd, version; uint16_t reserved; };
struct nlattr { uint16_t len, type; };
struct sockaddr_nl { uint16_t family, pad; uint32_t pid, groups; };

static int fails;
static void check(int ok, const char* name) {
    printf("[hwsim] %s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) fails++;
}

static int sock_fd;
static uint32_t seq = 1;

static int send_genl(uint16_t family, uint8_t cmd, uint16_t flags, uint16_t attr, const void* data, uint16_t len) {
    char buf[256];
    memset(buf, 0, sizeof(buf));
    struct nlmsghdr* h = (struct nlmsghdr*)buf;
    struct genlmsghdr* g = (struct genlmsghdr*)(h + 1);
    h->type = family;
    h->flags = NLM_F_REQUEST | flags;
    h->seq = seq++;
    g->cmd = cmd;
    g->version = 1;
    uint32_t off = sizeof(*h) + sizeof(*g);
    if (attr) {
        struct nlattr* a = (struct nlattr*)(buf + off);
        a->type = attr;
        a->len = sizeof(*a) + len;
        if (len) memcpy(a + 1, data, len);
        off += (a->len + 3) & ~3u;
    }
    h->len = off;
    struct sockaddr_nl to = { 16, 0, 0, 0 };
    return sendto(sock_fd, buf, off, 0, (struct sockaddr*)&to, sizeof(to)) == (ssize_t)off ? 0 : -1;
}

static const struct nlattr* find_attr(const void* attrs, int len, uint16_t type) {
    const char* p = (const char*)attrs;
    while (len >= (int)sizeof(struct nlattr)) {
        const struct nlattr* a = (const struct nlattr*)p;
        if (a->len < sizeof(*a) || a->len > len) break;
        if ((a->type & 0x3fff) == type) return a;
        int step = (a->len + 3) & ~3;
        p += step;
        len -= step;
    }
    return NULL;
}

typedef void (*msg_fn)(const struct genlmsghdr* g, const void* attrs, int len);

/* Reads replies until DONE or an error/ack; returns 0 or -errno. */
static int receive(msg_fn fn) {
    static char buf[65536];
    for (;;) {
        ssize_t n = recv(sock_fd, buf, sizeof(buf), 0);
        if (n < 0) return -errno;
        for (char* p = buf; p + sizeof(struct nlmsghdr) <= buf + n;) {
            struct nlmsghdr* h = (struct nlmsghdr*)p;
            if (h->len < sizeof(*h) || p + h->len > buf + n) return -EPROTO;
            if (h->type == NLMSG_DONE) return 0;
            if (h->type == NLMSG_ERROR) return *(int32_t*)(h + 1);
            const struct genlmsghdr* g = (const struct genlmsghdr*)(h + 1);
            if (fn) fn(g, g + 1, (int)h->len - (int)sizeof(*h) - (int)sizeof(*g));
            if (!(h->flags & 2 /* NLM_F_MULTI */)) return 0;
            p += (h->len + 3) & ~3u;
        }
    }
}

static uint16_t nl80211_id;
static void on_family(const struct genlmsghdr* g, const void* attrs, int len) {
    (void)g;
    const struct nlattr* a = find_attr(attrs, len, CTRL_ATTR_FAMILY_ID);
    if (a) nl80211_id = *(const uint16_t*)(a + 1);
}

static int wiphys;
static char wiphy_names[8][32];
static void on_wiphy(const struct genlmsghdr* g, const void* attrs, int len) {
    (void)g;
    const struct nlattr* name = find_attr(attrs, len, NL80211_ATTR_WIPHY_NAME);
    const struct nlattr* idx = find_attr(attrs, len, NL80211_ATTR_WIPHY);
    if (!name || !idx) return;
    /* A split dump sends one radio in several messages: count each name once. */
    for (int i = 0; i < wiphys; i++)
        if (!strcmp(wiphy_names[i], (const char*)(name + 1))) return;
    if (wiphys < 8) snprintf(wiphy_names[wiphys], 32, "%s", (const char*)(name + 1));
    printf("[hwsim] wiphy %u: %s\n", *(const uint32_t*)(idx + 1), (const char*)(name + 1));
    wiphys++;
}

static int interfaces;
static char if_names[8][16];
static uint32_t if_index[8];
static uint32_t index_of(const char* name) {
    for (int i = 0; i < interfaces && i < 8; i++)
        if (!strcmp(if_names[i], name)) return if_index[i];
    return 0;
}
static void on_interface(const struct genlmsghdr* g, const void* attrs, int len) {
    (void)g;
    const struct nlattr* name = find_attr(attrs, len, NL80211_ATTR_IFNAME);
    const struct nlattr* idx = find_attr(attrs, len, NL80211_ATTR_IFINDEX);
    const struct nlattr* type = find_attr(attrs, len, NL80211_ATTR_IFTYPE);
    const struct nlattr* mac = find_attr(attrs, len, NL80211_ATTR_MAC);
    if (!name) return;
    const uint8_t* m = mac ? (const uint8_t*)(mac + 1) : (const uint8_t*)"\0\0\0\0\0\0";
    printf("[hwsim] interface %s ifindex %u type %u mac %02x:%02x:%02x:%02x:%02x:%02x\n", (const char*)(name + 1),
           idx ? *(const uint32_t*)(idx + 1) : 0, type ? *(const uint32_t*)(type + 1) : 0, m[0], m[1], m[2], m[3],
           m[4], m[5]);
    if (interfaces < 8) {
        snprintf(if_names[interfaces], 16, "%s", (const char*)(name + 1));
        if_index[interfaces] = idx ? *(const uint32_t*)(idx + 1) : 0;
    }
    interfaces++;
}

/* ---- hwsim-probe wpa ---------------------------------------------------------- */
static int stations, authorized;
static uint32_t sta_rx, sta_tx;
static void on_station(const struct genlmsghdr* g, const void* attrs, int len) {
    (void)g;
    const struct nlattr* mac = find_attr(attrs, len, NL80211_ATTR_MAC);
    const struct nlattr* info = find_attr(attrs, len, NL80211_ATTR_STA_INFO);
    if (!mac || !info) return;
    stations++;
    const void* in = info + 1;
    int inlen = info->len - sizeof(*info);
    const struct nlattr* flags = find_attr(in, inlen, NL80211_STA_INFO_STA_FLAGS);
    const struct nlattr* rx = find_attr(in, inlen, NL80211_STA_INFO_RX_PACKETS);
    const struct nlattr* tx = find_attr(in, inlen, NL80211_STA_INFO_TX_PACKETS);
    if (flags && flags->len >= sizeof(*flags) + 8) {
        const uint32_t* f = (const uint32_t*)(flags + 1);   /* mask, set */
        if (f[1] & (1u << NL80211_STA_FLAG_AUTHORIZED)) authorized = 1;
    }
    if (rx) sta_rx = *(const uint32_t*)(rx + 1);
    if (tx) sta_tx = *(const uint32_t*)(tx + 1);
}

static pid_t start(const char* const* argv) {
    pid_t pid = fork();
    if (pid == 0) {
        execv(argv[0], (char* const*)argv);
        printf("[hwsim] exec %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    return pid;
}

static int if_flags(const char* name) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct { char name[16]; short flags; char pad[22]; } ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.name, sizeof(ifr.name), "%s", name);
    int r = ioctl(s, 0x8913 /* SIOCGIFFLAGS */, &ifr);
    close(s);
    return r < 0 ? -errno : (unsigned short)ifr.flags;
}

/* ---- DHCP and traffic across the radios ----------------------------------------
 * wlan0 (the access point) gets 192.168.77.1 by hand and runs a small DHCP
 * server; the kernel's DHCP client on wlan1 (the station) must get
 * 192.168.77.100 from it. Then pings both ways, UDP and TCP between the two
 * addresses: the stack routes each by the interface on that link that is not
 * the destination's own, so every packet crosses the air (encrypted, CCMP). */
#define AP_IP 0xC0A84D01u    /* 192.168.77.1 */
#define STA_IP 0xC0A84D64u   /* 192.168.77.100 */
#define DNS_IP 0xC0A84D35u   /* 192.168.77.53, the lease's name server */

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

struct ifreq_in { char name[16]; uint16_t family, port; uint32_t addr; char pad[16]; };

static int set_addr(const char* ifname, unsigned long request, uint32_t hostOrder) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct ifreq_in r;
    memset(&r, 0, sizeof(r));
    snprintf(r.name, sizeof(r.name), "%s", ifname);
    r.family = AF_INET;
    r.addr = htonl(hostOrder);
    int x = ioctl(s, request, &r);
    int e = errno;
    close(s);
    return x < 0 ? -e : 0;
}

static uint32_t get_addr(const char* ifname) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct ifreq_in r;
    memset(&r, 0, sizeof(r));
    snprintf(r.name, sizeof(r.name), "%s", ifname);
    int x = ioctl(s, 0x8915 /* SIOCGIFADDR */, &r);
    close(s);
    return x < 0 ? 0 : ntohl(r.addr);
}

static void get_mac(const char* ifname, uint8_t* mac) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct { char name[16]; uint16_t family; uint8_t data[14]; char pad[8]; } r;
    memset(&r, 0, sizeof(r));
    snprintf(r.name, sizeof(r.name), "%s", ifname);
    ioctl(s, 0x8927 /* SIOCGIFHWADDR */, &r);
    close(s);
    memcpy(mac, r.data, 6);
}

static int udp_socket(uint32_t ip, uint16_t port) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(ip);
    a.sin_port = htons(port);
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    if (bind(s, (struct sockaddr*)&a, sizeof(a)) < 0) { close(s); return -1; }
    struct timeval tv = { 0, 200000 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return s;
}

/* A BOOTP reply: OFFER (2) or ACK (5) for the station's MAC. */
static void dhcp_reply(int s, const uint8_t* request, uint8_t type) {
    uint8_t m[300];
    memset(m, 0, sizeof(m));
    m[0] = 2; m[1] = 1; m[2] = 6;
    memcpy(m + 4, request + 4, 4);          /* xid */
    m[10] = 0x80;                            /* broadcast */
    uint32_t yi = htonl(STA_IP), si = htonl(AP_IP), mask = htonl(0xFFFFFF00u), lease = htonl(3600);
    memcpy(m + 16, &yi, 4);
    memcpy(m + 20, &si, 4);
    memcpy(m + 28, request + 28, 16);       /* chaddr */
    uint8_t* o = m + 236;
    *o++ = 0x63; *o++ = 0x82; *o++ = 0x53; *o++ = 0x63;
    *o++ = 53; *o++ = 1; *o++ = type;
    *o++ = 54; *o++ = 4; memcpy(o, &si, 4); o += 4;
    *o++ = 1; *o++ = 4; memcpy(o, &mask, 4); o += 4;
    *o++ = 51; *o++ = 4; memcpy(o, &lease, 4); o += 4;
    uint32_t dns = htonl(DNS_IP);
    *o++ = 3; *o++ = 4; memcpy(o, &si, 4); o += 4;    /* router: the access point */
    *o++ = 6; *o++ = 4; memcpy(o, &dns, 4); o += 4;   /* a name server */
    *o++ = 255;
    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons(68);
    to.sin_addr.s_addr = htonl(0xFFFFFFFFu);
    sendto(s, m, (size_t)(o - m), 0, (struct sockaddr*)&to, sizeof(to));
}

static uint8_t dhcp_type(const uint8_t* m, ssize_t n) {
    for (ssize_t i = 240; i + 1 < n && m[i] != 255;) {
        if (m[i] == 0) { i++; continue; }
        if (m[i] == 53 && i + 2 < n) return m[i + 2];
        i += 2 + m[i + 1];
    }
    return 0;
}

static int dhcp_test(void) {
    check(set_addr("wlan0", 0x891c /* SIOCSIFNETMASK */, 0xFFFFFF00u) == 0 &&
          set_addr("wlan0", 0x8916 /* SIOCSIFADDR */, AP_IP) == 0, "wlan0 192.168.77.1 by hand");
    check(get_addr("wlan0") == AP_IP, "SIOCGIFADDR wlan0");
    uint8_t sta_mac[6];
    get_mac("wlan1", sta_mac);
    int s = udp_socket(AP_IP, 67);
    check(s >= 0, "DHCP server socket");
    int offers = 0, acks = 0;
    uint64_t end = now_ms() + 30000;
    while (now_ms() < end && get_addr("wlan1") != STA_IP) {
        uint8_t m[600];
        ssize_t n = recv(s, m, sizeof(m), 0);
        if (n < 240 || m[0] != 1 || memcmp(m + 28, sta_mac, 6) != 0) continue;
        uint8_t t = dhcp_type(m, n);
        if (t == 1) { dhcp_reply(s, m, 2); offers++; }
        if (t == 3) { dhcp_reply(s, m, 5); acks++; }
    }
    close(s);
    uint32_t got = get_addr("wlan1");
    printf("[hwsim] DHCP: %d offer(s), %d ack(s); wlan1 has %u.%u.%u.%u\n", offers, acks, got >> 24, (got >> 16) & 255,
           (got >> 8) & 255, got & 255);
    check(got == STA_IP, "wlan1 gets 192.168.77.100 by DHCP across the radios");
    return got == STA_IP;
}

static int ping_once(uint32_t to) {
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP);
    if (s < 0) return 0;
    struct timeval tv = { 1, 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(to);
    int ok = 0;
    for (int seq = 1; seq <= 5 && !ok; seq++) {
        uint8_t m[64];
        memset(m, 0xa5, sizeof(m));
        m[0] = 8; m[1] = 0; m[2] = m[3] = 0; m[4] = 0; m[5] = 1; m[6] = 0; m[7] = (uint8_t)seq;
        sendto(s, m, sizeof(m), 0, (struct sockaddr*)&a, sizeof(a));
        uint8_t r[128];
        ssize_t n = recv(s, r, sizeof(r), 0);
        if (n >= 8 && r[0] == 0) ok = 1;
    }
    close(s);
    return ok;
}

static int udp_echo(void) {
    int srv = udp_socket(AP_IP, 7001), cli = udp_socket(STA_IP, 7002);
    if (srv < 0 || cli < 0) return 0;
    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons(7001);
    to.sin_addr.s_addr = htonl(AP_IP);
    int good = 0;
    for (int i = 0; i < 50; i++) {
        char m[512], r[512];
        memset(m, 'a' + i % 26, sizeof(m));
        sendto(cli, m, sizeof(m), 0, (struct sockaddr*)&to, sizeof(to));
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        ssize_t n = recvfrom(srv, r, sizeof(r), 0, (struct sockaddr*)&from, &fl);
        if (n != (ssize_t)sizeof(m)) continue;
        sendto(srv, r, (size_t)n, 0, (struct sockaddr*)&from, sizeof(from));
        n = recv(cli, r, sizeof(r), 0);
        if (n == (ssize_t)sizeof(m) && memcmp(m, r, sizeof(m)) == 0) good++;
    }
    close(srv);
    close(cli);
    printf("[hwsim] UDP echo: %d/50 datagrams back\n", good);
    return good >= 45;
}

static int tcp_transfer(void) {
    int l = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(7003);
    a.sin_addr.s_addr = htonl(AP_IP);
    if (bind(l, (struct sockaddr*)&a, sizeof(a)) < 0 || listen(l, 1) < 0) return 0;
    int c = socket(AF_INET, SOCK_STREAM, 0);
    struct timeval tv = { 5, 0 };
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    if (connect(c, (struct sockaddr*)&a, sizeof(a)) < 0) {
        printf("[hwsim] TCP connect: %s\n", strerror(errno));
        return 0;
    }
    int s = accept(l, NULL, NULL);
    if (s < 0) return 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    fcntl(c, F_SETFL, O_NONBLOCK);
    /* 256 KiB each way through the radios, a byte pattern checked at the end. */
    enum { TOTAL = 256 * 1024 };
    static uint8_t out[TOTAL], in[TOTAL];
    for (int i = 0; i < TOTAL; i++) out[i] = (uint8_t)(i * 7 + (i >> 9));
    size_t sent = 0, got = 0;
    uint64_t t0 = now_ms();
    while (got < TOTAL && now_ms() - t0 < 30000) {
        if (sent < TOTAL) {
            ssize_t n = send(c, out + sent, TOTAL - sent > 16384 ? 16384 : TOTAL - sent, 0);
            if (n > 0) sent += (size_t)n;
        }
        ssize_t n = recv(s, in + got, TOTAL - got, MSG_DONTWAIT);
        if (n > 0) got += (size_t)n;
    }
    uint64_t ms = now_ms() - t0;
    int same = got == TOTAL && memcmp(in, out, TOTAL) == 0;
    printf("[hwsim] TCP: %zu of %d bytes station -> access point in %llu ms, %s\n", got, TOTAL,
           (unsigned long long)ms, same ? "intact" : "DIFFERENT");
    close(c);
    close(s);
    close(l);
    return same;
}

/* Name servers follow the default route: with the primary interface (eth0)
   down, NetGetConfig reports wlan1's, so resolv.conf gets them. */
static void dns_fallback_test(void) {
    struct net_config c;
    memset(&c, 0, sizeof(c));
    long r = instantos_syscall(INSTANTOS_SYS_NET_GET_CONFIG, (long)&c, 0, 0);
    check(r == 0 && c.dns_count > 0 && c.dns[0] != htonl(DNS_IP), "eth0 up: its own name server, not wlan1's");
    r = instantos_syscall(INSTANTOS_SYS_NET_SET_CONFIG, (long)&c, NET_CONFIG_DOWN, 0);
    check(r == 0, "eth0 taken down (NetSetConfig)");
    memset(&c, 0, sizeof(c));
    r = instantos_syscall(INSTANTOS_SYS_NET_GET_CONFIG, (long)&c, 0, 0);
    printf("[hwsim] eth0 down: %u name server(s), first %u.%u.%u.%u\n", c.dns_count, c.dns[0] & 255,
           (c.dns[0] >> 8) & 255, (c.dns[0] >> 16) & 255, c.dns[0] >> 24);
    check(r == 0 && c.dns_count == 1 && c.dns[0] == htonl(DNS_IP), "eth0 down: the name server comes from wlan1's lease");
    check(ping_once(AP_IP), "ping 192.168.77.1 with eth0 down");
    memset(&c, 0, sizeof(c));
    instantos_syscall(INSTANTOS_SYS_NET_SET_CONFIG, (long)&c, NET_CONFIG_DHCP_START, 0);
}

static void traffic_test(uint32_t ap_ifindex) {
    if (!dhcp_test()) return;
    check(ping_once(AP_IP), "ping 192.168.77.1 from the station's address (over the air)");
    check(ping_once(STA_IP), "ping 192.168.77.100 from the access point's address");
    check(udp_echo(), "UDP echo across the radios");
    check(tcp_transfer(), "TCP 256 KiB across the radios");
    dns_fallback_test();
    stations = authorized = 0;
    if (send_genl(nl80211_id, NL80211_CMD_GET_STATION, NLM_F_DUMP, NL80211_ATTR_IFINDEX, &ap_ifindex, 4) == 0)
        receive(on_station);
    printf("[hwsim] access point's station counters now: rx %u tx %u packets\n", sta_rx, sta_tx);
    check(sta_rx > 150 && sta_tx > 100, "the traffic crossed the radios (mac80211's station counters)");
}

static int wpa_test(void) {
    uint32_t ap = index_of("wlan0");
    check(ap != 0 && index_of("wlan1") != 0, "wlan0 and wlan1 exist");
    int f = if_flags("wlan0");
    printf("[hwsim] SIOCGIFFLAGS wlan0: %d\n", f);
    check(f >= 0, "interface ioctl");
    static const char* const hostapd[] = {"/bin/hostapd", "-d", "-d", "-K", "/lib/hwsim/hostapd.conf", NULL};
    static const char* const wpas[] = {"/bin/wpa_supplicant", "-d", "-d", "-K", "-D", "nl80211", "-i", "wlan1",
                                       "-c", "/lib/hwsim/wpa_supplicant.conf", NULL};
    pid_t h = start(hostapd);
    sleep(3);
    pid_t w = start(wpas);
    int ok = 0;
    for (int i = 0; i < 60 && !ok; i++) {
        sleep(1);
        stations = authorized = 0;
        if (send_genl(nl80211_id, NL80211_CMD_GET_STATION, NLM_F_DUMP, NL80211_ATTR_IFINDEX, &ap, 4) == 0)
            receive(on_station);
        if (authorized) ok = 1;
        int st;
        if (waitpid(h, &st, WNOHANG) == h) { printf("[hwsim] hostapd exited (%d)\n", st); h = 0; break; }
        if (waitpid(w, &st, WNOHANG) == w) { printf("[hwsim] wpa_supplicant exited (%d)\n", st); w = 0; break; }
    }
    printf("[hwsim] access point: %d station(s), authorized %d, rx %u tx %u packets\n", stations, authorized,
           sta_rx, sta_tx);
    check(ok, "WPA2-PSK association (station authorized)");
    f = if_flags("wlan1");
    printf("[hwsim] wlan1 flags 0x%x\n", f);
    check(f > 0 && (f & 0x40), "wlan1 running");
    if (ok) traffic_test(ap);
    if (h) kill(h, SIGTERM);
    if (w) kill(w, SIGTERM);
    sleep(1);
    if (h) kill(h, SIGKILL);
    if (w) kill(w, SIGKILL);
    while (waitpid(-1, NULL, WNOHANG) > 0) {}
    return ok;
}

int main(int argc, char** argv) {
    int wpa = argc > 1 && !strcmp(argv[1], "wpa");
    int expected = argc > 1 && !wpa ? atoi(argv[1]) : 2;
    setvbuf(stdout, NULL, _IONBF, 0);
    sock_fd = socket(16 /* AF_NETLINK */, SOCK_RAW, NETLINK_GENERIC);
    check(sock_fd >= 0, "netlink socket");
    if (sock_fd < 0) return 1;

    check(send_genl(GENL_ID_CTRL, CTRL_CMD_GETFAMILY, 0, CTRL_ATTR_FAMILY_NAME, "nl80211", 8) == 0, "ask for nl80211");
    int r = receive(on_family);
    check(r == 0 && nl80211_id != 0, "nl80211 family registered");
    printf("[hwsim] nl80211 family id %u (%d)\n", nl80211_id, r);
    if (!nl80211_id) return 1;

    check(send_genl(nl80211_id, NL80211_CMD_GET_WIPHY, NLM_F_DUMP, NL80211_ATTR_SPLIT_WIPHY_DUMP, NULL, 0) == 0,
          "dump wiphys");
    r = receive(on_wiphy);
    printf("[hwsim] wiphy dump: %d radios (%d)\n", wiphys, r);
    check(r == 0 && wiphys == expected, "radios");

    check(send_genl(nl80211_id, NL80211_CMD_GET_INTERFACE, NLM_F_DUMP, 0, NULL, 0) == 0, "dump interfaces");
    r = receive(on_interface);
    printf("[hwsim] interface dump: %d (%d)\n", interfaces, r);
    check(r == 0 && interfaces >= expected, "interfaces");
    if (wpa) wpa_test();

    printf("[hwsim] probe done, %d failed\n", fails);
    return fails ? 1 : 0;
}
