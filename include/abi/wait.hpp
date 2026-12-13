#pragma once

// Signals, events and ports (plans/native-abi.md step 2; programs use
// <zandex/wait.h>). Every object a program can wait for has signal bits:
// files, pipes, sockets and message queues have Readable, Writable,
// PeerClosed and Error (what poll reports), an event the bits its holders set
// (Signaled, User0-7), a port Readable while a packet waits. A thread waits
// for one or many objects with a deadline, or asks for a packet on a port when
// an object's signals come up (once, or each time they come up again).

#include <stdint.h>

struct HandleEntry;

namespace Abi {

enum Signal : uint32_t {
  SignalReadable = 1u << 0,
  SignalWritable = 1u << 1,
  SignalPeerClosed = 1u << 2,
  SignalError = 1u << 3,
  SignalSignaled = 1u << 4,   // an event's
  SignalTerminated = 1u << 5, // a process's, once it has ended
  SignalUserAll = 0xFFu << 24,
};

constexpr uint64_t kDeadlineInfinite = ~0ULL;   // deadlines are uptime nanoseconds

enum WaitAsyncOptions : uint32_t {
  WaitOnce = 0,     // one packet, then the wait is gone
  WaitRepeat = 1,   // a packet each time the signals come up again
};

enum PacketType : uint32_t {
  PacketSignal = 1,
  PacketUser = 2,
};

struct Packet {          // 64 bytes, as <zandex/wait.h> zdex_packet
  uint64_t key;
  uint32_t type;         // PacketType
  int32_t status;
  union {
    struct {
      uint32_t trigger;  // the signals asked for
      uint32_t observed; // the object's signals when it fired
      uint64_t count;
    } signal;
    uint8_t user[48];
  };
};
static_assert(sizeof(Packet) == 64);

struct WaitItem {        // object_wait_many's, as zdex_wait_item
  uint64_t handle;
  uint32_t waitFor;
  uint32_t pending;      // written back: the signals when the wait ended
};

uint64_t eventCreate(uint64_t options);
uint64_t objectSignal(uint64_t handle, uint64_t clearMask, uint64_t setMask);
uint64_t objectWaitOne(uint64_t handle, uint64_t signals, uint64_t deadline, uint64_t observedPtr);
uint64_t objectWaitMany(uint64_t itemsPtr, uint64_t count, uint64_t deadline);
uint64_t portCreate(uint64_t options);
uint64_t portQueue(uint64_t port, uint64_t packetPtr);
uint64_t portWait(uint64_t port, uint64_t deadline, uint64_t packetPtr);
uint64_t objectWaitAsync(uint64_t handle, uint64_t port, uint64_t key, uint64_t signals, uint64_t options);
uint64_t portCancel(uint64_t port, uint64_t handle, uint64_t key);

// The id of an event's or port's object (Handle Info), 0 for others.
uint64_t objectId(const HandleEntry* entry);

} // namespace Abi
