// Channels (include/abi/channel.hpp, plans/native-abi.md step 3).
//
// Each endpoint keeps the messages written to it (by its peer) in a list.
// Handles in a message are HandleEntry copies holding a reference each, taken
// from the writer's table (its handles are then closed: they move) and made
// the reader's handles when the message is read; a message dropped unread
// releases them. An endpoint's object lives while a handle, a message or a
// waiter holds it; when the last goes its peer sees PeerClosed.
//
// What may move: files, pipes, sockets (as SCM_RIGHTS passes them), VMOs,
// events and channels with the Transfer right. Not ports (their waits name the
// owner's handles), not the channel's own endpoints (a channel inside itself
// would never be freed).
#include <abi/channel.hpp>
#include <abi/wait_loop.hpp>
#include <common/string.hpp>

namespace Abi {
namespace {

struct Message {
  Message* next = nullptr;
  uint8_t* bytes = nullptr;
  uint32_t byteCount = 0;
  uint32_t handleCount = 0;
  HandleEntry* handles = nullptr;
};

constexpr uint32_t kMaxCalls = 16;   // calls waiting on one endpoint

struct Endpoint {
  uint32_t refs = 1;
  uint64_t id = 0;
  Endpoint* peer = nullptr;
  Message* head = nullptr;
  Message* tail = nullptr;
  uint32_t count = 0;
  uint32_t nextTxid = 1;
  uint32_t calls[kMaxCalls] = {};   // transaction ids of calls waiting here
};

uint64_t gNextChannelId = 1ULL << 41;

void freeMessage(Message* message) {
  for (uint32_t i = 0; i < message->handleCount; ++i) {
    if (message->handles[i].release) message->handles[i].release(message->handles[i].object);
  }
  delete[] message->handles;
  delete[] message->bytes;
  delete message;
}

void retainEndpoint(void* object) { static_cast<Endpoint*>(object)->refs++; }

void releaseEndpoint(void* object) {
  auto* ep = static_cast<Endpoint*>(object);
  if (--ep->refs != 0) return;
  // Detached first: a message dropped here may hold the last handle to an
  // endpoint whose release comes back to this one's peer.
  if (Endpoint* peer = ep->peer) {
    peer->peer = nullptr;
    ep->peer = nullptr;
    Scheduler::get().wakeChannel(peer);
  }
  while (Message* message = ep->head) {
    ep->head = message->next;
    freeMessage(message);
  }
  delete ep;
}

uint32_t txidOf(const Message* message) {
  uint32_t txid = 0;
  if (message->byteCount >= 4) memcpy(&txid, message->bytes, 4);
  return txid;
}

bool isCallReply(const Endpoint* ep, const Message* message) {
  const uint32_t txid = txidOf(message);
  if (!(txid & 0x80000000u)) return false;
  for (uint32_t i = 0; i < kMaxCalls; ++i) {
    if (ep->calls[i] == txid) return true;
  }
  return false;
}

// Unlinks and returns the first message `match` accepts.
template <typename Match>
Message* takeMessage(Endpoint* ep, Match&& match) {
  Message* previous = nullptr;
  for (Message* message = ep->head; message; previous = message, message = message->next) {
    if (!match(message)) continue;
    if (previous) previous->next = message->next; else ep->head = message->next;
    if (ep->tail == message) ep->tail = previous;
    ep->count--;
    message->next = nullptr;
    if (ep->peer) Scheduler::get().wakeChannel(ep->peer);   // its writer has room again
    return message;
  }
  return nullptr;
}

Endpoint* endpointOf(Process* current, uint64_t handle, uint32_t rights, uint64_t* error) {
  HandleEntry* entry = current ? current->getHandle(handle) : nullptr;
  if (!entry || entry->type != HandleType::Channel || !entry->object) {
    *error = syscall_error(entry ? SysErrInvalid : SysErrBadFile);
    return nullptr;
  }
  if ((entry->rights & rights) != rights) {
    *error = syscall_error(SysErrAccess);
    return nullptr;
  }
  return static_cast<Endpoint*>(entry->object);
}

// Builds a message from the caller's bytes and handles. The handles are only
// retained here; the caller closes them once the message is queued.
uint64_t buildMessage(Process* current, Endpoint* ep, uint64_t bytes, uint64_t byteCount, uint64_t handles,
                      uint64_t handleCount, uint64_t* values, Message** out) {
  if (byteCount > kChannelMaxBytes || handleCount > kChannelMaxHandles) return syscall_error(SysErrMessageSize);
  auto* message = new Message{};
  if (!message) return syscall_error(SysErrNoMemory);
  if (byteCount) {
    message->bytes = new uint8_t[byteCount];
    if (!message->bytes) {
      delete message;
      return syscall_error(SysErrNoMemory);
    }
    if (!Syscall::copyFromUser(message->bytes, bytes, byteCount)) {
      freeMessage(message);
      return syscall_error(SysErrFault);
    }
    message->byteCount = static_cast<uint32_t>(byteCount);
  }
  if (handleCount) {
    if (!Syscall::copyFromUser(values, handles, handleCount * sizeof(uint64_t))) {
      freeMessage(message);
      return syscall_error(SysErrFault);
    }
    message->handles = new HandleEntry[handleCount];
    if (!message->handles) {
      freeMessage(message);
      return syscall_error(SysErrNoMemory);
    }
    for (uint64_t i = 0; i < handleCount; ++i) {
      for (uint64_t j = 0; j < i; ++j) {
        if (values[j] == values[i]) {
          freeMessage(message);
          return syscall_error(SysErrInvalid);
        }
      }
      HandleEntry* entry = current->getHandle(values[i]);
      if (!entry || !entry->object) {
        freeMessage(message);
        return syscall_error(SysErrBadFile);
      }
      const HandleType type = entry->type;
      const bool legacy = type == HandleType::File || type == HandleType::Pipe || type == HandleType::Socket;
      const bool native = type == HandleType::Vmo || type == HandleType::Event || type == HandleType::Channel ||
                          type == HandleType::Process || type == HandleType::Job || type == HandleType::Directory;
      if (!legacy && !native) {
        freeMessage(message);
        return syscall_error(SysErrOperationNotSupported);
      }
      if (native && !(entry->rights & HandleRightTransfer)) {
        freeMessage(message);
        return syscall_error(SysErrAccess);
      }
      if (type == HandleType::Channel && (entry->object == ep || entry->object == ep->peer)) {
        freeMessage(message);
        return syscall_error(SysErrInvalid);   // a channel inside itself
      }
      message->handles[i] = *entry;
      message->handles[i].closeOnExec = false;
      if (entry->retain) entry->retain(entry->object);
      message->handleCount = static_cast<uint32_t>(i + 1);
    }
  }
  *out = message;
  return 0;
}

void enqueue(Endpoint* to, Message* message) {
  if (to->tail) to->tail->next = message; else to->head = message;
  to->tail = message;
  to->count++;
  Scheduler::get().wakeChannel(to);
}

// Gives the reader a message: its bytes and new handles. -EMSGSIZE (and the
// sizes) when the buffers are too small, the message left where it was.
uint64_t deliver(Process* current, Message* message, uint64_t bytes, uint32_t bytesCap, uint64_t handles,
                 uint32_t handlesCap) {
  if (message->byteCount && !Syscall::copyToUser(bytes, message->bytes, message->byteCount)) {
    return syscall_error(SysErrFault);
  }
  uint64_t values[kChannelMaxHandles];
  uint32_t installed = 0;
  for (; installed < message->handleCount; ++installed) {
    HandleEntry& h = message->handles[installed];
    const uint64_t value = current->allocateHandle(h.type, h.rights, h.object, h.retain, h.release);
    if (value == static_cast<uint64_t>(-1)) break;
    values[installed] = value;
  }
  if (installed < message->handleCount ||
      (installed && !Syscall::copyToUser(handles, values, installed * sizeof(uint64_t)))) {
    // Undo: the references stay the message's.
    for (uint32_t i = 0; i < installed; ++i) {
      if (message->handles[i].retain) message->handles[i].retain(message->handles[i].object);
      current->closeHandle(values[i]);
    }
    return syscall_error(installed < message->handleCount ? SysErrNoSpace : SysErrFault);
  }
  (void)bytesCap;
  (void)handlesCap;
  message->handleCount = 0;   // the references are the reader's handles now
  return 0;
}

}  // namespace

void channelSignals(void* object, uint32_t* signals, const void** channel) {
  auto* ep = static_cast<Endpoint*>(object);
  uint32_t s = 0;
  if (ep->count > 0) s |= SignalReadable;
  if (ep->peer && ep->peer->count < kChannelMaxQueued) s |= SignalWritable;
  if (!ep->peer) s |= SignalPeerClosed;
  *signals = s;
  *channel = ep;
}

uint64_t channelCreate(uint64_t options, uint64_t handlesOut) {
  Process* current = Scheduler::get().getCurrentProcess();
  if (!current || options != 0) return syscall_error(SysErrInvalid);
  auto* a = new Endpoint{};
  auto* b = new Endpoint{};
  if (!a || !b) {
    delete a;
    delete b;
    return syscall_error(SysErrNoMemory);
  }
  a->peer = b;
  b->peer = a;
  a->id = gNextChannelId++;
  b->id = gNextChannelId++;
  const uint32_t rights = HandleRightRead | HandleRightWrite | HandleRightWait | HandleRightDuplicate |
                          HandleRightTransfer;
  const uint64_t ha = current->allocateHandle(HandleType::Channel, rights, a, retainEndpoint, releaseEndpoint);
  if (ha == static_cast<uint64_t>(-1)) {
    a->peer = b->peer = nullptr;
    delete a;
    delete b;
    return syscall_error(SysErrNoSpace);
  }
  const uint64_t hb = current->allocateHandle(HandleType::Channel, rights, b, retainEndpoint, releaseEndpoint);
  if (hb == static_cast<uint64_t>(-1)) {
    releaseEndpoint(b);
    current->closeHandle(ha);
    return syscall_error(SysErrNoSpace);
  }
  const uint64_t pair[2] = {ha, hb};
  if (!Syscall::copyToUser(handlesOut, pair, sizeof(pair))) {
    current->closeHandle(ha);
    current->closeHandle(hb);
    return syscall_error(SysErrFault);
  }
  return 0;
}

uint64_t channelWrite(uint64_t handle, uint64_t bytes, uint64_t byteCount, uint64_t handles, uint64_t handleCount) {
  Process* current = Scheduler::get().getCurrentProcess();
  uint64_t error = 0;
  Endpoint* ep = endpointOf(current, handle, HandleRightWrite, &error);
  if (!ep) return error;
  if (!ep->peer) return syscall_error(SysErrBrokenPipe);
  if (ep->peer->count >= kChannelMaxQueued) return syscall_error(SysErrAgain);
  uint64_t values[kChannelMaxHandles];
  Message* message = nullptr;
  const uint64_t built = buildMessage(current, ep, bytes, byteCount, handles, handleCount, values, &message);
  if (built) return built;
  for (uint32_t i = 0; i < message->handleCount; ++i) current->closeHandle(values[i]);   // they move
  if (!ep->peer) {   // closing a moved handle may have dropped the peer
    freeMessage(message);
    return syscall_error(SysErrBrokenPipe);
  }
  enqueue(ep->peer, message);
  return 0;
}

uint64_t channelRead(uint64_t handle, uint64_t argsPtr) {
  Process* current = Scheduler::get().getCurrentProcess();
  uint64_t error = 0;
  Endpoint* ep = endpointOf(current, handle, HandleRightRead, &error);
  if (!ep) return error;
  ChannelReadArgs args;
  if (!Syscall::copyFromUser(&args, argsPtr, sizeof(args))) return syscall_error(SysErrFault);
  Message* message = ep->head;
  while (message && isCallReply(ep, message)) message = message->next;
  if (!message) return syscall_error(ep->peer ? SysErrAgain : SysErrBrokenPipe);
  args.actualBytes = message->byteCount;
  args.actualHandles = message->handleCount;
  if (message->byteCount > args.bytesCap || message->handleCount > args.handlesCap) {
    Syscall::copyToUser(argsPtr, &args, sizeof(args));
    return syscall_error(SysErrMessageSize);
  }
  const uint64_t delivered = deliver(current, message, args.bytes, args.bytesCap, args.handles, args.handlesCap);
  if (delivered) return delivered;
  takeMessage(ep, [&](Message* m) { return m == message; });
  freeMessage(message);
  return Syscall::copyToUser(argsPtr, &args, sizeof(args)) ? 0 : syscall_error(SysErrFault);
}

uint64_t channelCall(uint64_t handle, uint64_t argsPtr, uint64_t deadline) {
  Process* current = Scheduler::get().getCurrentProcess();
  uint64_t error = 0;
  Endpoint* ep = endpointOf(current, handle, HandleRightRead | HandleRightWrite, &error);
  if (!ep) return error;
  ChannelCallArgs args;
  if (!Syscall::copyFromUser(&args, argsPtr, sizeof(args))) return syscall_error(SysErrFault);
  if (args.writeByteCount < 4) return syscall_error(SysErrInvalid);
  if (!ep->peer) return syscall_error(SysErrBrokenPipe);
  if (ep->peer->count >= kChannelMaxQueued) return syscall_error(SysErrAgain);
  uint32_t slot = kMaxCalls;
  for (uint32_t i = 0; i < kMaxCalls; ++i) {
    if (ep->calls[i] == 0) { slot = i; break; }
  }
  if (slot == kMaxCalls) return syscall_error(SysErrAgain);

  uint64_t values[kChannelMaxHandles];
  Message* request = nullptr;
  const uint64_t built = buildMessage(current, ep, args.writeBytes, args.writeByteCount, args.writeHandles,
                                      args.writeHandleCount, values, &request);
  if (built) return built;
  const uint32_t txid = 0x80000000u | (ep->nextTxid++ & 0x7FFFFFFFu);
  if (ep->nextTxid == 0x80000000u) ep->nextTxid = 1;
  memcpy(request->bytes, &txid, 4);
  for (uint32_t i = 0; i < request->handleCount; ++i) current->closeHandle(values[i]);
  if (!ep->peer) {
    freeMessage(request);
    return syscall_error(SysErrBrokenPipe);
  }
  ep->calls[slot] = txid;
  retainEndpoint(ep);   // held across the wait, as Hold does
  enqueue(ep->peer, request);

  Message* reply = nullptr;
  const int64_t waited = waitUntil(current, deadline, [&](bool naming) -> int64_t {
    if (naming) current->addWaitChannel(ep);
    reply = takeMessage(ep, [&](Message* m) { return txidOf(m) == txid; });
    if (reply) return 1;
    if (!ep->peer) return -static_cast<int64_t>(SysErrBrokenPipe);
    return 0;
  });
  ep->calls[slot] = 0;
  uint64_t result = static_cast<uint64_t>(waited);
  if (reply) {
    args.actualBytes = reply->byteCount;
    args.actualHandles = reply->handleCount;
    if (reply->byteCount > args.readBytesCap || reply->handleCount > args.readHandlesCap) {
      result = syscall_error(SysErrMessageSize);   // the reply is dropped, as Zircon does
    } else {
      result = deliver(current, reply, args.readBytes, args.readBytesCap, args.readHandles, args.readHandlesCap);
    }
    freeMessage(reply);
    Syscall::copyToUser(argsPtr, &args, sizeof(args));
  }
  releaseEndpoint(ep);
  return result;
}

void* channelPairForKernel(Process* owner, uint64_t* userHandle) {
  auto* kernelEnd = new Endpoint{};
  auto* userEnd = new Endpoint{};
  if (!kernelEnd || !userEnd || !owner) {
    delete kernelEnd;
    delete userEnd;
    return nullptr;
  }
  kernelEnd->peer = userEnd;
  userEnd->peer = kernelEnd;
  kernelEnd->id = gNextChannelId++;
  userEnd->id = gNextChannelId++;
  const uint32_t rights = HandleRightRead | HandleRightWait | HandleRightDuplicate | HandleRightTransfer;
  const uint64_t handle = owner->allocateHandle(HandleType::Channel, rights, userEnd, retainEndpoint, releaseEndpoint);
  if (handle == static_cast<uint64_t>(-1)) {
    kernelEnd->peer = userEnd->peer = nullptr;
    delete kernelEnd;
    delete userEnd;
    return nullptr;
  }
  *userHandle = handle;
  return kernelEnd;
}

void channelKernelWrite(void* object, const void* bytes, uint32_t count) {
  auto* ep = static_cast<Endpoint*>(object);
  if (!ep || !ep->peer || ep->peer->count >= kChannelMaxQueued || count > kChannelMaxBytes) return;
  auto* message = new Message{};
  if (!message) return;
  message->bytes = new uint8_t[count ? count : 1];
  if (!message->bytes) {
    delete message;
    return;
  }
  memcpy(message->bytes, bytes, count);
  message->byteCount = count;
  enqueue(ep->peer, message);
}

bool channelKernelPeerOpen(void* object) {
  return object && static_cast<Endpoint*>(object)->peer != nullptr;
}

void channelKernelRelease(void* object) {
  if (object) releaseEndpoint(object);
}

uint64_t channelObjectId(const void* object) {
  return object ? static_cast<const Endpoint*>(object)->id : 0;
}

}  // namespace Abi
