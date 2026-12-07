// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_PROFILE_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_PROFILE_SERVICE_H_

#include <stdint.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <functional>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/everyday_magic/em_admit.h"
#include "chrome/browser/magican/everyday_magic/em_denylist.h"
#include "chrome/browser/magican/everyday_magic/em_moment.h"
#include "components/prefs/pref_change_registrar.h"
#include "services/network/public/cpp/simple_url_loader.h"

class Profile;

namespace network {
class SharedURLLoaderFactory;
}  // namespace network

namespace magican::em {

// Profile-bound broker for Everyday Magic's browser ingress.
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
// session authority and the loopback endpoint. Unknown, unreadable, failed,
// in flight, auth loss, or a scope change is off. Turning off, or starting
// a settings read, drops the queue at once.
// UI thread. One per regular, non-guest, non-automation profile.
class EmProfileService : public base::SupportsUserData::Data {
 public:
  static EmProfileService* Get(Profile* profile);

  EmProfileService(const EmProfileService&) = delete;
  EmProfileService& operator=(const EmProfileService&) = delete;
  ~EmProfileService() override;

  // True only while a positive read is current for the live grant, the
  // admitted endpoint, and no settings read is in flight.
  bool CaptureEnabled() const;

  // The signed-in host calls this when it sees `em_state` with
  // `enabled: false`. This broker does not open `/magic/stream`.
  void NoteHostOff();

  Denylist CurrentDenylist() const;

  // Fired when capture flips or the denylist prefs change.
  base::CallbackListSubscription AddListener(base::RepeatingClosure listener);

  // Drops `body` when capture is off or the queue already holds 8. The body
  // is memory only. A refusal is not retried with a new moment id.
  bool Enqueue(std::string tab_id,
               int generation,
               std::string document_key,
               std::string moment_id,
               std::string body);

  // Pins `tab_id` to the browser-owned primary document. Upload and retry
  // call `eligible` and refuse the body when it returns false.
  void NotePage(std::string tab_id,
                int generation,
                std::string document_key,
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

  struct BearerRead {
    bool engine_refused = false;
    GURL origin;
    std::string token;
  };

  static BearerRead ReadLoopbackBearer();

  struct RevokeInFlight {
    uint64_t id = 0;
    std::unique_ptr<network::SimpleURLLoader> loader;
  };

  void RefreshSettings();
  void OnBearer(uint64_t epoch,
                std::string principal,
                std::string workspace,
                BearerRead read);
  void StartSettingsGet(uint64_t epoch);
  void OnSettings(uint64_t epoch, std::optional<std::string> body);
  void OnStartup(uintptr_t profile_key, bool auth_lost);
  void OnPrefsChanged(const std::string& pref);

  void NoteOff();
  void LoseScope();
  void CloseForAuthLoss();
  void HoldForPendingRead();
  bool PageAdmitted(const QueuedMoment& item) const;
  void WipeCaller();
  void Install(Caller fresh);
  void Notify();

  void CancelMoment();
  void Pump();
  void OnMoment(uint64_t epoch, std::optional<std::string> body);

  void PostRevoke(std::string_view tab_id,
                  int generation,
                  std::string_view reason,
                  bool all);
  void OnRevoke(uint64_t id, std::optional<std::string> body);

  scoped_refptr<network::SharedURLLoaderFactory> Factory() const;
  std::unique_ptr<network::ResourceRequest> Request(const GURL& url,
                                                    const char* method) const;

  raw_ptr<Profile> profile_;
  uintptr_t profile_key_ = 0;
  uint64_t startup_listener_ = 0;

  struct LivePage {
    int generation = -1;
    std::string document_key;
    base::RepeatingCallback<bool(int, std::string_view)> eligible;
  };

  Caller caller_;
  bool caller_ready_ = false;
  bool positive_ = false;
  bool had_positive_ = false;
  bool settings_in_flight_ = false;
  GURL bound_origin_;
  std::string bound_authority_;
  std::map<std::string, LivePage, std::less<>> pages_;

  uint64_t read_epoch_ = 0;
  uint64_t settings_epoch_ = 0;
  uint64_t moment_epoch_ = 0;
  uint64_t next_revoke_id_ = 1;

  MomentQueue queue_;
  std::unique_ptr<network::SimpleURLLoader> settings_loader_;
  std::unique_ptr<network::SimpleURLLoader> moment_loader_;
  std::vector<RevokeInFlight> revokes_;

  PrefChangeRegistrar prefs_;
  base::RepeatingCallbackList<void()> listeners_;
  base::RepeatingTimer refresh_timer_;

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<EmProfileService> weak_factory_{this};
};

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_PROFILE_SERVICE_H_
