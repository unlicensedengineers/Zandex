// See instantos_window.h.

#include "ui/ozone/platform/instantos/instantos_window.h"

#include <instantos/window.h>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#include <stdlib.h>

#include <map>

#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/synchronization/lock.h"
#include "base/task/current_thread.h"
#include "ui/base/cursor/platform_cursor.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/dom/dom_code.h"
#include "ui/events/keycodes/dom/dom_key.h"
#include "ui/events/keycodes/dom/keycode_converter.h"
#include "ui/events/keycodes/keyboard_code_conversion.h"
#include "ui/events/types/event_type.h"

namespace ui {

namespace {

// Syscalls <instantos/window.h> has no helper for.
constexpr long kSysWindowControl = 59;
constexpr long kRequestFullscreen = 6;
constexpr long kRequestWindowed = 7;
// The owner's own requests (Maximize and Restore are the compositor's: it
// knows the work area); the compositor maximizes into the work area.
constexpr long kRequestMaximize = 18;
constexpr long kRequestRestore = 19;

// Key event modifiers (KeyModifiers in syscall.hpp).
constexpr uint16_t kModShift = 1 << 0;
constexpr uint16_t kModControl = 1 << 1;
constexpr uint16_t kModAlt = 1 << 2;
constexpr uint16_t kModCapsLock = 1 << 3;
constexpr uint16_t kModSuper = 1 << 4;
constexpr uint16_t kModNumLock = 1 << 5;

// Pointer actions and buttons.
constexpr uint16_t kPointerMove = 0;
constexpr uint16_t kPointerButton = 1;
constexpr uint16_t kPointerScroll = 2;
constexpr uint16_t kButtonLeft = 1;
constexpr uint16_t kButtonRight = 2;
constexpr uint16_t kButtonMiddle = 4;

struct Registry {
  base::Lock lock;
  std::map<gfx::AcceleratedWidget, uint64_t> windows;
  gfx::AcceleratedWidget next = 1;
};

Registry& GetRegistry() {
  static base::NoDestructor<Registry> registry;
  return *registry;
}

// The window holding the pointer (a menu while it is open): pointer events
// that reach any of our windows go to it, in its coordinates, as X11's grab
// would have them. UI thread only.
InstantOSWindow* g_capture = nullptr;

bool IsPopupType(PlatformWindowType type) {
  switch (type) {
    case PlatformWindowType::kMenu:
    case PlatformWindowType::kTooltip:
    case PlatformWindowType::kPopup:
    case PlatformWindowType::kDrag:
    case PlatformWindowType::kBubble:
      return true;
    default:
      return false;
  }
}

int ButtonFlag(uint16_t bit) {
  switch (bit) {
    case kButtonLeft:
      return EF_LEFT_MOUSE_BUTTON;
    case kButtonRight:
      return EF_RIGHT_MOUSE_BUTTON;
    case kButtonMiddle:
      return EF_MIDDLE_MOUSE_BUTTON;
  }
  return 0;
}

int ButtonFlags(uint16_t buttons) {
  return ButtonFlag(buttons & kButtonLeft) | ButtonFlag(buttons & kButtonRight) |
         ButtonFlag(buttons & kButtonMiddle);
}

int KeyFlags(uint16_t modifiers) {
  int flags = 0;
  if (modifiers & kModShift) flags |= EF_SHIFT_DOWN;
  if (modifiers & kModControl) flags |= EF_CONTROL_DOWN;
  if (modifiers & kModAlt) flags |= EF_ALT_DOWN;
  if (modifiers & kModCapsLock) flags |= EF_CAPS_LOCK_ON;
  if (modifiers & kModSuper) flags |= EF_COMMAND_DOWN;
  if (modifiers & kModNumLock) flags |= EF_NUM_LOCK_ON;
  return flags;
}

// The first code point of UTF-8 text (0 if none or malformed).
uint32_t FirstCodePoint(const char* text, size_t max) {
  const auto* s = reinterpret_cast<const unsigned char*>(text);
  if (max == 0 || s[0] == 0) return 0;
  if (s[0] < 0x80) return s[0];
  int extra = s[0] >= 0xF0 ? 3 : s[0] >= 0xE0 ? 2 : s[0] >= 0xC0 ? 1 : -1;
  if (extra < 0 || static_cast<size_t>(extra) >= max) return 0;
  uint32_t cp = s[0] & (0x3F >> extra);
  for (int i = 1; i <= extra; ++i) {
    if ((s[i] & 0xC0) != 0x80) return 0;
    cp = (cp << 6) | (s[i] & 0x3F);
  }
  return cp;
}

// INSTANTOS_OZONE_LOG=1: every event taken from the compositor and what
// Chromium made of it, on stderr.
bool LogEvents() {
  static const bool on = getenv("INSTANTOS_OZONE_LOG") != nullptr;
  return on;
}

void Dispatch(PlatformWindowDelegate* delegate, Event* event) {
  delegate->DispatchEvent(event);
  if (LogEvents()) {
    LOG(INFO) << "instantos: event " << event->GetName()
              << (event->IsLocatedEvent()
                      ? " at " + event->AsLocatedEvent()->location().ToString()
                      : std::string())
              << (event->handled() ? " handled" : "")
              << (event->stopped_propagation() ? " stopped" : "");
  }
}

}  // namespace

uint64_t InstantOSWindowHandleForWidget(gfx::AcceleratedWidget widget) {
  Registry& registry = GetRegistry();
  base::AutoLock hold(registry.lock);
  auto it = registry.windows.find(widget);
  return it == registry.windows.end() ? 0 : it->second;
}

namespace {

// A test of crash recovery (tools/chromium-port/gpu_crash_check.py, or by
// hand): with INSTANTOS_GPU_CRASH_AFTER_S=N, the first GPU process to draw
// into a window crashes N seconds later as a driver bug would (a write
// through a null pointer); /tmp/instantos-gpu-crashed keeps the next one
// from doing it again.
void* CrashGpuProcessLater(void* seconds) {
  sleep(static_cast<unsigned>(reinterpret_cast<uintptr_t>(seconds)));
  const int fd = open("/tmp/instantos-gpu-crashed", O_CREAT | O_WRONLY, 0644);
  if (fd >= 0) close(fd);
  LOG(ERROR) << "instantos: INSTANTOS_GPU_CRASH_AFTER_S: pid " << getpid() << " crashes now";
  *static_cast<volatile int*>(nullptr) = 0xdead;
  return nullptr;
}

void MaybeCrashForTest() {
  static bool armed = false;
  const char* after = getenv("INSTANTOS_GPU_CRASH_AFTER_S");
  if (armed || !after || access("/tmp/instantos-gpu-crashed", F_OK) == 0) {
    return;
  }
  armed = true;
  pthread_t thread;
  if (pthread_create(&thread, nullptr, CrashGpuProcessLater,
                     reinterpret_cast<void*>(static_cast<uintptr_t>(atoi(after)))) == 0) {
    pthread_detach(thread);
  }
}

}  // namespace

InstantOSDrawingTarget::InstantOSDrawingTarget(gfx::AcceleratedWidget widget)
    : widget_(widget) {}

InstantOSDrawingTarget::~InstantOSDrawingTarget() {
  if (opened_) {
    instantos_handle_close(static_cast<long>(opened_));
  }
}

uint64_t InstantOSDrawingTarget::handle() {
  if (const uint64_t own = InstantOSWindowHandleForWidget(widget_)) {
    return own;   // this process made the window (--in-process-gpu)
  }
  if (!tried_) {
    tried_ = true;
    const long opened = instantos_window_open_for_drawing(widget_);
    if (instantos_failed(opened)) {
      LOG(ERROR) << "instantos: cannot draw into window " << widget_
                 << " (error " << -opened << ")";
    } else {
      opened_ = static_cast<uint64_t>(opened);
      LOG(ERROR) << "instantos: pid " << getpid() << " draws into window " << widget_
                 << " (WindowShare)";
      MaybeCrashForTest();
    }
  }
  return opened_;
}

// A frameless window that floats above the others (the "is sharing your
// screen" bar: TYPE_WINDOW, remove_standard_frame, kFloatingUIElement) is
// placed by Chrome like a popup: no frame, no taskbar tile, over every window.
// As an ordinary window it got a frame and the default 1024x700 and covered
// the page.
static bool IsFloatingFrameless(const PlatformWindowInitProperties& properties) {
  return properties.remove_standard_frame &&
         (properties.z_order != ZOrderLevel::kNormal || properties.keep_on_top);
}

InstantOSWindow::InstantOSWindow(PlatformWindowDelegate* delegate,
                                 const PlatformWindowInitProperties& properties)
    : delegate_(delegate),
      bounds_(properties.bounds),
      popup_(IsPopupType(properties.type) || IsFloatingFrameless(properties)) {
  if (bounds_.width() <= 0 || bounds_.height() <= 0) {
    bounds_.set_size(popup_ ? gfx::Size(1, 1) : gfx::Size(1024, 700));
  }
  instantos_window window = {};
  if (instantos_window_create_flags(&window, bounds_.width(), bounds_.height(),
                                    "Chromium",
                                    popup_ ? INSTANTOS_WINDOW_POPUP : 0) != 0) {
    LOG(ERROR) << "instantos: no compositor window";
  } else {
    window_ = window.window;
    queue_ = window.queue;
    queue_fd_ = instantos_handle_fd(static_cast<long>(queue_));
    if (queue_fd_ < 0 ||
        !base::CurrentUIThread::Get()->WatchFileDescriptor(
            queue_fd_, /*persistent=*/true, base::MessagePumpForUI::WATCH_READ,
            &queue_watch_, this)) {
      LOG(ERROR) << "instantos: cannot watch the window's events";
    }
  }
  {
    Registry& registry = GetRegistry();
    base::AutoLock hold(registry.lock);
    // The widget is the window's kernel id, by which the GPU process opens
    // it (InstantOSDrawingTarget); without a window, a number no window has.
    const long id = window_ ? instantos_window_id(window_) : -1;
    widget_ = instantos_failed(id) ? static_cast<gfx::AcceleratedWidget>(0x80000000u | registry.next++)
                                   : static_cast<gfx::AcceleratedWidget>(id);
    registry.windows[widget_] = window_;
  }
  if (popup_) {
    PlacePopup();
  }
  delegate_->OnAcceleratedWidgetAvailable(widget_);
}

InstantOSWindow::~InstantOSWindow() {
  if (g_capture == this) {
    g_capture = nullptr;
  }
  queue_watch_.StopWatchingFileDescriptor();
  {
    Registry& registry = GetRegistry();
    base::AutoLock hold(registry.lock);
    registry.windows.erase(widget_);
  }
  if (queue_fd_ >= 0) {
    close(queue_fd_);   // closes the queue's handle too (the fd owns it)
  } else if (queue_) {
    instantos_handle_close(static_cast<long>(queue_));
  }
  if (window_) {
    instantos_handle_close(static_cast<long>(window_));
  }
}

void InstantOSWindow::Show(bool inactive) {
  visible_ = true;
  if (popup_) {
    PlacePopup();
    instantos_window_control(window_, INSTANTOS_CONTROL_POPUP_SHOW);
    return;
  }
  if (!inactive) {
    Activate();
  }
}

void InstantOSWindow::Hide() {
  visible_ = false;
  if (popup_) {
    instantos_window_control(window_, INSTANTOS_CONTROL_POPUP_HIDE);
  }
}

void InstantOSWindow::PlacePopup() {
  if (window_) {
    instantos_popup_place(window_, bounds_.x(), bounds_.y(), bounds_.width(),
                          bounds_.height());
  }
}

void InstantOSWindow::Close() {
  if (closed_) return;
  closed_ = true;
  delegate_->OnClosed();
}

bool InstantOSWindow::IsVisible() const {
  return visible_;
}

void InstantOSWindow::PrepareForShutdown() {}

void InstantOSWindow::SetBoundsInPixels(const gfx::Rect& bounds) {
  if (popup_) {
    // Ours to place, in screen coordinates.
    if (bounds.width() > 0 && bounds.height() > 0 && bounds != bounds_) {
      UpdateBounds(bounds);
      PlacePopup();
    }
    return;
  }
  // The compositor places ordinary windows; only the size is taken.
  if (window_ && bounds.size() != bounds_.size() && bounds.width() > 0 &&
      bounds.height() > 0) {
    UpdateBounds(gfx::Rect(bounds_.origin(), bounds.size()));
  }
}

gfx::Rect InstantOSWindow::GetBoundsInPixels() const {
  return bounds_;
}

void InstantOSWindow::SetBoundsInDIP(const gfx::Rect& bounds) {
  SetBoundsInPixels(delegate_->ConvertRectToPixels(bounds));
}

gfx::Rect InstantOSWindow::GetBoundsInDIP() const {
  return delegate_->ConvertRectToDIP(bounds_);
}

void InstantOSWindow::SetTitle(const std::u16string& title) {
  if (!window_) return;
  const std::string utf8 = base::UTF16ToUTF8(title);
  instantos_syscall(INSTANTOS_WSYS_WINDOW_SET_TITLE, static_cast<long>(window_),
                    reinterpret_cast<long>(utf8.c_str()), 0, 0, 0);
}

// The compositor sends the pointer to the window a press started in until the
// release, so capture is only bookkeeping, but views relies on it: a widget
// releases its capture only while HasCapture() says it holds it (a stub's
// false left the address field holding aura's capture after a click, and the
// page got no more mouse events).
void InstantOSWindow::SetCapture() {
  if (g_capture && g_capture != this) {
    g_capture->ReleaseCapture();
  }
  g_capture = this;
  has_capture_ = true;
}

void InstantOSWindow::ReleaseCapture() {
  if (g_capture == this) {
    g_capture = nullptr;
  }
  if (!has_capture_) return;
  has_capture_ = false;
  delegate_->OnLostCapture();
}

bool InstantOSWindow::HasCapture() const {
  return has_capture_;
}

void InstantOSWindow::SetFullscreen(bool fullscreen, int64_t target_display_id) {
  if (!window_) return;
  if (fullscreen && state_ != PlatformWindowState::kFullScreen) {
    restored_bounds_ = bounds_;
  }
  instantos_syscall(kSysWindowControl, static_cast<long>(window_),
                    fullscreen ? kRequestFullscreen : kRequestWindowed, 0, 0, 0);
  SetState(fullscreen ? PlatformWindowState::kFullScreen
                      : PlatformWindowState::kNormal);
}

void InstantOSWindow::Maximize() {
  if (!window_) return;
  instantos_syscall(kSysWindowControl, static_cast<long>(window_), kRequestMaximize,
                    0, 0, 0);
  SetState(PlatformWindowState::kMaximized);
}

void InstantOSWindow::Minimize() {
  if (!window_) return;
  instantos_window_control(window_, INSTANTOS_CONTROL_REQUEST_MINIMIZE);
  SetState(PlatformWindowState::kMinimized);
}

void InstantOSWindow::Restore() {
  if (!window_) return;
  if (state_ == PlatformWindowState::kFullScreen) {
    SetFullscreen(false, 0);
    return;
  }
  instantos_syscall(kSysWindowControl, static_cast<long>(window_), kRequestRestore,
                    0, 0, 0);
  SetState(PlatformWindowState::kNormal);
}

PlatformWindowState InstantOSWindow::GetPlatformWindowState() const {
  return state_;
}

void InstantOSWindow::Activate() {
  SetActive(true);
}

void InstantOSWindow::Deactivate() {
  SetActive(false);
}

void InstantOSWindow::SetUseNativeFrame(bool use_native_frame) {}

bool InstantOSWindow::ShouldUseNativeFrame() const {
  return true;   // the compositor draws every window's frame
}

void InstantOSWindow::SetCursor(scoped_refptr<PlatformCursor> cursor) {}
void InstantOSWindow::MoveCursorTo(const gfx::Point& location) {}
void InstantOSWindow::ConfineCursorToBounds(const gfx::Rect& bounds) {}

void InstantOSWindow::SetRestoredBoundsInDIP(const gfx::Rect& bounds) {
  restored_bounds_ = delegate_->ConvertRectToPixels(bounds);
}

gfx::Rect InstantOSWindow::GetRestoredBoundsInDIP() const {
  return delegate_->ConvertRectToDIP(restored_bounds_.value_or(bounds_));
}

void InstantOSWindow::SetWindowIcons(const gfx::ImageSkia& window_icon,
                                     const gfx::ImageSkia& app_icon) {}

void InstantOSWindow::SizeConstraintsChanged() {}

void InstantOSWindow::SetActive(bool active) {
  if (popup_) return;   // never focused: the keys stay with the browser window
  if (LogEvents()) {
    LOG(INFO) << "instantos: active " << active << " (was " << active_ << ")";
  }
  if (active_ == active) return;
  active_ = active;
  delegate_->OnActivationChanged(active);
}

void InstantOSWindow::UpdateBounds(const gfx::Rect& bounds) {
  const bool origin_changed = bounds.origin() != bounds_.origin();
  bounds_ = bounds;
  delegate_->OnBoundsChanged({origin_changed});
}

void InstantOSWindow::SetState(PlatformWindowState state) {
  if (state_ == state) return;
  const PlatformWindowState old = state_;
  state_ = state;
  delegate_->OnWindowStateChanged(old, state);
}

void InstantOSWindow::OnFileCanReadWithoutBlocking(int fd) {
  // A callback may destroy the window: stop if it did.
  base::WeakPtr<InstantOSWindow> alive = weak_factory_.GetWeakPtr();
  instantos_window window = {window_, queue_};
  for (int i = 0; i < 256 && alive; ++i) {
    instantos_event event = {};
    if (!instantos_window_next_event(&window, &event, 0)) {
      break;
    }
    HandleEvent(event);
  }
}

void InstantOSWindow::HandleEvent(const instantos_event& event) {
  if (LogEvents()) {
    LOG(INFO) << "instantos: compositor event type " << event.type << " action "
              << event.key.action << " raw " << event.pointer.buttons << " "
              << event.pointer.x << "," << event.pointer.y << " d "
              << event.pointer.delta_x << "," << event.pointer.delta_y;
  }
  switch (event.type) {
    case INSTANTOS_EVENT_KEY:
      HandleKey(event);
      break;
    case INSTANTOS_EVENT_POINTER:
      HandlePointer(event);
      break;
    case INSTANTOS_EVENT_WINDOW:
      switch (event.window.action) {
        case INSTANTOS_WINDOW_FOCUS_GAINED:
          SetActive(true);
          break;
        case INSTANTOS_WINDOW_FOCUS_LOST:
          // Another program's window took the focus: an open menu closes.
          buttons_ = 0;
          if (g_capture) {
            g_capture->ReleaseCapture();
          }
          ReleaseCapture();
          SetActive(false);
          break;
        case INSTANTOS_WINDOW_CLOSE_REQUESTED:
          delegate_->OnCloseRequest();
          break;
        // An ordinary window's x, y are its frame's: the content (our
        // bounds, in screen coordinates) starts inside it.
        case INSTANTOS_WINDOW_RESIZED:
          if (!popup_ && event.window.width > 0 && event.window.height > 0) {
            UpdateBounds(gfx::Rect(
                event.window.x + INSTANTOS_FRAME_LEFT,
                event.window.y + INSTANTOS_FRAME_TOP, event.window.width,
                event.window.height));
          }
          break;
        case INSTANTOS_WINDOW_MOVED:
          if (!popup_) {
            UpdateBounds(gfx::Rect(
                gfx::Point(event.window.x + INSTANTOS_FRAME_LEFT,
                           event.window.y + INSTANTOS_FRAME_TOP),
                bounds_.size()));
          }
          break;
      }
      break;
  }
}

void InstantOSWindow::HandleKey(const instantos_event& event) {
  const int flags = KeyFlags(event.key.modifiers);
  key_flags_ = flags & (EF_SHIFT_DOWN | EF_CONTROL_DOWN | EF_ALT_DOWN |
                        EF_COMMAND_DOWN);
  const bool down = event.key.action != INSTANTOS_KEY_RELEASE;
  const DomCode code =
      KeycodeConverter::UsbKeycodeToDomCode(0x070000u | event.key.keycode);
  DomKey key;
  KeyboardCode key_code;
  if (!DomCodeToUsLayoutDomKey(code, flags, &key, &key_code)) {
    key = DomKey::UNIDENTIFIED;
    key_code = VKEY_UNKNOWN;
  }
  // What the key typed, as the kernel's layout has it (not with Ctrl or Alt,
  // whose text is the plain character).
  if (!(flags & (EF_CONTROL_DOWN | EF_ALT_DOWN))) {
    const uint32_t cp = FirstCodePoint(event.key.text, sizeof(event.key.text));
    if (cp >= 0x20 && cp != 0x7F) {
      key = DomKey::FromCharacter(cp);
    }
  }
  int event_flags = flags;
  if (event.key.action == INSTANTOS_KEY_REPEAT) {
    event_flags |= EF_IS_REPEAT;
  }
  KeyEvent key_event(down ? EventType::kKeyPressed : EventType::kKeyReleased,
                     key_code, code, event_flags, key, base::TimeTicks::Now());
  Dispatch(delegate_, &key_event);
}

void InstantOSWindow::HandlePointer(const instantos_event& event) {
  // Another of our windows holds the pointer (an open menu): it gets the
  // event, in its own coordinates.
  InstantOSWindow* target = this;
  gfx::Point at(event.pointer.x, event.pointer.y);
  if (g_capture && g_capture != this) {
    target = g_capture;
    at += bounds_.OffsetFromOrigin() - target->bounds_.OffsetFromOrigin();
  }
  PlatformWindowDelegate* delegate = target->delegate_;
  const gfx::Point root = at;
  const base::TimeTicks now = base::TimeTicks::Now();
  pointer_ = at;

  if (event.pointer.action == kPointerScroll) {
    const gfx::Vector2d offset(event.pointer.delta_x * MouseWheelEvent::kWheelDelta,
                               event.pointer.delta_y * MouseWheelEvent::kWheelDelta);
    MouseWheelEvent wheel(offset, at, root, now,
                          key_flags_ | ButtonFlags(buttons_), 0);
    Dispatch(delegate, &wheel);
    return;
  }

  if (event.pointer.action == kPointerButton) {
    const uint16_t pressed = event.pointer.buttons & ~buttons_;
    const uint16_t released = buttons_ & ~event.pointer.buttons;
    for (uint16_t bit = 1; bit <= kButtonMiddle; bit <<= 1) {
      if (released & bit) {
        buttons_ &= ~bit;
        MouseEvent up(EventType::kMouseReleased, at, root, now,
                      key_flags_ | ButtonFlags(buttons_) | ButtonFlag(bit),
                      ButtonFlag(bit));
        up.SetClickCount(click_button_ == bit && click_count_ > 0 ? click_count_ : 1);
        Dispatch(delegate, &up);
      }
      if (pressed & bit) {
        buttons_ |= bit;
        const bool again = click_button_ == bit &&
                           now - click_time_ < base::Milliseconds(500) &&
                           std::abs(at.x() - click_at_.x()) <= 4 &&
                           std::abs(at.y() - click_at_.y()) <= 4;
        click_count_ = again ? click_count_ % 3 + 1 : 1;
        click_button_ = bit;
        click_at_ = at;
        click_time_ = now;
        MouseEvent down(EventType::kMousePressed, at, root, now,
                        key_flags_ | ButtonFlags(buttons_), ButtonFlag(bit));
        down.SetClickCount(click_count_);
        Dispatch(delegate, &down);
      }
    }
    return;
  }

  if (event.pointer.action == kPointerMove) {
    MouseEvent move(buttons_ ? EventType::kMouseDragged : EventType::kMouseMoved,
                    at, root, now, key_flags_ | ButtonFlags(buttons_), 0);
    Dispatch(delegate, &move);
  }
}

}  // namespace ui
