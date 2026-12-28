#pragma once

#include <stdint.h>
#include <stddef.h>
#include <cpu/process/handles.hpp>

// AF_NETLINK sockets (src/cpu/syscall/netlink.cpp): Linux's datagram protocol
// between programs and the kernel, for what Linux's Wi-Fi tools speak
// (nl80211 over generic netlink; plans/linux-drivers.md step 2). Protocols
// NETLINK_ROUTE (a minimal rtnetlink), NETLINK_KOBJECT_UEVENT (opens, never
// hears anything) and NETLINK_GENERIC, whose controller (nlctrl) is here and
// whose other families are registered by kernel code or .idrv modules
// (IdrvKernelApi::genlRegister). Like the AF_UNIX ones they are Socket handles
// told apart by their release function; socket.cpp forwards to them first.
namespace netlink {

struct NetlinkSocket;

constexpr int kAfNetlink = 16;
constexpr int kNetlinkRoute = 0;
constexpr int kNetlinkKobjectUevent = 15;
constexpr int kNetlinkGeneric = 16;

bool isNetlinkEntry(const HandleEntry* entry);
// Any socket object (a HandleEntry's object) that is a netlink socket.
bool isNetlinkObject(const void* object);
NetlinkSocket* fromHandle(uint64_t handle);

uint64_t create(int type, int protocol);
uint64_t bind(NetlinkSocket* socket, uint64_t address, uint64_t length);
uint64_t connect(NetlinkSocket* socket, uint64_t address, uint64_t length);
uint64_t sendTo(NetlinkSocket* socket, uint64_t buffer, uint64_t length, uint64_t flags, uint64_t address);
uint64_t recvFrom(NetlinkSocket* socket, uint64_t buffer, uint64_t length, uint64_t flags, uint64_t addressOut);
uint64_t getsockopt(NetlinkSocket* socket, uint64_t level, uint64_t option, uint64_t value, uint64_t lengthPtr);
uint64_t setsockopt(NetlinkSocket* socket, uint64_t level, uint64_t option, uint64_t value, uint64_t length);
uint64_t getsockname(NetlinkSocket* socket, uint64_t address, uint64_t lengthPtr);
uint64_t getpeername(NetlinkSocket* socket, uint64_t address, uint64_t lengthPtr);

int16_t poll(void* object, int16_t events);
const void* waitChannel(void* object);
uint64_t readableBytes(void* object);
bool isNonBlocking(void* object);
void setNonBlocking(void* object, bool nonBlocking);

// ---- the kernel side --------------------------------------------------------
// A generic netlink family. `receive` gets each request (the whole nlmsghdr,
// already checked for permission) with the sender's port id; it answers with
// unicast() and returns 0 (the controller then acks if NLM_F_ACK was asked and
// the request was no dump), 1 (it acked or finished the dump itself) or a
// negative errno (sent back as the request's error). `release` hears of every
// closed socket that had a port id, as Linux's NETLINK_URELEASE notifier.
struct GenlOp {
    uint8_t cmd;
    uint32_t flags;          // GENL_ADMIN_PERM 0x1, GENL_CMD_CAP_DO 0x2, _DUMP 0x4, GENL_UNS_ADMIN_PERM 0x10
};
struct GenlFamilyDesc {
    const char* name;        // < 16 bytes
    uint32_t version;
    uint32_t hdrsize;
    uint32_t maxattr;
    const GenlOp* ops;
    uint32_t opCount;
    const char* const* mcgrps;
    uint32_t mcgrpCount;
    int (*receive)(void* context, uint32_t portid, const void* message, size_t length);
    void (*release)(void* context, uint32_t portid);
    void* context;
};
// 0 with the family's id and one multicast group id per mcgrps entry, or a
// negative errno (-EEXIST: the name is taken).
int genlRegister(const GenlFamilyDesc* family, uint16_t* familyId, uint32_t* groupIds);
int genlUnregister(uint16_t familyId);

// To one socket (-ECONNREFUSED: no socket has the port id; -ENOBUFS: its queue
// is full) and to every socket of the protocol in a group (the number reached).
int unicast(int protocol, uint32_t portid, const void* message, size_t length);
int multicast(int protocol, uint32_t group, const void* message, size_t length);

// Interfaces kept by modules (Linux net_devices): their SIOC* ioctls and
// rtnetlink requests (IdrvNetifOps). `ioctl` answers the request (0x89xx) on
// the 40-byte ifreq at userIfreq: 0 or a negative errno (-ENODEV: no such
// interface).
struct NetifDesc {
    int (*ioctl)(void* context, unsigned long request, void* ifreq);
    int (*rtnl)(void* context, uint32_t portid, const void* message, size_t length);
    void* context;
};
int netifRegister(const NetifDesc* desc);
int64_t interfaceIoctl(uint64_t request, uint64_t userIfreq);
// The stack's interfaces changed (an address, a link): rtnetlink's listeners
// hear what is different since the last call.
void interfacesChanged();

} // namespace netlink

// net.cpp: SIOC* requests on the IPv4 stack's interfaces (addresses of any,
// links of its own NICs); the 40-byte ifreq in kernel memory. -19: no such
// interface, -95: not a request it answers.
int64_t netInterfaceIoctl(uint64_t request, uint8_t* ifr, bool privileged);
// SIOCETHTOOL on the interface named name: the command in buffer (capacity
// bytes, its input copied in), answered by the NIC's driver, or by the stack
// for what every NIC can say (driver name, link, MAC). The answer's length,
// or -errno.
int64_t netEthtool(const char* name, uint8_t* buffer, size_t capacity);
// SIOCGIFCONF's list: the loopback, then every interface with an address
// (names, IPv4 addresses in host order); returns how many, at most max.
int netInterfaceAddresses(char (*names)[16], uint32_t* addresses, int max);
// Every interface, the loopback first, for rtnetlink; returns how many.
struct NetInterfaceInfo {
    char name[16];
    int32_t index;
    uint32_t address, netmask;   // host order, 0 without one
    uint32_t mtu;
    uint8_t mac[6];
    bool loopback;
    bool linkUp;
};
int netInterfaces(NetInterfaceInfo* list, int max);

namespace netlink {

} // namespace netlink
