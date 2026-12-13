#include <boot/splash.hpp>

#include <cpu/cereal/cereal.hpp>
#include <graphics/virtio_gpu.hpp>
#include <graphics/console.hpp>
#include <iboot/splash.hpp>

namespace BootSplash {

namespace {

iFramebuffer* gFramebuffer = nullptr;
bool gActive = false;
bool gLight = false;   // iboot's light boot screen (BootInfo splashState bit 8)
int gPermille = 0;

iboot::splash::Target target() {
    iboot::splash::Target t;
    t.pixels = static_cast<unsigned int*>(gFramebuffer->getRaw());
    t.width = static_cast<int>(gFramebuffer->getWidth());
    t.height = static_cast<int>(gFramebuffer->getHeight());
    t.pitch = static_cast<int>(gFramebuffer->getPitch());
    t.rgb = false;   // the kernel's framebuffer is 0x00RRGGBB
    t.light = gLight;
    return t;
}

void flush(int x, int y, int w, int h) {
    VirtIOGPUDriver& gpu = VirtIOGPUDriver::get();
    if (gpu.isInitialized()) {
        gpu.flush(static_cast<uint32_t>(x), static_cast<uint32_t>(y), static_cast<uint32_t>(w), static_cast<uint32_t>(h));
    }
}

}  // namespace

void begin(iFramebuffer& framebuffer, const BootInfo* bootInfo) {
    gFramebuffer = &framebuffer;
    int state = 1;   // an older iboot left text: the kernel's picture replaces it
    int permille = 0;
    if (bootInfo->splashMagic == kBootSplashMagic) {
        state = static_cast<int>(bootInfo->splashState & 0xFF);
        gLight = (bootInfo->splashState & 0x100) != 0;
        permille = static_cast<int>(bootInfo->splashPermille);
    }
    if (state != 1) {
        framebuffer.clear(0);   // the text, as before (splash=off, or Esc in iboot)
        return;
    }
    gActive = true;
    gPermille = permille < 200 ? 200 : permille;
    Console::get().setFramebufferOutputEnabled(false);
    iboot::splash::draw(target(), gPermille);
}

bool active() {
    return gActive;
}

void progress(int permille) {
    if (!gActive || permille <= gPermille) return;
    gPermille = permille > 1000 ? 1000 : permille;
    const iboot::splash::Target t = target();
    iboot::splash::spinner(t, gPermille);
    const iboot::splash::Layout l = iboot::splash::layout(t.width, t.height);
    const int half = iboot::splash::kSpinnerSize / 2 + 1;
    flush(l.spinX - half, l.spinY - half, 2 * half, 2 * half);
}

void redraw() {
    if (!gActive) return;
    const iboot::splash::Target t = target();
    iboot::splash::draw(t, gPermille);
    flush(0, 0, t.width, t.height);
}

void escape() {
    if (!gActive) return;
    gActive = false;
    // The log so far (its newest part that fits), then whatever follows.
    Console& console = Console::get();
    console.setFramebufferOutputEnabled(true);
    console.drawRawUnlocked("\033[2J\033[H");
    static char tail[6144];
    const size_t n = Cereal::get().copyLog(tail, sizeof(tail) - 1);
    tail[n] = '\0';
    const char* start = tail;
    while (*start && *start != '\n' && start != tail + n) ++start;   // from a whole line
    if (*start == '\n') ++start;
    console.drawRawUnlocked(start);
    const iboot::splash::Target t = target();
    flush(0, 0, t.width, t.height);
}

void finish() {
    gActive = false;
}

namespace {
bool gUpdating = false;
int gUpdateTurn = 0;
}

void updating(int permille) {
    if (!gActive || !gFramebuffer) return;
    const iboot::splash::Target t = target();
    const bool whole = !gUpdating;
    gUpdating = true;
    gUpdateTurn = (gUpdateTurn + 9) % 1000;
    iboot::splash::updating(t, gUpdateTurn, permille / 10, whole);
    flush(0, 0, t.width, t.height);
}

void updatingDone() {
    if (!gUpdating) return;
    gUpdating = false;
    redraw();
}

}  // namespace BootSplash
