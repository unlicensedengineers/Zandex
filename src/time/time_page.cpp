#include <time/time_page.hpp>

#include <memory/pmm.hpp>
#include <memory/vmm.hpp>
#include <time/tsc_timer.hpp>

namespace TimePage {
namespace {

uint64_t s_frame = 0;

Data* data() {
    if (!s_frame) {
        s_frame = PMM::AllocFrame();
        if (!s_frame) {
            return nullptr;
        }
        auto* bytes = reinterpret_cast<uint8_t*>(VMM::PhysToVirt(s_frame));
        for (uint64_t i = 0; i < PAGE_SIZE; ++i) {
            bytes[i] = 0;
        }
    }
    return reinterpret_cast<Data*>(VMM::PhysToVirt(s_frame));
}

}  // namespace

void publish() {
    Data* d = data();
    if (!d) {
        return;
    }
    // A seqlock: readers retry while the count is odd or has moved.
    d->sequence = d->sequence + 1;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    d->magic = kMagic;
    uint64_t bootTsc = 0, cyclesPerMs = 0;
    time_tsc_parameters(&bootTsc, &cyclesPerMs);
    d->bootTsc = bootTsc;
    d->cyclesPerMs = cyclesPerMs;
    d->wallOffsetNs = time_wall_offset_ns();
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    d->sequence = d->sequence + 1;
}

bool mapInto(PageTable* pageTable) {
    if (!pageTable || !data()) {
        return false;
    }
    // Shared (fork keeps it, teardown leaves it), read-only, not executable.
    VMM::MapPageInto(pageTable, kUserAddress, s_frame, Present | UserSuper | NoExecute | kSharedFrame);
    return true;
}

}  // namespace TimePage
