// AF_NETLINK sockets and generic netlink (include/cpu/syscall/netlink.hpp).
//
// Every socket has a queue of whole messages (datagrams). A send to port 0 is
// for the kernel: each nlmsghdr in it goes to its protocol (rtnetlink or the
// generic netlink controller, which hands a family's requests to whoever
// registered it), and the answers are queued to the sender. Sends to another
// port id reach that socket. Dumps are answered whole at once (the queue is
// large), not piece by piece as Linux's dump callbacks are.
#include <cpu/syscall/netlink.hpp>
#include <cpu/syscall/syscall.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/cereal/cereal.hpp>
#include <common/string.hpp>
#include <time/tsc_timer.hpp>
#include <memory/heap.hpp>

namespace netlink {
namespace {

constexpr int kSockDgram = 2;
constexpr int kSockRaw = 3;
constexpr int kSockNonblock = 04000;
constexpr int kSockCloexec = 02000000;
constexpr uint64_t kMsgPeek = 0x2;
constexpr uint64_t kMsgTrunc = 0x20;
constexpr uint64_t kMsgDontWait = 0x40;
constexpr int kSolSocket = 1;
constexpr int kSolNetlink = 270;
constexpr int kSoType = 3;
constexpr int kSoError = 4;
constexpr int kSoSendBuffer = 7;
constexpr int kSoReceiveBuffer = 8;
constexpr int kSoReceiveTimeout = 20;
constexpr int kSoSendTimeout = 21;
constexpr int kSoProtocol = 38;
constexpr int kSoDomain = 39;
constexpr int kNetlinkAddMembership = 1;
constexpr int kNetlinkDropMembership = 2;
constexpr int kNetlinkPktinfo = 3;
constexpr int kNetlinkBroadcastError = 4;
constexpr int kNetlinkNoEnobufs = 5;
constexpr int kNetlinkListenAllNsid = 8;
constexpr int kNetlinkListMemberships = 9;
constexpr int kNetlinkCapAck = 10;
constexpr int kNetlinkExtAck = 11;
constexpr int kNetlinkGetStrictChk = 12;
constexpr int16_t kPollIn = 0x0001;
constexpr int16_t kPollOut = 0x0004;
constexpr int16_t kPollErr = 0x0008;
constexpr int kErrNoBuffers = 105;
constexpr uint64_t kQueueCapacity = 4 * 1024 * 1024;
constexpr uint64_t kMaxMessage = 1024 * 1024;
constexpr uint32_t kMaxGroups = 64;
constexpr uint32_t kSocketRights =
    HandleRightRead | HandleRightWrite | HandleRightDuplicate | HandleRightControl | HandleRightWait;

// Linux's netlink ABI.
struct SockaddrNl {
    uint16_t family;
    uint16_t pad;
    uint32_t pid;
    uint32_t groups;
};
struct NlMsgHdr {
    uint32_t len;
    uint16_t type;
    uint16_t flags;
    uint32_t seq;
    uint32_t pid;
};
struct NlAttr {
    uint16_t len;
    uint16_t type;
};
struct GenlMsgHdr {
    uint8_t cmd;
    uint8_t version;
    uint16_t reserved;
};
constexpr uint16_t kNlmsgNoop = 1;
constexpr uint16_t kNlmsgError = 2;
constexpr uint16_t kNlmsgDone = 3;
constexpr uint16_t kNlmsgMinType = 0x10;
constexpr uint16_t kNlmFRequest = 0x1;
constexpr uint16_t kNlmFMulti = 0x2;
constexpr uint16_t kNlmFAck = 0x4;
constexpr uint16_t kNlmFDump = 0x300;
constexpr uint16_t kNlmFCapped = 0x100;
constexpr uint16_t kNlaTypeMask = 0x3fff;
constexpr uint16_t kNlaFNested = 0x8000;
constexpr uint16_t kGenlIdCtrl = 0x10;
constexpr uint8_t kCtrlCmdNewFamily = 1;
constexpr uint8_t kCtrlCmdDelFamily = 2;
constexpr uint8_t kCtrlCmdGetFamily = 3;
constexpr uint16_t kCtrlAttrFamilyId = 1;
constexpr uint16_t kCtrlAttrFamilyName = 2;
constexpr uint16_t kCtrlAttrVersion = 3;
constexpr uint16_t kCtrlAttrHdrsize = 4;
constexpr uint16_t kCtrlAttrMaxattr = 5;
constexpr uint16_t kCtrlAttrOps = 6;
constexpr uint16_t kCtrlAttrMcastGroups = 7;
constexpr uint16_t kCtrlAttrOpId = 1;
constexpr uint16_t kCtrlAttrOpFlags = 2;
constexpr uint16_t kCtrlAttrMcastGrpName = 1;
constexpr uint16_t kCtrlAttrMcastGrpId = 2;
constexpr uint32_t kGenlAdminPerm = 0x1;
constexpr uint32_t kGenlUnsAdminPerm = 0x10;
constexpr uint32_t kCtrlNotifyGroup = kGenlIdCtrl;   // nlctrl's "notify", as Linux numbers it

constexpr uint32_t nlAlign(uint32_t n) { return (n + 3) & ~3u; }
constexpr uint32_t kHdrLen = nlAlign(sizeof(NlMsgHdr));

struct Message {
    uint8_t* data;
    uint32_t length;
    uint32_t srcPortid;
    uint32_t group;
    Message* next;
};

} // namespace

struct NetlinkSocket {
    uint32_t refs;
    int protocol;
    int type;
    bool nonBlocking;
    bool bound;
    bool capAck;
    bool extAck;
    bool noEnobufs;
    bool overrun;           // a message was dropped: the next recv says ENOBUFS
    uint32_t portid;
    uint32_t dstPortid;     // connect()
    uint32_t dstGroup;
    uint64_t groups;        // bit g-1: group g
    Message* head;
    Message* tail;
    uint64_t queued;
    uint64_t receiveTimeoutMs;
    uint32_t receiveBuffer;
    NetlinkSocket* next;    // every socket
};

namespace {

NetlinkSocket* gSockets = nullptr;
uint32_t gNextAutoPortid = 0xFFFFF000u;   // Linux hands out -4096 and down when the tgid is taken

struct Family {
    bool used;
    uint16_t id;
    char name[16];
    uint32_t version, hdrsize, maxattr;
    GenlOp ops[256];
    uint32_t opCount;
    char groupNames[8][16];
    uint32_t groupIds[8];
    uint32_t groupCount;
    int (*receive)(void*, uint32_t, const void*, size_t);
    void (*release)(void*, uint32_t);
    void* context;
};
constexpr int kMaxFamilies = 32;
Family gFamilies[kMaxFamilies];
uint16_t gNextFamilyId = kGenlIdCtrl + 1;
uint64_t gGroupsUsed = 1ull << (kCtrlNotifyGroup - 1);

void releaseSocket(void* object);
void retainSocket(void* object) {
    if (auto* s = static_cast<NetlinkSocket*>(object)) s->refs++;
}

void freeQueue(NetlinkSocket* s) {
    Message* m = s->head;
    while (m) {
        Message* next = m->next;
        delete[] m->data;
        delete m;
        m = next;
    }
    s->head = s->tail = nullptr;
    s->queued = 0;
}

void destroy(NetlinkSocket* s) {
    for (NetlinkSocket** p = &gSockets; *p; p = &(*p)->next) {
        if (*p == s) {
            *p = s->next;
            break;
        }
    }
    const uint32_t portid = s->bound ? s->portid : 0;
    const int protocol = s->protocol;
    freeQueue(s);
    delete s;
    if (portid != 0 && protocol == kNetlinkGeneric) {
        for (Family& f : gFamilies) {
            if (f.used && f.release) f.release(f.context, portid);
        }
    }
}

void releaseSocket(void* object) {
    auto* s = static_cast<NetlinkSocket*>(object);
    if (!s) return;
    if (s->refs > 0) s->refs--;
    if (s->refs == 0) destroy(s);
}

NetlinkSocket* findPort(int protocol, uint32_t portid) {
    for (NetlinkSocket* s = gSockets; s; s = s->next) {
        if (s->protocol == protocol && s->bound && s->portid == portid) return s;
    }
    return nullptr;
}

bool portTaken(int protocol, uint32_t portid) { return findPort(protocol, portid) != nullptr; }

void autobind(NetlinkSocket* s) {
    if (s->bound) return;
    Process* current = Scheduler::get().getCurrentProcess();
    uint32_t candidate = current ? current->getGroupPID() : 0;
    if (candidate == 0 || portTaken(s->protocol, candidate)) {
        do {
            candidate = gNextAutoPortid--;
            if (gNextAutoPortid < 0x80000000u) gNextAutoPortid = 0xFFFFF000u;
        } while (portTaken(s->protocol, candidate));
    }
    s->portid = candidate;
    s->bound = true;
}

// Queues one datagram (a copy) for `s`.
int enqueue(NetlinkSocket* s, const void* data, size_t length, uint32_t srcPortid, uint32_t group) {
    if (s->queued + length > kQueueCapacity) {
        if (!s->noEnobufs) s->overrun = true;
        Scheduler::get().wakeChannel(s);
        return -kErrNoBuffers;
    }
    auto* m = new Message {};
    uint8_t* copy = new uint8_t[length ? length : 1];
    if (!m || !copy) {
        delete m;
        delete[] copy;
        return -static_cast<int>(SysErrNoMemory);
    }
    memcpy(copy, data, length);
    m->data = copy;
    m->length = static_cast<uint32_t>(length);
    m->srcPortid = srcPortid;
    m->group = group;
    if (s->tail) s->tail->next = m;
    else s->head = m;
    s->tail = m;
    s->queued += length;
    Scheduler::get().wakeChannel(s);
    return 0;
}

// ---- building answers ----------------------------------------------------------
struct Builder {
    uint8_t buffer[16384];
    uint32_t length = 0;
    bool failed = false;

    void* put(uint32_t size) {
        if (length + nlAlign(size) > sizeof(buffer)) {
            failed = true;
            return nullptr;
        }
        uint8_t* p = buffer + length;
        memset(p, 0, nlAlign(size));
        length += nlAlign(size);
        return p;
    }
    NlMsgHdr* begin(uint16_t type, uint16_t flags, uint32_t seq, uint32_t portid) {
        auto* h = static_cast<NlMsgHdr*>(put(sizeof(NlMsgHdr)));
        if (h) {
            h->type = type;
            h->flags = flags;
            h->seq = seq;
            h->pid = portid;
        }
        return h;
    }
    void end(NlMsgHdr* h) {
        if (h) h->len = static_cast<uint32_t>(buffer + length - reinterpret_cast<uint8_t*>(h));
    }
    void attr(uint16_t type, const void* data, uint32_t size) {
        auto* a = static_cast<NlAttr*>(put(sizeof(NlAttr) + size));
        if (!a) return;
        a->len = static_cast<uint16_t>(sizeof(NlAttr) + size);
        a->type = type;
        memcpy(a + 1, data, size);
    }
    void u16(uint16_t type, uint16_t v) { attr(type, &v, sizeof(v)); }
    void u32(uint16_t type, uint32_t v) { attr(type, &v, sizeof(v)); }
    void str(uint16_t type, const char* s) { attr(type, s, static_cast<uint32_t>(strlen(s) + 1)); }
    NlAttr* nest(uint16_t type) {
        auto* a = static_cast<NlAttr*>(put(sizeof(NlAttr)));
        if (a) a->type = type | kNlaFNested;
        return a;
    }
    void endNest(NlAttr* a) {
        if (a) a->len = static_cast<uint16_t>(buffer + length - reinterpret_cast<uint8_t*>(a));
    }
};

// NLMSG_ERROR for `request` (error 0 is an ack): its header, and the request
// itself unless NETLINK_CAP_ACK (or it is an ack, as Linux trims acks too).
void sendError(NetlinkSocket* to, const NlMsgHdr* request, int error) {
    if (!to) return;
    const bool capped = to->capAck || error == 0;
    const uint32_t payload = capped ? sizeof(NlMsgHdr) : request->len;
    const uint32_t total = kHdrLen + nlAlign(sizeof(int32_t) + payload);
    auto* buffer = new uint8_t[total];
    if (!buffer) return;
    memset(buffer, 0, total);
    auto* h = reinterpret_cast<NlMsgHdr*>(buffer);
    h->len = total;
    h->type = kNlmsgError;
    h->flags = capped ? kNlmFCapped : 0;
    h->seq = request->seq;
    h->pid = to->portid;
    const int32_t e = error;
    memcpy(buffer + kHdrLen, &e, sizeof(e));
    memcpy(buffer + kHdrLen + sizeof(int32_t), request, payload);
    enqueue(to, buffer, total, 0, 0);
    delete[] buffer;
}

void sendDone(NetlinkSocket* to, const NlMsgHdr* request) {
    struct {
        NlMsgHdr h;
        int32_t error;
    } done {};
    done.h.len = sizeof(done);
    done.h.type = kNlmsgDone;
    done.h.flags = kNlmFMulti;
    done.h.seq = request->seq;
    done.h.pid = to->portid;
    enqueue(to, &done, sizeof(done), 0, 0);
}

constexpr char kNewline[2] = {10, 0};

void logDec(uint64_t value) {
    char text[21];
    int i = 20;
    text[i] = 0;
    do {
        text[--i] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0);
    Cereal::get().write(&text[i]);
}

// ---- attributes ------------------------------------------------------------------
// The attribute `type` among those in [data, data+length), or nullptr.
const NlAttr* findAttr(const uint8_t* data, uint32_t length, uint16_t type) {
    uint32_t off = 0;
    while (off + sizeof(NlAttr) <= length) {
        const auto* a = reinterpret_cast<const NlAttr*>(data + off);
        if (a->len < sizeof(NlAttr) || off + a->len > length) return nullptr;
        if ((a->type & kNlaTypeMask) == type) return a;
        off += nlAlign(a->len);
    }
    return nullptr;
}

const uint8_t* attrData(const NlAttr* a) { return reinterpret_cast<const uint8_t*>(a) + sizeof(NlAttr); }
uint32_t attrLength(const NlAttr* a) { return a->len - sizeof(NlAttr); }

// ---- the generic netlink controller -----------------------------------------------
void describeFamily(Builder& b, const Family& f, uint8_t cmd, uint32_t seq, uint32_t portid, uint16_t flags) {
    NlMsgHdr* h = b.begin(kGenlIdCtrl, flags, seq, portid);
    auto* g = static_cast<GenlMsgHdr*>(b.put(sizeof(GenlMsgHdr)));
    if (g) {
        g->cmd = cmd;
        g->version = 2;
    }
    b.str(kCtrlAttrFamilyName, f.name);
    b.u16(kCtrlAttrFamilyId, f.id);
    b.u32(kCtrlAttrVersion, f.version);
    b.u32(kCtrlAttrHdrsize, f.hdrsize);
    b.u32(kCtrlAttrMaxattr, f.maxattr);
    if (f.opCount) {
        NlAttr* ops = b.nest(kCtrlAttrOps);
        for (uint32_t i = 0; i < f.opCount; ++i) {
            NlAttr* op = b.nest(static_cast<uint16_t>(i + 1));
            b.u32(kCtrlAttrOpId, f.ops[i].cmd);
            b.u32(kCtrlAttrOpFlags, f.ops[i].flags);
            b.endNest(op);
        }
        b.endNest(ops);
    }
    if (f.groupCount) {
        NlAttr* groups = b.nest(kCtrlAttrMcastGroups);
        for (uint32_t i = 0; i < f.groupCount; ++i) {
            NlAttr* grp = b.nest(static_cast<uint16_t>(i + 1));
            b.u32(kCtrlAttrMcastGrpId, f.groupIds[i]);
            b.str(kCtrlAttrMcastGrpName, f.groupNames[i]);
            b.endNest(grp);
        }
        b.endNest(groups);
    }
    b.end(h);
}

Family gCtrl;   // nlctrl itself, listed like the others

void setUpCtrl() {
    if (gCtrl.used) return;
    gCtrl.used = true;
    gCtrl.id = kGenlIdCtrl;
    strncpy(gCtrl.name, "nlctrl", sizeof(gCtrl.name));
    gCtrl.version = 2;
    gCtrl.maxattr = 10;
    gCtrl.ops[0] = { kCtrlCmdGetFamily, 0x2 | 0x4 | 0x8 };
    gCtrl.opCount = 1;
    strncpy(gCtrl.groupNames[0], "notify", 16);
    gCtrl.groupIds[0] = kCtrlNotifyGroup;
    gCtrl.groupCount = 1;
}

Family* familyById(uint16_t id) {
    setUpCtrl();
    if (id == kGenlIdCtrl) return &gCtrl;
    for (Family& f : gFamilies) {
        if (f.used && f.id == id) return &f;
    }
    return nullptr;
}

Family* familyByName(const char* name, uint32_t length) {
    setUpCtrl();
    auto matches = [&](const Family& f) {
        const uint32_t n = static_cast<uint32_t>(strlen(f.name));
        return (length == n || (length == n + 1 && name[n] == '\0')) && memcmp(f.name, name, n) == 0;
    };
    if (matches(gCtrl)) return &gCtrl;
    for (Family& f : gFamilies) {
        if (f.used && matches(f)) return &f;
    }
    return nullptr;
}

int ctrlRequest(NetlinkSocket* from, const NlMsgHdr* h) {
    if (h->len < kHdrLen + sizeof(GenlMsgHdr)) return -static_cast<int>(SysErrInvalid);
    const auto* g = reinterpret_cast<const GenlMsgHdr*>(reinterpret_cast<const uint8_t*>(h) + kHdrLen);
    if (g->cmd != kCtrlCmdGetFamily) return -static_cast<int>(SysErrOperationNotSupported);
    const uint8_t* attrs = reinterpret_cast<const uint8_t*>(g) + nlAlign(sizeof(GenlMsgHdr));
    const uint32_t attrsLength = h->len - kHdrLen - nlAlign(sizeof(GenlMsgHdr));
    auto* b = new Builder;
    if (!b) return -static_cast<int>(SysErrNoMemory);
    int result = 1;
    if ((h->flags & kNlmFDump) == kNlmFDump) {
        describeFamily(*b, gCtrl, kCtrlCmdNewFamily, h->seq, from->portid, kNlmFMulti);
        enqueue(from, b->buffer, b->length, 0, 0);
        for (Family& f : gFamilies) {
            if (!f.used) continue;
            b->length = 0;
            describeFamily(*b, f, kCtrlCmdNewFamily, h->seq, from->portid, kNlmFMulti);
            enqueue(from, b->buffer, b->length, 0, 0);
        }
        sendDone(from, h);
    } else {
        Family* f = nullptr;
        if (const NlAttr* id = findAttr(attrs, attrsLength, kCtrlAttrFamilyId); id && attrLength(id) >= 2) {
            uint16_t v;
            memcpy(&v, attrData(id), 2);
            f = familyById(v);
        } else if (const NlAttr* name = findAttr(attrs, attrsLength, kCtrlAttrFamilyName)) {
            f = familyByName(reinterpret_cast<const char*>(attrData(name)), attrLength(name));
        } else {
            delete b;
            return -static_cast<int>(SysErrInvalid);
        }
        if (!f) {
            delete b;
            return -static_cast<int>(SysErrNoEntry);
        }
        describeFamily(*b, *f, kCtrlCmdNewFamily, h->seq, from->portid, 0);
        if (b->failed) result = -static_cast<int>(SysErrMessageSize);
        else {
            enqueue(from, b->buffer, b->length, 0, 0);
            result = 0;
        }
    }
    delete b;
    return result;
}

int genericRequest(NetlinkSocket* from, const NlMsgHdr* h) {
    if (h->type == kGenlIdCtrl) return ctrlRequest(from, h);
    Family* f = familyById(h->type);
    if (!f) return -static_cast<int>(SysErrNoEntry);
    if (h->len < kHdrLen + sizeof(GenlMsgHdr)) return -static_cast<int>(SysErrInvalid);
    const auto* g = reinterpret_cast<const GenlMsgHdr*>(reinterpret_cast<const uint8_t*>(h) + kHdrLen);
    const GenlOp* op = nullptr;
    for (uint32_t i = 0; i < f->opCount; ++i) {
        if (f->ops[i].cmd == g->cmd) op = &f->ops[i];
    }
    if (!op) return -static_cast<int>(SysErrOperationNotSupported);
    if (op->flags & (kGenlAdminPerm | kGenlUnsAdminPerm)) {
        Process* current = Scheduler::get().getCurrentProcess();
        if (!current || !current->isPrivileged()) return -static_cast<int>(SysErrPermission);
    }
    return f->receive ? f->receive(f->context, from->portid, h, h->len) : -static_cast<int>(SysErrOperationNotSupported);
}

// rtnetlink, the least programs ask: dumps of the links and IPv4 addresses
// (Chromium takes a computer without any for offline), other dumps empty, the
// rest EOPNOTSUPP; and the changes of both to their groups.
// Interfaces of modules (netifRegister): at most a few.
constexpr int kMaxNetifs = 4;
NetifDesc gNetifs[kMaxNetifs];
int gNetifCount;

constexpr uint16_t kRtmNewLink = 16, kRtmGetLink = 18, kRtmNewAddr = 20, kRtmDelAddr = 21, kRtmGetAddr = 22;
constexpr uint32_t kRtnlGroupLink = 1, kRtnlGroupIpv4Ifaddr = 5;
constexpr int kMaxInterfaces = 9;   // the stack's 8 and the loopback

// The stack's interfaces with the index programs know them by: a module's
// (wlan0 ...) has the module's, and its links are the module's to describe.
struct RouteInterface {
    NetInterfaceInfo info;
    bool moduleLink;
};

int routeInterfaces(RouteInterface* list) {
    auto* infos = new NetInterfaceInfo[kMaxInterfaces];
    if (!infos) return 0;
    const int n = netInterfaces(infos, kMaxInterfaces);
    for (int k = 0; k < n; ++k) {
        list[k].info = infos[k];
        list[k].moduleLink = false;
        for (int i = 0; i < gNetifCount && !list[k].moduleLink; ++i) {
            if (!gNetifs[i].rtnl || !gNetifs[i].ioctl) continue;
            uint8_t ifr[40] {};
            memcpy(ifr, infos[k].name, 15);
            if (gNetifs[i].ioctl(gNetifs[i].context, 0x8933, ifr) != 0) continue;   // SIOCGIFINDEX
            memcpy(&list[k].info.index, ifr + 16, 4);
            list[k].moduleLink = true;
        }
    }
    delete[] infos;
    return n;
}

void describeLink(Builder& b, const NetInterfaceInfo& e, uint16_t flags, uint32_t seq, uint32_t portid) {
    b.length = 0;
    NlMsgHdr* h = b.begin(kRtmNewLink, flags, seq, portid);
    struct { uint8_t family, pad; uint16_t type; int32_t index; uint32_t flags, change; } link {};
    link.type = e.loopback ? 772 : 1;   // ARPHRD_LOOPBACK, ARPHRD_ETHER
    link.index = e.index;
    // UP, then LOOPBACK or BROADCAST | MULTICAST, and with a link RUNNING | LOWER_UP.
    link.flags = 0x1 | (e.loopback ? 0x8 : 0x1002) | (e.linkUp ? 0x10040 : 0);
    if (void* p = b.put(sizeof(link))) memcpy(p, &link, sizeof(link));
    b.str(3, e.name);                   // IFLA_IFNAME
    b.u32(4, e.mtu);                    // IFLA_MTU
    b.attr(1, e.mac, 6);                // IFLA_ADDRESS
    const uint8_t state = e.loopback ? 0 : e.linkUp ? 6 : 2;
    b.attr(16, &state, 1);              // IFLA_OPERSTATE: unknown, up, down
    b.end(h);
}

void describeAddress(Builder& b, const NetInterfaceInfo& e, uint16_t type, uint16_t flags, uint32_t seq, uint32_t portid) {
    b.length = 0;
    NlMsgHdr* h = b.begin(type, flags, seq, portid);
    struct { uint8_t family, prefix, flags, scope; int32_t index; } address {};
    address.family = 2;                 // AF_INET
    address.prefix = static_cast<uint8_t>(__builtin_popcount(e.netmask));
    address.flags = 0x80;               // IFA_F_PERMANENT
    address.scope = e.loopback ? 254 : 0;
    address.index = e.index;
    if (void* p = b.put(sizeof(address))) memcpy(p, &address, sizeof(address));
    const uint32_t ip = __builtin_bswap32(e.address), broadcast = __builtin_bswap32(e.address | ~e.netmask);
    b.u32(1, ip);                       // IFA_ADDRESS
    b.u32(2, ip);                       // IFA_LOCAL
    if (!e.loopback) b.u32(4, broadcast);   // IFA_BROADCAST
    b.str(3, e.name);                   // IFA_LABEL
    b.end(h);
}

// The stack's part of a RTM_GETLINK or RTM_GETADDR dump.
void dumpInterfaces(NetlinkSocket* from, const NlMsgHdr* h) {
    const uint8_t family = h->len > kHdrLen ? reinterpret_cast<const uint8_t*>(h)[kHdrLen] : 0;
    if (h->type == kRtmGetAddr && family != 0 && family != 2) return;   // (no IPv6)
    auto* b = new Builder;
    auto* list = new RouteInterface[kMaxInterfaces];
    if (b && list) {
        const int n = routeInterfaces(list);
        for (int k = 0; k < n; ++k) {
            if (h->type == kRtmGetLink) {
                if (list[k].moduleLink) continue;
                describeLink(*b, list[k].info, kNlmFMulti, h->seq, from->portid);
            } else {
                if (list[k].info.address == 0) continue;
                describeAddress(*b, list[k].info, kRtmNewAddr, kNlmFMulti, h->seq, from->portid);
            }
            enqueue(from, b->buffer, b->length, 0, 0);
        }
    }
    delete[] list;
    delete b;
}

int routeRequest(NetlinkSocket* from, const NlMsgHdr* h) {
    const bool dump = (h->flags & kNlmFDump) == kNlmFDump;
    constexpr int kNoDev = -19, kNotSupported = -95;
    int result = kNotSupported;
    for (int i = 0; i < gNetifCount; ++i) {
        if (!gNetifs[i].rtnl) continue;
        // The module answers from the socket's port id, so it must be bound.
        const int r = gNetifs[i].rtnl(gNetifs[i].context, from->portid, h, h->len);
        if (dump) {
            if (r < 0 && r != kNoDev && r != kNotSupported) return r;
            if (r >= 0) result = 0;
            continue;   // every module's interfaces go in one dump
        }
        if (r != kNoDev && r != kNotSupported) return r;
        if (r == kNoDev) result = kNoDev;
    }
    if (dump && (h->type & 3) == 2) {   // RTM_GET*: what modules sent, the stack's own, then the end
        if (h->type == kRtmGetLink || h->type == kRtmGetAddr) dumpInterfaces(from, h);
        sendDone(from, h);
        return 1;
    }
    return result == kNoDev ? -static_cast<int>(SysErrNoDevice) : -static_cast<int>(SysErrOperationNotSupported);
}

// Everything a program sent to the kernel: one or more messages.
void kernelInput(NetlinkSocket* from, const uint8_t* data, uint32_t length) {
    uint32_t off = 0;
    while (off + sizeof(NlMsgHdr) <= length) {
        const auto* h = reinterpret_cast<const NlMsgHdr*>(data + off);
        if (h->len < sizeof(NlMsgHdr) || off + h->len > length) break;
        if ((h->flags & kNlmFRequest) && h->type >= kNlmsgMinType) {
            int r;
            switch (from->protocol) {
            case kNetlinkGeneric: r = genericRequest(from, h); break;
            case kNetlinkRoute: r = routeRequest(from, h); break;
            default: r = -static_cast<int>(SysErrOperationNotSupported); break;
            }
            const bool dump = (h->flags & kNlmFDump) == kNlmFDump;
            if (r < 0 || (r == 0 && (h->flags & kNlmFAck) && !dump)) sendError(from, h, r < 0 ? r : 0);
        } else if (h->type == kNlmsgNoop || !(h->flags & kNlmFRequest)) {
            // nothing to answer
        } else if (h->flags & kNlmFAck) {
            sendError(from, h, 0);
        }
        off += nlAlign(h->len);
    }
}

uint64_t deadline(uint64_t timeoutMs) { return timeoutMs == 0 ? 0 : time_deadline_after_ms(timeoutMs); }

// Sleep until a message comes, the deadline passes or a signal does. 0: look again.
uint64_t waitForMessage(NetlinkSocket* s, uint64_t deadlineMs) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);
    if (current->hasDeliverableSignal()) return syscall_error(SysErrInterrupted);
    if (deadlineMs != 0) {
        if (time_get_uptime_ms() >= deadlineMs) return syscall_error(SysErrAgain);
        current->sleepUntil(deadlineMs, true);
    }
    retainSocket(s);
    current->beginWaitChannels();
    current->addWaitChannel(s);
    if (!s->head && !s->overrun) {
        current->setState(ProcessState::Blocked);
        Scheduler::get().scheduleFromSyscall();
    }
    current->clearSleep();
    current->endWaitChannels();
    const bool closed = s->refs == 1;
    releaseSocket(s);
    if (closed) return syscall_error(SysErrBadFile);
    if (current->hasDeliverableSignal()) return syscall_error(SysErrInterrupted);
    return 0;
}

uint64_t putName(uint32_t portid, uint32_t groups, uint64_t address, uint64_t lengthPtr) {
    SockaddrNl nl {};
    nl.family = kAfNetlink;
    nl.pid = portid;
    nl.groups = groups;
    if (lengthPtr == 0) {
        // recvfrom's address: mlibc passes a sockaddr_in-sized buffer
        return Syscall::copyToUser(address, &nl, sizeof(nl)) ? 0 : syscall_error(SysErrFault);
    }
    uint32_t room = 0;
    if (!Syscall::copyFromUser(&room, lengthPtr, sizeof(room))) return syscall_error(SysErrFault);
    const uint32_t n = room < sizeof(nl) ? room : sizeof(nl);
    const uint32_t full = sizeof(nl);
    if ((n && !Syscall::copyToUser(address, &nl, n)) || !Syscall::copyToUser(lengthPtr, &full, sizeof(full))) {
        return syscall_error(SysErrFault);
    }
    return 0;
}

bool readAddress(uint64_t address, uint64_t length, SockaddrNl* out) {
    if (address == 0 || length < sizeof(SockaddrNl)) return false;
    if (!Syscall::copyFromUser(out, address, sizeof(SockaddrNl))) return false;
    return out->family == kAfNetlink;
}

} // namespace

// ---- the socket calls ----------------------------------------------------------------
bool isNetlinkEntry(const HandleEntry* entry) {
    return entry && entry->type == HandleType::Socket && entry->release == releaseSocket;
}

bool isNetlinkObject(const void* object) {
    if (!object) return false;
    for (NetlinkSocket* s = gSockets; s; s = s->next) {
        if (s == object) return true;
    }
    return false;
}

NetlinkSocket* fromHandle(uint64_t handle) {
    Process* current = Scheduler::get().getCurrentProcess();
    HandleEntry* entry = current ? current->getHandle(handle) : nullptr;
    return isNetlinkEntry(entry) ? static_cast<NetlinkSocket*>(entry->object) : nullptr;
}

uint64_t create(int type, int protocol) {
    const int base = type & ~(kSockNonblock | kSockCloexec);
    if (base != kSockDgram && base != kSockRaw) return syscall_error(SysErrInvalid);   // ESOCKTNOSUPPORT
    if (protocol != kNetlinkRoute && protocol != kNetlinkGeneric && protocol != kNetlinkKobjectUevent) {
        return syscall_error(SysErrProtocolNotSupported);
    }
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);
    auto* s = new NetlinkSocket {};
    if (!s) return syscall_error(SysErrNoMemory);
    s->refs = 1;
    s->protocol = protocol;
    s->type = base;
    s->nonBlocking = (type & kSockNonblock) != 0;
    s->receiveBuffer = 212992;
    const uint64_t handle = current->allocateHandle(HandleType::Socket, kSocketRights, s, retainSocket, releaseSocket);
    if (handle == static_cast<uint64_t>(-1)) {
        delete s;
        return syscall_error(SysErrNoMemory);
    }
    if (type & kSockCloexec) current->setHandleCloseOnExec(handle, true);
    s->next = gSockets;
    gSockets = s;
    return handle;
}

uint64_t bind(NetlinkSocket* s, uint64_t address, uint64_t length) {
    SockaddrNl nl;
    if (!readAddress(address, length, &nl)) return syscall_error(SysErrInvalid);
    if (nl.groups) {
        Process* current = Scheduler::get().getCurrentProcess();
        // Linux lets anyone listen on rtnetlink and generic netlink groups.
        (void)current;
    }
    if (nl.pid != 0) {
        if (s->bound && s->portid != nl.pid) return syscall_error(SysErrInvalid);
        if (!s->bound) {
            if (portTaken(s->protocol, nl.pid)) return syscall_error(SysErrAddressInUse);
            s->portid = nl.pid;
            s->bound = true;
        }
    } else {
        autobind(s);
    }
    s->groups = (s->groups & ~0xFFFFFFFFull) | nl.groups;
    return 0;
}

uint64_t connect(NetlinkSocket* s, uint64_t address, uint64_t length) {
    SockaddrNl nl;
    if (!readAddress(address, length, &nl)) return syscall_error(SysErrInvalid);
    autobind(s);
    s->dstPortid = nl.pid;
    s->dstGroup = nl.groups;
    return 0;
}

uint64_t sendTo(NetlinkSocket* s, uint64_t buffer, uint64_t length, uint64_t flags, uint64_t address) {
    (void)flags;
    uint32_t dstPortid = s->dstPortid;
    uint32_t dstGroups = s->dstGroup;
    if (address != 0) {
        SockaddrNl nl;
        if (!readAddress(address, sizeof(SockaddrNl), &nl)) return syscall_error(SysErrInvalid);
        dstPortid = nl.pid;
        dstGroups = nl.groups;
    }
    if (length > kMaxMessage) return syscall_error(SysErrMessageSize);
    if (dstGroups) {
        Process* current = Scheduler::get().getCurrentProcess();
        if (!current || !current->isPrivileged()) return syscall_error(SysErrPermission);
    }
    auto* data = new uint8_t[length ? length : 1];
    if (!data) return syscall_error(SysErrNoMemory);
    if (length && !Syscall::copyFromUser(data, buffer, length)) {
        delete[] data;
        return syscall_error(SysErrFault);
    }
    autobind(s);
    retainSocket(s);
    if (dstGroups) {
        for (uint32_t g = 1; g <= 32; ++g) {
            if (dstGroups & (1u << (g - 1))) multicast(s->protocol, g, data, length);
        }
    }
    uint64_t result = length;
    if (dstPortid == 0) {
        if (!dstGroups) kernelInput(s, data, static_cast<uint32_t>(length));
    } else {
        NetlinkSocket* to = findPort(s->protocol, dstPortid);
        if (!to) result = syscall_error(SysErrConnectionRefused);
        else if (enqueue(to, data, length, s->portid, 0) < 0) result = syscall_error(static_cast<SyscallErrno>(kErrNoBuffers));
    }
    releaseSocket(s);
    delete[] data;
    return result;
}

uint64_t recvFrom(NetlinkSocket* s, uint64_t buffer, uint64_t length, uint64_t flags, uint64_t addressOut) {
    const uint64_t end = deadline(s->receiveTimeoutMs);
    autobind(s);
    while (!s->head) {
        if (s->overrun) {
            s->overrun = false;
            return syscall_error(static_cast<SyscallErrno>(kErrNoBuffers));
        }
        if (s->nonBlocking || (flags & kMsgDontWait)) return syscall_error(SysErrAgain);
        const uint64_t r = waitForMessage(s, end);
        if (r != 0) return r;
    }
    Message* m = s->head;
    const uint64_t n = m->length < length ? m->length : length;
    if (n && !Syscall::copyToUser(buffer, m->data, n)) return syscall_error(SysErrFault);
    if (addressOut) {
        const uint64_t r = putName(m->srcPortid, m->group ? (m->group <= 32 ? 1u << (m->group - 1) : 0) : 0,
                                   addressOut, 0);
        if (r != 0) return r;
    }
    const uint64_t full = m->length;
    if (!(flags & kMsgPeek)) {
        s->head = m->next;
        if (!s->head) s->tail = nullptr;
        s->queued -= m->length;
        delete[] m->data;
        delete m;
    }
    return (flags & kMsgTrunc) ? full : n;
}

uint64_t getsockopt(NetlinkSocket* s, uint64_t level, uint64_t option, uint64_t value, uint64_t lengthPtr) {
    uint32_t room = 0;
    if (!Syscall::copyFromUser(&room, lengthPtr, sizeof(room))) return syscall_error(SysErrFault);
    auto putInt = [&](int32_t v) -> uint64_t {
        const uint32_t n = sizeof(v);
        if (room < n) return syscall_error(SysErrInvalid);
        if (!Syscall::copyToUser(value, &v, n) || !Syscall::copyToUser(lengthPtr, &n, sizeof(n))) {
            return syscall_error(SysErrFault);
        }
        return 0;
    };
    if (level == static_cast<uint64_t>(kSolSocket)) {
        switch (static_cast<int>(option)) {
        case kSoType: return putInt(kSockDgram);   // datagrams either way (mlibc's MsgSend/MsgRecv ask)
        case kSoError: return putInt(0);
        case kSoReceiveBuffer: return putInt(static_cast<int32_t>(s->receiveBuffer));
        case kSoSendBuffer: return putInt(212992);
        case kSoProtocol: return putInt(s->protocol);
        case kSoDomain: return putInt(kAfNetlink);
        default: return syscall_error(SysErrProtoOpt);
        }
    }
    if (level == static_cast<uint64_t>(kSolNetlink)) {
        switch (static_cast<int>(option)) {
        case kNetlinkCapAck: return putInt(s->capAck);
        case kNetlinkExtAck: return putInt(s->extAck);
        case kNetlinkNoEnobufs: return putInt(s->noEnobufs);
        case kNetlinkListMemberships: {
            const uint32_t need = sizeof(uint64_t);
            const uint32_t n = room < need ? room : need;
            if ((n && !Syscall::copyToUser(value, &s->groups, n)) || !Syscall::copyToUser(lengthPtr, &need, sizeof(need))) {
                return syscall_error(SysErrFault);
            }
            return 0;
        }
        default: return putInt(0);
        }
    }
    return syscall_error(SysErrProtoOpt);
}

uint64_t setsockopt(NetlinkSocket* s, uint64_t level, uint64_t option, uint64_t value, uint64_t length) {
    int32_t v = 0;
    if (length >= sizeof(v) && !Syscall::copyFromUser(&v, value, sizeof(v))) return syscall_error(SysErrFault);
    if (level == static_cast<uint64_t>(kSolSocket)) {
        switch (static_cast<int>(option)) {
        case kSoReceiveBuffer:
        case 33:   // SO_RCVBUFFORCE
            s->receiveBuffer = v > 0 ? static_cast<uint32_t>(v) : s->receiveBuffer;
            return 0;
        case kSoReceiveTimeout: {
            struct { int64_t sec, usec; } tv {};
            if (length < sizeof(tv) || !Syscall::copyFromUser(&tv, value, sizeof(tv)) || tv.sec < 0 || tv.usec < 0) {
                return syscall_error(SysErrInvalid);
            }
            s->receiveTimeoutMs = static_cast<uint64_t>(tv.sec) * 1000 + static_cast<uint64_t>(tv.usec) / 1000;
            return 0;
        }
        default:
            return 0;   // SO_SNDBUF, SO_PASSCRED, SO_TIMESTAMP ...: accepted
        }
    }
    if (level != static_cast<uint64_t>(kSolNetlink)) return syscall_error(SysErrProtoOpt);
    if (length < sizeof(v)) return syscall_error(SysErrInvalid);
    switch (static_cast<int>(option)) {
    case kNetlinkAddMembership:
    case kNetlinkDropMembership:
        if (v <= 0 || static_cast<uint32_t>(v) > kMaxGroups) return syscall_error(SysErrInvalid);
        autobind(s);
        if (option == kNetlinkAddMembership) s->groups |= 1ull << (v - 1);
        else s->groups &= ~(1ull << (v - 1));
        return 0;
    case kNetlinkCapAck: s->capAck = v != 0; return 0;
    case kNetlinkExtAck: s->extAck = v != 0; return 0;
    case kNetlinkNoEnobufs: s->noEnobufs = v != 0; if (v) s->overrun = false; return 0;
    case kNetlinkPktinfo:
    case kNetlinkBroadcastError:
    case kNetlinkListenAllNsid:
    case kNetlinkGetStrictChk:
        return 0;
    default:
        return syscall_error(SysErrProtoOpt);
    }
}

uint64_t getsockname(NetlinkSocket* s, uint64_t address, uint64_t lengthPtr) {
    return putName(s->bound ? s->portid : 0, static_cast<uint32_t>(s->groups), address, lengthPtr);
}

uint64_t getpeername(NetlinkSocket* s, uint64_t address, uint64_t lengthPtr) {
    return putName(s->dstPortid, s->dstGroup, address, lengthPtr);
}

int16_t poll(void* object, int16_t events) {
    auto* s = static_cast<NetlinkSocket*>(object);
    int16_t revents = 0;
    if ((events & kPollIn) && s->head) revents |= kPollIn;
    if (s->overrun) revents |= kPollErr | (events & kPollIn);
    if (events & kPollOut) revents |= kPollOut;
    return revents;
}

const void* waitChannel(void* object) { return object; }

uint64_t readableBytes(void* object) {
    auto* s = static_cast<NetlinkSocket*>(object);
    return s->head ? s->head->length : 0;
}

bool isNonBlocking(void* object) { return static_cast<NetlinkSocket*>(object)->nonBlocking; }
void setNonBlocking(void* object, bool nonBlocking) { static_cast<NetlinkSocket*>(object)->nonBlocking = nonBlocking; }

// ---- the kernel side -----------------------------------------------------------------
int unicast(int protocol, uint32_t portid, const void* message, size_t length) {
    NetlinkSocket* to = findPort(protocol, portid);
    if (!to) return -static_cast<int>(SysErrConnectionRefused);
    return enqueue(to, message, length, 0, 0);
}

int multicast(int protocol, uint32_t group, const void* message, size_t length) {
    if (group == 0 || group > kMaxGroups) return 0;
    int reached = 0;
    for (NetlinkSocket* s = gSockets; s; s = s->next) {
        if (s->protocol == protocol && (s->groups & (1ull << (group - 1)))) {
            if (enqueue(s, message, length, 0, group) == 0) reached++;
        }
    }
    return reached;
}

void interfacesChanged() {
    static RouteInterface known[kMaxInterfaces];
    static int knownCount = 0;
    auto* b = new Builder;
    auto* now = new RouteInterface[kMaxInterfaces];
    if (!b || !now) {
        delete b;
        delete[] now;
        return;
    }
    const int n = routeInterfaces(now);
    for (int k = 0; k < n; ++k) {
        const NetInterfaceInfo& e = now[k].info;
        const NetInterfaceInfo* before = nullptr;
        for (int i = 0; i < knownCount; ++i) {
            if (known[i].info.index == e.index) before = &known[i].info;
        }
        if (!now[k].moduleLink && (!before || before->linkUp != e.linkUp)) {
            describeLink(*b, e, 0, 0, 0);
            multicast(kNetlinkRoute, kRtnlGroupLink, b->buffer, b->length);
        }
        if (before && before->address == e.address && before->netmask == e.netmask) continue;
        if (before && before->address != 0) {
            describeAddress(*b, *before, kRtmDelAddr, 0, 0, 0);
            multicast(kNetlinkRoute, kRtnlGroupIpv4Ifaddr, b->buffer, b->length);
        }
        if (e.address != 0) {
            describeAddress(*b, e, kRtmNewAddr, 0, 0, 0);
            multicast(kNetlinkRoute, kRtnlGroupIpv4Ifaddr, b->buffer, b->length);
        }
    }
    for (int k = 0; k < n; ++k) known[k] = now[k];
    knownCount = n;
    delete b;
    delete[] now;
}

int netifRegister(const NetifDesc* desc) {
    if (!desc || gNetifCount >= kMaxNetifs) return -12;
    gNetifs[gNetifCount++] = *desc;
    return 0;
}

// SIOCGIFCONF: struct ifconf { int ifc_len; char* ifc_buf; } (16 bytes). A
// null buffer asks for the length the list needs, as on Linux.
static int64_t interfaceList(uint64_t userIfconf) {
    struct {
        int32_t len;
        int32_t pad;
        uint64_t buf;
    } ifc {};
    if (!Syscall::copyFromUser(&ifc, userIfconf, sizeof(ifc))) return -static_cast<int64_t>(SysErrFault);
    char names[8][16];
    uint32_t addresses[8];
    const int n = netInterfaceAddresses(names, addresses, 8);
    int32_t used = 0;
    if (ifc.buf == 0) {
        used = n * 40;
    } else {
        if (ifc.len < 0) return -static_cast<int64_t>(SysErrInvalid);
        for (int k = 0; k < n && used + 40 <= ifc.len; ++k) {
            uint8_t ifr[40] {};
            memcpy(ifr, names[k], 16);
            ifr[16] = 2;   // AF_INET
            const uint32_t a = __builtin_bswap32(addresses[k]);
            memcpy(ifr + 20, &a, 4);
            if (!Syscall::copyToUser(ifc.buf + static_cast<uint64_t>(used), ifr, 40)) {
                return -static_cast<int64_t>(SysErrFault);
            }
            used += 40;
        }
    }
    ifc.len = used;
    if (!Syscall::copyToUser(userIfconf, &ifc, sizeof(ifc))) return -static_cast<int64_t>(SysErrFault);
    return 0;
}

// SIOCETHTOOL (Linux's ethtool ioctl): ifr_data points at the command. Only
// commands that read are taken; each is copied in by its size in Linux's uapi
// <linux/ethtool.h> and answered in a kernel buffer the driver may fill past
// it (strings, statistics, EEPROM bytes), whose answer goes back whole.
static int64_t ethtoolIoctl(const uint8_t* ifr) {
    constexpr size_t kCapacity = 64 * 1024;
    uint64_t user = 0;
    memcpy(&user, ifr + 16, 8);
    uint32_t cmd = 0;
    if (!Syscall::copyFromUser(&cmd, user, 4)) return -static_cast<int64_t>(SysErrFault);
    size_t in = 0;
    switch (cmd) {
    case 0x01: in = 44; break;    // GSET: ethtool_cmd
    case 0x03: in = 196; break;   // GDRVINFO: ethtool_drvinfo
    case 0x05: in = 20; break;    // GWOL: ethtool_wolinfo
    case 0x07: in = 8; break;     // GMSGLVL
    case 0x0a: in = 8; break;     // GLINK
    case 0x0b: in = 16; break;    // GEEPROM: ethtool_eeprom, then the bytes
    case 0x0e: in = 92; break;    // GCOALESCE: ethtool_coalesce
    case 0x10: in = 36; break;    // GRINGPARAM: ethtool_ringparam
    case 0x12: in = 16; break;    // GPAUSEPARAM: ethtool_pauseparam
    case 0x1b: in = 12; break;    // GSTRINGS: ethtool_gstrings, then len x 32
    case 0x1d: in = 8; break;     // GSTATS: ethtool_stats, then n_stats x 8
    case 0x20: in = 8; break;     // GPERMADDR: ethtool_perm_addr, then the address
    case 0x37: in = 16; break;    // GSSET_INFO: ethtool_sset_info, then the counts
    case 0x3c: in = 36; break;    // GCHANNELS: ethtool_channels
    case 0x4c: {                  // GLINKSETTINGS: ethtool_link_settings + 3 masks
        int8_t nwords = 0;
        if (!Syscall::copyFromUser(&nwords, user + 15, 1)) return -static_cast<int64_t>(SysErrFault);
        in = 48 + (nwords > 0 ? 12 * static_cast<size_t>(nwords) : 0);
        break;
    }
    default:
        return -95;   // EOPNOTSUPP: not a read this kernel passes on
    }
    auto* buffer = static_cast<uint8_t*>(kmalloc(kCapacity));
    if (!buffer) return -static_cast<int64_t>(SysErrNoMemory);
    memset(buffer, 0, kCapacity);
    int64_t r = Syscall::copyFromUser(buffer, user, in) ? 0 : -static_cast<int64_t>(SysErrFault);
    if (r == 0) {
        char name[16] {};
        memcpy(name, ifr, 15);
        r = netEthtool(name, buffer, kCapacity);
        if (r > static_cast<int64_t>(kCapacity)) r = -static_cast<int64_t>(SysErrInvalid);
        if (r > 0 && !Syscall::copyToUser(user, buffer, static_cast<size_t>(r))) r = -static_cast<int64_t>(SysErrFault);
    }
    kfree(buffer);
    return r < 0 ? r : 0;
}

int64_t interfaceIoctl(uint64_t request, uint64_t userIfreq) {
    if (request == 0x8912) return interfaceList(userIfreq);   // SIOCGIFCONF
    uint8_t ifr[40];
    if (!Syscall::copyFromUser(ifr, userIfreq, sizeof(ifr))) return -static_cast<int64_t>(SysErrFault);
    ifr[15] = 0;   // the name
    if (request == 0x8946) return ethtoolIoctl(ifr);   // SIOCETHTOOL
    Process* current = Scheduler::get().getCurrentProcess();
    const bool privileged = current && current->isPrivileged();
    // Addresses are the IPv4 stack's; links are their drivers' (a module's
    // net_device), then the stack's for its own NICs (eth0).
    const bool address = request == 0x8915 || request == 0x8916 || request == 0x8919 || request == 0x891b ||
                         request == 0x891c;
    int64_t r = -19;
    if (!address) {
        for (int i = 0; i < gNetifCount && r == -19; ++i) {
            if (gNetifs[i].ioctl) r = gNetifs[i].ioctl(gNetifs[i].context, request, ifr);
        }
    }
    if (r == -19 || (r == -95 && !address)) {
        const int64_t k = netInterfaceIoctl(request, ifr, privileged);
        if (k != -19 || r == -19) r = k;
    }
    if (r < 0) return r;
    if (!Syscall::copyToUser(userIfreq, ifr, sizeof(ifr))) return -static_cast<int64_t>(SysErrFault);
    return 0;
}

int genlRegister(const GenlFamilyDesc* desc, uint16_t* familyId, uint32_t* groupIds) {
    setUpCtrl();
    if (!desc || !desc->name || strlen(desc->name) >= 16 || desc->opCount > 256 || desc->mcgrpCount > 8) {
        return -static_cast<int>(SysErrInvalid);
    }
    if (familyByName(desc->name, static_cast<uint32_t>(strlen(desc->name)))) return -static_cast<int>(SysErrExists);
    Family* f = nullptr;
    for (Family& candidate : gFamilies) {
        if (!candidate.used) {
            f = &candidate;
            break;
        }
    }
    if (!f) return -static_cast<int>(SysErrNoSpace);
    // One run of consecutive ids: Linux's families address their groups as
    // mcgrp_offset + index.
    uint32_t ids[8] = {};
    uint64_t used = gGroupsUsed;
    if (desc->mcgrpCount) {
        uint32_t first = 1;
        for (; first + desc->mcgrpCount - 1 <= kMaxGroups; ++first) {
            bool free = true;
            for (uint32_t i = 0; i < desc->mcgrpCount; ++i) {
                if (used & (1ull << (first + i - 1))) free = false;
            }
            if (free) break;
        }
        if (first + desc->mcgrpCount - 1 > kMaxGroups) return -static_cast<int>(SysErrNoSpace);
        for (uint32_t i = 0; i < desc->mcgrpCount; ++i) {
            ids[i] = first + i;
            used |= 1ull << (first + i - 1);
        }
    }
    gGroupsUsed = used;
    memset(f, 0, sizeof(*f));
    f->used = true;
    f->id = gNextFamilyId++;
    strncpy(f->name, desc->name, sizeof(f->name) - 1);
    f->version = desc->version;
    f->hdrsize = desc->hdrsize;
    f->maxattr = desc->maxattr;
    for (uint32_t i = 0; i < desc->opCount; ++i) f->ops[i] = desc->ops[i];
    f->opCount = desc->opCount;
    for (uint32_t i = 0; i < desc->mcgrpCount; ++i) {
        strncpy(f->groupNames[i], desc->mcgrps[i], 15);
        f->groupIds[i] = ids[i];
        if (groupIds) groupIds[i] = ids[i];
    }
    f->groupCount = desc->mcgrpCount;
    f->receive = desc->receive;
    f->release = desc->release;
    f->context = desc->context;
    if (familyId) *familyId = f->id;
    Cereal::get().write("[netlink] generic family ");
    Cereal::get().write(f->name);
    Cereal::get().write(": id ");
    logDec(f->id);
    Cereal::get().write(", ");
    logDec(f->opCount);
    Cereal::get().write(" commands, ");
    logDec(f->groupCount);
    Cereal::get().write(" groups");
    Cereal::get().write(kNewline);
    auto* b = new Builder;
    if (b) {
        describeFamily(*b, *f, kCtrlCmdNewFamily, 0, 0, 0);
        multicast(kNetlinkGeneric, kCtrlNotifyGroup, b->buffer, b->length);
        delete b;
    }
    return 0;
}

int genlUnregister(uint16_t familyId) {
    Family* f = familyById(familyId);
    if (!f || f == &gCtrl) return -static_cast<int>(SysErrNoEntry);
    auto* b = new Builder;
    if (b) {
        describeFamily(*b, *f, kCtrlCmdDelFamily, 0, 0, 0);
        multicast(kNetlinkGeneric, kCtrlNotifyGroup, b->buffer, b->length);
        delete b;
    }
    for (uint32_t i = 0; i < f->groupCount; ++i) gGroupsUsed &= ~(1ull << (f->groupIds[i] - 1));
    f->used = false;
    return 0;
}

} // namespace netlink
