// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/capture_linux.h"

#include <stdint.h>

#include <atomic>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/no_destructor.h"
#include "base/process/process_handle.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/os/linux/capture_rules_linux.h"
#include "chrome/browser/magican/os/linux/session_linux.h"
#include "chrome/browser/magican/os/linux/x11_session_linux.h"
#include "content/public/browser/desktop_capture.h"
#include "third_party/webrtc/modules/desktop_capture/desktop_capture_options.h"
#include "third_party/webrtc/modules/desktop_capture/desktop_capturer.h"
#include "third_party/webrtc/modules/desktop_capture/desktop_frame.h"
#include "third_party/webrtc/modules/desktop_capture/desktop_geometry.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/gfx/geometry/size.h"

namespace magican::os {

namespace {

// One frame normally arrives on the first CaptureFrame on X11.
constexpr base::TimeDelta kX11Budget = base::Seconds(15);
constexpr base::TimeDelta kPollInterval = base::Milliseconds(50);

constexpr OsFailure kCaptureUnavailable{OsError::kUnavailable,
                                        "Screen capture unavailable"};
constexpr OsFailure kCaptureBusy{OsError::kBusy,
                                 "A screen capture is already running"};
constexpr OsFailure kNoSuchDisplay{OsError::kInvalidArgument,
                                   "No such display"};
constexpr OsFailure kRegionOutside{OsError::kInvalidArgument,
                                   "The region is outside the captured screen"};

// One capture at a time, process-wide. A trivially destructible atomic, so
// it needs no NoDestructor.
std::atomic<bool> g_capture_in_flight{false};

OsResult<ScreenCapture> EncodeFrame(const webrtc::DesktopFrame& frame,
                                    const std::optional<PixelRect>& region) {
  if (!frame.data()) {
    return base::unexpected(kCaptureUnavailable);
  }
  const std::optional<PixelRect> crop =
      CropForRegion(frame.top_left().x(), frame.top_left().y(),
                    frame.size().width(), frame.size().height(), region);
  if (!crop) {
    return base::unexpected(kRegionOutside);
  }
  // webrtc frames are 32-bit BGRX. The crop lies inside the frame, so the
  // encoder reads `crop->height` rows of `stride` bytes from this pixel.
  const uint8_t* origin =
      frame.GetFrameDataAtPos(webrtc::DesktopVector(crop->x, crop->y));
  std::optional<std::vector<uint8_t>> png = gfx::PNGCodec::Encode(
      origin, gfx::PNGCodec::FORMAT_BGRA, gfx::Size(crop->width, crop->height),
      frame.stride(), /*discard_transparency=*/true, {});
  if (!png || png->empty()) {
    return base::unexpected(kCaptureUnavailable);
  }
  ScreenCapture capture;
  capture.png = std::move(*png);
  capture.width = crop->width;
  capture.height = crop->height;
  return capture;
}

// Drives one webrtc screen capturer on its own thread until a frame, a
// permanent error or the budget. Everything but the constructor runs on
// `runner_`, where the capturer is created and destroyed.
class ScreenGrab : public base::RefCountedThreadSafe<ScreenGrab>,
                   public webrtc::DesktopCapturer::Callback {
 public:
  ScreenGrab(std::optional<int> display,
             std::optional<PixelRect> region,
             base::TimeDelta budget,
             Capture::ScreenReply reply,
             scoped_refptr<base::SingleThreadTaskRunner> runner)
      : display_(display),
        region_(region),
        budget_(budget),
        reply_(std::move(reply)),
        runner_(std::move(runner)) {}

  ScreenGrab(const ScreenGrab&) = delete;
  ScreenGrab& operator=(const ScreenGrab&) = delete;

  void Start() {
    DCHECK(runner_->BelongsToCurrentThread());
    // The options open their own X display on this thread.
    capturer_ = content::desktop_capture::CreateScreenCapturer(
        content::desktop_capture::CreateDesktopCaptureOptions(),
        /*for_snapshot=*/true);
    if (!capturer_) {
      Finish(base::unexpected(kCaptureUnavailable));
      return;
    }
    if (display_) {
      webrtc::DesktopCapturer::SourceList sources;
      if (!capturer_->GetSourceList(&sources)) {
        Finish(base::unexpected(kCaptureUnavailable));
        return;
      }
      const std::optional<size_t> index =
          DisplaySourceIndex(*display_, sources.size());
      if (!index) {
        Finish(base::unexpected(kNoSuchDisplay));
        return;
      }
      if (!capturer_->SelectSource(sources[*index].id)) {
        Finish(base::unexpected(kCaptureUnavailable));
        return;
      }
    }
    deadline_ = base::TimeTicks::Now() + budget_;
    capturer_->Start(this);
    Poll();
  }

  // Only when Start was never posted, so nothing else touches the grab.
  void FailUnposted() { Finish(base::unexpected(kCaptureUnavailable)); }

 private:
  friend class base::RefCountedThreadSafe<ScreenGrab>;
  ~ScreenGrab() override = default;

  void Poll() {
    DCHECK(runner_->BelongsToCurrentThread());
    // Both the X11 and the PipeWire capturer answer inside CaptureFrame.
    // Finish only after it returns: the capturer is still on the stack.
    capturer_->CaptureFrame();
    if (outcome_) {
      OsResult<ScreenCapture> outcome = std::move(*outcome_);
      outcome_.reset();
      Finish(std::move(outcome));
      return;
    }
    if (base::TimeTicks::Now() >= deadline_) {
      Finish(base::unexpected(kCaptureUnavailable));
      return;
    }
    runner_->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(&ScreenGrab::Poll, base::WrapRefCounted(this)),
        kPollInterval);
  }

  void Finish(OsResult<ScreenCapture> result) {
    capturer_.reset();
    g_capture_in_flight.store(false);
    std::move(reply_).Run(std::move(result));
  }

  // webrtc::DesktopCapturer::Callback:
  void OnCaptureResult(webrtc::DesktopCapturer::Result result,
                       std::unique_ptr<webrtc::DesktopFrame> frame) override {
    switch (result) {
      case webrtc::DesktopCapturer::Result::SUCCESS:
        if (frame) {
          outcome_ = EncodeFrame(*frame, region_);
        } else {
          outcome_ = base::unexpected(kCaptureUnavailable);
        }
        return;
      case webrtc::DesktopCapturer::Result::ERROR_TEMPORARY:
        // No frame yet (a PipeWire stream still starting). Poll again.
        return;
      case webrtc::DesktopCapturer::Result::ERROR_PERMANENT:
        outcome_ = base::unexpected(kCaptureUnavailable);
        return;
    }
  }

  const std::optional<int> display_;
  const std::optional<PixelRect> region_;
  const base::TimeDelta budget_;
  Capture::ScreenReply reply_;
  const scoped_refptr<base::SingleThreadTaskRunner> runner_;
  std::unique_ptr<webrtc::DesktopCapturer> capturer_;
  std::optional<OsResult<ScreenCapture>> outcome_;
  base::TimeTicks deadline_;
};

// Starts a grab on a fresh dedicated thread. The caller holds the in-flight
// flag; the grab releases it when it replies.
void StartGrab(std::optional<int> display,
               std::optional<PixelRect> region,
               base::TimeDelta budget,
               Capture::ScreenReply reply) {
  // A dedicated thread, as content's DesktopCaptureDevice uses: webrtc's
  // X11 capturer keeps an Xlib display that must stay on one thread.
  scoped_refptr<base::SingleThreadTaskRunner> runner =
      base::ThreadPool::CreateSingleThreadTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          base::SingleThreadTaskRunnerThreadMode::DEDICATED);
  auto grab = base::MakeRefCounted<ScreenGrab>(display, region, budget,
                                               std::move(reply), runner);
  if (!runner->PostTask(FROM_HERE, base::BindOnce(&ScreenGrab::Start, grab))) {
    grab->FailUnposted();
  }
}

class LinuxCaptureImpl final : public Capture {
 public:
  OsAvailability Availability() const override {
    if (InAppSandbox()) {
      return OsAvailability::kUnsupported;
    }
    return CurrentDisplaySession() == DisplaySession::kX11
               ? OsAvailability::kSupported
               : OsAvailability::kUnsupported;
  }

  void CaptureScreen(std::optional<int> display,
                     std::string_view region,
                     ScreenReply reply) const override {
    if (InAppSandbox()) {
      Capture::CaptureScreen(display, region, std::move(reply));
      return;
    }
    std::optional<PixelRect> parsed;
    if (!region.empty()) {
      parsed = ParseCaptureRegion(region);
      if (!parsed) {
        std::move(reply).Run(base::unexpected(
            OsFailure{OsError::kInvalidArgument, "Invalid region"}));
        return;
      }
    }
    if (CurrentDisplaySession() != DisplaySession::kX11) {
      Capture::CaptureScreen(display, region, std::move(reply));
      return;
    }
    if (g_capture_in_flight.exchange(true)) {
      std::move(reply).Run(base::unexpected(kCaptureBusy));
      return;
    }
    StartGrab(display, parsed, kX11Budget, std::move(reply));
  }

  OsResult<base::ProcessId> FrontmostWindowOwner() const override {
    switch (CurrentDisplaySession()) {
      case DisplaySession::kWayland:
        return base::unexpected(OsFailure{OsError::kUnsupported, {}});
      case DisplaySession::kOther:
        return base::unexpected(OsFailure{OsError::kUnavailable, {}});
      case DisplaySession::kX11:
        break;
    }
    const std::optional<base::ProcessId> pid = X11ActiveWindowPid();
    if (!pid || *pid <= 0 || *pid == base::GetCurrentProcId()) {
      return base::unexpected(OsFailure{OsError::kUnavailable, {}});
    }
    return *pid;
  }
};

}  // namespace

const Capture& LinuxCapture() {
  static const base::NoDestructor<LinuxCaptureImpl> capture;
  return *capture;
}

}  // namespace magican::os
