#pragma once

#include <graphics/framebuffer.hpp>
#include <iboot/memory.hpp>

// The boot screen while the kernel starts (iboot/splash.hpp draws it): the
// same picture iboot left, its bar filled from iboot's 20% to 100% as the
// kernel's stages pass, the console kept off the screen. Esc shows the
// kernel log instead (as iboot's Esc did, which the kernel then keeps). It
// ends when the compositor maps the framebuffer (it fades in over it), or
// at a panic or kernel exception, whose report takes the screen.
namespace BootSplash {

// At the start of InstantOS(): on unless iboot said splash=off (BootInfo).
void begin(iFramebuffer& framebuffer, const BootInfo* bootInfo);
bool active();
// The bar, 0-1000 (only forward).
void progress(int permille);
// The framebuffer moved (virtio-gpu): draws the whole picture again.
void redraw();
// Esc: the log on the screen, from now on.
void escape();
// The compositor has the screen.
void finish();
// Setup 12 "Installing update" (an update applied at boot, update/apply.cpp)
// in place of the picture, at `permille`; updatingDone() puts the boot
// picture back.
void updating(int permille);
void updatingDone();

}
