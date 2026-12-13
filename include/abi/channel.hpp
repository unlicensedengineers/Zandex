#pragma once

// Channels (plans/native-abi.md step 3; programs use <zandex/channel.h>): a
// pair of endpoints; what one writes, the other reads, message by message.
// A message is up to kMaxBytes bytes and kMaxHandles handles, which move: the
// writer loses them and the reader gets new handles to the same objects.
// Signals: Readable while a message waits, Writable while the peer is there
// and its queue has room, PeerClosed once every handle to the peer is gone.
// channel_call writes a request whose first 4 bytes the kernel sets to a new
// transaction id and waits for the reply that starts with the same id;
// other readers never see that reply.

#include <stdint.h>

namespace Abi {

constexpr uint32_t kChannelMaxBytes = 65536;
constexpr uint32_t kChannelMaxHandles = 64;
constexpr uint32_t kChannelMaxQueued = 256;   // messages waiting at one endpoint

struct ChannelReadArgs {    // as zdex_channel_read_args
  uint64_t bytes;
  uint64_t handles;         // zdex_handle_t[handlesCap]
  uint32_t bytesCap;
  uint32_t handlesCap;
  uint32_t actualBytes;     // written back, also when the buffers are too small
  uint32_t actualHandles;
};

struct ChannelCallArgs {    // as zdex_channel_call_args
  uint64_t writeBytes;
  uint64_t writeHandles;
  uint32_t writeByteCount;  // at least 4: the transaction id goes there
  uint32_t writeHandleCount;
  uint64_t readBytes;
  uint64_t readHandles;
  uint32_t readBytesCap;
  uint32_t readHandlesCap;
  uint32_t actualBytes;
  uint32_t actualHandles;
};

uint64_t channelCreate(uint64_t options, uint64_t handlesOut);
uint64_t channelWrite(uint64_t handle, uint64_t bytes, uint64_t byteCount, uint64_t handles, uint64_t handleCount);
uint64_t channelRead(uint64_t handle, uint64_t argsPtr);
uint64_t channelCall(uint64_t handle, uint64_t argsPtr, uint64_t deadline);

}  // namespace Abi
