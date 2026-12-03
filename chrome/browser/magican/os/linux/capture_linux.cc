// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/capture_linux.h"

#include <stdint.h>

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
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
#include "chrome/browser/magican/os/linux/screencast_token_linux.h"
#include "chrome/browser/magican/os/linux/screenshot_portal_linux.h"
#include "chrome/browser/magican/os/linux/session_linux.h"
#include "chrome/browser/magican/os/linux/x11_session_linux.h"
#include "content/public/browser/desktop_capture.h"
#include "third_party/webrtc/modules/desktop_capture/desktop_capture_options.h"
#include "third_party/webrtc/modules/desktop_capture/desktop_capturer.h"
#include "third_party/webrtc/modules/desktop_capture/desktop_frame.h"
#include "third_party/webrtc/modules/desktop_capture/desktop_geometry.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/gfx/geometry/size.h"

#if defined(WEBRTC_USE_PIPEWIRE)
#include "third_party/webrtc/modules/desktop_capture/linux/wayland/restore_token_manager.h"
#endif

namespace magican::os {

namespace {

// One frame normally arrives on the first CaptureFrame on X11.
constexpr base::TimeDelta kX11Budget = base::Seconds(15);
#if defined(WEBRTC_USE_PIPEWIRE)
// With a restore token the portal answers without a dialog; the PipeWire
// stream then needs a moment for its first frame.
constexpr base::TimeDelta kWaylandBudget = base::Seconds(45);
// The setup consent waits on the user in the portal's picker.
constexpr base::TimeDelta kConsentBudget = base::Minutes(3);
#endif
constexpr base::TimeDelta kPollInterval = base::Milliseconds(50);

constexpr OsFailure kCaptureUnavailable{OsError::kUnavailable,
                                        "Screen capture unavailable"};
constexpr OsFailure kCaptureBusy{OsError::kBusy,
                                 "A screen capture is already running"};
constexpr OsFailure kNoSuchDisplay{OsError::kInvalidArgument,
                                   "No such display"};
constexpr OsFailure kRegionOutside{OsError::kInvalidArgument,
                                   "The region is outside the captured screen"};
constexpr OsFailure kNoDisplaySelection{
    OsError::kUnsupported, "Display selection is not available on Wayland"};

// One capture or consent at a time, process-wide. A trivially destructible
// atomic, so it needs no NoDestructor.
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

struct GrabSpec {
  // X11 only: the 1-based display.
  std::optional<int> display;
  std::optional<PixelRect> region;
  base::TimeDelta budget;
  // Wayland only: the ScreenCast restore token to use, empty to show the
  // portal's picker. nullopt on X11.
  std::optional<std::string> restore_token;
  // The setup consent: confirm that a frame arrives, but encode nothing.
  bool consent = false;
};

// Drives one webrtc screen capturer on its own thread until a frame, a
// permanent error or the budget. Everything but the constructor runs on
// `runner_`, where the capturer is created and destroyed.
class ScreenGrab : public base::RefCountedThreadSafe<ScreenGrab>,
                   public webrtc::DesktopCapturer::Callback {
 public:
  ScreenGrab(GrabSpec spec,
             Capture::ScreenReply reply,
             scoped_refptr<base::SingleThreadTaskRunner> runner)
      : spec_(std::move(spec)),
        reply_(std::move(reply)),
        runner_(std::move(runner)) {}

  ScreenGrab(const ScreenGrab&) = delete;
  ScreenGrab& operator=(const ScreenGrab&) = delete;

  void Start() {
    DCHECK(runner_->BelongsToCurrentThread());
    // The options open their own X display, or PipeWire, on this thread.
    capturer_ = content::desktop_capture::CreateScreenCapturer(
        content::desktop_capture::CreateDesktopCaptureOptions(),
        /*for_snapshot=*/true);
    if (!capturer_) {
      Finish(base::unexpected(kCaptureUnavailable));
      return;
    }
    if (spec_.restore_token) {
      if (!SelectRestoredSource()) {
        Finish(base::unexpected(kCaptureUnavailable));
        return;
      }
    } else if (spec_.display) {
      webrtc::DesktopCapturer::SourceList sources;
      if (!capturer_->GetSourceList(&sources)) {
        Finish(base::unexpected(kCaptureUnavailable));
        return;
      }
      const std::optional<size_t> index =
          DisplaySourceIndex(*spec_.display, sources.size());
      if (!index) {
        Finish(base::unexpected(kNoSuchDisplay));
        return;
      }
      if (!capturer_->SelectSource(sources[*index].id)) {
        Finish(base::unexpected(kCaptureUnavailable));
        return;
      }
    }
    deadline_ = base::TimeTicks::Now() + spec_.budget;
    capturer_->Start(this);
    Poll();
  }

  // Only when Start was never posted, so nothing else touches the grab.
  void FailUnposted() { Finish(base::unexpected(kCaptureUnavailable)); }

 private:
  friend class base::RefCountedThreadSafe<ScreenGrab>;
  ~ScreenGrab() override = default;

  // Wayland: seed webrtc's process-wide token map so the portal is asked to
  // restore, and to persist, the user's choice (RestoreTokenManager's
  // documented embedder flow).
  bool SelectRestoredSource() {
#if defined(WEBRTC_USE_PIPEWIRE)
    webrtc::RestoreTokenManager& tokens =
        webrtc::RestoreTokenManager::GetInstance();
    source_id_ = tokens.GetUnusedId();
    tokens.AddToken(source_id_, *spec_.restore_token,
                    webrtc::xdg_portal::ScreenCastPersistMode::kPersistent);
    return capturer_->SelectSource(source_id_);
#else
    return false;
#endif
  }

  // Wayland: tokens are single use. Keep the one the portal issued for this
  // session, or forget the old one when it issued none or the session
  // failed, so later captures fall back to the Screenshot portal rather
  // than show a picker. `streamed` is whether a frame arrived, whatever
  // became of it (a region outside the frame still proves the session).
  void PersistRestoreToken(bool streamed) {
#if defined(WEBRTC_USE_PIPEWIRE)
    if (!spec_.restore_token) {
      return;
    }
    if (!streamed) {
      if (!spec_.restore_token->empty()) {
        SaveScreenCastRestoreToken(std::string());
      }
      return;
    }
    SaveScreenCastRestoreToken(
        webrtc::RestoreTokenManager::GetInstance().GetEntry(source_id_).token);
#endif
  }

  void Poll() {
    DCHECK(runner_->BelongsToCurrentThread());
    // Both the X11 and the PipeWire capturer answer inside CaptureFrame.
    // Finish only after it returns: the capturer is still on the stack.
    capturer_->CaptureFrame();
    if (outcome_) {
      OsResult<ScreenCapture> outcome = std::move(*outcome_);
      outcome_.reset();
      PersistRestoreToken(streamed_);
      Finish(std::move(outcome));
      return;
    }
    if (base::TimeTicks::Now() >= deadline_) {
      // A picker left open is not a refusal; keep any stored token.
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
        streamed_ = frame != nullptr;
        if (!frame) {
          outcome_ = base::unexpected(kCaptureUnavailable);
        } else if (spec_.consent) {
          outcome_ = ScreenCapture();
        } else {
          outcome_ = EncodeFrame(*frame, spec_.region);
        }
        return;
      case webrtc::DesktopCapturer::Result::ERROR_TEMPORARY:
        // No frame yet (a PipeWire stream still starting). Poll again.
        return;
      case webrtc::DesktopCapturer::Result::ERROR_PERMANENT:
        // The portal failed, or the user closed its picker.
        outcome_ = base::unexpected(kCaptureUnavailable);
        return;
    }
  }

  const GrabSpec spec_;
  Capture::ScreenReply reply_;
  const scoped_refptr<base::SingleThreadTaskRunner> runner_;
  std::unique_ptr<webrtc::DesktopCapturer> capturer_;
  std::optional<OsResult<ScreenCapture>> outcome_;
  bool streamed_ = false;
  base::TimeTicks deadline_;
#if defined(WEBRTC_USE_PIPEWIRE)
  webrtc::DesktopCapturer::SourceId source_id_ = 0;
#endif
};

// Starts a grab on a fresh dedicated thread. The caller holds the in-flight
// flag; the grab releases it when it replies.
void StartGrab(GrabSpec spec, Capture::ScreenReply reply) {
  // A dedicated thread, as content's DesktopCaptureDevice uses: webrtc's
  // X11 capturer keeps an Xlib display that must stay on one thread. On
  // Wayland the portal's GDBus callbacks run on the browser's GLib loop.
  scoped_refptr<base::SingleThreadTaskRunner> runner =
      base::ThreadPool::CreateSingleThreadTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          base::SingleThreadTaskRunnerThreadMode::DEDICATED);
  auto grab = base::MakeRefCounted<ScreenGrab>(std::move(spec),
                                               std::move(reply), runner);
  if (!runner->PostTask(FROM_HERE, base::BindOnce(&ScreenGrab::Start, grab))) {
    grab->FailUnposted();
  }
}

// Wayland, on a blocking worker: restore the consented ScreenCast session
// when a token is held, else take one non-interactive portal screenshot.
void CaptureWayland(std::optional<PixelRect> region,
                    Capture::ScreenReply reply) {
#if defined(WEBRTC_USE_PIPEWIRE)
  if (std::optional<std::string> token = LoadScreenCastRestoreToken()) {
    StartGrab({.region = region,
               .budget = kWaylandBudget,
               .restore_token = std::move(*token)},
              std::move(reply));
    return;
  }
#endif
  OsResult<ScreenCapture> shot = TakePortalScreenshot(region);
  g_capture_in_flight.store(false);
  std::move(reply).Run(std::move(shot));
}

void PostCaptureWayland(std::optional<PixelRect> region,
                        Capture::ScreenReply reply) {
  // A refused post drops the task and the reply bound into it, so keep a
  // second handle on the reply to answer the caller then.
  auto [for_task, for_refusal] = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTask(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE,
           base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
          base::BindOnce(&CaptureWayland, region, std::move(for_task)))) {
    g_capture_in_flight.store(false);
    std::move(for_refusal).Run(base::unexpected(kCaptureUnavailable));
  }
}

class LinuxCaptureImpl final : public Capture {
 public:
  OsAvailability Availability() const override {
    if (InAppSandbox()) {
      return OsAvailability::kUnsupported;
    }
    switch (CurrentDisplaySession()) {
      case DisplaySession::kX11:
      case DisplaySession::kWayland:
        return OsAvailability::kSupported;
      case DisplaySession::kOther:
        return OsAvailability::kUnsupported;
    }
    return OsAvailability::kUnsupported;
  }

  void CaptureScreen(std::optional<int> display,
                     std::string_view region,
                     ScreenReply reply) const override {
    const DisplaySession session = CurrentDisplaySession();
    if (InAppSandbox() || session == DisplaySession::kOther) {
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
    // The ScreenCast stream is the one screen the user chose at consent,
    // and the Screenshot portal returns the whole desktop. Neither can
    // honour a display number; a region still crops either.
    if (session == DisplaySession::kWayland && display) {
      std::move(reply).Run(base::unexpected(kNoDisplaySelection));
      return;
    }
    if (g_capture_in_flight.exchange(true)) {
      std::move(reply).Run(base::unexpected(kCaptureBusy));
      return;
    }
    if (session == DisplaySession::kX11) {
      StartGrab({.display = display, .region = parsed, .budget = kX11Budget},
                std::move(reply));
      return;
    }
    // The token lives in a file; read it off the caller's sequence.
    PostCaptureWayland(parsed, std::move(reply));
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

void RequestScreenCastConsent(ConsentReply reply) {
#if defined(WEBRTC_USE_PIPEWIRE)
  if (InAppSandbox() || CurrentDisplaySession() != DisplaySession::kWayland) {
    std::move(reply).Run(
        base::unexpected(OsFailure{OsError::kUnsupported, {}}));
    return;
  }
  if (g_capture_in_flight.exchange(true)) {
    std::move(reply).Run(base::unexpected(kCaptureBusy));
    return;
  }
  // An empty token asks the portal for its picker, with persist_mode=2.
  StartGrab({.budget = kConsentBudget,
             .restore_token = std::string(),
             .consent = true},
            base::BindOnce(
                [](ConsentReply reply, OsResult<ScreenCapture> result) {
                  if (result.has_value()) {
                    std::move(reply).Run(PermissionGrant::kGranted);
                  } else if (result.error().code == OsError::kUnavailable) {
                    // A closed picker and a failed portal look the same.
                    std::move(reply).Run(PermissionGrant::kMissing);
                  } else {
                    std::move(reply).Run(base::unexpected(result.error()));
                  }
                },
                std::move(reply)));
#else
  std::move(reply).Run(base::unexpected(OsFailure{OsError::kUnsupported, {}}));
#endif
}

}  // namespace magican::os
