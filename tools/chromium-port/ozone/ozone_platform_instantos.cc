// The InstantOS Ozone platform: compositor windows (instantos_window.cc),
// software frames into their surfaces (instantos_surface_factory.cc), one
// display the size of the screen.

#include "ui/ozone/platform/instantos/ozone_platform_instantos.h"

#include <dlfcn.h>
#include <unistd.h>
#include <instantos/window.h>
#include <stdint.h>

#include <memory>
#include <vector>

#include "base/command_line.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/observer_list.h"
#include "ui/base/cursor/cursor_factory.h"
#include "ui/base/ime/input_method_minimal.h"
#include "ui/display/display.h"
#include "ui/display/display_list.h"
#include "ui/display/display_observer.h"
#include "ui/display/types/native_display_delegate.h"
#include "ui/events/ozone/layout/keyboard_layout_engine_manager.h"
#include "ui/events/ozone/layout/stub/stub_keyboard_layout_engine.h"
#include "ui/events/platform/platform_event_source.h"
#include "ui/ozone/common/bitmap_cursor_factory.h"
#include "ui/ozone/common/stub_client_native_pixmap_factory.h"
#include "ui/ozone/common/stub_overlay_manager.h"
#include "ui/ozone/platform/instantos/instantos_surface_factory.h"
#include "ui/ozone/platform/instantos/instantos_window.h"
#include "ui/ozone/public/gpu_platform_support_host.h"
#include "ui/ozone/public/input_controller.h"
#include "ui/ozone/public/ozone_platform.h"
#include "ui/ozone/public/platform_screen.h"
#include "ui/ozone/public/stub_input_controller.h"
#include "ui/ozone/public/system_input_injector.h"
#include "ui/platform_window/platform_window_init_properties.h"

namespace ui {

namespace {

constexpr long kSysFbInfo = 18;

// The screen's size (FBInfo: addr, then width and height).
gfx::Size ScreenSize() {
  struct {
    uint64_t addr;
    uint32_t width;
    uint32_t height;
    uint8_t rest[64];
  } info = {};
  if (instantos_failed(instantos_syscall(kSysFbInfo, reinterpret_cast<long>(&info),
                                         0, 0, 0, 0)) ||
      info.width == 0 || info.height == 0) {
    return gfx::Size(1280, 720);
  }
  return gfx::Size(static_cast<int>(info.width), static_cast<int>(info.height));
}

// One display, the screen, scale 1; the work area leaves the taskbar out
// (52 px high, 12 px above the bottom, as base program style has it).
class InstantOSScreen : public PlatformScreen {
 public:
  InstantOSScreen() {
    const gfx::Size size = ScreenSize();
    display::Display display(1, gfx::Rect(size));
    display.set_work_area(gfx::Rect(0, 0, size.width(),
                                     std::max(1, size.height() - 76)));
    display.set_device_scale_factor(1.0f);
    display_list_.AddDisplay(display, display::DisplayList::Type::PRIMARY);
  }

  const std::vector<display::Display>& GetAllDisplays() const override {
    return display_list_.displays();
  }
  display::Display GetPrimaryDisplay() const override {
    return *display_list_.GetPrimaryDisplayIterator();
  }
  display::Display GetDisplayForAcceleratedWidget(
      gfx::AcceleratedWidget widget) const override {
    return GetPrimaryDisplay();
  }
  gfx::Point GetCursorScreenPoint() const override { return gfx::Point(); }
  gfx::AcceleratedWidget GetAcceleratedWidgetAtScreenPoint(
      const gfx::Point& point) const override {
    return gfx::kNullAcceleratedWidget;
  }
  display::Display GetDisplayNearestPoint(const gfx::Point& point) const override {
    return GetPrimaryDisplay();
  }
  display::Display GetDisplayMatching(const gfx::Rect& match_rect) const override {
    return GetPrimaryDisplay();
  }
  void AddObserver(display::DisplayObserver* observer) override {
    display_list_.AddObserver(observer);
  }
  void RemoveObserver(display::DisplayObserver* observer) override {
    display_list_.RemoveObserver(observer);
  }

 private:
  display::DisplayList display_list_;
};

class InstantOSPlatformEventSource : public PlatformEventSource {
 public:
  InstantOSPlatformEventSource() = default;
  ~InstantOSPlatformEventSource() override = default;
};

// --use-gl=egl (zero copy, Mesa's EGL) needs the GPU's render node and a
// driver for it. A GPU process that fails to start GL is replaced by the
// browser with the next fallback, but with --in-process-gpu Chromium does not
// fall back: it goes on without GL and stops at the first context. So then
// the browser process tries Mesa's EGL before the GPU thread starts, and
// without it draws on the CPU instead (--use-gl=disabled, as --disable-gpu).
void CheckNativeEGL() {
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  if (command_line->HasSwitch("type") || command_line->GetSwitchValueASCII("use-gl") != "egl") {
    return;
  }
  // In a GPU process of its own a failed start is the browser's to recover
  // from (it relaunches, then gives up on GL), but slowly: without the GPU's
  // node there is nothing to try. In process a failure is fatal (in-process
  // GPU init does not fall back), so Mesa itself is asked first.
  if (!command_line->HasSwitch("in-process-gpu")) {
    if (access("/dev/dri/renderD128", F_OK) != 0) {
      LOG(ERROR) << "instantos: --use-gl=egl unavailable (no /dev/dri/renderD128): drawing on the CPU";
      command_line->AppendSwitchASCII("use-gl", "disabled");
    }
    return;
  }
  using GetDisplay = void* (*)(void*);
  using Initialize = unsigned (*)(void*, int*, int*);
  using GetError = int (*)();
  void* egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);
  const char* why = nullptr;
  if (!egl) {
    why = "libEGL.so.1 is missing";
  } else {
    auto get_display = reinterpret_cast<GetDisplay>(dlsym(egl, "eglGetDisplay"));
    auto initialize = reinterpret_cast<Initialize>(dlsym(egl, "eglInitialize"));
    auto get_error = reinterpret_cast<GetError>(dlsym(egl, "eglGetError"));
    void* display = get_display ? get_display(nullptr) : nullptr;
    int major = 0, minor = 0;
    if (!display) {
      why = "no EGL display";
    } else if (!initialize || !initialize(display, &major, &minor)) {
      LOG(ERROR) << "instantos: eglInitialize failed, error 0x" << std::hex
                 << (get_error ? get_error() : 0);
      why = "Mesa's EGL found no GPU";
    } else {
      LOG(ERROR) << "instantos: zero-copy drawing through Mesa's EGL " << major
                 << "." << minor;
    }
  }
  if (why) {
    LOG(ERROR) << "instantos: --use-gl=egl unavailable (" << why
               << "): drawing on the CPU";
    command_line->AppendSwitchASCII("use-gl", "disabled");
  }
}

class OzonePlatformInstantos : public OzonePlatform {
 public:
  OzonePlatformInstantos() = default;
  OzonePlatformInstantos(const OzonePlatformInstantos&) = delete;
  OzonePlatformInstantos& operator=(const OzonePlatformInstantos&) = delete;
  ~OzonePlatformInstantos() override = default;

  SurfaceFactoryOzone* GetSurfaceFactoryOzone() override {
    return surface_factory_.get();
  }
  OverlayManagerOzone* GetOverlayManager() override {
    return overlay_manager_.get();
  }
  CursorFactory* GetCursorFactory() override { return cursor_factory_.get(); }
  InputController* GetInputController() override {
    return input_controller_.get();
  }
  GpuPlatformSupportHost* GetGpuPlatformSupportHost() override {
    return gpu_platform_support_host_.get();
  }
  std::unique_ptr<SystemInputInjector> CreateSystemInputInjector() override {
    return nullptr;
  }
  std::unique_ptr<PlatformWindow> CreatePlatformWindow(
      PlatformWindowDelegate* delegate,
      PlatformWindowInitProperties properties) override {
    return std::make_unique<InstantOSWindow>(delegate, properties);
  }
  bool IsWindowCompositingSupported() const override { return true; }
  std::unique_ptr<display::NativeDisplayDelegate> CreateNativeDisplayDelegate()
      override {
    return nullptr;
  }
  std::unique_ptr<PlatformScreen> CreateScreen() override {
    return std::make_unique<InstantOSScreen>();
  }
  void InitScreen(PlatformScreen* screen) override {}
  std::unique_ptr<InputMethod> CreateInputMethod(
      ImeKeyEventDispatcher* ime_key_event_dispatcher,
      gfx::AcceleratedWidget widget) override {
    return std::make_unique<InputMethodMinimal>(ime_key_event_dispatcher);
  }
  const PlatformProperties& GetPlatformProperties() override {
    static base::NoDestructor<OzonePlatform::PlatformProperties> properties;
    return *properties;
  }

  bool InitializeUI(const InitParams& params) override {
    CheckNativeEGL();
    if (!surface_factory_) {
      surface_factory_ = std::make_unique<InstantOSSurfaceFactory>();
    }
    if (!PlatformEventSource::GetInstance()) {
      platform_event_source_ = std::make_unique<InstantOSPlatformEventSource>();
    }
    keyboard_layout_engine_ = std::make_unique<StubKeyboardLayoutEngine>();
    KeyboardLayoutEngineManager::SetKeyboardLayoutEngine(
        keyboard_layout_engine_.get());
    overlay_manager_ = std::make_unique<StubOverlayManager>();
    input_controller_ = std::make_unique<StubInputController>();
    cursor_factory_ = std::make_unique<BitmapCursorFactory>();
    gpu_platform_support_host_.reset(CreateStubGpuPlatformSupportHost());
    return true;
  }

  void InitializeGPU(const InitParams& params) override {
    if (!surface_factory_) {
      surface_factory_ = std::make_unique<InstantOSSurfaceFactory>();
    }
  }

 private:
  std::unique_ptr<KeyboardLayoutEngine> keyboard_layout_engine_;
  std::unique_ptr<InstantOSSurfaceFactory> surface_factory_;
  std::unique_ptr<PlatformEventSource> platform_event_source_;
  std::unique_ptr<CursorFactory> cursor_factory_;
  std::unique_ptr<InputController> input_controller_;
  std::unique_ptr<GpuPlatformSupportHost> gpu_platform_support_host_;
  std::unique_ptr<OverlayManagerOzone> overlay_manager_;
};

}  // namespace

OzonePlatform* CreateOzonePlatformInstantos() {
  return new OzonePlatformInstantos();
}

gfx::ClientNativePixmapFactory* CreateClientNativePixmapFactoryInstantos() {
  return CreateStubClientNativePixmapFactory();
}

}  // namespace ui
