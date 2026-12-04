// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/drop_lite/drop_lite_document.h"

#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>
#include <IOKit/hidsystem/IOLLEvent.h>

#include <utility>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/helpers/drop_speech.h"
#include "chrome/browser/magican/thread_binding/binding_capture.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "ui/gfx/native_ui_types.h"
#include "url/origin.h"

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

constexpr size_t kMaxEvents = 8;
constexpr size_t kMaxText = 8192;
constexpr size_t kMaxListenItems = 8;
constexpr auto kListenTimeout = base::Minutes(5);
constexpr auto kOptionHold = base::Milliseconds(420);
constexpr unsigned short kLeftOption = 58;

base::RepeatingCallbackList<void(content::WebContents*)>& Changes() {
  static base::NoDestructor<
      base::RepeatingCallbackList<void(content::WebContents*)>>
      changes;
  return *changes;
}

base::DictValue Accepted() {
  return base::DictValue().Set("ok", true);
}

base::DictValue Refused() {
  return base::DictValue()
      .Set("ok", false)
      .Set("error", "Lite is unavailable for this action");
}

bool ValidText(std::string_view text, size_t limit) {
  return !text.empty() && text.size() <= limit && base::IsStringUTF8(text);
}

}  // namespace

struct DropLiteDocument::NativeMedia {
  explicit NativeMedia(base::WeakPtr<DropLiteDocument> owner) {
    monitor = [NSEvent
        addLocalMonitorForEventsMatchingMask:NSEventMaskFlagsChanged |
                                             NSEventMaskKeyDown
                                     handler:^NSEvent*(NSEvent* event) {
                                       if (owner) {
                                         owner->media_->OnKey(*owner, event);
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

  ~NativeMedia() {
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
                         doc->media_->option_started = !!doc->capture_;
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
  std::deque<std::string> speech_queue;
  base::OneShotTimer listen_deadline;
  base::OneShotTimer hold;
  bool option_down = false;
  bool option_started = false;
};

DOCUMENT_USER_DATA_KEY_IMPL(DropLiteDocument);

DropLiteDocument::DropLiteDocument(content::RenderFrameHost* frame)
    : DocumentUserData(frame),
      WebContentsObserver(content::WebContents::FromRenderFrameHost(frame)) {
  no_ai_subscription_ = ObserveNoAiTabChanges(base::BindRepeating(
      [](DropLiteDocument* doc, base::WeakPtr<content::WebContents> changed) {
        if (changed && changed.get() == doc->web_contents() && doc->active_) {
          if (NoAiTab(changed.get())) {
            doc->Interrupt();
          }
          doc->Notify();
        }
      },
      base::Unretained(this)));
}

DropLiteDocument::~DropLiteDocument() {
  Disconnect();
}

bool DropLiteDocument::IsCandidate(content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  if (!contents || contents->GetPrimaryMainFrame() != &frame ||
      !frame.IsActive() || !frame.IsRenderFrameLive() || !profile ||
      !profile->IsRegularProfile() || profile->IsOffTheRecord()) {
    return false;
  }
  const auto& url = frame.GetLastCommittedURL();
  const auto path = url.path();
  const auto origin = chrome::ResolveMagicanUiOrigin(
      base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(
          switches::kMagicanUiOrigin));
  return !url.has_username() && !url.has_password() &&
         (path == "/home" || path == "/home/" || path == "/feed" ||
          path == "/feed/") &&
         frame.GetLastCommittedOrigin().IsSameOriginWith(origin) &&
         frame.GetLastCommittedOrigin().IsSameOriginWith(url);
}

DropLiteDocument* DropLiteDocument::ActiveFor(content::WebContents* contents) {
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame) {
    return nullptr;
  }
  auto* doc = GetForCurrentDocument(frame);
  return doc && doc->Current() ? doc : nullptr;
}

base::CallbackListSubscription DropLiteDocument::Observe(
    base::RepeatingCallback<void(content::WebContents*)> changed) {
  return Changes().Add(std::move(changed));
}

base::WeakPtr<DropLiteDocument> DropLiteDocument::GetWeakPtr() {
  return weak_factory_.GetWeakPtr();
}

bool DropLiteDocument::Current() const {
  return active_ && web_contents() && !NoAiTab(web_contents()) &&
         IsCandidate(render_frame_host());
}

bool DropLiteDocument::Foreground() const {
  if (!Current() ||
      web_contents()->GetVisibility() != content::Visibility::VISIBLE) {
    return false;
  }
  const auto* tab = tabs::TabInterface::MaybeGetFromContents(web_contents());
  if (!tab || tab->GetContents() != web_contents() || !tab->IsActivated()) {
    return false;
  }
  NSWindow* window =
      web_contents()->GetTopLevelNativeWindow().GetNativeNSWindow();
  return window && window == NSApp.keyWindow;
}

void DropLiteDocument::Notify() {
  if (web_contents()) {
    Changes().Notify(web_contents());
  }
}

void DropLiteDocument::SetActive(bool active) {
  if (active == active_) {
    return;
  }
  if (!active) {
    Disconnect();
    return;
  }
  active_ = true;
  if (auto* tab = tabs::TabInterface::MaybeGetFromContents(web_contents())) {
    tab_deactivation_subscription_ =
        tab->RegisterWillDeactivate(base::BindRepeating(
            &DropLiteDocument::OnTabDeactivating, GetWeakPtr()));
  }
  media_ = std::make_unique<NativeMedia>(GetWeakPtr());
  Notify();
}

void DropLiteDocument::Disconnect() {
  const bool was_active = std::exchange(active_, false);
  tab_deactivation_subscription_ = {};
  Interrupt();
  events_.clear();
  if (pending_) {
    std::move(pending_).Run(Refused());
  }
  card_id_.clear();
  frame_caption_.clear();
  media_.reset();
  if (was_active) {
    Notify();
  }
}

void DropLiteDocument::PrimaryPageChanged(content::Page& page) {
  if (!Current()) {
    Disconnect();
  }
}

void DropLiteDocument::DidFinishNavigation(
    content::NavigationHandle* navigation) {
  if (navigation->HasCommitted() && navigation->IsInPrimaryMainFrame() &&
      active_ && !IsCandidate(render_frame_host())) {
    Disconnect();
  }
}

void DropLiteDocument::OnVisibilityChanged(content::Visibility visibility) {
  if (visibility != content::Visibility::VISIBLE) {
    Interrupt();
  }
}

void DropLiteDocument::OnTabDeactivating(tabs::TabInterface* tab) {
  Interrupt();
}

bool DropLiteDocument::Emit(std::string_view name, base::DictValue payload) {
  if (!active_ || !web_contents() || !IsCandidate(render_frame_host()) ||
      events_.size() >= kMaxEvents) {
    return false;
  }
  auto event =
      base::DictValue().Set("type", name).Set("payload", std::move(payload));
  if (pending_) {
    std::move(pending_).Run(Accepted().Set("event", std::move(event)));
  } else {
    events_.push_back(std::move(event));
  }
  return true;
}

void DropLiteDocument::RequestEvent(Reply reply) {
  if (pending_) {
    std::move(reply).Run(Refused());
    return;
  }
  // A terminal listen emit can fail once the eight slots are full. The call
  // id is already cleared, so the next read has to deliver that loss before
  // this reply parks on an empty queue.
  if (events_.empty()) {
    FlushLostListen();
  }
  if (!events_.empty()) {
    auto event = std::move(events_.front());
    events_.pop_front();
    std::move(reply).Run(Accepted().Set("event", std::move(event)));
    // The pop opened a slot. A loss that could not be queued rides the next read.
    FlushLostListen();
    return;
  }
  pending_ = std::move(reply);
}

void DropLiteDocument::RequestPageSnapshot(Reply reply) {
  content::WebContents* home =
      content::WebContents::FromRenderFrameHost(&render_frame_host());
  auto* tab = home ? tabs::TabInterface::MaybeGetFromContents(home) : nullptr;
  auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  auto* active = window ? window->GetActiveTabInterface() : nullptr;
  content::WebContents* contents = active ? active->GetContents() : nullptr;
  if (!contents) {
    std::move(reply).Run(Accepted());
    return;
  }
  // CanCaptureThreadBinding refuses No-AI, the Magician UI, and the other
  // existing gates. The Home tab itself therefore comes back empty.
  magican::CaptureBindingForAction(
      *contents,
      base::BindOnce(
          [](base::WeakPtr<DropLiteDocument> weak, Reply reply,
             std::unique_ptr<magican::ThreadBindingCapture> capture) {
            if (!weak) {
              std::move(reply).Run(Refused());
              return;
            }
            const auto* snapshot = capture ? capture->snapshot() : nullptr;
            if (!snapshot || snapshot->url.empty()) {
              std::move(reply).Run(Accepted());
              return;
            }
            // No purpose. The Lite page asks before it attaches this snapshot.
            base::DictValue fields;
            fields.Set("url", snapshot->url);
            fields.Set("windowTitle", snapshot->window_title);
            fields.Set("tabId", static_cast<int>(snapshot->tab_id));
            fields.Set("hasSelection", snapshot->context_text.has_value());
            fields.Set("selectedTextLength",
                       static_cast<int>(snapshot->selected_text_length));
            if (snapshot->context_text) {
              fields.Set("contextText", *snapshot->context_text);
            }
            if (snapshot->frame_url) {
              fields.Set("frameUrl", *snapshot->frame_url);
            }
            std::move(reply).Run(Accepted().Set("snapshot", std::move(fields)));
          },
          weak_factory_.GetWeakPtr(), std::move(reply)));
}

void DropLiteDocument::Invoke(std::string_view method,
                              const base::DictValue& args,
                              Reply reply) {
  if (IsCandidate(render_frame_host()) && method == "dropLite.pageSnapshot" &&
      args.empty()) {
    RequestPageSnapshot(std::move(reply));
    return;
  }
  if (IsCandidate(render_frame_host()) && method == "dropLite.setActive" &&
      args.size() == 1) {
    if (auto active = args.FindBool("active")) {
      SetActive(*active);
      std::move(reply).Run(Accepted());
      return;
    }
  }
  if (active_ && IsCandidate(render_frame_host()) &&
      method == "dropLite.nextEvent" && args.empty()) {
    RequestEvent(std::move(reply));
    return;
  }
  if (Current()) {
    if (method == "dropLite.stopSpeaking" && args.empty()) {
      StopSpeaking();
      std::move(reply).Run(Accepted());
      return;
    }
    if (method == "dropLite.frame.set" && SetFrame(args)) {
      std::move(reply).Run(Accepted());
      return;
    }
    if (method == "dropLite.spokenClaim" && SetSpokenClaim(args)) {
      std::move(reply).Run(Accepted());
      return;
    }
    if (method == "dropLite.speak") {
      const auto outcome = Speak(args);
      if (outcome == SpeakOutcome::kRefused) {
        std::move(reply).Run(Refused());
        return;
      }
      auto accepted = Accepted();
      if (outcome == SpeakOutcome::kDropped) {
        accepted.Set("dropped", true);
      }
      std::move(reply).Run(std::move(accepted));
      return;
    }
  }
  std::move(reply).Run(Refused());
}

bool DropLiteDocument::SetFrame(const base::DictValue& args) {
  const auto* id = args.Find("cardId");
  const auto* chrome = args.Find("chrome");
  if (args.size() != 2 || !id || !chrome) {
    return false;
  }
  std::string card_id;
  std::u16string caption;
  if (!id->is_none() || !chrome->is_none()) {
    if (!id->is_string() || !ValidText(id->GetString(), 256) ||
        !chrome->is_dict()) {
      return false;
    }
    const auto& fields = chrome->GetDict();
    const auto* title = fields.FindString("title");
    const auto* byline = fields.FindString("byline");
    const auto position = fields.FindInt("position");
    const auto total = fields.FindInt("total");
    if (!title || !ValidText(*title, 256) ||
        (byline && !ValidText(*byline, 128)) ||
        position.has_value() != total.has_value() ||
        (position &&
         (*position < 1 || *position > *total || *total > 100000)) ||
        fields.size() != 1u + (byline ? 1u : 0u) + (position ? 2u : 0u)) {
      return false;
    }
    card_id = id->GetString();
    caption = base::UTF8ToUTF16(*title);
    if (byline) {
      caption += u" · " + base::UTF8ToUTF16(*byline);
    }
    if (position) {
      caption += u" · " + base::NumberToString16(*position) + u"/" +
                 base::NumberToString16(*total);
    }
  }
  if (card_id_ != card_id) {
    InterruptSpeech();
  }
  card_id_ = std::move(card_id);
  if (frame_caption_ != caption) {
    frame_caption_ = std::move(caption);
    Notify();
  }
  return true;
}

bool DropLiteDocument::Submit(std::string text) {
  text = std::string(base::TrimWhitespaceASCII(text, base::TRIM_ALL));
  return Foreground() && ValidText(text, kMaxText) &&
         Emit("omnibar.submit", base::DictValue().Set("text", std::move(text)));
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

void DropLiteDocument::StartCapture() {
  if (!Foreground() || capture_) {
    return;
  }
  StopSpeaking();
  released_ = false;
  last_capture_id_ = base::NumberToString(++capture_generation_);
  capture_claim_ = spoken_claim_;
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
}

base::DictValue DropLiteDocument::CapturePayload() const {
  auto payload = base::DictValue().Set("captureId", last_capture_id_);
  payload.Set("cardId",
              card_id_.empty() ? base::Value() : base::Value(card_id_));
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
  capture_claim_.reset();
  transcript =
      std::string(base::TrimWhitespaceASCII(transcript, base::TRIM_ALL));
  if (released && ValidText(transcript, kMaxText)) {
    payload.Set("transcript", std::move(transcript));
  }
  Emit("talk.release", std::move(payload));
  Notify();
}

DropLiteDocument::SpeakOutcome DropLiteDocument::Speak(
    const base::DictValue& args) {
  if (!Foreground() || capture_ || media_->utterance) {
    return SpeakOutcome::kRefused;
  }
  const auto* text = args.FindString("text");
  const auto* call_id = args.FindString("callId");
  const auto* follow_up = args.FindList("followUp");
  const std::string origin =
      call_id
          ? std::string(base::TrimWhitespaceASCII(*call_id, base::TRIM_ALL))
          : std::string();
  if (!text || !ValidText(origin, 128) ||
      args.size() != (follow_up ? 3u : 2u) ||
      (follow_up && follow_up->size() >= kMaxListenItems)) {
    return SpeakOutcome::kRefused;
  }
  std::deque<std::string> queue;
  auto append = [&queue](std::string_view line) {
    line = base::TrimWhitespaceASCII(line, base::TRIM_ALL);
    if (!ValidText(line, kMaxText)) {
      return false;
    }
    queue.emplace_back(line);
    return true;
  };
  if (!append(*text)) {
    return SpeakOutcome::kRefused;
  }
  if (follow_up) {
    for (const auto& line : *follow_up) {
      if (!line.is_string() || !append(line.GetString())) {
        return SpeakOutcome::kRefused;
      }
    }
  }
  if (!render_frame_host().ConsumeTransientUserActivation()) {
    return SpeakOutcome::kRefused;
  }
  if (!media_->synthesizer) {
    media_->synthesizer = [[AVSpeechSynthesizer alloc] init];
    media_->delegate = [[MagicanDropSpeechDelegate alloc] init];
    media_->delegate->completion =
        base::BindPostTaskToCurrentDefault(base::BindRepeating(
            [](base::WeakPtr<DropLiteDocument> doc,
               AVSpeechUtterance* utterance, bool finished) {
              if (doc && doc->media_ && doc->media_->utterance == utterance) {
                doc->OnSpeechEnded(finished);
              }
            },
            GetWeakPtr()));
    media_->synthesizer.delegate = media_->delegate;
  }
  media_->speech_queue = std::move(queue);
  speech_call_id_ = origin;
  if (!PlayNextUtterance()) {
    media_->speech_queue.clear();
    EmitListen("unavailable");
    speech_call_id_.clear();
    return SpeakOutcome::kRefused;
  }
  media_->listen_deadline.Start(
      FROM_HERE, kListenTimeout,
      base::BindOnce(&DropLiteDocument::StopSpeaking, GetWeakPtr()));
  const bool queued = EmitListen("speaking");
  return queued ? SpeakOutcome::kAccepted : SpeakOutcome::kDropped;
}

bool DropLiteDocument::PlayNextUtterance() {
  if (!media_->synthesizer || media_->speech_queue.empty() || !Foreground()) {
    return false;
  }
  media_->utterance = [AVSpeechUtterance
      speechUtteranceWithString:base::SysUTF8ToNSString(
                                    media_->speech_queue.front())];
  if (!media_->utterance) {
    return false;
  }
  media_->speech_queue.pop_front();
  [media_->synthesizer speakUtterance:media_->utterance];
  return true;
}

void DropLiteDocument::StopSpeaking() {
  if (!media_) {
    return;
  }
  const bool was_playing =
      media_->listen_deadline.IsRunning() || media_->utterance;
  media_->listen_deadline.Stop();
  media_->speech_queue.clear();
  if (media_->utterance) {
    media_->utterance = nil;
    [media_->synthesizer stopSpeakingAtBoundary:AVSpeechBoundaryImmediate];
  }
  if (was_playing) {
    EmitListen("idle");
    speech_call_id_.clear();
  }
}

void DropLiteDocument::OnSpeechEnded(bool finished) {
  media_->utterance = nil;
  if (!finished || !Foreground()) {
    StopSpeaking();
    return;
  }
  if (!media_->speech_queue.empty()) {
    if (!PlayNextUtterance()) {
      StopSpeaking();
    }
    return;
  }
  media_->listen_deadline.Stop();
  EmitListen("finished");
  speech_call_id_.clear();
}

bool DropLiteDocument::SetSpokenClaim(const base::DictValue& args) {
  const auto* request = args.Find("requestId");
  if (!request) {
    return false;
  }
  if (request->is_none()) {
    if (args.size() != 1) {
      return false;
    }
    spoken_claim_.reset();
    return true;
  }
  const auto* principal = args.FindString("principal");
  const auto* workspace = args.FindString("workspace");
  if (!request->is_string() || !principal || !workspace || args.size() != 3 ||
      !ValidText(request->GetString(), 256) || !ValidText(*principal, 256) ||
      !ValidText(*workspace, 256)) {
    return false;
  }
  spoken_claim_ = SpokenClaim{request->GetString(), *principal, *workspace};
  return true;
}

bool DropLiteDocument::EmitListen(const char* state) {
  if (!state || speech_call_id_.empty()) {
    return false;
  }
  auto payload =
      base::DictValue().Set("state", state).Set("callId", speech_call_id_);
  if (!lost_listen_calls_.empty()) {
    base::ListValue lost;
    for (const auto& id : lost_listen_calls_) {
      lost.Append(id);
    }
    payload.Set("lostCallIds", std::move(lost));
  }
  if (!Emit("listen.state", std::move(payload))) {
    RememberLost(speech_call_id_);
    return false;
  }
  lost_listen_calls_.clear();
  return true;
}

void DropLiteDocument::RememberLost(const std::string& call_id) {
  if (call_id.empty()) {
    return;
  }
  for (const auto& id : lost_listen_calls_) {
    if (id == call_id) {
      return;
    }
  }
  lost_listen_calls_.push_back(call_id);
  while (lost_listen_calls_.size() > kMaxEvents) {
    lost_listen_calls_.pop_front();
  }
}

void DropLiteDocument::RememberDiscardedListen() {
  for (const auto& event : events_) {
    const auto* type = event.FindString("type");
    if (!type || *type != "listen.state") {
      continue;
    }
    const auto* payload = event.FindDict("payload");
    if (!payload) {
      continue;
    }
    if (const auto* call_id = payload->FindString("callId")) {
      RememberLost(*call_id);
    }
    const auto* lost = payload->FindList("lostCallIds");
    if (!lost) {
      continue;
    }
    for (const auto& id : *lost) {
      if (id.is_string()) {
        RememberLost(id.GetString());
      }
    }
  }
}

void DropLiteDocument::FlushLostListen() {
  if (lost_listen_calls_.empty() || !speech_call_id_.empty()) {
    return;
  }
  speech_call_id_ = lost_listen_calls_.back();
  EmitListen("idle");
  speech_call_id_.clear();
}

void DropLiteDocument::Interrupt() {
  RememberDiscardedListen();
  events_.clear();
  InterruptSpeech();
}

void DropLiteDocument::InterruptSpeech() {
  RememberDiscardedListen();
  std::erase_if(events_, [](const auto& event) {
    const auto* type = event.FindString("type");
    return !type || *type != "omnibar.submit";
  });
  if (media_) {
    media_->hold.Stop();
    media_->option_down = false;
    media_->option_started = false;
  }
  CancelCapture();
  StopSpeaking();
  FlushLostListen();
}

}  // namespace magican::drop_lite
