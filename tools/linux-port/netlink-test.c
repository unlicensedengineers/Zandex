// AF_NETLINK in the OS (plans/linux-drivers.md step 2): generic netlink's
// controller as libnl and wpa_supplicant use it, acks and errors, port ids,
// datagrams between programs, groups, poll and non-blocking reads, rtnetlink's
// empty dumps. Built against mlibc (tools/linux-port/run-netlink-check.sh);
// exits 0 when every check passed.
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define AF_NETLINK_ 16
#define NETLINK_ROUTE_ 0
#define NETLINK_GENERIC_ 16
#define SOL_NETLINK_ 270
#define NETLINK_ADD_MEMBERSHIP_ 1
#define NETLINK_CAP_ACK_ 10

struct sockaddr_nl_ { uint16_t nl_family, nl_pad; uint32_t nl_pid, nl_groups; };
struct nlmsghdr_ { uint32_t nlmsg_len; uint16_t nlmsg_type, nlmsg_flags; uint32_t nlmsg_seq, nlmsg_pid; };
struct nlattr_ { uint16_t nla_len, nla_type; };
struct genlmsghdr_ { uint8_t cmd, version; uint16_t reserved; };

#define NLM_F_REQUEST 1
#define NLM_F_MULTI 2
#define NLM_F_ACK 4
#define NLM_F_DUMP 0x300
#define NLMSG_ERROR 2
#define NLMSG_DONE 3
#define GENL_ID_CTRL 0x10
#define CTRL_CMD_NEWFAMILY 1
#define CTRL_CMD_GETFAMILY 3
#define CTRL_ATTR_FAMILY_ID 1
#define CTRL_ATTR_FAMILY_NAME 2
#define CTRL_ATTR_MCAST_GROUPS 7
#define ALIGN4(n) (((n) + 3) & ~3u)

static int passed, failed;
static void check(int ok, const char* what) {
    if (ok) passed++;
    else failed++;
    printf("[nltest] %s: %s\n", ok ? "ok" : "FAIL", what);
}

static int open_genl(void) {
    int fd = socket(AF_NETLINK_, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC_);
    if (fd < 0) return -1;
    struct sockaddr_nl_ a = {AF_NETLINK_, 0, 0, 0};
    if (bind(fd, (struct sockaddr*)&a, sizeof(a)) < 0) return -1;
    return fd;
}

static uint8_t buf[65536];

// A GETFAMILY request for `name` (or a dump when name is NULL).
static int send_getfamily(int fd, const char* name, uint16_t flags, uint32_t seq) {
    uint8_t req[128];
    memset(req, 0, sizeof(req));
    struct nlmsghdr_* h = (void*)req;
    struct genlmsghdr_* g = (void*)(req + 16);
    g->cmd = CTRL_CMD_GETFAMILY;
    g->version = 1;
    uint32_t len = 16 + 4;
    if (name) {
        struct nlattr_* a = (void*)(req + len);
        a->nla_type = CTRL_ATTR_FAMILY_NAME;
        a->nla_len = 4 + strlen(name) + 1;
        memcpy(a + 1, name, strlen(name) + 1);
        len += ALIGN4(a->nla_len);
    }
    h->nlmsg_len = len;
    h->nlmsg_type = GENL_ID_CTRL;
    h->nlmsg_flags = NLM_F_REQUEST | flags;
    h->nlmsg_seq = seq;
    struct sockaddr_nl_ k = {AF_NETLINK_, 0, 0, 0};
    return sendto(fd, req, len, 0, (struct sockaddr*)&k, sizeof(k)) == (ssize_t)len ? 0 : -1;
}

static const struct nlattr_* find_attr(const uint8_t* p, uint32_t len, uint16_t type) {
    uint32_t off = 0;
    while (off + 4 <= len) {
        const struct nlattr_* a = (const void*)(p + off);
        if (a->nla_len < 4 || off + a->nla_len > len) return NULL;
        if ((a->nla_type & 0x3fff) == type) return a;
        off += ALIGN4(a->nla_len);
    }
    return NULL;
}

static int nl_recv(int fd, int flags) {
    struct sockaddr_nl_ from;
    socklen_t fl = sizeof(from);
    struct iovec iov = {buf, sizeof(buf)};
    struct msghdr m = {0};
    m.msg_name = &from;
    m.msg_namelen = fl;
    m.msg_iov = &iov;
    m.msg_iovlen = 1;
    return (int)recvmsg(fd, &m, flags);
}


/* ---- a family registered by a Linux module (modules/linux-genltest) ---- */
static uint16_t family_id;
static uint32_t events_group;

static int resolve(int fd, const char* name) {
    send_getfamily(fd, name, 0, 100);
    int n = nl_recv(fd, 0);
    struct nlmsghdr_* h = (void*)buf;
    if (n < 20 || h->nlmsg_type != GENL_ID_CTRL) return -1;
    const uint8_t* attrs = buf + 20;
    uint32_t len = h->nlmsg_len - 20;
    const struct nlattr_* id = find_attr(attrs, len, CTRL_ATTR_FAMILY_ID);
    const struct nlattr_* groups = find_attr(attrs, len, CTRL_ATTR_MCAST_GROUPS);
    if (!id) return -1;
    family_id = *(uint16_t*)(id + 1);
    if (groups) {
        const struct nlattr_* g = find_attr((const uint8_t*)(groups + 1), groups->nla_len - 4, 1);
        const struct nlattr_* gid = g ? find_attr((const uint8_t*)(g + 1), g->nla_len - 4, 2) : NULL;
        if (gid) events_group = *(uint32_t*)(gid + 1);
    }
    return 0;
}

/* A request to the test family: cmd, flags, then attributes (type, data, len). */
static int send_test(int fd, uint8_t cmd, uint16_t flags, uint32_t seq, int with_value, uint32_t value,
                     const char* text) {
    uint8_t req[256];
    memset(req, 0, sizeof(req));
    struct nlmsghdr_* h = (void*)req;
    struct genlmsghdr_* g = (void*)(req + 16);
    g->cmd = cmd;
    g->version = 1;
    uint32_t len = 20;
    if (with_value) {
        struct nlattr_* a = (void*)(req + len);
        a->nla_type = 1;
        a->nla_len = 8;
        memcpy(a + 1, &value, 4);
        len += 8;
    }
    if (text) {
        struct nlattr_* a = (void*)(req + len);
        a->nla_type = 2;
        a->nla_len = 4 + strlen(text) + 1;
        memcpy(a + 1, text, strlen(text) + 1);
        len += ALIGN4(a->nla_len);
    }
    h->nlmsg_len = len;
    h->nlmsg_type = family_id;
    h->nlmsg_flags = NLM_F_REQUEST | flags;
    h->nlmsg_seq = seq;
    struct sockaddr_nl_ k = {AF_NETLINK_, 0, 0, 0};
    return sendto(fd, req, len, 0, (struct sockaddr*)&k, sizeof(k)) == (ssize_t)len ? 0 : -1;
}

static int error_of(int n) {
    struct nlmsghdr_* h = (void*)buf;
    return n >= 20 && h->nlmsg_type == NLMSG_ERROR ? *(int32_t*)(buf + 16) : 1;
}

static void test_module_family(void) {
    int fd = open_genl(), ev = open_genl();
    if (resolve(fd, "lkpi_test") < 0) {
        check(0, "the lkpi_test family (modules/linux-genltest on the disk's /drivers)");
        return;
    }
    check(family_id > GENL_ID_CTRL && events_group != 0, "a Linux module's family resolves, with its events group");
    int group = (int)events_group;
    setsockopt(ev, SOL_NETLINK_, NETLINK_ADD_MEMBERSHIP_, &group, sizeof(group));

    send_test(fd, 1, 0, 200, 1, 41, "hi");
    int n = nl_recv(fd, 0);
    struct nlmsghdr_* h = (void*)buf;
    int ok = 0;
    if (n > 20 && h->nlmsg_type == family_id && h->nlmsg_seq == 200) {
        const struct nlattr_* v = find_attr(buf + 20, h->nlmsg_len - 20, 1);
        const struct nlattr_* t = find_attr(buf + 20, h->nlmsg_len - 20, 2);
        ok = v && *(uint32_t*)(v + 1) == 42 && t && strcmp((const char*)(t + 1), "hi") == 0;
    }
    check(ok, "ECHO through the module's doit: value + 1 and the text back");
    n = recv(ev, buf, sizeof(buf), MSG_DONTWAIT);
    check(n > 20 && ((struct nlmsghdr_*)buf)->nlmsg_type == family_id, "the module's multicast reaches the group");

    send_test(fd, 1, NLM_F_ACK, 201, 1, 1, NULL);
    nl_recv(fd, 0);
    n = nl_recv(fd, 0);
    check(error_of(n) == 0, "ECHO with NLM_F_ACK: answer, then ack");

    send_test(fd, 1, 0, 202, 0, 0, "no value");
    check(error_of(nl_recv(fd, 0)) == -EINVAL, "a missing required attribute: -EINVAL from the module");
    send_test(fd, 1, 0, 203, 1, 1, "far too long for the policy of thirty-one bytes");
    n = nl_recv(fd, 0);
    check(error_of(n) < 0 && error_of(n) != 1, "Linux's nlattr.c enforces the policy's length");
    send_test(fd, 9, 0, 204, 0, 0, NULL);
    check(error_of(nl_recv(fd, 0)) == -EOPNOTSUPP, "an unknown command: -EOPNOTSUPP");

    send_test(fd, 2, NLM_F_DUMP, 205, 0, 0, NULL);
    int entries = 0, messages = 0, ordered = 1, done = 0;
    for (int i = 0; i < 1000 && !done; ++i) {
        n = nl_recv(fd, 0);
        if (n <= 0) break;
        messages++;
        for (int off = 0; off + 16 <= n;) {
            struct nlmsghdr_* m = (void*)(buf + off);
            if (m->nlmsg_len < 16) break;
            if (m->nlmsg_type == NLMSG_DONE) { done = 1; break; }
            const struct nlattr_* idx = find_attr(buf + off + 20, m->nlmsg_len - 20, 3);
            if (!idx || *(uint32_t*)(idx + 1) != (uint32_t)entries) ordered = 0;
            entries++;
            off += ALIGN4(m->nlmsg_len);
        }
    }
    check(done && entries == 300 && ordered && messages > 2, "a dump of 300 entries over several messages, then DONE");

    send_test(fd, 3, NLM_F_ACK, 206, 0, 0, NULL);
    check(error_of(nl_recv(fd, 0)) == 0, "an admin-only command works for root");
    close(fd);
    close(ev);
}

int main(void) {
    int fd = open_genl();
    check(fd >= 0, "socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC) and bind");
    if (fd < 0) return 1;

    struct sockaddr_nl_ self;
    socklen_t sl = sizeof(self);
    check(getsockname(fd, (struct sockaddr*)&self, &sl) == 0 && self.nl_family == AF_NETLINK_ &&
              self.nl_pid == (uint32_t)getpid(),
          "getsockname gives the process id as the port id");

    // nlctrl by name, as genl_ctrl_resolve does
    check(send_getfamily(fd, "nlctrl", 0, 1) == 0, "send GETFAMILY nlctrl");
    int n = nl_recv(fd, 0);
    struct nlmsghdr_* h = (void*)buf;
    int resolved = 0;
    if (n >= 20 && h->nlmsg_type == GENL_ID_CTRL && h->nlmsg_seq == 1) {
        struct genlmsghdr_* g = (void*)(buf + 16);
        const struct nlattr_* id = find_attr(buf + 20, h->nlmsg_len - 20, CTRL_ATTR_FAMILY_ID);
        const struct nlattr_* groups = find_attr(buf + 20, h->nlmsg_len - 20, CTRL_ATTR_MCAST_GROUPS);
        resolved = g->cmd == CTRL_CMD_NEWFAMILY && id && *(uint16_t*)(id + 1) == GENL_ID_CTRL && groups;
    }
    check(resolved, "nlctrl resolves to 0x10 with its notify group");

    // an unknown family: ENOENT in an NLMSG_ERROR
    send_getfamily(fd, "no-such-family", 0, 2);
    n = nl_recv(fd, 0);
    check(n >= 36 && h->nlmsg_type == NLMSG_ERROR && *(int32_t*)(buf + 16) == -ENOENT &&
              ((struct nlmsghdr_*)(buf + 20))->nlmsg_seq == 2,
          "an unknown family is -ENOENT with the request echoed");

    // NLM_F_ACK: the answer, then an ack (error 0)
    send_getfamily(fd, "nlctrl", NLM_F_ACK, 3);
    n = nl_recv(fd, 0);
    int answer = n > 0 && h->nlmsg_type == GENL_ID_CTRL;
    n = nl_recv(fd, 0);
    check(answer && n >= 20 && h->nlmsg_type == NLMSG_ERROR && *(int32_t*)(buf + 16) == 0, "NLM_F_ACK acks");

    // a dump: NLM_F_MULTI parts, then NLMSG_DONE
    send_getfamily(fd, NULL, NLM_F_DUMP, 4);
    int parts = 0, done = 0;
    for (int i = 0; i < 64 && !done; ++i) {
        n = nl_recv(fd, 0);
        if (n <= 0) break;
        if (h->nlmsg_type == NLMSG_DONE) done = 1;
        else if (h->nlmsg_type == GENL_ID_CTRL && (h->nlmsg_flags & NLM_F_MULTI)) parts++;
    }
    check(done && parts >= 1, "a family dump ends with NLMSG_DONE");

    // MSG_PEEK | MSG_TRUNC tells the size, as libnl asks
    send_getfamily(fd, "nlctrl", 0, 5);
    uint8_t small[8];
    ssize_t full = recv(fd, small, sizeof(small), MSG_PEEK | MSG_TRUNC);
    n = nl_recv(fd, 0);
    check(full > 8 && full == n, "MSG_PEEK|MSG_TRUNC gives the whole length, the message stays");

    // nothing queued: poll says so, a non-blocking read is EAGAIN
    struct pollfd p = {fd, POLLIN, 0};
    check(poll(&p, 1, 0) == 0, "poll: nothing to read");
    errno = 0;
    check(recv(fd, buf, sizeof(buf), MSG_DONTWAIT) < 0 && errno == EAGAIN, "MSG_DONTWAIT: EAGAIN");
    send_getfamily(fd, "nlctrl", 0, 6);
    p.revents = 0;
    check(poll(&p, 1, 1000) == 1 && (p.revents & POLLIN), "poll: readable after a request");
    nl_recv(fd, 0);

    // a second socket of the process gets another port id; datagrams between them
    int fd2 = open_genl();
    struct sockaddr_nl_ other;
    sl = sizeof(other);
    getsockname(fd2, (struct sockaddr*)&other, &sl);
    check(fd2 >= 0 && other.nl_pid != self.nl_pid && other.nl_pid != 0, "a second socket gets its own port id");
    const char hello[] = "hello, port";
    struct sockaddr_nl_ to = {AF_NETLINK_, 0, other.nl_pid, 0};
    sendto(fd, hello, sizeof(hello), 0, (struct sockaddr*)&to, sizeof(to));
    struct sockaddr_nl_ from;
    socklen_t fl = sizeof(from);
    memset(&from, 0, sizeof(from));
    n = recvfrom(fd2, buf, sizeof(buf), 0, (struct sockaddr*)&from, &fl);
    check(n == sizeof(hello) && memcmp(buf, hello, n) == 0 && from.nl_pid == self.nl_pid,
          "a datagram to another port id arrives with the sender's");
    to.nl_pid = 12345678;
    errno = 0;
    check(sendto(fd, hello, sizeof(hello), 0, (struct sockaddr*)&to, sizeof(to)) < 0 && errno == ECONNREFUSED,
          "to a port nobody has: ECONNREFUSED");

    // a group: fd2 joins 3, fd sends to it (root may)
    int group = 3;
    check(setsockopt(fd2, SOL_NETLINK_, NETLINK_ADD_MEMBERSHIP_, &group, sizeof(group)) == 0, "join group 3");
    struct sockaddr_nl_ grp = {AF_NETLINK_, 0, 0, 1u << 2};
    sendto(fd, hello, sizeof(hello), 0, (struct sockaddr*)&grp, sizeof(grp));
    fl = sizeof(from);
    n = recvfrom(fd2, buf, sizeof(buf), MSG_DONTWAIT, (struct sockaddr*)&from, &fl);
    check(n == sizeof(hello) && from.nl_groups == (1u << 2), "a multicast to group 3 reaches its member");

    // NETLINK_CAP_ACK trims the echoed request
    int one = 1;
    setsockopt(fd, SOL_NETLINK_, NETLINK_CAP_ACK_, &one, sizeof(one));
    send_getfamily(fd, "no-such-family", 0, 7);
    n = nl_recv(fd, 0);
    check(n == 36 && h->nlmsg_type == NLMSG_ERROR && (h->nlmsg_flags & 0x100), "NETLINK_CAP_ACK caps the error");

    int sotype = 0;
    socklen_t tl = sizeof(sotype);
    check(getsockopt(fd, SOL_SOCKET, SO_TYPE, &sotype, &tl) == 0 && sotype == SOCK_DGRAM, "SO_TYPE is SOCK_DGRAM");

    // rtnetlink: RTM_GETLINK dump answers (empty for now)
    int rt = socket(AF_NETLINK_, SOCK_RAW, NETLINK_ROUTE_);
    struct { struct nlmsghdr_ h; uint8_t ifi[16]; } rq;
    memset(&rq, 0, sizeof(rq));
    rq.h.nlmsg_len = sizeof(rq);
    rq.h.nlmsg_type = 18;   // RTM_GETLINK
    rq.h.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    rq.h.nlmsg_seq = 9;
    struct sockaddr_nl_ k = {AF_NETLINK_, 0, 0, 0};
    sendto(rt, &rq, sizeof(rq), 0, (struct sockaddr*)&k, sizeof(k));
    n = recv(rt, buf, sizeof(buf), 0);
    check(rt >= 0 && n >= 16 && h->nlmsg_type == NLMSG_DONE && h->nlmsg_seq == 9, "rtnetlink RTM_GETLINK dump ends");
    check(socket(AF_NETLINK_, SOCK_RAW, 99) < 0 && errno == EPROTONOSUPPORT, "an unknown protocol: EPROTONOSUPPORT");

    test_module_family();

    close(fd2);
    close(fd);
    close(rt);
    printf("[nltest] SCORE pass=%d total=%d fail=%d\n", passed, passed + failed, failed);
    return failed ? 1 : 0;
}
