// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/paired_sync_join.h"
#include "chrome/browser/magican/welcome/paired_join_journal.h"

#include <algorithm>
#include <map>
#include <ranges>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/synchronization/lock.h"
#include "base/synchronization/waitable_event.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/edge/edge_service.h"
#include "chrome/browser/magican/iroh/pipe_supervisor.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/sync/base/data_type.h"
#include "components/sync/model/crypto/key_derivation_params.h"
#include "components/sync/nigori/required_passphrase_verifier_impl.h"
#include "components/sync/protocol/sync.pb.h"

namespace magican::welcome {
namespace {

constexpr size_t kMaxPairedSyncOfferBytes = 4096;
constexpr size_t kMaxPairedNigoriBytes = 512 * 1024;
constexpr char kPairedSyncPath[] = "/api/magician/v2/browser-sync/";

credential::OutboundHttp PairedSyncRequest(
    const edge::EdgeSyncPipeAccess& access,
    std::string method,
    std::string path) {
  credential::OutboundHttp request;
  request.method = std::move(method);
  request.url = access.lease->effective_origin().Resolve(path).spec();
  request.headers = {{"Authorization", "Bearer " + access.bearer},
                     {"X-Magician-Device-Id", access.device_id}};
  return request;
}

bool HasLivePairedOrigin(const edge::EdgeSyncPipeAccess& access) {
  return !access.principal.empty() && access.engine_origin.is_valid() &&
         !access.workspace.empty() && access.lease && access.lease->IsLive() &&
         access.lease->effective_origin().SchemeIs("http") &&
         access.lease->effective_origin().host() == "127.0.0.1";
}

bool IsOfferForPipe(const base::DictValue& offer,
                    const edge::EdgeSyncPipeAccess& access) {
  const auto* workspace = offer.FindString("workspace_id");
  const auto* principal = offer.FindString("principal");
  return workspace && *workspace == access.workspace && principal &&
         *principal == access.principal;
}

}  // namespace

void PairedJoinAttempt::SetAdmissionGuard(
    scoped_refptr<base::SequencedTaskRunner> runner,
    base::RepeatingCallback<bool()> guard) {
  guard_runner_ = std::move(runner);
  guard_ = std::move(guard);
}

void PairedJoinAttempt::SetCommitFence(
    base::RepeatingCallback<bool(base::OnceCallback<bool()>)> fence) {
  commit_fence_ = std::move(fence);
}

bool PairedJoinAttempt::CommitIfCurrent(base::OnceCallback<bool()> commit) {
  if (commit_fence_.is_null())
    return false;
  return commit_fence_.Run(base::BindOnce(
      [](scoped_refptr<PairedJoinAttempt> attempt,
         base::OnceCallback<bool()> commit) {
        base::AutoTryLock lock(attempt->retirement_lock_);
        if (!lock.is_acquired() || attempt->retired())
          return false;
        return std::move(commit).Run();
      }, base::WrapRefCounted(this), std::move(commit)));
}

bool PairedJoinAttempt::TryAdmitWithFence() {
  if (commit_fence_.is_null())
    return TryAdmitUnchecked();  // Isolated transport fixtures only.
  const bool admitted = commit_fence_.Run(base::BindOnce(
      [](scoped_refptr<PairedJoinAttempt> attempt) {
        return attempt->TryAdmitUnchecked();
      }, base::WrapRefCounted(this)));
  if (!admitted)
    Retire();
  return admitted;
}

void PairedJoinAttempt::SetAdmissionClockForTesting(
    base::RepeatingCallback<base::TimeTicks()> clock,
    base::RepeatingClosure after_wait) {
  clock_for_testing_ = std::move(clock);
  after_wait_for_testing_ = std::move(after_wait);
}

namespace {
class AdmissionHandoff : public base::RefCountedThreadSafe<AdmissionHandoff> {
 public:
  explicit AdmissionHandoff(base::RepeatingCallback<base::TimeTicks()> clock)
      : clock(std::move(clock)), deadline(Now() + base::Seconds(1)) {}
  base::TimeTicks Now() const {
    return clock ? clock.Run() : base::TimeTicks::Now();
  }
  const base::RepeatingCallback<base::TimeTicks()> clock;
  const base::TimeTicks deadline;
  base::Lock lock;
  base::WaitableEvent done;
  bool expired GUARDED_BY(lock) = false;
  bool admitted GUARDED_BY(lock) = false;
 private:
  friend class base::RefCountedThreadSafe<AdmissionHandoff>;
  ~AdmissionHandoff() = default;
};
}  // namespace

bool PairedJoinAttempt::TryAdmit() {
  if (!guard_runner_)
    return TryAdmitWithFence();
  auto handoff = base::MakeRefCounted<AdmissionHandoff>(clock_for_testing_);
  if (guard_runner_->RunsTasksInCurrentSequence()) {
    if (!guard_.Run() || handoff->Now() >= handoff->deadline) {
      Retire();
      return false;
    }
    return TryAdmitWithFence();
  }
  if (!guard_runner_->PostTask(FROM_HERE, base::BindOnce(
          [](scoped_refptr<PairedJoinAttempt> attempt,
             scoped_refptr<AdmissionHandoff> handoff) {
            {
              base::AutoLock lock(handoff->lock);
              if (handoff->expired) {
                handoff->done.Signal();
                return;
              }
            }
            const bool allowed = attempt->guard_.Run();
            {
              base::AutoLock lock(handoff->lock);
              if (!handoff->expired && allowed &&
                  handoff->Now() < handoff->deadline)
                handoff->admitted = attempt->TryAdmitWithFence();
              else {
                handoff->expired = true;
                attempt->Retire();
              }
            }
            handoff->done.Signal();
          }, base::WrapRefCounted(this), handoff))) {
    Retire();
    return false;
  }
  const bool signaled = handoff->done.TimedWait(
      std::max(base::TimeDelta(), handoff->deadline - handoff->Now()));
  if (!after_wait_for_testing_.is_null())
    after_wait_for_testing_.Run();
  base::AutoLock lock(handoff->lock);
  if (!signaled && !handoff->admitted) {
    handoff->expired = true;
    Retire();
  }
  return handoff->admitted;
}

std::optional<base::DictValue> FetchPairedSyncOffer(
    edge::EdgeSyncPipeAccess access,
    std::optional<base::DictValue> offered) {
  return FetchPairedSyncOfferGuarded(std::move(access), std::move(offered),
                                     nullptr);
}

std::optional<base::DictValue> FetchPairedSyncOfferGuarded(
    edge::EdgeSyncPipeAccess access,
    std::optional<base::DictValue> offered,
    scoped_refptr<PairedJoinAttempt> confirmation_attempt) {
  if (!HasLivePairedOrigin(access) ||
      (offered && !IsOfferForPipe(*offered, access))) {
    return std::nullopt;
  }
  const auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(8));
  constexpr char kOffersPath[] = "/api/magician/v2/browser-sync/join-offer";
  if (offered) {
    if (!confirmation_attempt)
      return std::nullopt;
    const auto* profile = offered->FindDict("profile");
    const auto* id = profile ? profile->FindString("id") : nullptr;
    const auto* label = profile ? profile->FindString("label") : nullptr;
    const auto* workspace = offered->FindString("workspace_label");
    const auto* binding = offered->FindDict("binding");
    if (!id || !sync::IsValidSyncProfileId(*id) || !label || !workspace ||
        !binding) {
      return std::nullopt;
    }
    auto body = base::WriteJson(base::DictValue()
                                    .Set("binding", binding->Clone())
                                    .Set("profile_label", *label)
                                    .Set("workspace_label", *workspace));
    if (!body) {
      return std::nullopt;
    }
    auto write = PairedSyncRequest(access, "POST",
                                   kPairedSyncPath + *id + "/confirm-binding");
    write.headers.emplace_back("Content-Type", "application/json");
    write.has_body = true;
    write.body = std::move(*body);
    auto guarded = transport->SendWithAdmission(
        write, base::BindRepeating(&PairedJoinAttempt::TryAdmit,
                                   confirmation_attempt));
    if (!guarded.response || guarded.response->status != 204 ||
        !access.lease->IsLive()) {
      return std::nullopt;
    }
  }
  auto reply = transport->Send(PairedSyncRequest(access, "GET", kOffersPath));
  if (!reply.has_value() || reply->status != 200 ||
      reply->body.size() > kMaxPairedSyncOfferBytes ||
      !access.lease->IsLive()) {
    return std::nullopt;
  }
  auto current = base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  if (!current || !IsOfferForPipe(*current, access)) {
    return std::nullopt;
  }
  if (offered) {
    const auto* original = offered->FindDict("profile");
    const auto* saved = current->FindDict("profile");
    const auto* original_binding = offered->FindDict("binding");
    const auto* saved_binding = current->FindDict("binding");
    const auto* original_id = original ? original->FindString("id") : nullptr;
    const auto* saved_id = saved ? saved->FindString("id") : nullptr;
    if (!original_id || !saved_id || *original_id != *saved_id ||
        !original_binding || !saved_binding ||
        *original_binding != *saved_binding ||
        !saved->FindBool("confirmed").value_or(false)) {
      return std::nullopt;
    }
  }
  return current;
}

std::optional<PairedBookmarkTarget> ResolvePairedBookmarkTarget(
    const Profile& owner,
    const base::DictValue& offer,
    const edge::EdgeSyncPipeAccess& access) {
  const auto* principal = offer.FindString("principal");
  const auto* workspace = offer.FindString("workspace_id");
  const auto* binding = offer.FindDict("binding");
  const auto* set = binding ? binding->FindString("sign_in_set") : nullptr;
  const auto* slot = offer.FindDict("profile");
  const auto* id = slot ? slot->FindString("id") : nullptr;
  if (!g_browser_process || !g_browser_process->local_state() ||
      !g_browser_process->profile_manager() || !principal ||
      principal->empty() || principal->find('/') != std::string::npos ||
      *principal != access.principal || !access.engine_origin.is_valid() ||
      !workspace || !set || set->empty() ||
      set->find('/') != std::string::npos || !id ||
      !sync::IsValidSyncProfileId(*id) ||
      !slot->FindBool("confirmed").value_or(false)) {
    return std::nullopt;
  }
  auto* manager = g_browser_process->profile_manager();
  const auto& mappings = g_browser_process->local_state()->GetDict(
      prefs::kMagicanWorkspaceProfiles);
  const auto owner_directory = owner.GetPath().BaseName().AsUTF8Unsafe();
  const std::string personal_key = *principal + "/personal";
  const auto* mapped_owner = mappings.FindString(personal_key);
  const auto* owner_entry =
      manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(
          owner.GetPath());
  if (owner.GetPath().DirName() != manager->user_data_dir() || !owner_entry ||
      owner_entry->IsMagicanSignInSet() || owner_entry->IsSigninRequired() ||
      (mapped_owner && *mapped_owner != owner_directory)) {
    return std::nullopt;
  }
  const bool personal = *set == "personal";
  const std::string key = *principal + "/" + *set;
  const auto* mapped = mappings.FindString(key);
  if (!personal && (!mapped || !mapped_owner)) {
    return std::nullopt;
  }
  const auto directory = mapped ? *mapped : owner_directory;
  const auto relative = base::FilePath::FromUTF8Unsafe(directory);
  if (relative.empty() || relative != relative.BaseName() ||
      relative.ReferencesParent() || directory == "." ||
      std::ranges::any_of(mappings, [&](const auto& entry) {
        return entry.second.is_string() &&
               ((entry.first != key && entry.second.GetString() == directory) ||
                (entry.first != personal_key &&
                 entry.second.GetString() == owner_directory));
      })) {
    return std::nullopt;
  }
  const auto* target_entry =
      manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(
          manager->user_data_dir().Append(relative));
  const auto* imported = g_browser_process->local_state()
                             ->GetDict(prefs::kMagicanLegacyWorkspaceImports)
                             .FindDict(directory);
  const auto* imported_key =
      imported ? imported->FindString("mapping_key") : nullptr;
  const bool dedicated =
      target_entry && (target_entry->IsMagicanSignInSet() ||
                       (imported_key && *imported_key == key));
  if (!target_entry || target_entry->IsSigninRequired() ||
      dedicated == personal) {
    return std::nullopt;
  }

  return PairedBookmarkTarget{*id, key, directory, personal,
                              base::DictValue()
                                  .Set("owner", access.owner_profile_path.AsUTF8Unsafe())
                                  .Set("principal", access.principal)
                                  .Set("origin", access.engine_origin.spec())
                                  .Set("server", access.lease->server_id())
                                  .Set("peer", access.lease->peer_node_id())
                                  .Set("device", access.device_id)
                                  .Set("workspace", *workspace)
                                  .Set("mapping", key)
                                  .Set("binding", binding->Clone())
                                  .Set("sync_profile", *id)};
}

namespace {

// This operation authorizes membership for the exact confirmed slot. It does
// not touch local sync settings or send the passphrase to the engine.
PairedJoinOutcome AdmitPairedSyncJoin(
    const edge::EdgeSyncPipeAccess& access,
    const base::DictValue& offered,
    scoped_refptr<PairedJoinAttempt> attempt,
    std::string_view attempt_id) {
  if (!attempt || attempt_id.empty()) {
    return PairedJoinOutcome::kNotSent;
  }
  const auto* profile = offered.FindDict("profile");
  const auto* id = profile ? profile->FindString("id") : nullptr;
  const auto* binding = offered.FindDict("binding");
  if (!id || !sync::IsValidSyncProfileId(*id) || !binding ||
      !profile->FindBool("confirmed").value_or(false) ||
      !HasLivePairedOrigin(access) || !IsOfferForPipe(offered, access)) {
    return PairedJoinOutcome::kNotSent;
  }
  const auto* stamp = offered.FindString("pipe_stamp");
  if (!stamp || !IsValidPairedPipeStamp(*stamp))
    return PairedJoinOutcome::kNotSent;
  auto body = base::WriteJson(base::DictValue()
                                        .Set("attempt_id", attempt_id)
                                        .Set("pipe_stamp", *stamp)
                                        .Set("sign_in_binding", binding->Clone()));
  if (!body) {
    return PairedJoinOutcome::kNotSent;
  }
  auto request = PairedSyncRequest(access, "POST",
                                   kPairedSyncPath + *id + "/join-verified");
  request.has_body = true;
  request.headers.emplace_back("Content-Type", "application/json");
  request.body = std::move(*body);
  const auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(8));
  std::optional<credential::InboundHttp> response;
  auto send_outcome = PairedJoinOutcome::kNotSent;
  auto guarded = transport->SendWithAdmission(
      request, base::BindRepeating(&PairedJoinAttempt::TryAdmit, attempt));
  if (guarded.state == credential::GuardedSendState::kMayHaveWritten)
    send_outcome = PairedJoinOutcome::kMayHaveWritten;
  response = std::move(guarded.response);
  if (!response || response->status != 200 ||
      response->body.size() > kMaxPairedSyncOfferBytes ||
      !HasLivePairedOrigin(access)) {
    return send_outcome;
  }
  const auto joined =
      base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
  const auto* joined_id = joined ? joined->FindString("id") : nullptr;
  const auto* joined_binding =
      joined ? joined->FindDict("sign_in_binding") : nullptr;
  const auto* received_attempt = joined ? joined->FindString("attempt_id") : nullptr;
  const auto* state = joined ? joined->FindString("state") : nullptr;
  const auto* response_stamp = joined ? joined->FindString("pipe_stamp") : nullptr;
  const bool exact_attempt = received_attempt && *received_attempt == attempt_id && state &&
       *state == "committed" && response_stamp && *response_stamp == *stamp;
  if (joined_id && *joined_id == *id && joined_binding &&
      *joined_binding == *binding && exact_attempt &&
      joined->FindBool("joined").value_or(false)) {
    return PairedJoinOutcome::kJoined;
  }
  return send_outcome;
}

}  // namespace

VerifiedPairedSyncCode VerifyPairedSyncCode(edge::EdgeSyncPipeAccess access,
                                            base::DictValue offered,
                                            sync::SyncKey key) {
  using State = VerifiedPairedSyncCode::State;
  const auto journal = ReadPairedJoinJournal(access.owner_profile_path);
  if (journal.state == PairedJournalState::kError)
    return {};
  const auto* stamp = offered.FindString("pipe_stamp");
  const auto* profile = offered.FindDict("profile");
  const auto* profile_id = profile ? profile->FindString("id") : nullptr;
  const auto fresh = FetchPairedSyncOffer(access, std::nullopt);
  const auto* current_stamp = fresh ? fresh->FindString("pipe_stamp") : nullptr;
  if (!stamp || !IsValidPairedPipeStamp(*stamp) || !profile_id ||
      !sync::IsValidSyncProfileId(*profile_id) || !fresh || !current_stamp ||
      !SamePairedPipeStamp(*stamp, *current_stamp) ||
      !SameConfirmedPairedOffer(offered, *fresh) || !HasLivePairedOrigin(access) ||
      !IsOfferForPipe(offered, access))
    return {};
  if (journal.state == PairedJournalState::kPresent) {
    const auto plan = base::JSONReader::ReadDict(journal.record, base::JSON_PARSE_RFC);
    const auto* rows = plan ? plan->FindList("attempts") : nullptr;
    if (!rows)
      return {};
    const bool matches_saved_row = std::ranges::any_of(*rows, [&](const auto& value) {
      const auto* row = value.GetIfDict();
      const auto* saved = row ? row->FindDict("offer") : nullptr;
      const auto* saved_stamp = row ? row->FindString("pipe_stamp") : nullptr;
      return saved && saved_stamp && SamePairedPipeStamp(*saved_stamp, *stamp) &&
             SameConfirmedPairedOffer(*saved, offered);
    });
    if (!matches_saved_row)
      return {};
  }

  // This read-only endpoint compares the exact confirmed binding and stamp;
  // it has no membership or sync-command side effects.
  const auto* binding = offered.FindDict("binding");
  if (!binding)
    return {};
  auto body = base::WriteJson(base::DictValue()
                                  .Set("pipe_stamp", *stamp)
                                  .Set("sign_in_binding", binding->Clone()));
  if (!body)
    return {};
  auto request = PairedSyncRequest(
      access, "POST", kPairedSyncPath + *profile_id + "/nigori-proof");
  request.has_body = true;
  request.headers.emplace_back("Content-Type", "application/json");
  request.body = std::move(*body);

  const auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(8));
  const auto reply = transport->Send(request);
  sync_pb::ClientToServerResponse response;
  if (!reply.has_value() || reply->status != 200 ||
      reply->body.size() > kMaxPairedNigoriBytes ||
      !HasLivePairedOrigin(access) || !response.ParseFromString(reply->body) ||
      response.error_code() != sync_pb::SyncEnums::SUCCESS ||
      !response.has_get_updates() ||
      response.get_updates().entries_size() != 1 ||
      response.get_updates().changes_remaining() != 0) {
    return {};
  }
  const auto& entry = response.get_updates().entries(0);
  const auto& specifics = entry.specifics().nigori();
  if (entry.deleted() || !entry.specifics().has_nigori() ||
      specifics.passphrase_type() !=
          sync_pb::NigoriSpecifics::CUSTOM_PASSPHRASE ||
      !specifics.has_encryption_keybag()) {
    return {};
  }
  auto derivation = syncer::KeyDerivationParams::CreateForPbkdf2();
  switch (specifics.custom_passphrase_key_derivation_method()) {
    case sync_pb::NigoriSpecifics::UNSPECIFIED:
    case sync_pb::NigoriSpecifics::PBKDF2_HMAC_SHA1_1003:
      break;
    case sync_pb::NigoriSpecifics::SCRYPT_8192_8_11: {
      std::string salt;
      if (!base::Base64Decode(specifics.custom_passphrase_key_derivation_salt(),
                              &salt) ||
          salt.empty() || salt.size() > 64) {
        return {};
      }
      derivation =
          syncer::KeyDerivationParams::CreateForScrypt(std::move(salt));
      break;
    }
    default:
      return {};
  }
  syncer::RequiredPassphraseVerifierImpl verifier(
      std::move(derivation), specifics.encryption_keybag());
  return verifier.IsValidDecryptionPassphrase(sync::SyncKeyToPassphrase(key))
             ? VerifiedPairedSyncCode{State::kVerified, key}
             : VerifiedPairedSyncCode{State::kWrongCode, std::nullopt};
}

std::optional<base::ListValue> FetchJoinWorkspaces(
    std::vector<edge::EdgeSyncPipeAccess> accesses) {
  if (accesses.empty() || !HasLivePairedOrigin(accesses.front())) {
    return std::nullopt;
  }
  const auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(8));
  auto reply = transport->Send(PairedSyncRequest(
      accesses.front(), "GET", "/api/magician/v2/browser-sync/join-workspaces"));
  if (!reply.has_value() || reply->status != 200 ||
      reply->body.size() > 16 * 1024 || !accesses.front().lease->IsLive()) {
    return std::nullopt;
  }
  auto rows = base::JSONReader::ReadList(reply->body, base::JSON_PARSE_RFC);
  if (!rows || rows->size() > 64) {
    return std::nullopt;
  }
  base::ListValue choices;
  std::vector<std::string> paired_ids;
  for (const auto& access : accesses) {
    if (HasLivePairedOrigin(access) &&
        access.principal == accesses.front().principal &&
        access.engine_origin == accesses.front().engine_origin &&
        access.lease->server_id() == accesses.front().lease->server_id()) {
      paired_ids.push_back(access.workspace);
    }
  }
  for (const auto& row : *rows) {
    const auto* workspace = row.GetIfDict();
    const auto* id =
        workspace ? workspace->FindString("workspace_id") : nullptr;
    const auto* label =
        workspace ? workspace->FindString("display_name") : nullptr;
    const auto* set =
        workspace ? workspace->FindString("sign_in_set") : nullptr;
    if (!workspace || workspace->size() != 2 + (set ? 1 : 0) || !id ||
        id->empty() || id->size() > 64 || !label || label->empty() ||
        label->size() > 128 ||
        (set && (set->empty() || set->size() > 128 ||
                 set->find('/') != std::string::npos))) {
      return std::nullopt;
    }
    auto choice = base::DictValue()
                      .Set("workspaceId", *id)
                      .Set("displayName", *label)
                      .Set("paired", false);
    if (set) {
      choice.Set("signInSet", *set);
    } else {
      choice.Set("signInSet", base::Value());
    }
    choices.Append(std::move(choice));
  }
  return MarkJoinWorkspacesPaired(std::move(choices), paired_ids);
}

std::optional<std::vector<PairedWorkspaceEnrollment>> FetchPairedSyncOffers(
    std::vector<edge::EdgeSyncPipeAccess> accesses,
    std::optional<base::DictValue> confirmed_offer) {
  std::vector<PairedWorkspaceEnrollment> enrollments;
  std::vector<base::DictValue> offers;
  if (accesses.empty() || !HasLivePairedOrigin(accesses.front()))
    return std::nullopt;
  const auto principal = accesses.front().principal;
  const auto origin = accesses.front().engine_origin;
  const auto server = accesses.front().lease->server_id();
  for (auto& access : accesses) {
    if (!HasLivePairedOrigin(access) || access.principal != principal ||
        access.engine_origin != origin || access.lease->server_id() != server) {
      return std::nullopt;
    }
    const auto* confirmed_workspace =
        confirmed_offer ? confirmed_offer->FindString("workspace_id")
                        : nullptr;
    const bool is_confirmed =
        confirmed_workspace && access.workspace == *confirmed_workspace;
    auto offer = FetchPairedSyncOffer(
        access, is_confirmed ? confirmed_offer : std::nullopt);
    if (!offer) {
      return std::nullopt;
    }
    enrollments.emplace_back(std::move(access), offer->Clone());
    offers.push_back(std::move(*offer));
  }
  auto deduplicated =
      ValidatePairedOffersBySignInSet(std::move(offers));
  if (!deduplicated) {
    return std::nullopt;
  }
  std::vector<PairedWorkspaceEnrollment> result;
  for (auto& offer : *deduplicated) {
    const auto* workspace = offer.FindString("workspace_id");
    auto it = std::ranges::find_if(
        enrollments, [&](const PairedWorkspaceEnrollment& entry) {
          const auto* candidate = entry.second.FindString("workspace_id");
          return workspace && candidate && *workspace == *candidate;
        });
    if (it == enrollments.end()) {
      return std::nullopt;
    }
    result.emplace_back(std::move(it->first), std::move(offer));
  }
  return result;
}

std::optional<RecoveredPairedPlan> ReconcilePairedJoinJournal(
    const base::FilePath& owner_profile,
    const std::vector<edge::EdgeSyncPipeAccess>& live_pipes,
    const base::ListValue& selected_workspaces,
    const base::DictValue& primary_offer,
    bool verified_code_present,
    scoped_refptr<PairedJoinAttempt> attempt,
    bool allow_replay) {
  auto journal = ReadPairedJoinJournal(owner_profile);
  if (journal.state == PairedJournalState::kAbsent)
    return RecoveredPairedPlan();
  if ((journal.state != PairedJournalState::kPresent &&
       journal.state != PairedJournalState::kCompleted) || !attempt)
    return std::nullopt;
  auto data = base::JSONReader::ReadDict(journal.record, base::JSON_PARSE_RFC);
  const auto* rows = data ? data->FindList("attempts") : nullptr;
  // Exact renewed selection authorizes remote reconciliation; a missing code
  // still gates the corresponding local stage on the UI thread.
  (void)verified_code_present;
  const auto* recorded_primary = data ? data->FindDict("primary_offer") : nullptr;
  const auto* recorded_selection = data ? data->FindList("selected_workspaces") : nullptr;
  if (!data || !recorded_primary || !recorded_selection ||
      !ValidatePairedRecoveryRows(*data, *recorded_selection))
    return std::nullopt;
  if (!data || !recorded_primary ||
      !CanResumePairedPlan(*data, selected_workspaces, *recorded_primary,
                           /*verified_code_present=*/true) ||
      !ValidatePairedRecoveryRows(*data, selected_workspaces) || !rows)
    return std::nullopt;
  if (!IsSelectedPairedOffer(*data, primary_offer))
    return std::nullopt;

  // Validate every current offer before any row can issue a replay. Keep the
  // actual captured lease and original offer through the UI handoff.
  std::vector<PairedWorkspaceEnrollment> validated;
  for (const auto& value : *rows) {
    const auto& row = value.GetDict();
    const auto* workspace = row.FindString("workspace");
    const auto* principal = row.FindString("principal");
    const auto* origin = row.FindString("origin");
    const auto* server = row.FindString("server");
    const auto* peer = row.FindString("peer");
    const auto* device = row.FindString("device");
    const auto* stamp = row.FindString("pipe_stamp");
    const auto* offer = row.FindDict("offer");
    if (!workspace || !principal || !origin || !server || !peer || !device || !stamp || !offer ||
        attempt->retired())
      return std::nullopt;
    const auto pipe = std::ranges::find_if(live_pipes, [&](const auto& current) {
      return current.owner_profile_path == owner_profile &&
             current.principal == *principal && current.engine_origin.spec() == *origin &&
             current.workspace == *workspace && current.device_id == *device &&
             HasLivePairedOrigin(current) && current.lease->server_id() == *server &&
             current.lease->peer_node_id() == *peer;
    });
    if (pipe == live_pipes.end())
      return std::nullopt;
    const auto fresh = FetchPairedSyncOffer(*pipe, std::nullopt);
    const auto* fresh_stamp = fresh ? fresh->FindString("pipe_stamp") : nullptr;
    if (!fresh || !fresh_stamp || !SamePairedPipeStamp(*stamp, *fresh_stamp) ||
        !SameConfirmedPairedOffer(*offer, *fresh) || attempt->retired())
      return std::nullopt;
    validated.emplace_back(*pipe, offer->Clone());
  }

  for (size_t i = 0; i < rows->size(); ++i) {
    const auto& row = (*rows)[i].GetDict();
    const auto& [pipe, offer] = validated[i];
    const auto& id = *row.FindString("attempt_id");
    const auto& profile = *row.FindString("sync_profile");
    const auto& binding = *row.FindDict("binding");
    const auto& stamp = *row.FindString("pipe_stamp");
    if (attempt->retired() || !HasLivePairedOrigin(pipe))
      return std::nullopt;
    auto transport = credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(8));
    auto reply = transport->Send(PairedSyncRequest(
        pipe, "GET", kPairedSyncPath + profile + "/join-receipt?attempt_id=" + id + "&pipe_stamp=" + stamp));
    if (!reply.has_value() || !HasLivePairedOrigin(pipe) ||
        reply->body.size() > kMaxPairedSyncOfferBytes || attempt->retired())
      return std::nullopt;
    const auto body = base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
    const auto* state = body ? body->FindString("state") : nullptr;
    const auto* receipt_stamp = body ? body->FindString("pipe_stamp") : nullptr;
    if (!receipt_stamp || *receipt_stamp != stamp)
      return std::nullopt;
    if (reply->status == 404 && state && *state == "not_found") {
      if (!allow_replay || journal.state == PairedJournalState::kCompleted ||
          !VerifyDurablePairedJoinJournal(owner_profile, journal.record) ||
          AdmitPairedSyncJoin(pipe, offer, attempt, id) != PairedJoinOutcome::kJoined)
        return std::nullopt;
      continue;
    }
    const auto* receipt_id = body ? body->FindString("attempt_id") : nullptr;
    const auto* receipt_profile = body ? body->FindString("id") : nullptr;
    const auto* receipt_binding = body ? body->FindDict("sign_in_binding") : nullptr;
    if (reply->status != 200 || !state || *state != "committed" ||
        !receipt_id || *receipt_id != id || !receipt_profile ||
        *receipt_profile != profile || !receipt_binding ||
        *receipt_binding != binding || !body->FindBool("joined").value_or(false))
      return std::nullopt;
  }
  if (attempt->retired())
    return std::nullopt;
  for (const auto& entry : validated) {
    if (!HasLivePairedOrigin(entry.first))
      return std::nullopt;
  }
  return RecoveredPairedPlan(std::move(journal.record), std::move(validated));
}

PairedJoinOutcome JoinPairedMemberships(
    const std::vector<PairedWorkspaceEnrollment>& enrollments,
    const base::ListValue& selected_workspaces,
    const edge::EdgeSyncPipeAccess& primary_access,
    const base::DictValue& primary_offer,
    bool requires_verified_code,
    const base::DictValue& set_modes,
    const base::DictValue& bookmark_choices,
    scoped_refptr<PairedJoinAttempt> attempt,
    std::string* journal_record) {
  if (!attempt || !journal_record)
    return PairedJoinOutcome::kNotSent;
  std::vector<PairedWorkspaceEnrollment> all;
  for (const auto& [access, offer] : enrollments)
    all.emplace_back(access, offer.Clone());
  all.emplace_back(primary_access, primary_offer.Clone());
  std::vector<base::DictValue> preflight;
  for (const auto& entry : all)
    preflight.push_back(entry.second.Clone());
  if (!ValidatePairedOffersBySignInSet(std::move(preflight)))
    return PairedJoinOutcome::kNotSent;
  const base::FilePath profile_path = primary_access.owner_profile_path;
  // The startup continuation must already be durable before any send.
  if (profile_path.empty() || !VerifyPairedJoinResume(profile_path))
    return PairedJoinOutcome::kNotSent;
  base::ListValue rows;
  std::vector<std::string> ids;
  for (size_t index = 0; index < all.size(); ++index) {
    const auto& [access, offer] = all[index];
    const auto* profile = offer.FindDict("profile");
    const auto* sync_id = profile ? profile->FindString("id") : nullptr;
    const auto* binding = offer.FindDict("binding");
    const auto* stamp = offer.FindString("pipe_stamp");
    if (!stamp || !IsValidPairedPipeStamp(*stamp) || !access.lease || !access.lease->IsLive() ||
        !primary_access.lease || access.principal != primary_access.principal ||
        access.engine_origin != primary_access.engine_origin ||
        access.lease->server_id() != primary_access.lease->server_id() ||
        access.owner_profile_path != profile_path || !sync_id || !binding ||
        !IsOfferForPipe(offer, access))
      return PairedJoinOutcome::kNotSent;
    ids.push_back(base::Uuid::GenerateRandomV4().AsLowercaseString());
    rows.Append(base::DictValue()
                    .Set("attempt_id", ids.back())
                    .Set("is_primary", index + 1 == all.size())
                    .Set("pipe_stamp", *stamp)
                    .Set("offer", offer.Clone())
                    .Set("sync_profile", *sync_id)
                    .Set("binding", binding->Clone())
                    .Set("workspace", access.workspace)
                    .Set("principal", access.principal)
                    .Set("origin", access.engine_origin.spec())
                    .Set("server", access.lease->server_id())
                    .Set("peer", access.lease->peer_node_id())
                    .Set("device", access.device_id));
  }
  auto plan = base::DictValue().Set("attempts", std::move(rows))
          .Set("selected_workspaces", selected_workspaces.Clone())
          .Set("primary_offer", primary_offer.Clone())
          .Set("requires_verified_code", requires_verified_code)
          .Set("set_modes", set_modes.Clone())
          .Set("bookmark_choices", bookmark_choices.Clone());
  if (!ValidatePairedRecoveryRows(plan, selected_workspaces))
    return PairedJoinOutcome::kNotSent;
  auto journal = base::WriteJson(plan);
  if (!journal || !CreatePairedJoinJournal(profile_path, *journal))
    return PairedJoinOutcome::kNotSent;
  *journal_record = *journal;

  for (size_t i = 0; i < all.size(); ++i) {
    const auto& [access, offer] = all[i];
    if (attempt->retired() || !access.lease || !access.lease->IsLive()) {
      if (!attempt->may_have_written() && !attempt->retired())
        ClearPairedJoinJournal(profile_path, *journal);
      return (attempt->may_have_written() || attempt->retired()) ? PairedJoinOutcome::kMayHaveWritten
                                         : PairedJoinOutcome::kNotSent;
    }
    const auto outcome = AdmitPairedSyncJoin(access, offer, attempt, ids[i]);
    if (outcome != PairedJoinOutcome::kJoined) {
      if (!attempt->may_have_written() && !attempt->retired())
        ClearPairedJoinJournal(profile_path, *journal);
      return (attempt->may_have_written() || attempt->retired()) ? PairedJoinOutcome::kMayHaveWritten
                                         : outcome;
    }
  }
  // Keep the journal through the exact local settlement.
  return attempt->retired() ? PairedJoinOutcome::kMayHaveWritten
                            : PairedJoinOutcome::kJoined;
}

}  // namespace magican::welcome
