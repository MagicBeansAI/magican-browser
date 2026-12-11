// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/scoped_observation.h"
#include "base/task/bind_post_task.h"
#include "chrome/browser/magican/drop_lite/drop_lite_media.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/tts_controller.h"
#include "content/public/browser/tts_platform.h"
#include "content/public/browser/tts_utterance.h"
#include "content/public/browser/web_contents.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"

namespace magican::drop_lite {
namespace {

class SpeechCompletion final : public content::UtteranceEventDelegate {
 public:
  explicit SpeechCompletion(base::OnceCallback<void(bool)> reply);
  ~SpeechCompletion() override;
  base::WeakPtr<SpeechCompletion> GetWeakPtr();

 private:
  void OnTtsEvent(content::TtsUtterance* utterance,
                  content::TtsEventType event_type,
                  int char_index,
                  int length,
                  const std::string& error_message) override;

  base::OnceCallback<void(bool)> reply_;
  base::WeakPtrFactory<SpeechCompletion> weak_factory_{this};
};

SpeechCompletion::SpeechCompletion(base::OnceCallback<void(bool)> reply)
    : reply_(std::move(reply)) {}
SpeechCompletion::~SpeechCompletion() = default;

base::WeakPtr<SpeechCompletion> SpeechCompletion::GetWeakPtr() {
  return weak_factory_.GetWeakPtr();
}

void SpeechCompletion::OnTtsEvent(content::TtsUtterance* utterance,
                                  content::TtsEventType event_type,
                                  int char_index,
                                  int length,
                                  const std::string& error_message) {
  if (reply_ && content::IsFinalTtsEventType(event_type)) {
    std::move(reply_).Run(event_type == content::TTS_EVENT_END);
  }
}

}  // namespace

struct DropLiteDocument::NativeMedia::Platform : public views::WidgetObserver {
  explicit Platform(base::WeakPtr<DropLiteDocument> owner);
  ~Platform() override;

  bool ObserveCurrentWindow();
  void OnTabDetaching(tabs::TabInterface* tab,
                      tabs::TabInterface::DetachReason reason);
  void OnWidgetActivationChanged(views::Widget* widget, bool active) override;
  void OnWidgetDestroying(views::Widget* widget) override;

  base::WeakPtr<DropLiteDocument> owner;
  base::ScopedObservation<views::Widget, views::WidgetObserver> observation{
      this};
  base::CallbackListSubscription tab_detach;
  base::WeakPtr<SpeechCompletion> speech;
  uint64_t generation = 0;
  bool playing = false;
  base::WeakPtrFactory<Platform> weak_factory{this};
};

DropLiteDocument::NativeMedia::Platform::Platform(
    base::WeakPtr<DropLiteDocument> owner)
    : owner(std::move(owner)) {
  if (auto* tab = tabs::TabInterface::MaybeGetFromContents(
          this->owner->web_contents())) {
    tab_detach = tab->RegisterWillDetach(base::BindRepeating(
        &Platform::OnTabDetaching, weak_factory.GetWeakPtr()));
  }
  ObserveCurrentWindow();
  // Let Speech Dispatcher initialize before the person presses Listen.
  content::TtsPlatform::GetInstance();
}
DropLiteDocument::NativeMedia::Platform::~Platform() = default;

bool DropLiteDocument::NativeMedia::Platform::ObserveCurrentWindow() {
  auto* widget = views::Widget::GetWidgetForNativeWindow(
      owner->web_contents()->GetTopLevelNativeWindow());
  if (!widget) {
    return false;
  }
  if (!observation.IsObservingSource(widget)) {
    observation.Reset();
    observation.Observe(widget);
  }
  return true;
}

void DropLiteDocument::NativeMedia::Platform::OnTabDetaching(
    tabs::TabInterface* tab,
    tabs::TabInterface::DetachReason reason) {
  observation.Reset();
  if (owner) {
    owner->Interrupt();
  }
}

void DropLiteDocument::NativeMedia::Platform::OnWidgetActivationChanged(
    views::Widget* widget,
    bool active) {
  if (!active && owner) {
    owner->Interrupt();
  }
}

void DropLiteDocument::NativeMedia::Platform::OnWidgetDestroying(
    views::Widget* widget) {
  observation.Reset();
  if (owner) {
    owner->Interrupt();
  }
}

DropLiteDocument::NativeMedia::NativeMedia(
    base::WeakPtr<DropLiteDocument> owner)
    : platform_(std::make_unique<Platform>(std::move(owner))) {}

DropLiteDocument::NativeMedia::~NativeMedia() {
  Stop();
}

bool DropLiteDocument::NativeMedia::IsWindowActive(
    content::WebContents& contents) {
  auto* tab = tabs::TabInterface::MaybeGetFromContents(&contents);
  auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  return window && window->IsActive();
}

bool DropLiteDocument::NativeMedia::Play(const std::string& text) {
  auto* native = content::TtsPlatform::GetInstance();
  if (!platform_->ObserveCurrentWindow() || !native->PlatformImplSupported() ||
      !native->PlatformImplInitialized()) {
    return false;
  }
  std::vector<content::VoiceData> voices;
  native->GetVoices(&voices);
  if (voices.empty() ||
      !std::ranges::all_of(voices, [](const content::VoiceData& voice) {
        return voice.native && !voice.remote;
      })) {
    return false;
  }

  // A contextless utterance only sees Chromium's platform voices. The
  // controller chooses among those voices using the application locale.
  // This document owns cancellation via tab visibility and window activation.
  auto utterance = content::TtsUtterance::Create();
  utterance->SetText(text);
  utterance->SetShouldClearQueue(false);
  const uint64_t generation = ++platform_->generation;
  auto delegate = std::make_unique<SpeechCompletion>(
      base::BindPostTaskToCurrentDefault(base::BindOnce(
          [](base::WeakPtr<Platform> state, uint64_t generation,
             bool finished) {
            if (state && state->owner && state->generation == generation) {
              state->playing = false;
              state->owner->OnSpeechEnded(finished);
            }
          },
          platform_->weak_factory.GetWeakPtr(), generation)));
  platform_->speech = delegate->GetWeakPtr();
  platform_->playing = true;
  utterance->SetEventDelegate(std::move(delegate));
  content::TtsController::GetInstance()->SpeakOrEnqueue(std::move(utterance));
  return true;
}

bool DropLiteDocument::NativeMedia::IsSpeaking() const {
  return platform_->playing;
}

void DropLiteDocument::NativeMedia::Stop() {
  ++platform_->generation;
  platform_->playing = false;
  if (auto* speech = platform_->speech.get()) {
    platform_->speech.reset();
    content::TtsController::GetInstance()->RemoveUtteranceEventDelegate(speech);
  }
}

}  // namespace magican::drop_lite
