#include <cpu/clipboard.hpp>

#include <common/string.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/syscall/syscall.hpp>
#include <memory/shared_pages.hpp>
#include <time/time.hpp>

namespace SystemClipboard {

namespace {

struct Format {
    char mime[48];
    SharedPages* data;   // one file reference held
    uint64_t size;
};

struct Entry {
    uint64_t id;
    uint64_t timeNs;
    uint32_t sourcePID;
    uint32_t formatCount;
    char source[32];
    Format formats[kClipboardMaxFormats];
};

// Newest first.
Entry* gEntries[kClipboardMaxHistory] = {};
uint32_t gCount = 0;
uint64_t gNextId = 1;
uint64_t gSequence = 1;

uint64_t entryBytes(const Entry* entry) {
    uint64_t total = 0;
    for (uint32_t i = 0; i < entry->formatCount; ++i) {
        total += entry->formats[i].size;
    }
    return total;
}

void freeEntry(Entry* entry) {
    for (uint32_t i = 0; i < entry->formatCount; ++i) {
        if (entry->formats[i].data) {
            entry->formats[i].data->releaseFile();
        }
    }
    delete entry;
}

// Takes entry `index` out of the list (not freed).
Entry* take(uint32_t index) {
    Entry* entry = gEntries[index];
    for (uint32_t i = index; i + 1 < gCount; ++i) {
        gEntries[i] = gEntries[i + 1];
    }
    gEntries[--gCount] = nullptr;
    return entry;
}

void pushFront(Entry* entry) {
    if (gCount == kClipboardMaxHistory) {
        freeEntry(take(gCount - 1));
    }
    for (uint32_t i = gCount; i > 0; --i) {
        gEntries[i] = gEntries[i - 1];
    }
    gEntries[0] = entry;
    ++gCount;
    // The oldest go while the history holds too much (never the new one).
    uint64_t total = 0;
    for (uint32_t i = 0; i < gCount; ++i) {
        total += entryBytes(gEntries[i]);
    }
    while (gCount > 1 && total > kTotalBytes) {
        Entry* old = take(gCount - 1);
        total -= entryBytes(old);
        freeEntry(old);
    }
}

int32_t indexOf(uint64_t id) {
    if (id == 0) {
        return gCount ? 0 : -1;
    }
    for (uint32_t i = 0; i < gCount; ++i) {
        if (gEntries[i]->id == id) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

// "text/plain;charset=utf-8" is "text/plain".
bool sameMime(const char* a, const char* b) {
    while (*a && *a != ';' && *b && *b != ';') {
        char x = *a++, y = *b++;
        if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
        if (x != y) return false;
    }
    return (*a == '\0' || *a == ';') && (*b == '\0' || *b == ';');
}

const Format* findFormat(const Entry* entry, const char* mime) {
    if (entry->formatCount == 0) {
        return nullptr;
    }
    if (!mime || !mime[0]) {
        return &entry->formats[0];
    }
    for (uint32_t i = 0; i < entry->formatCount; ++i) {
        if (sameMime(entry->formats[i].mime, mime)) {
            return &entry->formats[i];
        }
    }
    return nullptr;
}

bool sameData(const Format& a, const Format& b) {
    if (a.size != b.size) {
        return false;
    }
    uint8_t x[512], y[512];
    for (uint64_t offset = 0; offset < a.size; offset += sizeof(x)) {
        const uint64_t n = a.size - offset < sizeof(x) ? a.size - offset : sizeof(x);
        if (a.data->read(x, n, offset) != static_cast<int64_t>(n) ||
            b.data->read(y, n, offset) != static_cast<int64_t>(n) || memcmp(x, y, n) != 0) {
            return false;
        }
    }
    return true;
}

// A text-only entry equal to `entry`'s text: copying it again moves it up.
int32_t sameTextAs(const Entry* entry) {
    if (entry->formatCount != 1 || !sameMime(entry->formats[0].mime, "text/plain")) {
        return -1;
    }
    for (uint32_t i = 0; i < gCount; ++i) {
        const Entry* old = gEntries[i];
        if (old->formatCount == 1 && sameMime(old->formats[0].mime, "text/plain") &&
            sameData(old->formats[0], entry->formats[0])) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

const char* baseName(const char* path) {
    const char* base = path;
    for (const char* p = path; p && *p; ++p) {
        if (*p == '/') base = p + 1;
    }
    return base;
}

void copyString(char* dest, uint64_t capacity, const char* src) {
    uint64_t i = 0;
    for (; src && src[i] && i + 1 < capacity; ++i) {
        dest[i] = src[i];
    }
    dest[i] = '\0';
}

uint64_t set(uint64_t formatsPtr, uint64_t count) {
    if (count == 0 || count > kClipboardMaxFormats) {
        return syscall_error(SysErrInvalid);
    }
    ClipboardFormatIn in[kClipboardMaxFormats];
    if (!Syscall::copyFromUser(in, formatsPtr, count * sizeof(ClipboardFormatIn))) {
        return syscall_error(SysErrFault);
    }
    uint64_t total = 0;
    for (uint64_t i = 0; i < count; ++i) {
        if (in[i].size > kClipboardMaxEntryBytes || (in[i].size && !Syscall::isValidUserPointer(in[i].data, in[i].size))) {
            return syscall_error(SysErrInvalid);
        }
        total += in[i].size;
    }
    if (total > kClipboardMaxEntryBytes) {
        return syscall_error(SysErrInvalid);
    }

    auto* entry = new Entry {};
    if (!entry) {
        return syscall_error(SysErrNoMemory);
    }
    Process* current = Scheduler::get().getCurrentProcess();
    entry->timeNs = time_get_unix_ns();
    entry->sourcePID = current ? current->getGroupPID() : 0;
    copyString(entry->source, sizeof(entry->source), current ? baseName(current->getName()) : "kernel");

    uint8_t bounce[1024];
    for (uint64_t i = 0; i < count; ++i) {
        Format& format = entry->formats[i];
        if (!Syscall::copyUserString(in[i].mime, format.mime, sizeof(format.mime)) || !format.mime[0]) {
            freeEntry(entry);
            return syscall_error(SysErrInvalid);
        }
        format.data = SharedPages::create(0);
        entry->formatCount = static_cast<uint32_t>(i + 1);
        if (!format.data) {
            freeEntry(entry);
            return syscall_error(SysErrNoMemory);
        }
        for (uint64_t offset = 0; offset < in[i].size; offset += sizeof(bounce)) {
            const uint64_t n = in[i].size - offset < sizeof(bounce) ? in[i].size - offset : sizeof(bounce);
            if (!Syscall::copyFromUser(bounce, in[i].data + offset, n)) {
                freeEntry(entry);
                return syscall_error(SysErrFault);
            }
            if (format.data->write(bounce, n, offset) != static_cast<int64_t>(n)) {
                freeEntry(entry);
                return syscall_error(SysErrNoMemory);
            }
        }
        format.size = in[i].size;
    }

    const int32_t again = sameTextAs(entry);
    if (again >= 0) {
        freeEntry(take(static_cast<uint32_t>(again)));
    }
    entry->id = gNextId++;
    pushFront(entry);
    ++gSequence;
    return entry->id;
}

uint64_t get(uint64_t id, uint64_t mimePtr, uint64_t buffer, uint64_t capacity) {
    char mime[48] = "";
    if (mimePtr && !Syscall::copyUserString(mimePtr, mime, sizeof(mime))) {
        return syscall_error(SysErrFault);
    }
    const int32_t index = indexOf(id);
    if (index < 0) {
        return syscall_error(SysErrNoEntry);
    }
    const Format* format = findFormat(gEntries[index], mime);
    if (!format) {
        return syscall_error(SysErrNoEntry);
    }
    const uint64_t n = capacity < format->size ? capacity : format->size;
    if (n && !Syscall::isValidUserPointer(buffer, n)) {
        return syscall_error(SysErrFault);
    }
    uint8_t bounce[1024];
    for (uint64_t offset = 0; offset < n; offset += sizeof(bounce)) {
        const uint64_t chunk = n - offset < sizeof(bounce) ? n - offset : sizeof(bounce);
        if (format->data->read(bounce, chunk, offset) != static_cast<int64_t>(chunk) ||
            !Syscall::copyToUser(buffer + offset, bounce, chunk)) {
            return syscall_error(SysErrFault);
        }
    }
    return format->size;
}

// The start of the text, cut at a whole UTF-8 character.
void preview(const Entry* entry, char* out, uint64_t capacity) {
    out[0] = '\0';
    const Format* text = findFormat(entry, "text/plain");
    if (!text || !text->size) {
        return;
    }
    uint64_t n = text->size < capacity - 1 ? text->size : capacity - 1;
    if (text->data->read(out, n, 0) != static_cast<int64_t>(n)) {
        return;
    }
    if (n < text->size) {
        while (n > 0 && (static_cast<uint8_t>(out[n]) & 0xC0) == 0x80) {
            --n;   // out[n] continues a character that does not fit
        }
    }
    out[n] = '\0';
}

uint64_t list(uint64_t out, uint64_t capacity) {
    for (uint32_t i = 0; i < gCount && i < capacity; ++i) {
        const Entry* entry = gEntries[i];
        ClipboardEntryInfo info {};
        info.id = entry->id;
        info.timeNs = entry->timeNs;
        info.sourcePID = entry->sourcePID;
        info.formatCount = entry->formatCount;
        copyString(info.source, sizeof(info.source), entry->source);
        for (uint32_t f = 0; f < entry->formatCount; ++f) {
            copyString(info.mimes[f], sizeof(info.mimes[f]), entry->formats[f].mime);
            info.sizes[f] = entry->formats[f].size;
        }
        preview(entry, info.preview, sizeof(info.preview));
        if (!Syscall::copyToUser(out + i * sizeof(ClipboardEntryInfo), &info, sizeof(info))) {
            return syscall_error(SysErrFault);
        }
    }
    return gCount;
}

}  // namespace

uint64_t syscall(uint64_t op, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    switch (op) {
        case ClipboardSet:
            return set(a, b);
        case ClipboardGet:
            return get(a, b, c, d);
        case ClipboardList:
            return list(a, b);
        case ClipboardSelect: {
            const int32_t index = indexOf(a);
            if (index < 0 || a == 0) {
                return syscall_error(SysErrNoEntry);
            }
            if (index > 0) {
                pushFront(take(static_cast<uint32_t>(index)));
                ++gSequence;
            }
            return 0;
        }
        case ClipboardRemove: {
            if (a == 0) {
                while (gCount) {
                    freeEntry(take(gCount - 1));
                }
                ++gSequence;
                return 0;
            }
            const int32_t index = indexOf(a);
            if (index < 0) {
                return syscall_error(SysErrNoEntry);
            }
            freeEntry(take(static_cast<uint32_t>(index)));
            ++gSequence;
            return 0;
        }
        case ClipboardSequence:
            return gSequence;
        default:
            return syscall_error(SysErrInvalid);
    }
}

}  // namespace SystemClipboard
