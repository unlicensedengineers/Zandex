#pragma once

#include <stdint.h>

class Process;
class VNode;

// epoll and eventfd (src/cpu/syscall/epoll.cpp): Linux's two event interfaces,
// which libuv (Node.js) and Chromium build their loops on. Both are file
// handles, so read, write, close, dup, fork and poll work on them as on a pipe.
namespace evt {

// The Epoll syscall (190): (EpollOp, a, b, c, d).
enum EpollOp : uint64_t {
    EpollCreate = 0,   // (flags: O_CLOEXEC) -> handle
    EpollCtl = 1,      // (epoll handle, 1 add | 2 del | 3 mod, handle, epoll_event*)
    EpollWait = 2,     // (epoll handle, epoll_event*, max, timeout ms or -1) -> count
};
uint64_t sysEpoll(uint64_t op, uint64_t a, uint64_t b, uint64_t c, uint64_t d);

// The EventFd syscall (191): (initial value, flags: EFD_SEMAPHORE 1, O_NONBLOCK, O_CLOEXEC) -> handle
uint64_t sysEventFd(uint64_t initial, uint64_t flags);

// For poll (fs.cpp): is this node one of ours (or inotify's, fs/inotify.hpp), what a poll on it reports, and
// the object whose changes end a wait on it.
bool isEventNode(VNode* node);
bool isCounterNode(VNode* node);   // an eventfd (read and written without the big kernel lock)
bool* nonBlockFlag(VNode* node);   // an eventfd's or inotify's O_NONBLOCK, for fcntl; else nullptr
int16_t poll(Process* current, VNode* node, int16_t events);
const void* channel(VNode* node);

}  // namespace evt

// fs.cpp: what poll would report for one handle of `current` now, and the
// kernel object whose changes can end a wait on it (nullptr: any event).
int16_t pollHandleFor(Process* current, int64_t handle, int16_t events);
const void* pollChannelFor(Process* current, int64_t handle, int16_t events);
