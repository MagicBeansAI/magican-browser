// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_session.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/startup/startup_exchange.h"
#include "chrome/common/magican_ui_origin.h"
#include "crypto/hash.h"
#include "crypto/random.h"
#include "crypto/secure_util.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/settings/settings_store.h"
#endif

namespace magican::startup {
namespace {

bool SameBytes(std::string_view left, std::string_view right) {
  return left.size() == right.size() &&
         crypto::SecureMemEqual(base::as_byte_span(left),
                                base::as_byte_span(right));
}

bool TagsEqual(const std::array<uint8_t, 32>& left,
               const std::array<uint8_t, 32>& right) {
  return crypto::SecureMemEqual(base::as_byte_span(left),
                                base::as_byte_span(right));
}

base::ListValue CardList(const std::vector<Card>& cards) {
  base::ListValue list;
  for (const Card& card : cards) {
    base::DictValue row;
    row.Set("id", card.id);
    row.Set("title", card.title);
    row.Set("status", card.status);
    if (!card.author.empty()) {
      row.Set("author", card.author);
    }
    if (!card.preview.empty()) {
      row.Set("preview", card.preview);
    }
    list.Append(std::move(row));
  }
  return list;
}

base::DictValue ProjectionDict(const Projection& projection) {
  base::ListValue conversations;
  for (const Conversation& item : projection.conversations) {
    conversations.Append(
        base::DictValue().Set("id", item.id).Set("title", item.title));
  }
  base::ListValue crew;
  for (const CrewMember& member : projection.crew) {
    base::DictValue row;
    row.Set("id", member.id);
    row.Set("name", member.name);
    if (member.last_seen) {
      row.Set("lastSeen", *member.last_seen);
    } else {
      row.Set("lastSeen", base::Value());
    }
    if (member.online) {
      row.Set("online", true);
    }
    crew.Append(std::move(row));
  }
  base::DictValue result;
  result.Set("schema", kProjectionSchema);
  result.Set("revision", projection.revision);
  result.Set("feed", CardList(projection.feed));
  result.Set("drops", CardList(projection.drops));
  result.Set("conversations", std::move(conversations));
  result.Set("crew", std::move(crew));
  if (projection.saved_at) {
    result.Set("savedAt", *projection.saved_at);
  }
  if (!projection.owner_name.empty()) {
    result.Set("ownerName", projection.owner_name);
  }
  return result;
}

}  // namespace

StartupSession::StartupSession(StartupStore* store,
                               StartupCipher* cipher,
                               std::string installation_id,
                               std::array<uint8_t, 32> process_nonce)
    : store_(store),
      cipher_(cipher),
      installation_id_(std::move(installation_id)),
      process_nonce_hex_(base::HexEncodeLower(process_nonce)) {
  DCHECK(store_);
  DCHECK(cipher_);
}

StartupSession::~StartupSession() = default;

void StartupSession::SetInstallationId(std::string installation_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (installation_id == installation_id_) {
    return;
  }
  installation_id_ = std::move(installation_id);
  std::vector<uintptr_t> keys;
  keys.reserve(profiles_.size());
  for (const auto& entry : profiles_) {
    keys.push_back(entry.first);
  }
  for (const uintptr_t key : keys) {
    if (Profile* profile = Find(key)) {
      Retire(key, profile, std::nullopt, false);
    }
  }
}

void StartupSession::Touch(uintptr_t profile_key, std::string_view stable_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (profile_key == 0 || stable_id.empty()) {
    return;
  }
  if (const auto existing = profiles_.find(profile_key);
      existing != profiles_.end()) {
    if (existing->second.stable_id == stable_id) {
      return;
    }
    profiles_.erase(existing);
  }
  Profile profile;
  profile.stable_id = std::string(stable_id);
  Load(&profile);
  profiles_.emplace(profile_key, std::move(profile));
}

void StartupSession::ForgetProfile(uintptr_t profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  profiles_.erase(profile_key);
}

void StartupSession::NoteBearer(uintptr_t profile_key, std::string bearer) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Ensure(profile_key);
  if (profile && !bearer.empty()) {
    profile->bearer_tag = crypto::hash::Sha256(bearer);
  }
  std::ranges::fill(bearer, '\0');
}

void StartupSession::NoteBearerTag(uintptr_t profile_key,
                                   std::array<uint8_t, 32> tag,
                                   uint64_t attempt_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  if (!profile || profile->attempt_id != attempt_id) {
    return;
  }
  profile->bearer_tag = tag;
}

void StartupSession::SetMode(uintptr_t profile_key, DisplayMode mode) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Ensure(profile_key);
  if (!profile || profile->mode == mode) {
    return;
  }
  profile->mode = mode;
  Notify(profile_key, false);
}

void StartupSession::SetRecovery(uintptr_t profile_key,
                                 RecoveryState state,
                                 std::string generation) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Ensure(profile_key);
  if (!profile || generation.empty() || generation.size() > 128) {
    return;
  }
  profile->recovery = state;
  profile->generation = std::move(generation);
  Notify(profile_key, false);
}

bool StartupSession::AcceptGrant(uintptr_t profile_key,
                                 const GrantEnvelope& grant,
                                 uint64_t observed_publish_generation,
                                 base::Time now) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Ensure(profile_key);
  if (!profile || observed_publish_generation != profile->publish_generation ||
      installation_id_.empty() ||
      !SameBytes(grant.installation_id, installation_id_) ||
      !SameBytes(grant.process_nonce, process_nonce_hex_) ||
      !SameBytes(grant.profile_nonce, profile->profile_nonce) ||
      grant.epoch != profile->epoch || grant.schema != kProjectionSchema ||
      grant.expiry.is_null() || grant.expiry <= now ||
      grant.engine_session_generation.empty() ||
      grant.engine_session_generation.size() > 128 ||
      !IsValidScope(grant.scope) ||
      (profile->scope && grant.scope != *profile->scope)) {
    return false;
  }
  const KeyStatus key = cipher_->status();
  if (!KeyQualifies(key.kind) || key.key_id.empty() ||
      !SameBytes(grant.key_id, key.key_id) ||
      grant.projection_json.size() > kMaxProjectionBytes) {
    return false;
  }
  const std::string digest = DigestHex(grant.projection_json);
  if (!SameBytes(digest, grant.digest)) {
    return false;
  }
  std::optional<Projection> projection = ParseProjection(grant.projection_json);
  if (!projection) {
    return false;
  }
  std::optional<std::string> ciphertext =
      cipher_->Encrypt(grant.projection_json);
  if (!ciphertext ||
      observed_publish_generation != profile->publish_generation ||
      grant.epoch != profile->epoch) {
    return false;
  }
  if (!profile->scope) {
    profile->scope = grant.scope;
  }
  Grant stored;
  stored.projection = std::move(*projection);
  stored.revision = stored.projection.revision;
  stored.digest = digest;
  stored.scope = grant.scope;
  stored.expiry = grant.expiry;
  stored.epoch = profile->epoch;
  stored.process_nonce = process_nonce_hex_;
  stored.profile_nonce = profile->profile_nonce;
  stored.installation_id = installation_id_;
  stored.key_id = key.key_id;
  stored.engine_session_generation = grant.engine_session_generation;
  stored.engine_key_id = grant.engine_key_id;
  stored.mac = grant.mac;
  stored.boot_id = grant.boot_id;
  stored.bearer_tag = profile->bearer_tag;
  profile->grant = std::move(stored);
  profile->ciphertext = std::move(*ciphertext);
  profile->publish_generation++;
  profile->exchange_attempts = 0;
  profile->probe_armed = true;
  Notify(profile_key, false);
  // A listener may have retired the grant before this returns.
  if (!profile->grant) {
    return false;
  }
  Persist(profile);
  return profile->grant.has_value();
}

StartupSession::GrantConsumeResult StartupSession::ConsumeAuthenticatedGrant(
    uintptr_t profile_key,
    const GrantEnvelope& grant,
    uint64_t observed_publish_generation,
    base::Time now) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Ensure(profile_key);
  if (!profile || observed_publish_generation != profile->publish_generation ||
      grant.installation_id.empty() || grant.mac.empty() ||
      grant.engine_key_id.empty() || grant.boot_id.empty() ||
      grant.engine_session_generation.empty() ||
      grant.engine_session_generation.size() > 128 ||
      grant.schema != kProjectionSchema || grant.expiry.is_null() ||
      grant.expiry <= now || grant.epoch != profile->epoch ||
      !SameBytes(grant.process_nonce, process_nonce_hex_) ||
      !SameBytes(grant.profile_nonce, profile->profile_nonce) ||
      !IsValidScope(grant.scope) ||
      (profile->scope && grant.scope != *profile->scope) ||
      grant.projection_json.size() > kMaxProjectionBytes ||
      !SameBytes(DigestHex(grant.projection_json), grant.digest) ||
      !ParseProjection(grant.projection_json)) {
    return GrantConsumeResult::kRejected;
  }
  const KeyStatus key = cipher_->status();
  if (!KeyQualifies(key.kind) || key.key_id.empty() ||
      !SameBytes(grant.key_id, key.key_id)) {
    return GrantConsumeResult::kRejected;
  }
  if (!installation_id_.empty() &&
      !SameBytes(grant.installation_id, installation_id_)) {
    SetInstallationId(grant.installation_id);
    return GrantConsumeResult::kRetired;
  }
  if (profile->grant &&
      !profile->grant->engine_session_generation.empty() &&
      !SameBytes(profile->grant->engine_session_generation,
                 grant.engine_session_generation)) {
    Retire(profile_key, profile, profile->scope, false);
    return GrantConsumeResult::kRetired;
  }
  if (profile->grant && !profile->grant->engine_key_id.empty() &&
      !SameBytes(profile->grant->engine_key_id, grant.engine_key_id)) {
    Retire(profile_key, profile, profile->scope, false);
    return GrantConsumeResult::kRetired;
  }
  if (installation_id_.empty()) {
    installation_id_ = grant.installation_id;
  }
  if (!AcceptGrant(profile_key, grant, observed_publish_generation, now)) {
    return GrantConsumeResult::kRejected;
  }
  return GrantConsumeResult::kPublished;
}

StartupSession::GrantConsumeResult StartupSession::CompleteOfflineGrant(
    uintptr_t profile_key,
    uint64_t observed_publish_generation,
    std::string_view response_json,
    base::Time now) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const GrantBody body = ParseGrantBody(response_json);
  if (body.kind == GrantBodyKind::kWithheld) {
    return GrantConsumeResult::kWithheld;
  }
  if (body.kind != GrantBodyKind::kGrant) {
    return GrantConsumeResult::kRejected;
  }
  return ConsumeAuthenticatedGrant(profile_key, body.envelope,
                                   observed_publish_generation, now);
}

StartupSession::OfflineGrantAttempt
StartupSession::PrepareOfflineGrantAttempt(uintptr_t profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  OfflineGrantAttempt attempt;
  Profile* profile = Ensure(profile_key);
  if (!profile) {
    return attempt;
  }
  const KeyStatus key = cipher_->status();
  if (!KeyQualifies(key.kind) || key.key_id.empty() ||
      profile->profile_nonce.empty()) {
    return attempt;
  }
  attempt.ready = true;
  attempt.observed_publish_generation = profile->publish_generation;
  attempt.body =
      GrantRequestBody(profile->epoch, profile->profile_nonce,
                       process_nonce_hex_, key.key_id, false,
                       profile->retired_navigation_id);
  return attempt;
}

void StartupSession::SetOfflineGrantsForTesting(bool enabled) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  offline_grants_enabled_ = enabled;
}

bool StartupSession::offline_grants_enabled() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return offline_grants_enabled_;
}

bool StartupSession::TryStartExchange(uintptr_t profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  // Off does not post, and that refusal is not an attempt. Production
  // starts on. The header is attached by the loopback post, not here.
  if (!offline_grants_enabled_ || !profile || profile->exchange_in_flight ||
      profile->grant || profile->pending_retire ||
      profile->exchange_attempts >= 2) {
    return false;
  }
  profile->exchange_in_flight = true;
  profile->exchange_attempts++;
  ReleaseOwnedConnecting(profile);
  profile->attempt_id++;
  return true;
}

bool StartupSession::TryStartWorkspaceParentExchange(uintptr_t profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto* profile = Find(profile_key);
  return profile && !profile->workspace_parent_exchange_fenced &&
         TryStartExchange(profile_key);
}

void StartupSession::FinishExchange(uintptr_t profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (Profile* profile = Find(profile_key)) {
    profile->exchange_in_flight = false;
  }
}

void StartupSession::FinishExchangeAttempt(uintptr_t profile_key,
                                           uint64_t attempt_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  if (!profile || profile->attempt_id != attempt_id) {
    return;
  }
  profile->exchange_in_flight = false;
}

uint64_t StartupSession::exchange_attempt_id(uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile ? profile->attempt_id : 0;
}

bool StartupSession::AllowsSaved(const StartupDocument& document,
                                 bool allow_dev,
                                 std::string_view authority,
                                 std::string_view revision,
                                 base::Time now) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!IsFeedFirstDocument(document, allow_dev)) {
    return false;
  }
  Profile* profile = Ensure(document.profile_key);
  if (!profile || profile->display_handle.empty() ||
      !SameBytes(authority, profile->display_handle)) {
    return false;
  }
  return GrantAllows(*profile, Authority(*profile), revision, now);
}

bool StartupSession::ClaimLaunch(const StartupDocument& document,
                                 bool allow_dev) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (launch_claimed_ || !document.visible ||
      !IsFeedFirstDocument(document, allow_dev)) {
    return false;
  }
  launch_claimed_ = true;
  return true;
}

bool StartupSession::Retry(const StartupDocument& document,
                           bool allow_dev,
                           std::string_view generation) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!IsFeedFirstDocument(document, allow_dev)) {
    return false;
  }
  Profile* profile = Ensure(document.profile_key);
  if (!profile || profile->recovery != RecoveryState::kExhausted ||
      !SameBytes(profile->generation, generation)) {
    return false;
  }
  profile->recovery = RecoveryState::kStarting;
  std::string next = base::StrCat(
      {profile->generation, ".",
       base::NumberToString(++profile->generation_clock)});
  if (next.size() > 128) {
    next = base::StrCat({"b", base::NumberToString(profile->generation_clock)});
  }
  profile->generation = std::move(next);
  Notify(document.profile_key, false);
  return true;
}

bool StartupSession::SignOut(const StartupDocument& document, bool allow_dev) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!IsStartupSurface(document, allow_dev)) {
    return false;
  }
  Profile* profile = Ensure(document.profile_key);
  if (!profile) {
    return false;
  }
  const bool ok = Retire(document.profile_key, profile, std::nullopt, true);
  MaybeDeliverRetire(document.profile_key);
  return ok;
}

bool StartupSession::RetireCredential(const StartupDocument& document,
                                      bool allow_dev,
                                      std::string_view expected_bearer) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!IsStartupSurface(document, allow_dev) || expected_bearer.empty()) {
    return false;
  }
  Profile* profile = Ensure(document.profile_key);
  if (!profile || !profile->bearer_tag) {
    return false;
  }
  const std::array<uint8_t, 32> tag = crypto::hash::Sha256(expected_bearer);
  if (!crypto::SecureMemEqual(base::as_byte_span(tag),
                              base::as_byte_span(*profile->bearer_tag))) {
    return false;
  }
  const bool ok = Retire(document.profile_key, profile, std::nullopt, true);
  MaybeDeliverRetire(document.profile_key);
  return ok;
}

bool StartupSession::ChangeScope(uintptr_t profile_key,
                                 std::optional<Scope> scope) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (scope && !IsValidScope(*scope)) {
    return false;
  }
  Profile* profile = Ensure(profile_key);
  if (!profile) {
    return false;
  }
  if (profile->scope == scope) {
    return true;
  }
  const bool ok = Retire(profile_key, profile, std::move(scope), true);
  MaybeDeliverRetire(profile_key);
  return ok;
}

std::optional<std::string> StartupSession::SessionAuthority(
    uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  if (!profile || !profile->grant || !profile->scope ||
      !IsValidScope(*profile->scope)) {
    return std::nullopt;
  }
  const std::string authority = Authority(*profile);
  if (!GrantAllows(*profile, authority, profile->grant->revision,
                   base::Time::Now())) {
    return std::nullopt;
  }
  return authority;
}

std::optional<Scope> StartupSession::VerifiedScope(
    uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!SessionAuthority(profile_key)) {
    return std::nullopt;
  }
  const Profile* profile = Find(profile_key);
  if (!profile || !profile->scope) {
    return std::nullopt;
  }
  return *profile->scope;
}

std::optional<std::array<uint8_t, 32>> StartupSession::VerifiedSessionBearerTag(
    uintptr_t profile_key) const {
  if (!SessionAuthority(profile_key)) {
    return std::nullopt;
  }
  return Find(profile_key)->grant->bearer_tag;
}

bool StartupSession::MatchesSessionBearerTag(
    uintptr_t profile_key,
    const std::array<uint8_t, 32>& tag) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile && profile->grant && profile->grant->bearer_tag &&
         TagsEqual(*profile->grant->bearer_tag, tag) &&
         SessionAuthority(profile_key).has_value();
}

std::optional<StartupSession::WelcomeProfileProof>
StartupSession::GetWelcomeProfileProof(uintptr_t profile_key) const {
  if (!SessionAuthority(profile_key)) {
    return std::nullopt;
  }
  const Profile* profile = Find(profile_key);
  const Grant& grant = *profile->grant;
  if (!profile->requires_native_custody || !profile->native_route_revision ||
      !grant.bearer_tag || grant.profile_nonce.empty() ||
      grant.process_nonce.empty()) {
    return std::nullopt;
  }
  return WelcomeProfileProof{
      grant.profile_nonce, grant.process_nonce,
      grant.epoch,         *profile->native_route_revision,
      grant.expiry,        *grant.bearer_tag};
}

bool StartupSession::ConfirmRevocation(uintptr_t profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Ensure(profile_key);
  if (!profile) {
    return false;
  }
  const bool ok = Retire(profile_key, profile, std::nullopt, true);
  MaybeDeliverRetire(profile_key);
  return ok;
}

bool StartupSession::ReplaceServer(uintptr_t profile_key) {
  return ConfirmRevocation(profile_key);
}

std::string StartupSession::ContextJson(const StartupDocument& document,
                                        bool allow_dev,
                                        base::Time now) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!IsFeedFirstDocument(document, allow_dev)) {
    return std::string();
  }
  Profile* profile = Ensure(document.profile_key);
  if (!profile) {
    return std::string();
  }
  const bool show =
      profile->grant &&
      GrantAllows(*profile, Authority(*profile), profile->grant->revision, now);
  base::DictValue root;
  root.Set("authority", profile->display_handle);
  const bool packaged_owner =
      profile->requires_native_custody &&
      document.origin == chrome::kPackagedMagicanUiOrigin;
  if (profile->scope && (!packaged_owner || show)) {
    root.Set("scope", base::DictValue()
                          .Set("principal", profile->scope->principal)
                          .Set("workspace", profile->scope->workspace));
  } else {
    root.Set("scope", base::Value());
  }
  root.Set("recovery",
           base::DictValue()
               .Set("generation", profile->generation)
               .Set("state", RecoveryStateWire(profile->recovery)));
  root.Set("mode", DisplayModeWire(profile->mode));
  root.Set("nativeLeftLoom", document.native_left_loom);
  if (document.native_composer) {
    root.Set("nativeComposer", true);
  }
  if (profile->acquisition == AcquisitionState::kSignIn ||
      profile->acquisition == AcquisitionState::kSignInAgain) {
    root.Set("acquisition", "sign-in");
  } else if (profile->acquisition == AcquisitionState::kRetry) {
    root.Set("acquisition", "retry");
  } else if (packaged_owner &&
             profile->acquisition == AcquisitionState::kConnecting &&
             profile->connection_retry_number > 0) {
    root.Set("connectionRetry",
             base::DictValue()
                 .Set("number", profile->connection_retry_number)
                 .Set("limit", profile->connection_retry_limit));
  }
  if (show && profile->grant) {
    root.Set("saved",
             base::DictValue()
                 .Set("projection", ProjectionDict(profile->grant->projection))
                 .Set("expiresAt",
                      static_cast<double>(
                          profile->grant->expiry.InMillisecondsSinceUnixEpoch())));
  } else {
    root.Set("saved", base::Value());
  }
  if (profile->local_error) {
    root.Set("localError", true);
  }
  return base::WriteJson(root).value_or(std::string());
}

StartupSession::AcquisitionState StartupSession::acquisition_state(
    uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile ? profile->acquisition : AcquisitionState::kIdle;
}

void StartupSession::SetAcquisitionState(uintptr_t profile_key,
                                         AcquisitionState state) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  if (!profile || profile->acquisition == state) {
    return;
  }
  profile->acquisition = state;
  profile->connection_retry_number = 0;
  Notify(profile_key, state == AcquisitionState::kSignIn ||
                          state == AcquisitionState::kSignInAgain);
}

bool StartupSession::NoteGrantClock(uintptr_t profile_key, base::Time now) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  if (!profile || !profile->requires_native_custody || !profile->grant ||
      profile->acquisition != AcquisitionState::kIdle ||
      now < profile->grant->expiry) {
    return false;
  }
  // Leave the stored grant in place. A later sign-in replaces it. Tabs and
  // windows stay; listeners only republish the sign-in cue.
  SetAcquisitionState(profile_key, AcquisitionState::kSignInAgain);
  return profile->acquisition == AcquisitionState::kSignInAgain;
}

std::optional<base::Time> StartupSession::GrantExpiry(
    uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  if (!profile || !profile->requires_native_custody || !profile->grant ||
      profile->acquisition != AcquisitionState::kIdle) {
    return std::nullopt;
  }
  return profile->grant->expiry;
}

void StartupSession::SetConnectionRetry(uintptr_t profile_key,
                                        uint64_t attempt_id,
                                        int number,
                                        int limit) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  if (!profile || profile->attempt_id != attempt_id ||
      profile->acquisition != AcquisitionState::kConnecting || number < 1 ||
      number > limit) {
    return;
  }
  profile->connection_retry_number = number;
  profile->connection_retry_limit = limit;
  Notify(profile_key, false);
}

void StartupSession::FenceNativeCredentials(uintptr_t profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  if (!profile) {
    return;
  }
  profile->exchange_attempts = 0;
  profile->probe_armed = false;
  profile->native_route_revision.reset();
  profile->pending_retire = false;
  profile->retire_in_flight = false;
  ++profile->retire_post_id;
  // An old best-effort retire addresses the previous pair even if it arrives
  // after a replacement credential has acquired its grant.
  profile->profile_nonce = base::HexEncodeLower(crypto::RandBytesAsArray<32>());
  Retire(profile_key, profile, std::nullopt, false);
}

bool StartupSession::MatchesProfile(uintptr_t profile_key,
                                    std::string_view stable_id) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile && profile->stable_id == stable_id;
}

void StartupSession::RequireNativeCustody(uintptr_t profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (Profile* profile = Find(profile_key);
      profile && !profile->requires_native_custody) {
    profile->requires_native_custody = true;
    if (profile->grant && !profile->native_route_revision) {
      FenceNativeCredentials(profile_key);
    }
  }
}

bool StartupSession::RequiresNativeCustody(uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile && profile->requires_native_custody;
}

void StartupSession::BindNativeRoute(uintptr_t profile_key,
                                     uint64_t route_revision) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (Profile* profile = Find(profile_key)) {
    profile->native_route_revision = route_revision;
  }
}

void StartupSession::NotifyNativeAcquisitionSettled(uintptr_t profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Notify(profile_key, false);
}

bool StartupSession::TryStartNativeAcquisition(uintptr_t profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  if (!offline_grants_enabled_ || !profile || profile->exchange_in_flight ||
      profile->acquisition != AcquisitionState::kIdle) {
    return false;
  }
  // This attempt becomes the owner of kConnecting. Do not settle it here.
  ++profile->attempt_id;
  profile->exchange_in_flight = true;
  SetAcquisitionState(profile_key, AcquisitionState::kConnecting);
  return true;
}

bool StartupSession::NativeAcquisitionCurrent(
    uintptr_t profile_key,
    uint64_t attempt_id,
    uint64_t publish_generation,
    std::string_view recovery_generation) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile && profile->attempt_id == attempt_id &&
         profile->publish_generation == publish_generation &&
         profile->generation == recovery_generation;
}

std::string StartupSession::RecoveryGeneration(uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile ? profile->generation : std::string();
}

std::string StartupSession::NativeRetireBody(uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  if (!profile || !offline_grants_enabled_) {
    return {};
  }
  return GrantRequestBody(profile->epoch + 1, profile->profile_nonce,
                          process_nonce_hex_, cipher_->status().key_id, true,
                          std::nullopt);
}

uint64_t StartupSession::AddListener(Listener listener) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const uint64_t id = next_listener_++;
  listeners_.emplace(id, std::move(listener));
  return id;
}

void StartupSession::RemoveListener(uint64_t id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  listeners_.erase(id);
}

std::string StartupSession::process_nonce() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return process_nonce_hex_;
}

std::string StartupSession::profile_nonce_for_testing(
    uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile ? profile->profile_nonce : std::string();
}

uint64_t StartupSession::epoch_for_testing(uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile ? profile->epoch : 0;
}

uint64_t StartupSession::publish_generation_for_testing(
    uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile ? profile->publish_generation : 0;
}

std::string StartupSession::authority_for_testing(uintptr_t profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Ensure(profile_key);
  return profile ? Authority(*profile) : std::string();
}

std::string StartupSession::display_handle_for_testing(uintptr_t profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Ensure(profile_key);
  return profile ? profile->display_handle : std::string();
}

std::string StartupSession::installation_id_for_testing() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return installation_id_;
}

std::string StartupSession::engine_session_generation_for_testing(
    uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  if (!profile || !profile->grant) {
    return std::string();
  }
  return profile->grant->engine_session_generation;
}

std::string StartupSession::engine_key_id_for_testing(
    uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  if (!profile || !profile->grant) {
    return std::string();
  }
  return profile->grant->engine_key_id;
}

std::string StartupSession::mac_for_testing(uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  if (!profile || !profile->grant) {
    return std::string();
  }
  return profile->grant->mac;
}

bool StartupSession::local_error_for_testing(uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile && profile->local_error;
}

std::string StartupSession::generation_for_testing(
    uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile ? profile->generation : std::string();
}

RecoveryState StartupSession::recovery_for_testing(
    uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile ? profile->recovery : RecoveryState::kUnknown;
}

bool StartupSession::probe_armed_for_testing(uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile && profile->probe_armed;
}

bool StartupSession::pending_retire_for_testing(uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile && profile->pending_retire;
}

bool StartupSession::retire_in_flight_for_testing(
    uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile && profile->retire_in_flight;
}

uint64_t StartupSession::attempt_id_for_testing(uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile ? profile->attempt_id : 0;
}

int StartupSession::exchange_attempts_for_testing(
    uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile ? profile->exchange_attempts : 0;
}

std::optional<int64_t> StartupSession::retired_navigation_for_testing(
    uintptr_t profile_key) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const Profile* profile = Find(profile_key);
  return profile ? profile->retired_navigation_id : std::nullopt;
}

StartupSession::Profile* StartupSession::Find(uintptr_t profile_key) {
  const auto it = profiles_.find(profile_key);
  return it == profiles_.end() ? nullptr : &it->second;
}

const StartupSession::Profile* StartupSession::Find(
    uintptr_t profile_key) const {
  const auto it = profiles_.find(profile_key);
  return it == profiles_.end() ? nullptr : &it->second;
}

StartupSession::Profile* StartupSession::Ensure(uintptr_t profile_key) {
  Profile* profile = Find(profile_key);
  if (!profile) {
    return nullptr;
  }
  SyncKey(profile_key, profile);
  return Find(profile_key);
}

void StartupSession::Load(Profile* profile) {
  RotateDisplayHandle(profile);
  profile->key = cipher_->status();
  profile->saw_key = true;
  std::optional<StartupRecord> record = store_->Read(profile->stable_id);
  if (!record || record->profile_nonce.empty()) {
    profile->profile_nonce =
        base::HexEncodeLower(crypto::RandBytesAsArray<32>());
    profile->epoch = 0;
    Persist(profile);
    return;
  }
  profile->profile_nonce = record->profile_nonce;
  profile->epoch = record->epoch;
  profile->ciphertext = record->ciphertext;
  if (record->has_scope) {
    Scope scope{record->principal, record->workspace};
    if (IsValidScope(scope)) {
      profile->scope = std::move(scope);
    }
  }
  const bool key_ok = KeyQualifies(profile->key.kind) &&
                      !profile->key.key_id.empty() &&
                      profile->key.key_id == record->key_id;
  // A matching key still does not create a display grant. A key or provider
  // change drops the old copy without decrypting it.
  if (!profile->ciphertext.empty() && !key_ok) {
    profile->ciphertext.clear();
    profile->epoch++;
    Persist(profile);
  }
}

bool StartupSession::Persist(Profile* profile) {
  const uint64_t epoch = profile->epoch;
  const uint64_t generation = profile->publish_generation;
  if (!store_->Write(profile->stable_id, ToRecord(*profile))) {
    profile->local_error = true;
    return false;
  }
  if (profile->epoch != epoch || profile->publish_generation != generation) {
    profile->local_error = true;
    return false;
  }
  profile->local_error = false;
  return true;
}

bool StartupSession::Retire(uintptr_t profile_key,
                            Profile* profile,
                            std::optional<Scope> scope,
                            bool schedule_authority_post) {
  ReleaseOwnedConnecting(profile);
  profile->attempt_id++;
  profile->exchange_in_flight = false;
  profile->grant.reset();
  profile->bearer_tag.reset();
  profile->ciphertext.clear();
  profile->scope = std::move(scope);
  profile->epoch++;
  profile->publish_generation++;
  RotateDisplayHandle(profile);
  if (schedule_authority_post) {
    profile->workspace_parent_exchange_fenced = true;
  }
  if (schedule_authority_post && offline_grants_enabled_) {
    profile->pending_retire = true;
    profile->retire_process_nonce = process_nonce_hex_;
    profile->retire_profile_nonce = profile->profile_nonce;
    profile->retire_epoch = profile->epoch;
    if (profile->retire_in_flight) {
      profile->retire_post_id++;
      profile->retire_in_flight = false;
    }
  }
  Notify(profile_key, true);
  return Persist(profile);
}

void StartupSession::MaybeDeliverRetire(uintptr_t profile_key) {
  if (!deliver_retires_) {
    return;
  }
  DeliverPendingRetire(profile_key);
}

void StartupSession::ReleaseOwnedConnecting(Profile* profile) {
  if (profile->requires_native_custody &&
      profile->acquisition == AcquisitionState::kConnecting) {
    profile->acquisition = AcquisitionState::kRetry;
    profile->connection_retry_number = 0;
  }
}

void StartupSession::SyncKey(uintptr_t profile_key, Profile* profile) {
  const KeyStatus key = cipher_->status();
  // The packaged acquisition installs the process key after it has taken its
  // attempt. Missing to present is the first sighting, not a rotation: nothing
  // was sealed without a key, so the attempt and generations stay valid.
  if (!profile->saw_key || !KeyQualifies(profile->key.kind)) {
    profile->key = key;
    profile->saw_key = true;
    return;
  }
  if (key == profile->key) {
    return;
  }
  profile->key = key;
  ReleaseOwnedConnecting(profile);
  profile->attempt_id++;
  profile->exchange_in_flight = false;
  profile->grant.reset();
  profile->ciphertext.clear();
  profile->epoch++;
  profile->publish_generation++;
  RotateDisplayHandle(profile);
  Notify(profile_key, true);
  Persist(profile);
}

void StartupSession::Notify(uintptr_t profile_key, bool auth_lost) {
  std::vector<Listener> listeners;
  listeners.reserve(listeners_.size());
  for (const auto& entry : listeners_) {
    listeners.push_back(entry.second);
  }
  for (const Listener& listener : listeners) {
    if (listener) {
      listener.Run(profile_key, auth_lost);
    }
  }
}

void StartupSession::RotateDisplayHandle(Profile* profile) {
  std::string handle;
  do {
    handle = base::StrCat(
        {"h1:", base::HexEncodeLower(crypto::RandBytesAsArray<32>())});
  } while (handle.find(process_nonce_hex_) != std::string::npos);
  profile->display_handle = std::move(handle);
}

std::string StartupSession::Authority(const Profile& profile) const {
  return base::StrCat({"v1:", process_nonce_hex_, ":",
                       base::NumberToString(profile.epoch)});
}

bool StartupSession::GrantAllows(const Profile& profile,
                                 std::string_view authority,
                                 std::string_view revision,
                                 base::Time now) const {
#if BUILDFLAG(IS_MAC)
  if (profile.requires_native_custody &&
      (!profile.native_route_revision ||
       *profile.native_route_revision != settings::EngineRouteRevision())) {
    return false;
  }
#endif
  if (!profile.grant || !SameBytes(authority, Authority(profile)) ||
      !SameBytes(revision, profile.grant->revision) ||
      now >= profile.grant->expiry || profile.grant->epoch != profile.epoch ||
      !SameBytes(profile.grant->process_nonce, process_nonce_hex_) ||
      !SameBytes(profile.grant->profile_nonce, profile.profile_nonce) ||
      installation_id_.empty() ||
      !SameBytes(profile.grant->installation_id, installation_id_) ||
      !KeyQualifies(profile.key.kind) || profile.key.key_id.empty() ||
      !SameBytes(profile.grant->key_id, profile.key.key_id) || !profile.scope ||
      profile.grant->scope != *profile.scope) {
    return false;
  }
  return true;
}

StartupRecord StartupSession::ToRecord(const Profile& profile) const {
  StartupRecord record;
  record.profile_nonce = profile.profile_nonce;
  record.epoch = profile.epoch;
  record.key_id = profile.key.key_id;
  record.installation_id = installation_id_;
  record.ciphertext = profile.ciphertext;
  if (profile.scope) {
    record.has_scope = true;
    record.principal = profile.scope->principal;
    record.workspace = profile.scope->workspace;
  }
  return record;
}

StartupSession::GrantFetchEffect StartupSession::CompleteGrantFetch(
    uintptr_t profile_key,
    uint64_t attempt_id,
    uint64_t observed_publish_generation,
    std::optional<int> status,
    std::string body,
    std::optional<std::array<uint8_t, 32>> bearer_tag,
    base::Time now,
    const std::optional<Scope>& required_scope) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  if (!profile || profile->attempt_id != attempt_id) {
    return GrantFetchEffect::kNone;
  }
  if (observed_publish_generation != profile->publish_generation) {
    FinishExchangeAttempt(profile_key, attempt_id);
    return GrantFetchEffect::kNone;
  }
  std::optional<GrantBody> checked_body;
  if (required_scope) {
    if (status == 200) {
      checked_body = ParseGrantBody(body);
    }
    if (!checked_body || checked_body->kind != GrantBodyKind::kGrant ||
        checked_body->envelope.scope != *required_scope) {
      FinishExchangeAttempt(profile_key, attempt_id);
      return GrantFetchEffect::kNone;
    }
  }
  const bool mismatch =
      bearer_tag && profile->grant && profile->grant->bearer_tag &&
      !TagsEqual(*bearer_tag, *profile->grant->bearer_tag);
  if (!status) {
    if (mismatch) {
      FinishExchangeAttempt(profile_key, attempt_id);
      Retire(profile_key, profile, profile->scope, false);
      return GrantFetchEffect::kNone;
    }
    profile->probe_armed = true;
    FinishExchangeAttempt(profile_key, attempt_id);
    return GrantFetchEffect::kNone;
  }
  const int code = *status;
  // issue_display_grant records this id only when it returns Ok, which
  // is HTTP 200. A 4xx or 5xx leaves it for the next authenticating post.
  if (code >= 200 && code < 300 && profile->grant) {
    profile->retired_navigation_id.reset();
  }
  if (mismatch) {
    FinishExchangeAttempt(profile_key, attempt_id);
    Retire(profile_key, profile, profile->scope, false);
    return GrantFetchEffect::kNone;
  }
  if (code == 401) {
    const bool confirmed = profile->grant && profile->grant->bearer_tag &&
                           bearer_tag &&
                           TagsEqual(*profile->grant->bearer_tag, *bearer_tag);
    if (confirmed || !profile->grant) {
      FinishExchangeAttempt(profile_key, attempt_id);
      if (confirmed) {
        Retire(profile_key, profile, profile->scope, false);
      }
      return GrantFetchEffect::kNone;
    }
    profile->probe_armed = true;
    FinishExchangeAttempt(profile_key, attempt_id);
    return GrantFetchEffect::kNone;
  }
  if (code < 200 || code >= 300) {
    profile->probe_armed = true;
    FinishExchangeAttempt(profile_key, attempt_id);
    return GrantFetchEffect::kNone;
  }
  const GrantBody parsed =
      checked_body ? std::move(*checked_body) : ParseGrantBody(body);
  if (parsed.kind != GrantBodyKind::kGrant || !bearer_tag) {
    profile->probe_armed = false;
    FinishExchangeAttempt(profile_key, attempt_id);
    return GrantFetchEffect::kNone;
  }
  const bool had_grant = profile->grant.has_value();
  std::string old_generation;
  std::string old_key;
  std::string old_install;
  if (had_grant) {
    old_generation = profile->grant->engine_session_generation;
    old_key = profile->grant->engine_key_id;
    old_install = profile->grant->installation_id;
  }
  const auto previous_tag = profile->bearer_tag;
  NoteBearerTag(profile_key, *bearer_tag, attempt_id);
  const GrantConsumeResult consumed = ConsumeAuthenticatedGrant(
      profile_key, parsed.envelope, observed_publish_generation, now);
  profile = Find(profile_key);
  if (!profile) {
    return consumed == GrantConsumeResult::kRetired
               ? GrantFetchEffect::kStartCold
               : GrantFetchEffect::kNone;
  }
  if (consumed == GrantConsumeResult::kRetired) {
    return GrantFetchEffect::kStartCold;
  }
  // A listener can retire during publish. That bump is a newer attempt.
  // Restoring the tag or finishing here would undo it.
  if (profile->attempt_id != attempt_id) {
    return GrantFetchEffect::kNone;
  }
  if (consumed == GrantConsumeResult::kRejected) {
    profile->bearer_tag = previous_tag;
  }
  if (consumed == GrantConsumeResult::kPublished && had_grant &&
      profile->grant &&
      SameBytes(profile->grant->engine_session_generation, old_generation) &&
      SameBytes(profile->grant->engine_key_id, old_key) &&
      SameBytes(profile->grant->installation_id, old_install)) {
    profile->probe_armed = false;
  }
  if (consumed != GrantConsumeResult::kPublished) {
    profile->probe_armed = false;
  }
  FinishExchangeAttempt(profile_key, attempt_id);
  return GrantFetchEffect::kNone;
}

StartupSession::ExchangeTicket StartupSession::BeginRevalidate(
    uintptr_t profile_key,
    int64_t navigation_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ExchangeTicket ticket;
  Profile* profile = Find(profile_key);
  if (!offline_grants_enabled_ || !profile || !profile->grant ||
      profile->exchange_in_flight || !profile->probe_armed ||
      profile->pending_retire || navigation_id <= 0) {
    return ticket;
  }
  const KeyStatus key = cipher_->status();
  if (!KeyQualifies(key.kind) || key.key_id.empty() ||
      profile->profile_nonce.empty()) {
    return ticket;
  }
  ReleaseOwnedConnecting(profile);
  profile->attempt_id++;
  profile->exchange_in_flight = true;
  profile->last_revalidate_navigation = navigation_id;
  ticket.started = true;
  ticket.attempt_id = profile->attempt_id;
  ticket.observed_publish_generation = profile->publish_generation;
  ticket.body = GrantRequestBody(profile->epoch, profile->profile_nonce,
                                 process_nonce_hex_, key.key_id, false,
                                 profile->retired_navigation_id);
  return ticket;
}

StartupSession::RetirePost StartupSession::BeginRetirePost(
    uintptr_t profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  RetirePost post;
  Profile* profile = Find(profile_key);
  if (!profile || !profile->pending_retire || profile->retire_in_flight) {
    return post;
  }
  profile->retire_in_flight = true;
  profile->retire_post_id++;
  std::string key_id;
  if (const KeyStatus key = cipher_->status(); KeyQualifies(key.kind)) {
    key_id = key.key_id;
  }
  post.started = true;
  post.retire_post_id = profile->retire_post_id;
  post.body = GrantRequestBody(profile->retire_epoch,
                               profile->retire_profile_nonce,
                               profile->retire_process_nonce, key_id, true,
                               std::nullopt);
  return post;
}

void StartupSession::CompleteRetireFetch(uintptr_t profile_key,
                                         uint64_t retire_post_id,
                                         std::optional<int> status) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  if (!profile || !profile->pending_retire ||
      profile->retire_post_id != retire_post_id) {
    return;
  }
  const bool stop =
      status && (*status == 200 || (*status >= 400 && *status < 500));
  if (stop) {
    profile->pending_retire = false;
  }
  profile->retire_in_flight = false;
}

StartupSession::FeedAttachPlan StartupSession::OnFeedAttach(
    uintptr_t profile_key,
    int64_t navigation_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  FeedAttachPlan plan;
  Profile* profile = Find(profile_key);
  if (!profile) {
    return plan;
  }
  if (!profile->last_revalidate_navigation ||
      *profile->last_revalidate_navigation != navigation_id) {
    profile->probe_armed = true;
  }
  if (profile->pending_retire) {
    plan.retire = !profile->retire_in_flight;
    return plan;
  }
  plan.cold = true;
  plan.revalidate = true;
  return plan;
}

void StartupSession::NoteRetiredNavigation(uintptr_t profile_key,
                                           int64_t navigation_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Profile* profile = Find(profile_key);
  if (!profile || navigation_id <= 0) {
    return;
  }
  profile->retired_navigation_id = navigation_id;
}

void StartupSession::EnableProcessRetireDelivery() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  deliver_retires_ = true;
}

SealingCipher& GetProcessSealingCipher() {
  static base::NoDestructor<SealingCipher> cipher;
  return *cipher;
}

StartupSession& GetStartupSession() {
  static base::NoDestructor<MemoryStartupStore> store;
  // A 32-byte array is trivially destructible, so NoDestructor refuses it.
  // The bytes are random, so this is a function-local static, not constinit.
  static const std::array<uint8_t, 32> nonce = crypto::RandBytesAsArray<32>();
  static base::NoDestructor<StartupSession> session(
      store.get(), &GetProcessSealingCipher(), std::string(), nonce);
  session->EnableProcessRetireDelivery();
  return *session;
}

}  // namespace magican::startup
