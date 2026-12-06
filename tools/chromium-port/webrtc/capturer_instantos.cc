// WebRTC's screen and window capturers on InstantOS: capture sessions of the
// compositor (<instantos/capture.h>). Copied to
// third_party/webrtc/modules/desktop_capture/instantos/ by build.sh; BUILD.gn
// takes it in place of screen_capturer_null.cc and window_capturer_null.cc
// (patch-chromium.py). getDisplayMedia, Chrome's picker (its thumbnails too)
// and screen sharing in Meet and the like come through here.
//
// The first session of the browser asks the user ("Allow Chromium to see
// your screen?"), once per account. A session copies only what changed into
// its slots; here a frame is copied whole into a DesktopFrame only when the
// one handed out last is still held (else just the changed area), and a call
// with nothing new hands out the last frame again with nothing updated.

#include <instantos/capture.h>

#include <cstring>
#include <memory>
#include <utility>

#include "modules/desktop_capture/desktop_capture_options.h"
#include "modules/desktop_capture/desktop_capturer.h"
#include "modules/desktop_capture/desktop_frame.h"
#include "modules/desktop_capture/shared_desktop_frame.h"
#include "rtc_base/logging.h"

namespace webrtc {

namespace {

class InstantOSCapturer : public DesktopCapturer {
 public:
  explicit InstantOSCapturer(bool window) : window_(window) {}
  ~InstantOSCapturer() override { Close(); }

  InstantOSCapturer(const InstantOSCapturer&) = delete;
  InstantOSCapturer& operator=(const InstantOSCapturer&) = delete;

  void Start(Callback* callback) override { callback_ = callback; }

  void SetMaxFrameRate(uint32_t max_frame_rate) override { max_fps_ = max_frame_rate; }

  bool GetSourceList(SourceList* sources) override {
    if (!window_) {
      Source screen;
      screen.id = 0;
      screen.title = "Entire screen";
      sources->push_back(screen);
      return true;
    }
    isc_window list[64];
    const int n = isc_windows(list, 64);
    if (n < 0) {
      return false;
    }
    for (int i = 0; i < n && i < 64; ++i) {
      Source source;
      source.id = static_cast<SourceId>(list[i].id);
      source.title = list[i].title;
      sources->push_back(source);
    }
    return true;
  }

  bool SelectSource(SourceId id) override {
    if (!window_) {
      return id == 0 || id == kFullDesktopScreenId;
    }
    if (id != selected_) {
      Close();
      selected_ = id;
      failed_ = false;
      last_.reset();
    }
    return true;
  }

  bool FocusOnSelectedSource() override { return false; }

  void CaptureFrame() override {
    if (!open_ && !failed_) {
      Open();
    }
    if (failed_) {
      callback_->OnCaptureResult(Result::ERROR_PERMANENT, nullptr);
      return;
    }
    isc_frame f;
    // The first frame of a session comes with the compositor's next pass.
    const int status = isc_next(&session_, &f, last_ ? 0 : 500);
    if (status == ISC_ERR_ENDED) {
      RTC_LOG(LS_INFO) << "InstantOS capture: the session ended";
      Close();
      failed_ = true;
      callback_->OnCaptureResult(Result::ERROR_PERMANENT, nullptr);
      return;
    }
    if (status == ISC_OK) {
      Take(f);
      isc_release(&session_);
    }
    if (!last_) {
      callback_->OnCaptureResult(Result::ERROR_TEMPORARY, nullptr);
      return;
    }
    std::unique_ptr<SharedDesktopFrame> out = last_->Share();
    if (status != ISC_OK) {
      out->mutable_updated_region()->Clear();   // nothing new: the same picture
    }
    callback_->OnCaptureResult(Result::SUCCESS, std::move(out));
  }

 private:
  void Open() {
    isc_options options;
    std::memset(&options, 0, sizeof(options));
    options.window = window_ ? static_cast<uint64_t>(selected_) : 0;
    options.max_fps = max_fps_ ? max_fps_ : 30;
    options.flags = window_ ? ISC_NO_CURSOR : ISC_CURSOR;
    if (window_ && selected_ == 0) {
      failed_ = true;
      return;
    }
    const int status = isc_open(&session_, &options);
    open_ = status == ISC_OK;
    failed_ = !open_;
    RTC_LOG(LS_INFO) << "InstantOS capture: " << (window_ ? "window" : "screen") << " session: "
                     << (open_ ? "open" : status == ISC_ERR_DENIED ? "not allowed" : "failed");
  }

  void Close() {
    if (open_) {
      isc_close(&session_);
      open_ = false;
    }
  }

  // The slot's frame into last_: the changed area when last_ is ours alone
  // and of the same size, else the whole picture into a new frame.
  void Take(const isc_frame& f) {
    const DesktopSize size(static_cast<int>(f.width), static_cast<int>(f.height));
    DesktopRect damage = DesktopRect::MakeXYWH(f.damage_x, f.damage_y, f.damage_w, f.damage_h);
    damage.IntersectWith(DesktopRect::MakeSize(size));
    const bool whole = !last_ || last_->IsShared() || !last_->size().equals(size) || f.skipped != 0 ||
                       damage.is_empty();
    if (whole) {
      if (!last_ || last_->IsShared() || !last_->size().equals(size)) {
        last_ = SharedDesktopFrame::Wrap(std::make_unique<BasicDesktopFrame>(size));
      }
      damage = DesktopRect::MakeSize(size);
    }
    uint8_t* dst = last_->data();
    const int dst_stride = last_->stride();
    for (int y = damage.top(); y < damage.bottom(); ++y) {
      std::memcpy(dst + static_cast<size_t>(y) * dst_stride + damage.left() * DesktopFrame::kBytesPerPixel,
                  f.pixels + static_cast<size_t>(y) * f.stride + damage.left() * 4,
                  static_cast<size_t>(damage.width()) * 4);
    }
    last_->mutable_updated_region()->SetRect(damage);
  }

  const bool window_;
  Callback* callback_ = nullptr;
  uint32_t max_fps_ = 0;
  SourceId selected_ = 0;
  bool open_ = false;
  bool failed_ = false;
  isc_session session_ = {};
  std::unique_ptr<SharedDesktopFrame> last_;
};

}  // namespace

// static
std::unique_ptr<DesktopCapturer> DesktopCapturer::CreateRawScreenCapturer(const DesktopCaptureOptions& options) {
  return std::make_unique<InstantOSCapturer>(false);
}

// static
std::unique_ptr<DesktopCapturer> DesktopCapturer::CreateRawWindowCapturer(const DesktopCaptureOptions& options) {
  return std::make_unique<InstantOSCapturer>(true);
}

}  // namespace webrtc
