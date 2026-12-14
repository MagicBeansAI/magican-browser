// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/drop_lite/drop_lite_document.h"

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/drop_lite/drop_lite_media.h"
#include "chrome/browser/magican/thread_binding/binding_capture.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "url/origin.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/helpers/drop_speech.h"
#include "chrome/browser/magican/menus/magican_menu_observer.h"
#include "content/public/browser/render_widget_host_view.h"
#endif

namespace magican::drop_lite {
namespace {

constexpr size_t kMaxEvents = 8;
constexpr size_t kMaxText = 8192;
constexpr size_t kMaxListenItems = 8;
constexpr auto kListenTimeout = base::Minutes(5);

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

#if BUILDFLAG(IS_MAC)
DictatedDraftOffer& DictatedOffer() {
  static base::NoDestructor<DictatedDraftOffer> offer;
  return *offer;
}
#endif

}  // namespace

DOCUMENT_USER_DATA_KEY_IMPL(DropLiteDocument);

#if BUILDFLAG(IS_MAC)
void SetDictatedDraftOffer(DictatedDraftOffer offer) {
  DictatedOffer() = std::move(offer);
}
#endif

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

bool DropLiteDocument::IsTrustedDocument(content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  if (!contents || contents->GetPrimaryMainFrame() != &frame ||
      !frame.IsActive() || !frame.IsRenderFrameLive() || !profile ||
      !profile->IsRegularProfile() || profile->IsOffTheRecord()) {
    return false;
  }
  const auto& url = frame.GetLastCommittedURL();
  const auto origin = chrome::GetMagicanUiOrigin();
  return !url.has_username() && !url.has_password() &&
         frame.GetLastCommittedOrigin().IsSameOriginWith(origin) &&
         frame.GetLastCommittedOrigin().IsSameOriginWith(url);
}

bool DropLiteDocument::IsCandidate(content::RenderFrameHost& frame) {
  const auto path = frame.GetLastCommittedURL().path();
  return (path == "/home" || path == "/home/" || path == "/feed" ||
          path == "/feed/") &&
         IsTrustedDocument(frame);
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
  return NativeMedia::IsWindowActive(*web_contents());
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
#if BUILDFLAG(IS_MAC)
  composer_mic_floor_ = {};
#endif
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
    // The pop opened a slot. A loss that could not be queued rides the next
    // read.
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
#if BUILDFLAG(IS_MAC)
  if (IsCandidate(render_frame_host()) && method == "dropLite.claimPageDropOrigin" &&
      args.size() == 1) {
    const auto* id = args.FindString("captureId");
    auto* contents = web_contents();
    auto* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
    auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
    auto* view = contents ? contents->GetRenderWidgetHostView() : nullptr;
    if (!id || id->empty() || id->size() > 128 || !window || !view ||
        !tab->IsActivated() || contents->GetVisibility() != content::Visibility::VISIBLE ||
        !NativeMedia::IsWindowActive(*contents)) {
      std::move(reply).Run(Refused());
      return;
    }
    auto source = menus::ClaimPageDropMotionOrigin(*window, *id);
    if (!source) {
      std::move(reply).Run(Accepted());
      return;
    }
    const gfx::Rect feed = view->GetViewBounds();
    auto origin = base::DictValue()
        .Set("x", source->screen_bounds.x() - feed.x())
        .Set("y", source->screen_bounds.y() - feed.y())
        .Set("width", source->screen_bounds.width())
        .Set("height", source->screen_bounds.height())
        .Set("viewportWidth", feed.width())
        .Set("viewportHeight", feed.height())
        .Set("jpeg", std::move(source->jpeg_base64));
    std::move(reply).Run(Accepted().Set("origin", std::move(origin)));
    return;
  }
#endif
  if (IsCandidate(render_frame_host()) && method == "dropLite.pageSnapshot" &&
      args.empty()) {
    RequestPageSnapshot(std::move(reply));
    return;
  }
  if (IsCandidate(render_frame_host()) && method == "dropLite.setActive" &&
      args.size() == 1) {
    if (auto active = args.FindBool("active")) {
      SetActive(*active);
      auto accepted = Accepted();
#if BUILDFLAG(IS_LINUX)
      if (*active) {
        accepted.Set("listenUsesLocalSpeech", true);
      }
#endif
      std::move(reply).Run(std::move(accepted));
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

DropLiteDocument::SpeakOutcome DropLiteDocument::Speak(
    const base::DictValue& args) {
  if (!Foreground() || media_->IsSpeaking()) {
    return SpeakOutcome::kRefused;
  }
#if BUILDFLAG(IS_MAC)
  if (capture_) {
    return SpeakOutcome::kRefused;
  }
#endif
  const auto* text = args.FindString("text");
  const auto* call_id = args.FindString("callId");
  const auto* follow_up = args.FindList("followUp");
  const std::string origin =
      call_id ? std::string(base::TrimWhitespaceASCII(*call_id, base::TRIM_ALL))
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
  if (media_->speech_queue.empty() || !Foreground() ||
      !media_->Play(media_->speech_queue.front())) {
    return false;
  }
  media_->speech_queue.pop_front();
  return true;
}

void DropLiteDocument::StopSpeaking() {
  if (!media_) {
    return;
  }
  const bool was_playing =
      media_->listen_deadline.IsRunning() || media_->IsSpeaking();
  media_->listen_deadline.Stop();
  media_->speech_queue.clear();
  media_->Stop();
  if (was_playing) {
    EmitListen("idle");
    speech_call_id_.clear();
  }
}

void DropLiteDocument::OnSpeechEnded(bool finished) {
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

#if BUILDFLAG(IS_MAC)
bool DropLiteDocument::OfferFloorDraft(
    base::DictValue payload,
    std::string transcript,
    const std::optional<startup::WindowScopeAuthority>& capture_scope) {
  auto& offer = DictatedOffer();
  if (offer.is_null() || pending_floor_release_) {
    return false;
  }
  const uint64_t generation = capture_generation_;
  pending_floor_release_ = PendingFloorRelease{
      generation, std::move(payload), std::move(transcript)};
  offer.Run(render_frame_host(), capture_scope,
            pending_floor_release_->transcript,
            base::BindOnce(&DropLiteDocument::ResolveFloorRelease,
                           GetWeakPtr(), generation));
  return true;
}

void DropLiteDocument::ResolveFloorRelease(uint64_t generation, bool accepted) {
  if (!pending_floor_release_ ||
      pending_floor_release_->generation != generation) {
    // A late reply for a release this document no longer holds.
    return;
  }
  auto pending = std::move(*pending_floor_release_);
  pending_floor_release_.reset();
  if (!accepted) {
    pending.payload.Set("transcript", std::move(pending.transcript));
  }
  // An accepted release carries no transcript: the page retires the spoken
  // binding (liteBridge treats it as a cancel) and the bar alone holds the
  // draft. A refused release lands the transcript through the Lite intake,
  // exactly as before this hand-off existed.
  Emit("talk.release", std::move(pending.payload));
}
#endif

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
#if BUILDFLAG(IS_MAC)
  if (media_) {
    media_->ResetCaptureGesture();
  }
  CancelCapture();
#endif
  StopSpeaking();
  FlushLostListen();
}

}  // namespace magican::drop_lite
