#pragma once

// The system's clipboard and its history (the Clipboard syscall, 185; the
// ABI is ClipboardOp/ClipboardFormatIn/ClipboardEntryInfo in syscall.hpp,
// and programs use <instantos/clipboard.h>).
//
// An entry holds up to kClipboardMaxFormats representations of one thing,
// each a MIME type and its bytes, which live in SharedPages (page frames, not
// the kernel heap: a screenshot is megabytes). The newest entry is the
// clipboard; the others are its history, kClipboardMaxHistory at most, and
// the oldest go first when they would hold more than kTotalBytes together.
// Copying a text that is in the history already moves that entry up. Under
// the big kernel lock.

#include <stdint.h>

namespace SystemClipboard {

constexpr uint64_t kTotalBytes = 256ULL << 20;

// op: ClipboardOp; the arguments are as ClipboardOp's comments say.
uint64_t syscall(uint64_t op, uint64_t a, uint64_t b, uint64_t c, uint64_t d);

}  // namespace SystemClipboard
