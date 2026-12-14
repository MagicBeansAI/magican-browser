// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_DROP_LITE_DROP_LITE_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_DROP_LITE_DROP_LITE_DOCUMENT_H_

#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/startup/startup_types.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "content/public/browser/document_user_data.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents_observer.h"

namespace content {
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace magican::helpers {
class DropSpeechCapture;
}

namespace tabs {
class TabInterface;
}

namespace magican::drop_lite {

class DropLiteDocument final
    : public content::DocumentUserData<DropLiteDocument>,
      public content::WebContentsObserver {
 public:
  using Reply = base::OnceCallback<void(base::DictValue)>;

  static bool IsTrustedDocument(content::RenderFrameHost& frame);
  static bool IsCandidate(content::RenderFrameHost& frame);
  static DropLiteDocument* ActiveFor(content::WebContents* contents);
  static base::CallbackListSubscription Observe(
      base::RepeatingCallback<void(content::WebContents*)> changed);

  ~DropLiteDocument() override;
  base::WeakPtr<DropLiteDocument> GetWeakPtr();
  void Invoke(std::string_view method,
              const base::DictValue& args,
              Reply reply);
  void Disconnect();
  bool Submit(std::string text);
  const std::u16string& frame_caption() const { return frame_caption_; }
#if BUILDFLAG(IS_MAC)
  void ToggleMicrophone();
  void SetComposerMicMounted(content::RenderFrameHost& floor, bool mounted);
  bool ComposerMicMounted() const;
  bool capturing() const { return capture_ && !released_; }
#endif

 private:
  friend class content::DocumentUserData<DropLiteDocument>;
  struct NativeMedia;

  explicit DropLiteDocument(content::RenderFrameHost* frame);
  void OnVisibilityChanged(content::Visibility visibility) override;
  void PrimaryPageChanged(content::Page& page) override;
  void DidFinishNavigation(content::NavigationHandle* navigation) override;
  void OnTabDeactivating(tabs::TabInterface* tab);
  void Notify();
  bool Current() const;
  bool Foreground() const;
  bool Emit(std::string_view name, base::DictValue payload = {});
  // Delivers one queued event. When the queue is empty, a recorded listen
  // loss is emitted first so a dropped terminal event still reaches the page.
  void RequestEvent(Reply reply);
  // Active tab of this Lite document's window. Uses the thread-binding
  // capture gate and does not publish a purpose. Allowed before setActive.
  void RequestPageSnapshot(Reply reply);
  void SetActive(bool active);
  bool SetFrame(const base::DictValue& args);
#if BUILDFLAG(IS_MAC)
  void StartCapture();
  void ReleaseCapture();
  void CancelCapture();
  base::DictValue CapturePayload() const;
  // The window's native scope authority right now. Frozen into the capture
  // at StartCapture and re-required by the floor offer.
  std::optional<startup::WindowScopeAuthority> CurrentCaptureScope() const;
  void FinishCapture(uint64_t generation, std::string transcript);
  // Offers a finished, unbound dictated ask to the floor bar first
  // (AU3.first-days.8). Stores the release and returns true when the bar's
  // offer is registered; ResolveFloorRelease then emits the held talk.release
  // with (refusal) or without (acceptance) the transcript. capture_scope is
  // the native scope authority — scope and its credential identity — frozen
  // at capture start; the offer requires the same authority, so a hold that
  // outlived an account, credential, or session change cannot draft into the
  // new owner's custody.
  bool OfferFloorDraft(base::DictValue payload,
                       std::string transcript,
                       const std::optional<startup::WindowScopeAuthority>&
                           capture_scope);
  void ResolveFloorRelease(uint64_t generation, bool accepted);
#endif
  // kDropped means playback started and the opening listen event was not queued.
  enum class SpeakOutcome { kRefused, kAccepted, kDropped };
  SpeakOutcome Speak(const base::DictValue& args);
  bool PlayNextUtterance();
  void StopSpeaking();
  void OnSpeechEnded(bool finished);
  void Interrupt();
  void InterruptSpeech();
  bool SetSpokenClaim(const base::DictValue& args);
  // Tags the active speak. A failed emit records that call so the next
  // listen event can close it without borrowing another call's state.
  bool EmitListen(const char* state);
  void RememberLost(const std::string& call_id);
  // A cleared queue is a dropped event. Record every call it carried.
  void RememberDiscardedListen();
  // Playback already stopped, so the next listen event has to carry the loss.
  // RequestEvent emits that event before parking on an empty queue, and
  // again after a pop opens a slot.
  void FlushLostListen();

  struct SpokenClaim {
    std::string request_id;
    std::string principal;
    std::string workspace;
  };

#if BUILDFLAG(IS_MAC)
  // One dictated ask held while the floor bar decides custody. The payload
  // is the snapshotted talk.release; the transcript rides it only on a
  // refusal, and the generation retires a late reply.
  struct PendingFloorRelease {
    uint64_t generation;
    base::DictValue payload;
    std::string transcript;
  };
#endif

  bool active_ = false;
  std::deque<base::DictValue> events_;
  Reply pending_;
  std::string card_id_;
  std::u16string frame_caption_;
  std::unique_ptr<NativeMedia> media_;
#if BUILDFLAG(IS_MAC)
  scoped_refptr<helpers::DropSpeechCapture> capture_;
  bool released_ = false;
  content::WeakDocumentPtr composer_mic_floor_;
  uint64_t capture_generation_ = 0;
  std::string last_capture_id_;
  std::optional<SpokenClaim> capture_claim_;
  // The card this hold began on, snapshotted at StartCapture so a card change
  // mid-hold cannot turn a card-bound hold into a floor draft.
  std::string capture_card_id_;
  // The native scope authority frozen at capture start, re-required by the
  // floor offer so a hold that outlived an account, credential, or session
  // change falls back to the release instead of drafting into the new
  // owner's custody.
  std::optional<startup::WindowScopeAuthority> capture_scope_;
  std::optional<PendingFloorRelease> pending_floor_release_;
#endif
  std::string speech_call_id_;
  std::deque<std::string> lost_listen_calls_;
  std::optional<SpokenClaim> spoken_claim_;
  base::CallbackListSubscription tab_deactivation_subscription_;
  base::CallbackListSubscription no_ai_subscription_;
  base::WeakPtrFactory<DropLiteDocument> weak_factory_{this};
  DOCUMENT_USER_DATA_KEY_DECL();
};

#if BUILDFLAG(IS_MAC)
// The floor bar's offer for a finished, unbound dictated ask
// (AU3.first-days.8). The composer owner registers this because it owns the
// floor custody plumbing and Drop Lite cannot depend on the composer (the
// composer depends on Drop Lite for the panel mic). The offer runs the same
// claim and custody checks as a typed draft hand-off — including requiring
// capture_scope, the scope authority and its credential identity frozen at
// capture start, to still be the window's live authority — and replies true
// only when the bar accepted the draft; a false reply keeps the transcript
// with the caller.
using DictatedDraftOffer = base::RepeatingCallback<void(
    content::RenderFrameHost& source,
    const std::optional<startup::WindowScopeAuthority>& capture_scope,
    const std::string& text,
    base::OnceCallback<void(bool)> reply)>;
void SetDictatedDraftOffer(DictatedDraftOffer offer);
#endif

}  // namespace magican::drop_lite

#endif  // CHROME_BROWSER_MAGICAN_DROP_LITE_DROP_LITE_DOCUMENT_H_
