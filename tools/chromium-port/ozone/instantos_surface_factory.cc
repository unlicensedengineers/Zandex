// See instantos_surface_factory.h.

#include "ui/ozone/platform/instantos/instantos_surface_factory.h"

#include <instantos/window.h>
#include <string.h>

#include <algorithm>

#include "base/logging.h"
#include "skia/ext/legacy_display_globals.h"
#include "third_party/skia/include/core/SkCanvas.h"
#include "third_party/skia/include/core/SkImageInfo.h"
#include "third_party/skia/include/core/SkPixmap.h"
#include "third_party/skia/include/core/SkRefCnt.h"
#include "third_party/skia/include/core/SkSurface.h"
#include "third_party/skia/include/core/SkSurfaceProps.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/vsync_provider.h"
#include "ui/gl/gl_implementation.h"
#include "ui/gl/gl_surface_egl.h"
#include "ui/ozone/common/egl_util.h"
#include "ui/ozone/common/gl_ozone_egl.h"
#include "ui/ozone/common/gl_surface_egl_readback.h"
#include "ui/ozone/platform/instantos/instantos_window.h"
#include "ui/ozone/public/surface_ozone_canvas.h"

namespace ui {

namespace {

// Shared-memory surfaces (the UI library's way: ui::Window::make_buffer).
constexpr long kSysSharedMap = 45;
constexpr long kSysSharedFree = 46;
constexpr long kSysSurfaceCreate = 47;
constexpr long kFormatBgra8 = 1;

// Puts frames into a window: a shared-memory surface of the frame's size,
// attached to the window once it is whole, then only the damaged rows copied
// and committed. Used by the software canvas and by the GL surface, whose
// frames are read back from the GPU.
class WindowPresenter {
 public:
  explicit WindowPresenter(gfx::AcceleratedWidget widget) : target_(widget) {}
  WindowPresenter(const WindowPresenter&) = delete;
  WindowPresenter& operator=(const WindowPresenter&) = delete;
  ~WindowPresenter() {
    FreeSurface(surface_);
    if (shown_ != surface_) FreeSurface(shown_);
  }

  // `pixels` is BGRA, top row first, `stride` pixels a row.
  bool Present(const uint32_t* pixels, int width, int height, size_t stride,
               gfx::Rect dirty) {
    const uint64_t window = target_.handle();
    if (!window || !pixels || width <= 0 || height <= 0) {
      return false;
    }
    if (!pixels_ || width != width_ || height != height_) {
      if (surface_ != shown_) FreeSurface(surface_);
      surface_ = 0;
      pixels_ = nullptr;
      const long surface =
          instantos_syscall(kSysSurfaceCreate, width, height, kFormatBgra8, 0, 0);
      if (instantos_failed(surface)) {
        LOG(ERROR) << "instantos: surface_create failed";
        return false;
      }
      const long mapped = instantos_syscall(kSysSharedMap, surface, 0, 0, 0, 0);
      if (instantos_failed(mapped) || mapped == 0) {
        instantos_syscall(kSysSharedFree, surface, 0, 0, 0, 0);
        LOG(ERROR) << "instantos: shared_map(surface) failed";
        return false;
      }
      surface_ = surface;
      pixels_ = reinterpret_cast<uint32_t*>(mapped);
      width_ = width;
      height_ = height;
      dirty = gfx::Rect(0, 0, width, height);
    }
    dirty.Intersect(gfx::Rect(0, 0, width, height));
    if (dirty.IsEmpty()) {
      return true;
    }
    // The page is opaque: the window shows no alpha.
    for (int y = dirty.y(); y < dirty.bottom(); ++y) {
      const uint32_t* from = pixels + static_cast<size_t>(y) * stride + dirty.x();
      uint32_t* to = pixels_ + static_cast<size_t>(y) * width_ + dirty.x();
      for (int x = 0; x < dirty.width(); ++x) {
        to[x] = from[x] | 0xFF000000u;
      }
    }
    if (shown_ != surface_) {
      if (instantos_failed(instantos_syscall(INSTANTOS_WSYS_WINDOW_ATTACH_SURFACE,
                                             static_cast<long>(window), surface_,
                                             0, 0, 0))) {
        LOG(ERROR) << "instantos: window_attach_surface failed";
      } else {
        FreeSurface(shown_);
        shown_ = surface_;
      }
    }
    const long packed = (static_cast<long>(dirty.width()) << 32) | dirty.height();
    instantos_syscall(INSTANTOS_WSYS_SURFACE_COMMIT, surface_, dirty.x(),
                      dirty.y(), packed, 0);
    return true;
  }

 private:
  static void FreeSurface(long surface) {
    if (surface) instantos_syscall(kSysSharedFree, surface, 0, 0, 0, 0);
  }

  InstantOSDrawingTarget target_;
  long surface_ = 0;   // the surface frames go into
  long shown_ = 0;     // the one the window shows
  uint32_t* pixels_ = nullptr;
  int width_ = 0;
  int height_ = 0;
};

class InstantOSCanvas : public SurfaceOzoneCanvas {
 public:
  explicit InstantOSCanvas(gfx::AcceleratedWidget widget) : presenter_(widget) {}
  InstantOSCanvas(const InstantOSCanvas&) = delete;
  InstantOSCanvas& operator=(const InstantOSCanvas&) = delete;
  ~InstantOSCanvas() override = default;

  // SurfaceOzoneCanvas:
  void ResizeCanvas(const gfx::Size& viewport_size, float scale) override {
    const SkSurfaceProps props = skia::LegacyDisplayGlobals::GetSkSurfaceProps();
    canvas_ = SkSurfaces::Raster(
        SkImageInfo::MakeN32Premul(viewport_size.width(), viewport_size.height()),
        &props);
  }

  SkCanvas* GetCanvas() override { return canvas_->getCanvas(); }

  void PresentCanvas(const gfx::Rect& damage) override {
    SkPixmap source;
    if (!canvas_ || !canvas_->peekPixels(&source)) {
      return;
    }
    // BGRA (Skia's N32 on x86 Linux).
    presenter_.Present(static_cast<const uint32_t*>(source.addr32()), source.width(),
                       source.height(), source.rowBytesAsPixels(), damage);
  }

  std::unique_ptr<gfx::VSyncProvider> CreateVSyncProvider() override {
    return nullptr;
  }

 private:
  WindowPresenter presenter_;
  sk_sp<SkSurface> canvas_;
};

// GPU frames: the display compositor draws with GL (ANGLE, on Vulkan: the
// GPU's driver, or SwiftShader) into a pbuffer, which is read back at every
// swap (BGRA, top row first) and put into the window.
class InstantOSGLSurface : public GLSurfaceEglReadback {
 public:
  InstantOSGLSurface(gl::GLDisplayEGL* display, gfx::AcceleratedWidget widget)
      : GLSurfaceEglReadback(display), presenter_(widget) {}
  InstantOSGLSurface(const InstantOSGLSurface&) = delete;
  InstantOSGLSurface& operator=(const InstantOSGLSurface&) = delete;

 private:
  ~InstantOSGLSurface() override = default;

  // GLSurfaceEglReadback:
  bool HandlePixels(uint8_t* pixels) override {
    const gfx::Size size = GetSize();
    return presenter_.Present(reinterpret_cast<const uint32_t*>(pixels), size.width(),
                              size.height(), static_cast<size_t>(size.width()),
                              gfx::Rect(size));
  }

  WindowPresenter presenter_;
};

class InstantOSGLOzone : public GLOzoneEGL {
 public:
  InstantOSGLOzone() = default;
  InstantOSGLOzone(const InstantOSGLOzone&) = delete;
  InstantOSGLOzone& operator=(const InstantOSGLOzone&) = delete;
  ~InstantOSGLOzone() override = default;

  // GLOzone:
  scoped_refptr<gl::GLSurface> CreateViewGLSurface(
      gl::GLDisplay* display,
      gfx::AcceleratedWidget widget) override {
    return gl::InitializeGLSurface(base::MakeRefCounted<InstantOSGLSurface>(
        display->GetAs<gl::GLDisplayEGL>(), widget));
  }

  scoped_refptr<gl::GLSurface> CreateOffscreenGLSurface(
      gl::GLDisplay* display,
      const gfx::Size& size) override {
    return gl::InitializeGLSurface(base::MakeRefCounted<gl::PbufferGLSurfaceEGL>(
        display->GetAs<gl::GLDisplayEGL>(), size));
  }

 protected:
  // GLOzoneEGL:
  gl::EGLDisplayPlatform GetNativeDisplay() override {
    return gl::EGLDisplayPlatform(EGL_DEFAULT_DISPLAY);
  }

  bool LoadGLES2Bindings(const gl::GLImplementationParts& implementation) override {
    return LoadDefaultEGLGLES2Bindings(implementation);
  }
};

// Zero copy (--use-gl=egl): Mesa's EGL on the InstantOS platform draws each
// frame into a linear buffer exported as a dma-buf, attaches it to the
// compositor window and commits it at eglSwapBuffers; the compositor shows
// (or, on the GL backend, samples) the GPU's buffer itself, and the next
// frame waits for a buffer the compositor has let go. The native window is
// a struct instantos_egl_window, whose size Mesa follows.
class InstantOSNativeEGLSurface : public gl::NativeViewGLSurfaceEGL {
 public:
  InstantOSNativeEGLSurface(gl::GLDisplayEGL* display,
                            std::unique_ptr<InstantOSDrawingTarget> target,
                            std::unique_ptr<instantos_egl_window> window)
      : NativeViewGLSurfaceEGL(display,
                               reinterpret_cast<EGLNativeWindowType>(window.get()),
                               nullptr),
        target_(std::move(target)),
        window_(std::move(window)) {}
  InstantOSNativeEGLSurface(const InstantOSNativeEGLSurface&) = delete;
  InstantOSNativeEGLSurface& operator=(const InstantOSNativeEGLSurface&) = delete;

  bool Resize(const gfx::Size& size,
              float scale_factor,
              const gfx::ColorSpace& color_space,
              bool has_alpha) override {
    window_->width = std::max(size.width(), 1);
    window_->height = std::max(size.height(), 1);
    return NativeViewGLSurfaceEGL::Resize(size, scale_factor, color_space, has_alpha);
  }

 private:
  ~InstantOSNativeEGLSurface() override {
    Destroy();   // while the native window is still there
  }

  std::unique_ptr<InstantOSDrawingTarget> target_;
  std::unique_ptr<instantos_egl_window> window_;
};

class InstantOSNativeGLOzone : public GLOzoneEGL {
 public:
  InstantOSNativeGLOzone() = default;
  InstantOSNativeGLOzone(const InstantOSNativeGLOzone&) = delete;
  InstantOSNativeGLOzone& operator=(const InstantOSNativeGLOzone&) = delete;
  ~InstantOSNativeGLOzone() override = default;

  // GLOzone:
  scoped_refptr<gl::GLSurface> CreateViewGLSurface(
      gl::GLDisplay* display,
      gfx::AcceleratedWidget widget) override {
    auto target = std::make_unique<InstantOSDrawingTarget>(widget);
    auto window = std::make_unique<instantos_egl_window>();
    window->window = target->handle();
    if (!window->window) {
      return nullptr;
    }
    // Chromium sizes the surface before its first frame.
    window->width = 1;
    window->height = 1;
    return gl::InitializeGLSurface(base::MakeRefCounted<InstantOSNativeEGLSurface>(
        display->GetAs<gl::GLDisplayEGL>(), std::move(target), std::move(window)));
  }

  scoped_refptr<gl::GLSurface> CreateOffscreenGLSurface(
      gl::GLDisplay* display,
      const gfx::Size& size) override {
    return gl::InitializeGLSurface(base::MakeRefCounted<gl::PbufferGLSurfaceEGL>(
        display->GetAs<gl::GLDisplayEGL>(), size));
  }

 protected:
  // GLOzoneEGL: Mesa's libEGL.so.1 and libGLESv2.so.2 (/lib/mlibc), whose
  // default platform is InstantOS's.
  gl::EGLDisplayPlatform GetNativeDisplay() override {
    return gl::EGLDisplayPlatform(EGL_DEFAULT_DISPLAY);
  }

  bool LoadGLES2Bindings(const gl::GLImplementationParts& implementation) override {
    return LoadDefaultEGLGLES2Bindings(implementation);
  }
};

}  // namespace

InstantOSSurfaceFactory::InstantOSSurfaceFactory()
    : egl_(std::make_unique<InstantOSGLOzone>()),
      native_egl_(std::make_unique<InstantOSNativeGLOzone>()) {}
InstantOSSurfaceFactory::~InstantOSSurfaceFactory() = default;

std::vector<gl::GLImplementationParts>
InstantOSSurfaceFactory::GetAllowedGLImplementations() {
  return {gl::GLImplementationParts(gl::kGLImplementationEGLANGLE),
          gl::GLImplementationParts(gl::kGLImplementationEGLGLES2)};
}

GLOzone* InstantOSSurfaceFactory::GetGLOzone(
    const gl::GLImplementationParts& implementation) {
  switch (implementation.gl) {
    case gl::kGLImplementationEGLANGLE:
      return egl_.get();
    case gl::kGLImplementationEGLGLES2:
      return native_egl_.get();
    default:
      return nullptr;
  }
}

std::unique_ptr<SurfaceOzoneCanvas> InstantOSSurfaceFactory::CreateCanvasForWidget(
    gfx::AcceleratedWidget widget) {
  return std::make_unique<InstantOSCanvas>(widget);
}

}  // namespace ui
