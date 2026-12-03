// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_speech_mac.h"

#import <AppKit/AppKit.h>
#include <IOKit/hidsystem/IOLLEvent.h>

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_util.h"
#include "base/timer/timer.h"
#include "base/uuid.h"
#include "chrome/browser/magican/helpers/drop_speech.h"
#include "chrome/browser/magican/welcome/welcome_constants.h"
#include "chrome/browser/magican/welcome/welcome_window.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/gfx/native_ui_types.h"
#include "url/gurl.h"

namespace magican::welcome {
namespace {

constexpr auto kOptionHold = base::Milliseconds(420);
constexpr unsigned short kLeftOption = 58;
constexpr size_t kMaxTranscriptBytes = 8192;

}  // namespace

struct WelcomeSpeech::State : public content::WebContentsObserver {
  State(content::WebContents* contents, Emit emit)
      : WebContentsObserver(contents), emit(std::move(emit)) {
    const auto weak = weak_factory.GetWeakPtr();
    monitor = [NSEvent
        addLocalMonitorForEventsMatchingMask:NSEventMaskFlagsChanged |
                                             NSEventMaskKeyDown
                                     handler:^NSEvent*(NSEvent* event) {
                                       if (weak) {
                                         weak->OnKey(event);
                                       }
                                       return event;
                                     }];
    resign = [NSNotificationCenter.defaultCenter
        addObserverForName:NSWindowDidResignKeyNotification
                    object:nil
                     queue:nil
                usingBlock:^(NSNotification* notification) {
                  if (weak && notification.object == weak->Window()) {
                    weak->Interrupt();
                  }
                }];
  }

  ~State() override {
    Reset();
    if (monitor) {
      [NSEvent removeMonitor:monitor];
    }
    if (resign) {
      [NSNotificationCenter.defaultCenter removeObserver:resign];
    }
  }

  NSWindow* Window() const {
    return web_contents()
               ? web_contents()->GetTopLevelNativeWindow().GetNativeNSWindow()
               : nil;
  }

  bool Foreground() const {
    if (!web_contents() || !IsPackagedWelcomeWindow(*web_contents()) ||
        web_contents()->GetVisibility() != content::Visibility::VISIBLE ||
        ![NSApp isActive] || ![Window() isKeyWindow]) {
      return false;
    }
    const auto* frame = web_contents()->GetPrimaryMainFrame();
    return frame && frame->IsActive() &&
           (frame->GetLastCommittedURL() == GURL(kWelcomeUrl) ||
            frame->GetLastCommittedURL() == GURL(kWelcomeImportResumeUrl));
  }

  void OnKey(NSEvent* event) {
    if (target_id.empty()) {
      return;
    }
    const NSUInteger flags = event.modifierFlags;
    if (!Foreground() || (event.window && event.window != Window()) ||
        event.type == NSEventTypeKeyDown || event.keyCode != kLeftOption ||
        (flags & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
                  NSEventModifierFlagShift | NX_DEVICERALTKEYMASK))) {
      CancelOption();
      return;
    }
    const bool down = (flags & NX_DEVICELALTKEYMASK) != 0;
    if (down == option_down) {
      return;
    }
    option_down = down;
    if (down) {
      hold.Start(FROM_HERE, kOptionHold,
                 base::BindOnce(&State::OnHold, weak_factory.GetWeakPtr()));
    } else {
      hold.Stop();
      if (std::exchange(option_started, false)) {
        Release();
      }
    }
  }

  void OnHold() {
    if (option_down) {
      option_started = Start();
    }
  }

  void CancelOption() {
    option_down = false;
    hold.Stop();
    if (std::exchange(option_started, false)) {
      Cancel();
    }
  }

  bool Start() {
    if (target_id.empty() || capture || !Foreground()) {
      return false;
    }
    capture_id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    capture = helpers::BeginDropSpeech(base::BindOnce(
        &State::Complete, weak_factory.GetWeakPtr(), capture_id));
    if (!capture) {
      Report("unavailable");
      capture_id.clear();
      return false;
    }
    Report("listening");
    return true;
  }

  void Release() {
    if (!capture || released) {
      return;
    }
    if (!Foreground()) {
      Cancel();
      return;
    }
    released = true;
    option_started = false;
    capture->Release();
    Report("transcribing");
  }

  void Complete(std::string id, std::string transcript) {
    if (id != capture_id || !capture) {
      return;
    }
    if (!Foreground()) {
      Cancel();
      return;
    }
    if (!released || transcript.size() > kMaxTranscriptBytes ||
        !base::IsStringUTF8(transcript)) {
      transcript.clear();
    }
    capture.reset();
    option_started = false;
    Report("finished", base::TrimWhitespaceASCII(transcript, base::TRIM_ALL));
    capture_id.clear();
    released = false;
  }

  void Cancel() {
    if (!capture) {
      return;
    }
    capture->Cancel();
    capture.reset();
    option_started = false;
    released = false;
    Report("cancelled");
    capture_id.clear();
  }

  void Report(std::string_view phase, std::string_view transcript = {}) {
    if (target_id.empty()) {
      return;
    }
    auto event = base::DictValue()
                     .Set("targetId", target_id)
                     .Set("captureId", capture_id)
                     .Set("phase", phase);
    if (!transcript.empty()) {
      event.Set("transcript", transcript);
    }
    emit.Run(std::move(event));
  }

  void Interrupt() {
    CancelOption();
    Cancel();
  }

  void Reset() {
    target_id.clear();
    Interrupt();
  }

  void PrimaryPageChanged(content::Page&) override { Reset(); }
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override {
    Reset();
  }
  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility != content::Visibility::VISIBLE) {
      Interrupt();
    }
  }
  void OnWebContentsLostFocus(content::RenderWidgetHost*) override {
    Interrupt();
  }
  void WebContentsDestroyed() override { Reset(); }

  const Emit emit;
  id __strong monitor = nil;
  id __strong resign = nil;
  base::OneShotTimer hold;
  std::string target_id;
  std::string capture_id;
  scoped_refptr<helpers::DropSpeechCapture> capture;
  bool option_down = false;
  bool option_started = false;
  bool released = false;
  base::WeakPtrFactory<State> weak_factory{this};
};

WelcomeSpeech::WelcomeSpeech(content::WebContents* contents, Emit emit)
    : state_(std::make_unique<State>(contents, std::move(emit))) {}

WelcomeSpeech::~WelcomeSpeech() = default;

void WelcomeSpeech::Attach(std::string target_id) {
  if (state_->target_id != target_id) {
    state_->Reset();
    state_->target_id = std::move(target_id);
  }
}

void WelcomeSpeech::Detach(std::string_view target_id) {
  if (state_->target_id == target_id) {
    state_->Reset();
  }
}

bool WelcomeSpeech::Start(std::string_view target_id) {
  return state_->target_id == target_id && state_->Start();
}

void WelcomeSpeech::Release(std::string_view target_id,
                            std::string_view capture_id) {
  if (state_->target_id == target_id && state_->capture_id == capture_id) {
    state_->Release();
  }
}

void WelcomeSpeech::Cancel(std::string_view target_id,
                           std::string_view capture_id) {
  if (state_->target_id == target_id && state_->capture_id == capture_id) {
    state_->Cancel();
  }
}

}  // namespace magican::welcome
