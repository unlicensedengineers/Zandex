// A Chromium window as an InstantOS compositor window: the compositor draws the
// frame, this takes its events (keys, the pointer in content coordinates,
// resizes, focus, close) from the window's event queue on the UI thread, and
// the canvas (instantos_surface_factory.cc) shows the frames.

#ifndef UI_OZONE_PLATFORM_INSTANTOS_INSTANTOS_WINDOW_H_
#define UI_OZONE_PLATFORM_INSTANTOS_INSTANTOS_WINDOW_H_

#include <stdint.h>

#include <optional>
#include <string>

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/message_loop/message_pump_for_ui.h"
#include "base/time/time.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/native_ui_types.h"
#include "ui/platform_window/platform_window.h"
#include "ui/platform_window/platform_window_delegate.h"
#include "ui/platform_window/platform_window_init_properties.h"

struct instantos_event;

namespace ui {

// The compositor window behind a widget (0: none, or it is gone). Any thread.
// Menus, drop-downs, tooltips and bubbles are the compositor's popups: no
// frame, never focused (the keys stay with the browser window), placed in
// screen coordinates by us.
uint64_t InstantOSWindowHandleForWidget(gfx::AcceleratedWidget widget);

// What draws into a widget's window from this process holds one: the
// window's own handle in the process that made it; elsewhere (the GPU
// process) a handle opened through the kernel's WindowShare, the widget being
// the window's kernel id, closed with this object. The window still goes when
// the browser closes it; drawing into it then fails.
class InstantOSDrawingTarget {
 public:
  explicit InstantOSDrawingTarget(gfx::AcceleratedWidget widget);
  InstantOSDrawingTarget(const InstantOSDrawingTarget&) = delete;
  InstantOSDrawingTarget& operator=(const InstantOSDrawingTarget&) = delete;
  ~InstantOSDrawingTarget();

  // 0: no window to draw into.
  uint64_t handle();
  gfx::AcceleratedWidget widget() const { return widget_; }

 private:
  const gfx::AcceleratedWidget widget_;
  uint64_t opened_ = 0;
  bool tried_ = false;
};

class InstantOSWindow : public PlatformWindow,
                        public base::MessagePumpForUI::FdWatcher {
 public:
  InstantOSWindow(PlatformWindowDelegate* delegate,
                  const PlatformWindowInitProperties& properties);
  InstantOSWindow(const InstantOSWindow&) = delete;
  InstantOSWindow& operator=(const InstantOSWindow&) = delete;
  ~InstantOSWindow() override;

  // PlatformWindow:
  void Show(bool inactive) override;
  void Hide() override;
  void Close() override;
  bool IsVisible() const override;
  void PrepareForShutdown() override;
  void SetBoundsInPixels(const gfx::Rect& bounds) override;
  gfx::Rect GetBoundsInPixels() const override;
  void SetBoundsInDIP(const gfx::Rect& bounds) override;
  gfx::Rect GetBoundsInDIP() const override;
  void SetTitle(const std::u16string& title) override;
  void SetCapture() override;
  void ReleaseCapture() override;
  bool HasCapture() const override;
  void SetFullscreen(bool fullscreen, int64_t target_display_id) override;
  void Maximize() override;
  void Minimize() override;
  void Restore() override;
  PlatformWindowState GetPlatformWindowState() const override;
  void Activate() override;
  void Deactivate() override;
  void SetUseNativeFrame(bool use_native_frame) override;
  bool ShouldUseNativeFrame() const override;
  void SetCursor(scoped_refptr<PlatformCursor> cursor) override;
  void MoveCursorTo(const gfx::Point& location) override;
  void ConfineCursorToBounds(const gfx::Rect& bounds) override;
  void SetRestoredBoundsInDIP(const gfx::Rect& bounds) override;
  gfx::Rect GetRestoredBoundsInDIP() const override;
  void SetWindowIcons(const gfx::ImageSkia& window_icon,
                      const gfx::ImageSkia& app_icon) override;
  void SizeConstraintsChanged() override;

  // base::MessagePumpForUI::FdWatcher:
  void OnFileCanReadWithoutBlocking(int fd) override;
  void OnFileCanWriteWithoutBlocking(int fd) override {}

 private:
  void HandleEvent(const instantos_event& event);
  void HandleKey(const instantos_event& event);
  void HandlePointer(const instantos_event& event);
  void SetActive(bool active);
  void UpdateBounds(const gfx::Rect& bounds);
  void SetState(PlatformWindowState state);
  void PlacePopup();

  raw_ptr<PlatformWindowDelegate> delegate_;
  gfx::Rect bounds_;
  gfx::AcceleratedWidget widget_ = gfx::kNullAcceleratedWidget;
  uint64_t window_ = 0;   // the compositor window's handle
  uint64_t queue_ = 0;    // its event queue's handle
  int queue_fd_ = -1;     // the same queue as an mlibc fd, for the UI loop
  base::MessagePumpForUI::FdWatchController queue_watch_{FROM_HERE};
  bool visible_ = false;
  bool active_ = false;
  bool closed_ = false;
  bool popup_ = false;
  bool has_capture_ = false;
  PlatformWindowState state_ = PlatformWindowState::kNormal;
  std::optional<gfx::Rect> restored_bounds_;
  uint16_t buttons_ = 0;   // compositor bits: 1 left, 2 right, 4 middle
  // Double and triple clicks (as Windows counts them).
  int click_count_ = 0;
  uint16_t click_button_ = 0;
  gfx::Point click_at_;
  base::TimeTicks click_time_;
  gfx::Point pointer_;
  int key_flags_ = 0;   // the modifiers of the last key event, for the pointer's

  base::WeakPtrFactory<InstantOSWindow> weak_factory_{this};
};

}  // namespace ui

#endif  // UI_OZONE_PLATFORM_INSTANTOS_INSTANTOS_WINDOW_H_
