#pragma once

#include <stdint.h>

class VNode;
class FileSystem;

// Pages of files that programs map privately (shared libraries above all), kept
// once in memory for every process: a page is read from its file the first time
// anyone touches it, together with its neighbours, and mapped read-only (and
// copy-on-write where the mapping is writable) from then on.
//
// Only file systems whose files change through known places take part
// (FileSystem::cachesPages): those call invalidate() after a file's data
// changed. A page dropped then, or by reclaim(), stays with the mappings that
// have it (frames are reference counted) and is read again by the next one.
//
// It has a lock of its own and never reads a file itself under it, so it may be
// used with or without the big kernel lock.
namespace FileCache {

constexpr uint64_t kClusterPages = 128;   // mapped around a fault
// Read at a time: 2 MiB. On a hard disk a command costs a seek (~10 ms) and
// 2 MiB more transfer about as much, and programs touch most of their files'
// pages (Chromium read 267 of its 220 MB binary's MiB in 512 KiB pieces).
constexpr uint64_t kReadPages = 512;

bool caches(VNode* node);

// The page's frame with a reference for the caller, or 0.
uint64_t get(VNode* node, uint64_t page);

// Reads `page` and what of its cluster the file has (`pages` long) and keeps it.
// May give up the big kernel lock while it reads, where the caller's
// StorageLock::AllowUnlocked says so; read again when a file of its bucket
// changed meanwhile. False: nothing was kept (no memory, a read error, or
// changes all eight times).
bool fill(VNode* node, uint64_t page, uint64_t pages);

// read() of a file on a disk (ext4) through the cache: what is here is copied,
// a miss reads its cluster (read-ahead). How many bytes (0 at the end), or -1
// when the cache cannot serve it; *whole: it served all up to `size` or the
// end, else the rest is for the caller to read directly.
int64_t read(VNode* node, void* buffer, uint64_t size, uint64_t offset, bool* whole);

// The file's data changed from byte `from` on, `length` bytes of it (~0: all).
void invalidate(FileSystem* fs, uint64_t inode, uint64_t from = 0, uint64_t length = ~0ULL);

// Gives back up to `pages` pages that nothing maps; how many it was.
uint64_t reclaim(uint64_t pages);

// Frames kept now (the kernel's memory report).
uint64_t pages();

}
