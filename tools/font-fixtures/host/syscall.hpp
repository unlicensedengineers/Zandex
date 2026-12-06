#pragma once
// The few calls src/ui/font.cpp (ilibcxx) makes, on the build machine
// (tools/run-font-fixtures.sh). FONT_FIXTURE_NO_MMAP=1 in the environment
// makes the file-mapping call fail, so the read path runs too.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace std {
using Handle = uint64_t;
struct Stat {
    uint64_t st_size;
};
enum class Syscall : uint64_t { MmapFile = 1 };

inline uint64_t stat(const char* path, Stat* out) noexcept {
    struct ::stat info;
    if (::stat(path, &info) != 0) {
        return static_cast<uint64_t>(-1);
    }
    out->st_size = static_cast<uint64_t>(info.st_size);
    return 0;
}
inline Handle open(const char* path, int flags) noexcept {
    const int fd = ::open(path, flags);
    return fd < 0 ? static_cast<Handle>(-1) : static_cast<Handle>(fd);
}
inline uint64_t read(Handle file, void* buffer, uint64_t count) noexcept {
    return static_cast<uint64_t>(::read(static_cast<int>(file), buffer, count));
}
inline uint64_t close(Handle file) noexcept {
    return static_cast<uint64_t>(::close(static_cast<int>(file)));
}
}  // namespace std

inline std::uint64_t _syscall_impl(std::uint64_t, std::uint64_t argsAddress) noexcept {
    const auto* args = reinterpret_cast<const std::uint64_t*>(argsAddress);   // address, length, protection, flags, file, offset
    if (std::getenv("FONT_FIXTURE_NO_MMAP")) {
        return static_cast<std::uint64_t>(-38);
    }
    void* at = ::mmap(nullptr, args[1], PROT_READ, MAP_PRIVATE, static_cast<int>(args[4]), 0);
    return at == MAP_FAILED ? static_cast<std::uint64_t>(-12) : reinterpret_cast<std::uint64_t>(at);
}
