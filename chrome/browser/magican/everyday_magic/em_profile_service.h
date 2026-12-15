// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_PROFILE_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_PROFILE_SERVICE_H_

#include <stdint.h>

#include <array>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/magican/everyday_magic/em_admit.h"
#include "chrome/browser/magican/everyday_magic/em_denylist.h"
#include "chrome/browser/magican/everyday_magic/em_detectors.h"
#include "chrome/browser/magican/everyday_magic/em_moment.h"
#include "chrome/browser/magican/everyday_magic/em_selection_result.h"
#include "components/prefs/pref_change_registrar.h"
#include "content/public/browser/weak_document_ptr.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/cpp/simple_url_loader_stream_consumer.h"

class BrowserWindowInterface;
class Profile;

namespace magican::startup {
class WorkspaceWindowSession;
}

namespace base {
class FilePath;
}  // namespace base

namespace network {
class SharedURLLoaderFactory;
}  // namespace network

namespace magican::em {

// Broker for one admitted Personal profile or Workspace-window session.
//
// Reads GET /api/magician/v2/magic/settings. Sends
// POST /api/magician/v2/magic/browser/moments and
// POST /api/magician/v2/magic/browser/revoke. Never PUTs the setting.
// Consent is not a method here: the browser never answers
// POST /magic/moments/{id}/consent.
//
// The gate (local if configured, otherwise hosted, and only for a public
// page) is the engine's decision on that authenticated route. This broker
// does not choose a gate and does not send `source`.
//
// Capture runs only after a positive settings read bound to the live
// session authority and the loopback endpoint, and after that same scope's
// authenticated GET /api/magician/v2/magic/stream has delivered em_state
// enabled. Unknown, unreadable, failed, in flight, auth loss, a scope
// change, or an em_state that is off or malformed is off. Turning off, or
// starting a settings read, drops the queue at once. The stream is how
// app-host Off reaches this broker. Only projected selection results for
// admitted dispatches leave the stream parser.
// UI thread. Workspace windows use separate transport, pages, and events.
class EmProfileService : public base::RefCounted<EmProfileService>,
                         public network::SimpleURLLoaderStreamConsumer {
 public:
  static EmProfileService* Get(Profile* profile);
#if BUILDFLAG(IS_MAC)
  static scoped_refptr<EmProfileService> GetForWorkspace(
      Profile* profile,
      const BrowserWindowInterface& window);
#endif
  bool OwnsWindow(const BrowserWindowInterface& window) const;

  EmProfileService(const EmProfileService&) = delete;
  EmProfileService& operator=(const EmProfileService&) = delete;
  ~EmProfileService() override;

  // True only while a positive read is current for the live grant, the
  // admitted endpoint, the scope's em_state stream is on, and no settings
  // read is in flight.
  bool CaptureEnabled() const;
  bool CorrespondenceNoticesEnabled() const;
  std::string_view CaptureStatus() const;

  // Verified loopback caller for a consented per-tab audio session. Empty
  // unless the caller is current and names a loopback engine.
  std::optional<Caller> CaptureCaller() const;
  scoped_refptr<network::SharedURLLoaderFactory> CaptureFactory() const;

  // True during a settings read. Capture is off, and a tab keeps its dwell
  // across that read. Definite off is capture off without this hold and
  // without a stream that is still connecting.
  bool SettingsReadInFlight() const;

  // True after a positive read until the stream's first em_state arrives.
  // Capture is off. This is not definite off.
  bool StreamConnecting() const;

  // em_state enabled:false, a malformed em_state, or a dead stream.
  void NoteHostOff();

  Denylist CurrentDenylist() const;

  // Fired when the capture status, denylist, or Ear state changes.
  base::CallbackListSubscription AddListener(base::RepeatingClosure listener);

  using SelectionListener =
      base::RepeatingCallback<void(content::WeakDocumentPtr,
                                   const SelectionResult&)>;
  base::CallbackListSubscription AddSelectionListener(
      SelectionListener listener);
  void NotifyLocalSelection(content::WeakDocumentPtr document,
                            std::string_view moment_id,
                            SelectionStage stage,
                            std::vector<gfx::Rect> line_rects = {});
  void SetSelectionPresented(std::string_view moment_id, bool presented);
  void NoteSelectionOfferOpened(std::string_view moment_id,
                                std::string_view offer_id);
  size_t EarUnread() const;
  uint32_t EarArrivalRevision() const;
  void NoteEarOpened();
  Loudness selection_loudness() const { return selection_loudness_; }
  void SetSelectionLoudness(Loudness loudness);
  std::optional<std::string> SelectionScopeKey() const;

  // Drops `body` when capture is off or the queue already holds 8. The body
  // is memory only. A refusal is not retried with a new moment id.
  bool Enqueue(std::string tab_id,
               int generation,
               std::string document_key,
               content::WeakDocumentPtr document,
               std::string moment_id,
               bool ambient,
               uint64_t flight,
               std::string body,
               std::string selection_sha256,
               bool correspondence_open);

  // Claims the profile quiet period for one dwell or article_done. Select
  // does not call this. Zero leaves the caller's detector uncommitted.
  uint64_t TryReserveAmbient(base::TimeTicks now);

  // True while `flight` is the id TryReserveAmbient handed out.
  bool AmbientFlightOpen(uint64_t flight) const;

  // The flight ended before the upload started. The quiet period stays.
  void ReleaseAmbient(uint64_t flight);

  // Pins `tab_id` to the browser-owned primary document. Upload and retry
  // call `eligible` and refuse the body when it returns false. `document`
  // expires when that document is replaced, including when the frame host
  // is reused.
  void NotePage(std::string tab_id,
                int generation,
                std::string document_key,
                content::WeakDocumentPtr document,
                base::RepeatingCallback<bool(int, std::string_view)> eligible);
  void ForgetPage(std::string_view tab_id);

  // Cancels an in-flight moment for `tab_id`, wipes queued bodies for it,
  // then revokes that generation. A failed revoke is not re-queued.
  void DropTab(std::string_view tab_id, int generation, std::string_view reason);

  // Drops unsent bodies for `tab_id` without a revoke. Used when the pane
  // or window loses admission and the document itself is still current.
  void DropQueued(std::string_view tab_id);

 private:
  explicit EmProfileService(Profile* profile);
  void Start();

  struct ReadContext {
    ReadContext(std::string authority,
                std::string principal,
                std::string workspace,
                uint64_t route_revision,
                bool native_custody);
    ReadContext(ReadContext&&);
    ~ReadContext();

    std::string authority;
    std::string principal;
    std::string workspace;
    uint64_t route_revision;
    bool native_custody;
    bool operator==(const ReadContext&) const = default;
  };

  struct BearerRead {
    BearerRead();
    BearerRead(BearerRead&&);
    ~BearerRead();

    GURL origin;
    std::string token;
    std::array<uint8_t, 32> tag{};
    base::Time expiry = base::Time::Max();
  };

  static BearerRead ReadLoopbackBearer(const base::FilePath& profile_path,
                                       uint64_t route_revision,
                                       bool native_custody);
#if BUILDFLAG(IS_MAC)
  static BearerRead ReadWorkspaceBearer(
      scoped_refptr<startup::WorkspaceWindowSession> session);
#endif
  std::optional<ReadContext> CurrentReadContext() const;
  bool ReadContextCurrent(const ReadContext& context) const;
  bool CallerCurrent() const;

  struct RevokeInFlight {
    uint64_t id = 0;
    std::unique_ptr<network::SimpleURLLoader> loader;
  };

  void RefreshSettings();
  void OnBearer(uint64_t epoch, ReadContext context, BearerRead read);
  void StartSettingsGet(uint64_t epoch);
  void OnSettings(uint64_t epoch, std::optional<std::string> body);
  void OnStartup(uintptr_t profile_key, bool auth_lost);
  void OnPrefsChanged(const std::string& pref);

  void NoteOff();
  void LoseScope();
  void RecoverAfterStreamGap();
  void HoldForPendingRead();
  bool PageAdmitted(const QueuedMoment& item) const;
  bool SameDocument(const content::WeakDocumentPtr& left,
                    const content::WeakDocumentPtr& right) const;
  void DiscardFront();
  void DiscardQueue();
  void DiscardTabQueue(std::string_view tab_id);
  void WipeCaller();
  // When not forced, publish only a new capture gate, even between two
  // paused states. Other effects such as a loudness change force a notice.
  void Notify(bool force = true);

  void CancelMoment();
  void Pump();
  void HoldAmbient(uint64_t flight, std::string_view tab_id);
  void NoteAmbientUpload(uint64_t flight);
  void ReleaseUnsentAmbient();
  void OnMoment(uint64_t epoch, std::optional<std::string> body);

  void PostRevoke(std::string_view tab_id,
                  int generation,
                  std::string_view reason,
                  bool all);
  void OnRevoke(uint64_t id, std::optional<std::string> body);

  scoped_refptr<network::SharedURLLoaderFactory> Factory() const;
  std::unique_ptr<network::ResourceRequest> Request(const GURL& url,
                                                    const char* method) const;

  void StopStream(bool keep_selection = false);
  void SetCorrespondenceNotices(bool enabled);
  bool StartStream(bool keep_selection = false);
  bool StreamScopeCurrent() const;
  void ClearStreamParse();
  // False when the frame turned capture off and the loader is gone.
  bool ConsumeStream(std::string_view chunk);
  bool FinishStreamFrame();
  void TrackSelection(const QueuedMoment& item, bool started);
  void DeliverSelectionResult(SelectionResult result);
  void OnStreamResponse(uint64_t epoch,
                        const GURL& final_url,
                        const network::mojom::URLResponseHead& head);

  // network::SimpleURLLoaderStreamConsumer:
  void OnDataReceived(std::string_view string_piece,
                      base::OnceClosure resume) override;
  void OnComplete(bool success) override;
  void OnRetry(base::OnceClosure start_retry) override;

  raw_ptr<Profile> profile_;
  uintptr_t profile_key_ = 0;
  uint64_t startup_listener_ = 0;
#if BUILDFLAG(IS_MAC)
  scoped_refptr<startup::WorkspaceWindowSession> workspace_session_;
#endif

  struct LivePage {
    int generation = -1;
    std::string document_key;
    content::WeakDocumentPtr document;
    base::RepeatingCallback<bool(int, std::string_view)> eligible;
  };

  Caller caller_;
  std::optional<ReadContext> caller_context_;
  std::array<uint8_t, 32> caller_tag_{};
  base::Time caller_expiry_;
  bool positive_ = false;
  bool had_positive_ = false;
  bool settings_in_flight_ = false;
  bool stream_live_ = false;
  bool stream_connecting_ = false;
  bool notice_correspondence_ = false;
  uint64_t correspondence_epoch_ = 0;
  std::map<std::string, LivePage, std::less<>> pages_;
  std::map<std::string, content::WeakDocumentPtr, std::less<>>
      moment_documents_;
  struct SelectionUpload {
    std::string moment_id;
    std::string tab_id;
    int generation;
    std::string selection_sha256;
    content::WeakDocumentPtr document;
    base::TimeTicks expires;
    std::vector<std::string> offers;
    std::vector<std::string> opened;
    std::vector<std::string> routed_to_ear;
    bool presented = false;
    bool started = false;
  };
  void CountEarOffer(SelectionUpload& upload, const std::string& offer_id);
  std::deque<SelectionUpload> selection_uploads_;
  base::RepeatingCallbackList<void(content::WeakDocumentPtr,
                                   const SelectionResult&)>
      selection_listeners_;
  std::deque<std::string> ear_unread_;
  uint32_t ear_arrival_revision_ = 0;
  std::string_view last_capture_status_;
  Loudness selection_loudness_ = Loudness::kGraded;

  uint64_t read_epoch_ = 0;
  uint64_t settings_epoch_ = 0;
  uint64_t moment_epoch_ = 0;
  uint64_t next_revoke_id_ = 1;

  AmbientGate ambient_gate_;
  // The flight the gate still owns, and the tab that queued it. A body
  // carries its own id. Stamping or releasing one body clears this only
  // when the ids match.
  uint64_t ambient_flight_ = 0;
  std::string ambient_tab_;
  MomentQueue queue_;
  std::unique_ptr<network::SimpleURLLoader> settings_loader_;
  std::unique_ptr<network::SimpleURLLoader> moment_loader_;
  std::unique_ptr<network::SimpleURLLoader> stream_loader_;
  std::vector<RevokeInFlight> revokes_;

  uint64_t stream_epoch_ = 0;
  uint64_t stream_bind_epoch_ = 0;
  std::string stream_line_;
  std::string stream_event_;
  std::string stream_data_;
  bool stream_line_overflow_ = false;
  bool stream_frame_unsafe_ = false;

  PrefChangeRegistrar prefs_;
  base::RepeatingCallbackList<void()> listeners_;
  size_t reconnect_attempts_left_ = 0;
  base::OneShotTimer reconnect_timer_;
  base::RepeatingTimer refresh_timer_;
  // Wakes Pump when an owned ambient body must wait out a later attempt.
  base::OneShotTimer ambient_wait_;

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<EmProfileService> weak_factory_{this};
};

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_PROFILE_SERVICE_H_
