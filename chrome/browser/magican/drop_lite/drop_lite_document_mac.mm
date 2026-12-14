// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>
#include <IOKit/hidsystem/IOLLEvent.h>

#include <utility>

#include "base/functional/bind.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "chrome/browser/magican/drop_lite/drop_lite_media.h"
#include "chrome/browser/magican/helpers/drop_speech.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "ui/gfx/native_ui_types.h"

@interface MagicanDropSpeechDelegate : NSObject <AVSpeechSynthesizerDelegate> {
 @public
  base::RepeatingCallback<void(AVSpeechUtterance*, bool)> completion;
}
@end

@implementation MagicanDropSpeechDelegate
- (void)speechSynthesizer:(AVSpeechSynthesizer*)synthesizer
    didFinishSpeechUtterance:(AVSpeechUtterance*)utterance {
  completion.Run(utterance, true);
}
- (void)speechSynthesizer:(AVSpeechSynthesizer*)synthesizer
    didCancelSpeechUtterance:(AVSpeechUtterance*)utterance {
  completion.Run(utterance, false);
}
@end

namespace magican::drop_lite {
namespace {

constexpr size_t kMaxText = 8192;
constexpr auto kOptionHold = base::Milliseconds(420);
constexpr unsigned short kLeftOption = 58;

}  // namespace

struct DropLiteDocument::NativeMedia::Platform {
  explicit Platform(base::WeakPtr<DropLiteDocument> owner) {
    monitor = [NSEvent
        addLocalMonitorForEventsMatchingMask:NSEventMaskFlagsChanged |
                                             NSEventMaskKeyDown
                                     handler:^NSEvent*(NSEvent* event) {
                                       if (owner) {
                                         owner->media_->platform_->OnKey(*owner,
                                                                         event);
                                       }
                                       return event;
                                     }];
    resign = [NSNotificationCenter.defaultCenter
        addObserverForName:NSWindowDidResignKeyNotification
                    object:nil
                     queue:nil
                usingBlock:^(NSNotification* notification) {
                  if (owner && owner->web_contents() &&
                      notification.object == owner->web_contents()
                                                 ->GetTopLevelNativeWindow()
                                                 .GetNativeNSWindow()) {
                    owner->Interrupt();
                  }
                }];
  }

  ~Platform() {
    if (monitor) {
      [NSEvent removeMonitor:monitor];
    }
    if (resign) {
      [NSNotificationCenter.defaultCenter removeObserver:resign];
    }
    synthesizer.delegate = nil;
    [synthesizer stopSpeakingAtBoundary:AVSpeechBoundaryImmediate];
  }

  void OnKey(DropLiteDocument& owner, NSEvent* event) {
    const NSUInteger modifiers = event.modifierFlags;
    if (!owner.Foreground() || event.type == NSEventTypeKeyDown ||
        event.keyCode != kLeftOption ||
        (modifiers & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
                      NSEventModifierFlagShift | NX_DEVICERALTKEYMASK))) {
      if (option_down) {
        option_down = false;
        hold.Stop();
        if (std::exchange(option_started, false)) {
          owner.CancelCapture();
        }
      }
      return;
    }
    const bool down = (modifiers & NX_DEVICELALTKEYMASK) != 0;
    if (down == option_down) {
      return;
    }
    option_down = down;
    if (down) {
      hold.Start(FROM_HERE, kOptionHold,
                 base::BindOnce(
                     [](base::WeakPtr<DropLiteDocument> doc) {
                       if (doc && doc->Foreground() && !doc->capture_) {
                         doc->StartCapture();
                         doc->media_->platform_->option_started =
                             !!doc->capture_;
                       }
                     },
                     owner.GetWeakPtr()));
    } else {
      hold.Stop();
      if (std::exchange(option_started, false)) {
        owner.ReleaseCapture();
      }
    }
  }

  id __strong monitor = nil;
  id __strong resign = nil;
  AVSpeechSynthesizer* __strong synthesizer = nil;
  MagicanDropSpeechDelegate* __strong delegate = nil;
  AVSpeechUtterance* __strong utterance = nil;
  base::OneShotTimer hold;
  bool option_down = false;
  bool option_started = false;
};

DropLiteDocument::NativeMedia::NativeMedia(
    base::WeakPtr<DropLiteDocument> owner)
    : platform_(std::make_unique<Platform>(owner)), owner_(std::move(owner)) {}

DropLiteDocument::NativeMedia::~NativeMedia() = default;

bool DropLiteDocument::NativeMedia::IsWindowActive(
    content::WebContents& contents) {
  NSWindow* window = contents.GetTopLevelNativeWindow().GetNativeNSWindow();
  return window && window == NSApp.keyWindow;
}

bool DropLiteDocument::NativeMedia::Play(const std::string& text) {
  auto& state = *platform_;
  if (!state.synthesizer) {
    state.synthesizer = [[AVSpeechSynthesizer alloc] init];
    state.delegate = [[MagicanDropSpeechDelegate alloc] init];
    state.delegate->completion =
        base::BindPostTaskToCurrentDefault(base::BindRepeating(
            [](base::WeakPtr<DropLiteDocument> doc,
               AVSpeechUtterance* utterance, bool finished) {
              if (doc && doc->media_ &&
                  doc->media_->platform_->utterance == utterance) {
                doc->media_->platform_->utterance = nil;
                doc->OnSpeechEnded(finished);
              }
            },
            owner_));
    state.synthesizer.delegate = state.delegate;
  }
  state.utterance = [AVSpeechUtterance
      speechUtteranceWithString:base::SysUTF8ToNSString(text)];
  if (!state.utterance) {
    return false;
  }
  [state.synthesizer speakUtterance:state.utterance];
  return true;
}

bool DropLiteDocument::NativeMedia::IsSpeaking() const {
  return platform_->utterance != nil;
}

void DropLiteDocument::NativeMedia::Stop() {
  if (IsSpeaking()) {
    platform_->utterance = nil;
    [platform_->synthesizer stopSpeakingAtBoundary:AVSpeechBoundaryImmediate];
  }
}

void DropLiteDocument::NativeMedia::ResetCaptureGesture() {
  platform_->hold.Stop();
  platform_->option_down = false;
  platform_->option_started = false;
}

bool DropLiteDocument::ComposerMicMounted() const {
  return composer_mic_floor_.AsRenderFrameHostIfValid() != nullptr;
}

void DropLiteDocument::SetComposerMicMounted(content::RenderFrameHost& floor,
                                            bool mounted) {
  auto* current = composer_mic_floor_.AsRenderFrameHostIfValid();
  if (mounted && current != &floor) {
    composer_mic_floor_ = floor.GetWeakDocumentPtr();
    Notify();
  } else if (!mounted && current == &floor) {
    composer_mic_floor_ = {};
    Notify();
  }
}

void DropLiteDocument::ToggleMicrophone() {
  if (!Foreground()) {
    return;
  }
  if (capture_) {
    ReleaseCapture();
  } else {
    StartCapture();
  }
}

std::optional<startup::WindowScopeAuthority>
DropLiteDocument::CurrentCaptureScope() const {
  const auto* tab = tabs::TabInterface::MaybeGetFromContents(web_contents());
  const auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  return window ? startup::LiveWindowScope(*window) : std::nullopt;
}

void DropLiteDocument::StartCapture() {
  if (!Foreground() || capture_) {
    return;
  }
  if (pending_floor_release_) {
    // The previous dictated ask is still with the floor bar. A new hold
    // would strand its release (the page retires a stale capture id), so
    // the press waits for that decision instead of competing with it.
    return;
  }
  StopSpeaking();
  released_ = false;
  last_capture_id_ = base::NumberToString(++capture_generation_);
  capture_claim_ = spoken_claim_;
  capture_card_id_ = card_id_;
  capture_scope_ = CurrentCaptureScope();
  capture_ = helpers::BeginDropSpeech(base::BindOnce(
      &DropLiteDocument::FinishCapture, GetWeakPtr(), capture_generation_));
  if (!capture_) {
    CancelCapture();
    return;
  }
  if (!Emit("talk.hold", CapturePayload())) {
    CancelCapture();
    return;
  }
  Notify();
}

void DropLiteDocument::ReleaseCapture() {
  if (capture_ && !std::exchange(released_, true)) {
    if (Foreground()) {
      capture_->Release();
      Notify();
    } else {
      CancelCapture();
    }
  }
}

void DropLiteDocument::CancelCapture() {
  if (capture_) {
    capture_->Cancel();
    capture_.reset();
    released_ = false;
    Notify();
  }
  if (!last_capture_id_.empty()) {
    auto payload = CapturePayload();
    last_capture_id_.clear();
    capture_claim_.reset();
    Emit("talk.release", std::move(payload));
  } else {
    capture_claim_.reset();
  }
  capture_scope_.reset();
  capture_card_id_.clear();
}

base::DictValue DropLiteDocument::CapturePayload() const {
  // The release must carry the capture-time card so it matches the hold even
  // if the focused card changed mid-hold; liteBridge routes on that identity.
  auto payload = base::DictValue().Set("captureId", last_capture_id_);
  payload.Set("cardId", capture_card_id_.empty() ? base::Value()
                                                 : base::Value(capture_card_id_));
  if (capture_claim_) {
    payload.Set("requestId", capture_claim_->request_id);
    payload.Set("principal", capture_claim_->principal);
    payload.Set("workspace", capture_claim_->workspace);
  }
  return payload;
}

void DropLiteDocument::FinishCapture(uint64_t generation,
                                     std::string transcript) {
  if (generation != capture_generation_ || !capture_) {
    return;
  }
  if (!Foreground()) {
    InterruptSpeech();
    return;
  }
  capture_.reset();
  const bool released = std::exchange(released_, false);
  auto payload = CapturePayload();
  // A card- or request-bound hold keeps its existing scoped release: the
  // Lite page routes it to the card reply or the frozen spoken-yes
  // decision, which re-checks the frozen claim against the live scope.
  // Binding is decided from the card snapshotted at StartCapture, so a card
  // change mid-hold cannot turn a card-bound hold into a floor draft.
  // Only an unbound, standalone dictated ask goes to the floor bar.
  const bool standalone = capture_card_id_.empty() && !capture_claim_;
  capture_claim_.reset();
  transcript =
      std::string(base::TrimWhitespaceASCII(transcript, base::TRIM_ALL));
  const bool speakable = released && !transcript.empty() &&
                         transcript.size() <= kMaxText &&
                         base::IsStringUTF8(transcript);
  // A dictated ask first goes to the window's floor bar, exactly like a
  // typed draft hand-off (AU3.first-days.8): the bar applies it as a Do
  // draft under the same lease and custody and acknowledges before the
  // release fires. Only a refusal, an absent bar, an unregistered offer,
  // or a scope authority change during the hold falls through to the Lite
  // intake below, so the transcript is never dropped.
  if (speakable && standalone &&
      OfferFloorDraft(payload.Clone(), transcript, capture_scope_)) {
    capture_scope_.reset();
    capture_card_id_.clear();
    Notify();
    return;
  }
  capture_scope_.reset();
  capture_card_id_.clear();
  if (speakable) {
    payload.Set("transcript", std::move(transcript));
  }
  Emit("talk.release", std::move(payload));
  Notify();
}

}  // namespace magican::drop_lite
