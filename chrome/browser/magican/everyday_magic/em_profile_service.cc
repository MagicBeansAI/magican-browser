// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_profile_service.h"

#include <algorithm>
#include <utility>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/supports_user_data.h"
#include "base/task/thread_pool.h"
#include "build/build_config.h"
#include "chrome/browser/magican/common/automation_link.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/everyday_magic/em_switch.h"
#include "chrome/browser/magican/everyday_magic/em_text.h"
#include "chrome/browser/magican/everyday_magic/em_url.h"
#include "chrome/browser/magican/everyday_magic/everyday_magic_enabled.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/storage_partition.h"
#include "crypto/hash.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/startup/startup_custody.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#endif

namespace magican::em {
namespace {

constexpr char kSettingsPath[] = "/api/magician/v2/magic/settings";
constexpr char kStreamPath[] = "/api/magician/v2/magic/stream";
constexpr char kMomentsPath[] = "/api/magician/v2/magic/browser/moments";
constexpr char kRevokePath[] = "/api/magician/v2/magic/browser/revoke";
constexpr size_t kMaxSettingsFrame = 512;
constexpr size_t kMaxStreamLine = 16 * 1024;
constexpr size_t kMaxSelectionUploads = 64;
constexpr size_t kMaxEarUnread = 99;
constexpr base::TimeDelta kSelectionResultsLifetime = base::Minutes(5);

constexpr size_t kMaxSettingsBytes = 4096;
constexpr size_t kMaxMomentResponseBytes = 2048;
constexpr size_t kMaxRevokeResponseBytes = 1024;
constexpr size_t kMaxRevokes = 8;
constexpr base::TimeDelta kRequestTimeout = base::Seconds(15);
constexpr base::TimeDelta kRefreshInterval = base::Seconds(60);
constexpr size_t kReconnectAttempts = 5;
constexpr base::TimeDelta kReconnectBaseDelay = base::Seconds(1);

constexpr net::NetworkTrafficAnnotationTag kTraffic =
    net::DefineNetworkTrafficAnnotation("magican_everyday_magic_browser", R"(
        semantics {
          sender: "Magican Everyday Magic"
          description:
            "Reads the owner's Everyday Magic on/off setting, listens on "
            "that scope's authenticated event stream for em_state, and sends "
            "a real-tab moment or a revocation to the owner's loopback "
            "Magician engine. The engine decides the gate. Other stream "
            "events are discarded. The browser does not send this to a "
            "remote, dev-preview, or container engine, and it does not "
            "answer a consent prompt."
          trigger:
            "The owner has a verified scope, the selected engine is "
            "loopback, and a positive settings read is current. The stream "
            "stays open while that read is current. Revocations also run "
            "when that read or the stream turns off, or the scope changes."
          data:
            "The setting request carries the engine session bearer and the "
            "verified principal and workspace. A moment carries a sanitized "
            "http(s) URL and a title. A selection also carries the selected "
            "text. A dwell or an article-done carries no page excerpt. "
            "Pages the browser denylist refuses are not sent. No cookies."
          destination: OTHER
          destination_other:
            "The owner's Magician engine on 127.0.0.1 or ::1."
          internal {
            contacts {
              owners: "//chrome/browser/magican/everyday_magic/BUILD.gn"
            }
          }
          user_data {
            type: SENSITIVE_URL
            type: OTHER
          }
          last_reviewed: "2026-12-07"
        }
        policy {
          cookies_allowed: NO
          setting:
            "Sent only while Everyday Magic reads on for the verified "
            "scope. Turning it off drops unsent moments."
          policy_exception_justification:
            "A loopback call to the owner's own Magician engine."
        })");

const void* ServiceKey() {
  static const int kKey = 0;
  return &kKey;
}

class PersonalBrokerOwner : public base::SupportsUserData::Data {
 public:
  explicit PersonalBrokerOwner(scoped_refptr<EmProfileService> broker)
      : broker_(std::move(broker)) {}

  EmProfileService* get() const { return broker_.get(); }

 private:
  scoped_refptr<EmProfileService> broker_;
};

std::vector<std::string> HostsFromPref(const PrefService* prefs,
                                       const char* name) {
  std::vector<std::string> hosts;
  if (!prefs) {
    return hosts;
  }
  for (const base::Value& entry : prefs->GetList(name)) {
    if (const std::string* host = entry.GetIfString()) {
      hosts.push_back(*host);
    }
  }
  return hosts;
}

std::string_view TrimView(std::string_view text) {
  while (!text.empty() &&
         (text.front() == ' ' || text.front() == '\t')) {
    text.remove_prefix(1);
  }
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
    text.remove_suffix(1);
  }
  return text;
}

}  // namespace

EmProfileService::ReadContext::ReadContext(std::string authority,
                                           std::string principal,
                                           std::string workspace,
                                           uint64_t route_revision,
                                           bool native_custody)
    : authority(std::move(authority)),
      principal(std::move(principal)),
      workspace(std::move(workspace)),
      route_revision(route_revision),
      native_custody(native_custody) {}
EmProfileService::ReadContext::ReadContext(ReadContext&&) = default;
EmProfileService::ReadContext::~ReadContext() = default;

EmProfileService::BearerRead::BearerRead() = default;
EmProfileService::BearerRead::BearerRead(BearerRead&&) = default;
EmProfileService::BearerRead::~BearerRead() {
  Wipe(&token);
}

// Off the UI thread. Use one route snapshot for credential selection.
EmProfileService::BearerRead EmProfileService::ReadLoopbackBearer(
    const base::FilePath& profile_path,
    uint64_t route_revision,
    bool native_custody) {
  BearerRead read;
  const auto route = edge::ReadSelectedSettingsEngineRoute();
  if (!route || route->revision != route_revision ||
      !IsLoopbackEngine(route->url)) {
    return read;
  }
  read.origin = route->url;
  if (native_custody) {
#if BUILDFLAG(IS_MAC)
    auto session = startup::ReadCustody(startup::MakeCustodyOwner(profile_path),
                                        read.origin);
    if (session) {
      read.token = std::string(session->bearer());
      read.tag = crypto::hash::Sha256(read.token);
      read.expiry = session->expiry();
    }
#endif
    return read;
  }

  const std::optional<credential::ApiOrigin> parsed =
      credential::ParseApiOrigin(read.origin.spec());
  if (!parsed) {
    return read;
  }
  const std::string account = credential::EngineKeychainAccount(*parsed);
  if (!credential::IsKeychainAccount(account)) {
    return read;
  }
  base::expected<std::optional<std::string>, std::string> item =
      credential::CopyStoredSecret(credential::kEngineSessionService, account,
                                   /*allow_ui=*/false);
  if (!item.has_value() || !item.value()) {
    return read;
  }
  std::string raw = std::move(*item.value());
  base::expected<std::optional<std::string>, std::string> decoded =
      credential::DecodeEngineSession(*parsed, raw);
  Wipe(&raw);
  if (decoded.has_value() && decoded.value()) {
    read.token = std::move(*decoded.value());
    read.tag = crypto::hash::Sha256(read.token);
  }
  return read;
}

// static
EmProfileService* EmProfileService::Get(Profile* profile) {
  if (!profile || profile->IsOffTheRecord() || profile->IsGuestSession() ||
      IsAutomationProfile(profile)) {
    return nullptr;
  }
  if (auto* existing = static_cast<PersonalBrokerOwner*>(
          profile->GetUserData(ServiceKey()))) {
    return existing->get();
  }
  auto created = base::WrapRefCounted(new EmProfileService(profile));
  profile->SetUserData(ServiceKey(),
                       std::make_unique<PersonalBrokerOwner>(created));
  created->Start();
  return created.get();
}

#if BUILDFLAG(IS_MAC)
scoped_refptr<EmProfileService> EmProfileService::GetForWorkspace(
    Profile* profile,
    const BrowserWindowInterface& window) {
  if (!profile || profile->IsOffTheRecord() || profile->IsGuestSession() ||
      IsAutomationProfile(profile) || window.GetProfile() != profile) {
    return nullptr;
  }
  auto session = startup::WorkspaceSessionForWindow(window);
  if (!session) {
    return nullptr;
  }
  static base::NoDestructor<
      std::map<const startup::WorkspaceWindowSession*,
               base::WeakPtr<EmProfileService>>> brokers;
  std::erase_if(*brokers, [](const auto& item) { return !item.second; });
  auto& broker = (*brokers)[session.get()];
  if (broker) {
    return base::WrapRefCounted(broker.get());
  }
  auto created = base::WrapRefCounted(new EmProfileService(profile));
  created->workspace_session_ = std::move(session);
  broker = created->weak_factory_.GetWeakPtr();
  created->Start();
  return created;
}

EmProfileService::BearerRead EmProfileService::ReadWorkspaceBearer(
    scoped_refptr<startup::WorkspaceWindowSession> session) {
  const auto& roster = session->roster();
  BearerRead read;
  if (!session->current() || !startup::IsWorkspaceRosterCurrent(roster) ||
      !IsLoopbackEngine(roster.engine)) {
    return read;
  }
  read.origin = roster.engine;
  read.token = std::string(session->session_.bearer());
  read.tag = crypto::hash::Sha256(read.token);
  read.expiry = session->expiry();
  return read;
}
#endif

bool EmProfileService::OwnsWindow(const BrowserWindowInterface& window) const {
  if (window.GetProfile() != profile_) {
    return false;
  }
#if BUILDFLAG(IS_MAC)
  if (workspace_session_) {
    return startup::WorkspaceSessionForWindow(window) == workspace_session_;
  }
#endif
  const auto* init = BrowserInitState::From(&window);
  return init && !init->RequiresMagicanWorkspaceSession();
}

EmProfileService::EmProfileService(Profile* profile)
    : profile_(profile),
      profile_key_(reinterpret_cast<uintptr_t>(profile)) {}

void EmProfileService::Start() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
#if BUILDFLAG(IS_MAC)
  if (!workspace_session_)
#endif
  {
    selection_loudness_ = ParseLoudness(profile_->GetPrefs()->GetString(
                                            prefs::kMagicanEmSelectionLoudness))
                              .value_or(Loudness::kGraded);
  }
  prefs_.Init(profile_->GetPrefs());
  prefs_.Add(prefs::kMagicanEverydayMagicEnabled,
             base::BindRepeating(&EmProfileService::OnPrefsChanged,
                                 base::Unretained(this)));
  prefs_.Add(prefs::kMagicanEmDeniedHosts,
             base::BindRepeating(&EmProfileService::OnPrefsChanged,
                                 base::Unretained(this)));
  prefs_.Add(prefs::kMagicanEmDeniedHostsAdmin,
             base::BindRepeating(&EmProfileService::OnPrefsChanged,
                                 base::Unretained(this)));
  startup_listener_ = startup::GetStartupSession().AddListener(
      base::BindRepeating(&EmProfileService::OnStartup,
                          weak_factory_.GetWeakPtr()));
  refresh_timer_.Start(FROM_HERE, kRefreshInterval, this,
                       &EmProfileService::RefreshSettings);
  RefreshSettings();
}

EmProfileService::~EmProfileService() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  refresh_timer_.Stop();
  reconnect_timer_.Stop();
  ambient_wait_.Stop();
  if (startup_listener_ != 0) {
    startup::GetStartupSession().RemoveListener(startup_listener_);
  }
  StopStream();
  settings_loader_.reset();
  moment_loader_.reset();
  revokes_.clear();
  queue_.DropAll();
  WipeCaller();
}

bool EmProfileService::CaptureEnabled() const {
  return CaptureStatus() == "ready";
}

bool EmProfileService::CorrespondenceNoticesEnabled() const {
  return notice_correspondence_ && CaptureEnabled();
}

std::string_view EmProfileService::CaptureStatus() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!everyday_magic::IsEnabled(profile_)) {
    return "browser-off";
  }
  if (!caller_context_) {
    return "identity-pending";
  }
  if (settings_in_flight_) {
    return "settings-pending";
  }
  if (!positive_) {
    return "settings-unconfirmed";
  }
  if (!CallerCurrent()) {
    return "authority-changed";
  }
  return stream_live_ && stream_loader_ && stream_bind_epoch_ == stream_epoch_
             ? "ready"
             : "stream-pending";
}

void EmProfileService::NoteHostOff() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  NoteOff();
}

bool EmProfileService::SettingsReadInFlight() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return settings_in_flight_;
}

bool EmProfileService::StreamConnecting() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return stream_connecting_;
}

Denylist EmProfileService::CurrentDenylist() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const PrefService* prefs = profile_ ? profile_->GetPrefs() : nullptr;
  return Denylist(HostsFromPref(prefs, prefs::kMagicanEmDeniedHosts),
                  HostsFromPref(prefs, prefs::kMagicanEmDeniedHostsAdmin));
}

base::CallbackListSubscription EmProfileService::AddListener(
    base::RepeatingClosure listener) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return listeners_.Add(std::move(listener));
}

base::CallbackListSubscription EmProfileService::AddSelectionListener(
    SelectionListener listener) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return selection_listeners_.Add(std::move(listener));
}

void EmProfileService::NotifyLocalSelection(content::WeakDocumentPtr document,
                                            std::string_view moment_id,
                                            SelectionStage stage,
                                            std::vector<gfx::Rect> line_rects) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  DCHECK(stage == SelectionStage::kSelected ||
         stage == SelectionStage::kQueued ||
         stage == SelectionStage::kRetired);
  if (!moment_id.empty()) {
    SelectionResult result;
    result.moment_id = moment_id;
    result.stage = stage;
    result.line_rects = std::move(line_rects);
    selection_listeners_.Notify(std::move(document), result);
  }
}

void EmProfileService::SetSelectionPresented(std::string_view moment_id,
                                             bool presented) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto entry = std::ranges::find(selection_uploads_, moment_id,
                                 &SelectionUpload::moment_id);
  if (entry == selection_uploads_.end() || entry->presented == presented) {
    return;
  }
  entry->presented = presented;
  if (!presented) {
    for (const auto& id : entry->offers) {
      if (std::ranges::find(entry->opened, id) == entry->opened.end()) {
        CountEarOffer(*entry, id);
      }
    }
    Notify();
  }
}

void EmProfileService::NoteSelectionOfferOpened(std::string_view moment_id,
                                               std::string_view offer_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto entry = std::ranges::find(selection_uploads_, moment_id,
                                 &SelectionUpload::moment_id);
  if (entry != selection_uploads_.end() &&
      std::ranges::find(entry->offers, offer_id) != entry->offers.end() &&
      std::ranges::find(entry->opened, offer_id) == entry->opened.end()) {
    entry->opened.emplace_back(offer_id);
  }
}

size_t EmProfileService::EarUnread() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return ear_unread_.size();
}

uint32_t EmProfileService::EarArrivalRevision() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return ear_arrival_revision_;
}

void EmProfileService::NoteEarOpened() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!ear_unread_.empty()) {
    ear_unread_.clear();
    Notify();
  }
}

void EmProfileService::SetSelectionLoudness(Loudness loudness) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!everyday_magic::IsEnabled(profile_) || selection_loudness_ == loudness) {
    return;
  }
  selection_loudness_ = loudness;
#if BUILDFLAG(IS_MAC)
  if (!workspace_session_)
#endif
  {
    profile_->GetPrefs()->SetString(prefs::kMagicanEmSelectionLoudness,
                                    LoudnessName(loudness));
  }
  Notify();
}

std::optional<std::string> EmProfileService::SelectionScopeKey() const {
  if (!stream_live_ || !StreamScopeCurrent()) {
    return std::nullopt;
  }
  return caller_context_->principal + ":" + caller_context_->workspace;
}

void EmProfileService::CountEarOffer(SelectionUpload& upload,
                                    const std::string& offer_id) {
  if (std::ranges::find(upload.routed_to_ear, offer_id) !=
      upload.routed_to_ear.end()) {
    return;
  }
  upload.routed_to_ear.push_back(offer_id);
  if (selection_loudness_ != Loudness::kBold) {
    // This is an event counter, not the unread count: arrivals still animate
    // after the visible badge reaches its cap. Reserve zero for the initial
    // state so wrapping cannot hide the next arrival.
    if (++ear_arrival_revision_ == 0) {
      ++ear_arrival_revision_;
    }
  }
  if (ear_unread_.size() < kMaxEarUnread) {
    ear_unread_.push_back(offer_id);
  }
}

bool EmProfileService::Enqueue(std::string tab_id,
                               int generation,
                               std::string document_key,
                               content::WeakDocumentPtr document,
                               std::string moment_id,
                               bool ambient,
                               uint64_t flight,
                               std::string body,
                               std::string selection_sha256,
                               bool correspondence_open) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!CaptureEnabled() ||
      (correspondence_open && !CorrespondenceNoticesEnabled()) ||
      tab_id.empty() || document_key.empty() || moment_id.empty() ||
      generation < 0 || !document.AsRenderFrameHostIfValid()) {
    Wipe(&body);
    return false;
  }
  QueuedMoment item;
  item.tab_id = std::move(tab_id);
  item.generation = generation;
  item.document_key = std::move(document_key);
  item.moment_id = std::move(moment_id);
  item.ambient = ambient;
  item.correspondence_epoch = correspondence_open ? correspondence_epoch_ : 0;
  item.flight = ambient ? flight : 0;
  item.body = std::move(body);
  item.selection_sha256 = std::move(selection_sha256);
  const std::string id = item.moment_id;
  moment_documents_.insert_or_assign(id, std::move(document));
  if (!PageAdmitted(item)) {
    moment_documents_.erase(id);
    Wipe(&item.body);
    return false;
  }
  if (ambient) {
    HoldAmbient(flight, item.tab_id);
  } else {
    TrackSelection(item, /*started=*/false);
  }
  if (!queue_.Push(std::move(item))) {
    moment_documents_.erase(id);
    std::erase_if(selection_uploads_,
                  [&](const auto& upload) { return upload.moment_id == id; });
    if (ambient) {
      ReleaseAmbient(flight);
    }
    return false;
  }
  Pump();
  return true;
}

uint64_t EmProfileService::TryReserveAmbient(base::TimeTicks now) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return ambient_gate_.TryReserve(now);
}

bool EmProfileService::AmbientFlightOpen(uint64_t flight) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return ambient_gate_.Owns(flight);
}

void EmProfileService::ReleaseAmbient(uint64_t flight) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (ambient_flight_ == flight) {
    ambient_flight_ = 0;
    ambient_tab_.clear();
  }
  ambient_gate_.Release(flight);
}

void EmProfileService::HoldAmbient(uint64_t flight, std::string_view tab_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ambient_gate_.HoldForUpload(flight);
  if (!ambient_gate_.Owns(flight)) {
    return;
  }
  ambient_flight_ = flight;
  ambient_tab_ = std::string(tab_id);
}

void EmProfileService::NoteAmbientUpload(uint64_t flight) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ambient_gate_.NoteSent(flight, base::TimeTicks::Now());
  if (ambient_flight_ == flight) {
    ambient_flight_ = 0;
    ambient_tab_.clear();
  }
}

void EmProfileService::ReleaseUnsentAmbient() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (ambient_flight_ == 0) {
    return;
  }
  const uint64_t flight = ambient_flight_;
  ambient_flight_ = 0;
  ambient_tab_.clear();
  ambient_gate_.Release(flight);
}

void EmProfileService::NotePage(
    std::string tab_id,
    int generation,
    std::string document_key,
    content::WeakDocumentPtr document,
    base::RepeatingCallback<bool(int, std::string_view)> eligible) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (tab_id.empty() || document_key.empty() || generation < 0 || !eligible ||
      !document.AsRenderFrameHostIfValid()) {
    return;
  }
  LivePage page;
  page.generation = generation;
  page.document_key = std::move(document_key);
  page.document = std::move(document);
  page.eligible = std::move(eligible);
  pages_.insert_or_assign(std::move(tab_id), std::move(page));
}

void EmProfileService::ForgetPage(std::string_view tab_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto it = pages_.find(tab_id);
  if (it != pages_.end()) {
    pages_.erase(it);
  }
}

void EmProfileService::DropTab(std::string_view tab_id,
                               int generation,
                               std::string_view reason) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const QueuedMoment* front = queue_.Front();
  if (moment_loader_ && front && front->tab_id == tab_id) {
    CancelMoment();
  }
  DiscardTabQueue(tab_id);
  std::erase_if(selection_uploads_, [&](const SelectionUpload& item) {
    return item.tab_id == tab_id && item.generation == generation;
  });
  if (caller_context_ && IsRevokeReason(reason)) {
    PostRevoke(tab_id, generation, reason, /*all=*/false);
  }
  Pump();
}

void EmProfileService::DropQueued(std::string_view tab_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const QueuedMoment* front = queue_.Front();
  if (moment_loader_ && front && front->tab_id == tab_id) {
    CancelMoment();
  }
  DiscardTabQueue(tab_id);
  Pump();
}

std::optional<EmProfileService::ReadContext>
EmProfileService::CurrentReadContext() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!everyday_magic::IsEnabled(profile_)) {
    return std::nullopt;
  }
  const uint64_t route_revision = settings::EngineRouteRevision();
#if BUILDFLAG(IS_MAC)
  if (workspace_session_) {
    const auto& roster = workspace_session_->roster();
    if (!workspace_session_->current() ||
        roster.route_revision != route_revision) {
      return std::nullopt;
    }
    return ReadContext{workspace_session_->session_.record().AsLowercaseString(),
                       roster.login_scope.principal,
                       workspace_session_->workspace().id, route_revision,
                       /*native_custody=*/true};
  }
#endif
  const auto& session = startup::GetStartupSession();
  const auto authority = session.SessionAuthority(profile_key_);
  const auto scope = session.VerifiedScope(profile_key_);
  if (!authority || !scope) {
    return std::nullopt;
  }
  return ReadContext{*authority, scope->principal, scope->workspace,
                     route_revision,
                     session.RequiresNativeCustody(profile_key_)};
}

bool EmProfileService::ReadContextCurrent(const ReadContext& context) const {
  const auto current = CurrentReadContext();
  return current && *current == context;
}

std::optional<Caller> EmProfileService::CaptureCaller() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!CallerCurrent() || !IsLoopbackEngine(caller_.origin)) {
    return std::nullopt;
  }
  return AdmitCaller(caller_.origin, caller_.bearer, caller_.principal,
                     caller_.workspace);
}

scoped_refptr<network::SharedURLLoaderFactory> EmProfileService::CaptureFactory()
    const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return Factory();
}

bool EmProfileService::CallerCurrent() const {
  if (!caller_context_ || base::Time::Now() >= caller_expiry_ ||
      !ReadContextCurrent(*caller_context_)) {
    return false;
  }
#if BUILDFLAG(IS_MAC)
  if (workspace_session_) {
    // The window session is immutable. A different grant gets a new broker.
    return true;
  }
#endif
  return startup::GetStartupSession().MatchesSessionBearerTag(profile_key_,
                                                               caller_tag_);
}

void EmProfileService::RefreshSettings() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  reconnect_timer_.Stop();
  const uint64_t epoch = ++read_epoch_;
  if (!everyday_magic::IsEnabled(profile_)) {
    NoteOff();
    return;
  }
  auto context = CurrentReadContext();
  if (!context) {
    if (caller_context_) {
      LoseScope();
    } else {
      NoteOff();
    }
    return;
  }
  if (caller_context_ && !CallerCurrent()) {
    LoseScope();
  }
  if (epoch != read_epoch_) {
    return;
  }
  // The contract counts an in-flight read as off. Drop anything still queued
  // before the bearer read returns.
  HoldForPendingRead();
  if (epoch != read_epoch_) {
    return;
  }
  // The Linux credential store waits on the Secret Service bus.
  auto read = base::BindOnce(&EmProfileService::ReadLoopbackBearer,
                             profile_->GetPath(), context->route_revision,
                             context->native_custody);
#if BUILDFLAG(IS_MAC)
  if (workspace_session_) {
    read = base::BindOnce(&EmProfileService::ReadWorkspaceBearer,
                          workspace_session_);
  }
#endif
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE,
           base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
          std::move(read),
          base::BindOnce(&EmProfileService::OnBearer,
                         weak_factory_.GetWeakPtr(), epoch,
                         std::move(*context)))) {
    NoteOff();
  }
}

void EmProfileService::OnBearer(uint64_t epoch,
                                ReadContext context,
                                BearerRead read) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (epoch != read_epoch_) {
    return;
  }
  bool current_tag = false;
#if BUILDFLAG(IS_MAC)
  if (workspace_session_) {
    current_tag = workspace_session_->current();
  } else
#endif
  {
    current_tag = startup::GetStartupSession().MatchesSessionBearerTag(
        profile_key_, read.tag);
  }
  if (!ReadContextCurrent(context) || read.token.empty() ||
      base::Time::Now() >= read.expiry || !current_tag) {
    if (caller_context_) {
      LoseScope();
    } else {
      NoteOff();
    }
    return;
  }
  const bool same_binding = caller_context_ && *caller_context_ == context &&
                            caller_.origin == read.origin &&
                            caller_tag_ == read.tag;
  if (!same_binding) {
    if (caller_context_) {
      LoseScope();
    }
    if (epoch != read_epoch_) {
      return;
    }
    std::optional<Caller> admitted =
        AdmitCaller(std::move(read.origin), std::move(read.token),
                    context.principal, context.workspace);
    if (!admitted) {
      NoteOff();
      return;
    }
    caller_ = std::move(*admitted);
    caller_context_.emplace(std::move(context));
    caller_tag_ = read.tag;
  }
  caller_expiry_ = read.expiry;
  StartSettingsGet(epoch);
}

void EmProfileService::StartSettingsGet(uint64_t epoch) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (epoch != read_epoch_) {
    return;
  }
  if (!CallerCurrent()) {
    NoteOff();
    return;
  }
  settings_in_flight_ = true;
  settings_loader_.reset();
  scoped_refptr<network::SharedURLLoaderFactory> factory = Factory();
  const GURL url = caller_.origin.Resolve(kSettingsPath);
  if (!factory || !url.is_valid()) {
    NoteOff();
    return;
  }
  const uint64_t settings_epoch = ++settings_epoch_;
  auto request = Request(url, "GET");
  settings_loader_ =
      network::SimpleURLLoader::Create(std::move(request), kTraffic);
  settings_loader_->SetTimeoutDuration(kRequestTimeout);
  settings_loader_->SetAllowHttpErrorResults(true);
  settings_loader_->DownloadToString(
      factory.get(),
      base::BindOnce(&EmProfileService::OnSettings, weak_factory_.GetWeakPtr(),
                     settings_epoch),
      kMaxSettingsBytes);
  Notify(/*force=*/false);
}

void EmProfileService::OnSettings(uint64_t epoch,
                                  std::optional<std::string> body) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (epoch != settings_epoch_ || !settings_loader_) {
    if (body) {
      Wipe(&*body);
    }
    return;
  }
  const int net_error = settings_loader_->NetError();
  const network::mojom::URLResponseHead* head =
      settings_loader_->ResponseInfo();
  const int http = head && head->headers ? head->headers->response_code() : 0;
  settings_loader_.reset();
  const bool caller_current = CallerCurrent();
  SettingsRead parsed;
  if (caller_current && net_error == net::OK) {
    parsed = ParseSettingsBody(http, body ? std::string_view(*body)
                                         : std::string_view());
  }
  if (body) {
    Wipe(&*body);
  }
  if (!caller_current) {
    LoseScope();
    return;
  }
  settings_in_flight_ = false;
  if (IsPositiveSettings(parsed)) {
    positive_ = true;
    had_positive_ = true;
    const bool same_binding = StreamScopeCurrent();
    // A verified Off may be newer than a queued On on this same stream.
    // Rebind before resuming capture. The new stream has its own snapshot.
    if (!CanKeepSettingsStream(parsed, same_binding) &&
        !StartStream(/*keep_selection=*/same_binding)) {
      NoteOff();
      return;
    }
    Notify();
    return;
  }
  if (net_error != net::OK && http == 0) {
    RecoverAfterStreamGap();
    return;
  }
  NoteOff();
}

void EmProfileService::OnStartup(uintptr_t profile_key, bool auth_lost) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (profile_key != profile_key_) {
    return;
  }
  if (auth_lost) {
    LoseScope();
  }
  RefreshSettings();
}

void EmProfileService::OnPrefsChanged(const std::string& pref) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (pref == prefs::kMagicanEverydayMagicEnabled) {
    RefreshSettings();
    return;
  }
  Notify();
}

void EmProfileService::NoteOff() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  reconnect_timer_.Stop();
  reconnect_attempts_left_ = 0;
  StopStream();
  const bool was = positive_;
  const bool revoke = had_positive_ && caller_context_;
  positive_ = false;
  had_positive_ = false;
  settings_in_flight_ = false;
  // Neither a queued worker reply nor an in-flight response may rearm this
  // binding after an Off or a stream gap.
  ++read_epoch_;
  ++settings_epoch_;
  settings_loader_.reset();
  CancelMoment();
  DiscardQueue();
  if (revoke) {
    PostRevoke(/*tab_id=*/"", /*generation=*/0, "em_off", /*all=*/true);
  }
  Notify(/*force=*/was || revoke);
}

void EmProfileService::LoseScope() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  reconnect_timer_.Stop();
  reconnect_attempts_left_ = 0;
  StopStream();
  const bool had_caller = caller_context_.has_value();
  positive_ = false;
  had_positive_ = false;
  settings_in_flight_ = false;
  ++settings_epoch_;
  settings_loader_.reset();
  CancelMoment();
  DiscardQueue();
  if (had_caller) {
    PostRevoke(/*tab_id=*/"", /*generation=*/0, "scope_change", /*all=*/true);
  }
  WipeCaller();
  Notify();
}

void EmProfileService::RecoverAfterStreamGap() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const bool lost_live_stream = stream_live_ && StreamScopeCurrent();
  const size_t attempts =
      lost_live_stream ? kReconnectAttempts : reconnect_attempts_left_;
  const uint64_t next_epoch = read_epoch_ + 1;
  NoteOff();
  if (attempts == 0 || read_epoch_ != next_epoch || !CallerCurrent()) {
    return;
  }
  reconnect_attempts_left_ = attempts - 1;
  // Leave the loader callback before starting a fresh authenticated read.
  // A short burst covers a restarting engine. Only transport failures retry.
  const base::TimeDelta delay =
      lost_live_stream
          ? base::TimeDelta()
          : kReconnectBaseDelay * (1 << (kReconnectAttempts - attempts));
  reconnect_timer_.Start(FROM_HERE, delay, this,
                         &EmProfileService::RefreshSettings);
}

void EmProfileService::HoldForPendingRead() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  settings_in_flight_ = true;
  // A settings body already in flight must not turn capture back on. Its
  // callback sees the epoch mismatch and leaves this flag set.
  ++settings_epoch_;
  settings_loader_.reset();
  // The stream stays up across this read so an em_state Off is not delayed
  // until the next poll. Detectors are kept: this hold is not definite off.
  const bool was_positive = std::exchange(positive_, false);
  CancelMoment();
  DiscardQueue();
  Notify(/*force=*/was_positive);
}

bool EmProfileService::PageAdmitted(const QueuedMoment& item) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!CaptureEnabled() || item.document_key.empty() || item.generation < 0 ||
      (item.correspondence_epoch != 0 &&
       (!notice_correspondence_ ||
        item.correspondence_epoch != correspondence_epoch_))) {
    return false;
  }
  const auto it = pages_.find(item.tab_id);
  if (it == pages_.end() || it->second.generation != item.generation ||
      it->second.document_key != item.document_key || !it->second.eligible) {
    return false;
  }
  const auto document = moment_documents_.find(item.moment_id);
  if (document == moment_documents_.end() ||
      !SameDocument(document->second, it->second.document)) {
    return false;
  }
  return it->second.eligible.Run(item.generation, item.document_key);
}

bool EmProfileService::SameDocument(
    const content::WeakDocumentPtr& left,
    const content::WeakDocumentPtr& right) const {
  content::RenderFrameHost* const a = left.AsRenderFrameHostIfValid();
  content::RenderFrameHost* const b = right.AsRenderFrameHostIfValid();
  return a && a == b;
}

void EmProfileService::DiscardFront() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (QueuedMoment* front = queue_.Front()) {
    // Release this body's id only. A newer hold on the same tab stays.
    if (front->flight != 0) {
      ReleaseAmbient(front->flight);
    }
    moment_documents_.erase(front->moment_id);
  }
  queue_.PopFront();
}

void EmProfileService::DiscardQueue() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ambient_wait_.Stop();
  ReleaseUnsentAmbient();
  moment_documents_.clear();
  queue_.DropAll();
}

void EmProfileService::DiscardTabQueue(std::string_view tab_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (ambient_flight_ != 0 && ambient_tab_ == tab_id) {
    ReleaseUnsentAmbient();
  }
  for (const std::string& id : queue_.MomentIdsForTab(tab_id)) {
    moment_documents_.erase(id);
  }
  queue_.DropTab(tab_id);
}

void EmProfileService::WipeCaller() {
  Wipe(&caller_.bearer);
  Wipe(&caller_.principal);
  Wipe(&caller_.workspace);
  caller_.origin = GURL();
  caller_context_.reset();
  caller_tag_ = {};
  caller_expiry_ = base::Time();
}

void EmProfileService::Notify(bool force) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto status = CaptureStatus();
  const bool changed = status != last_capture_status_;
  if (changed) {
    last_capture_status_ = status;
    VLOG(1) << "EM capture gate: " << status;
  }
  if (force || changed) {
    listeners_.Notify();
  }
}

void EmProfileService::CancelMoment() {
  ++moment_epoch_;
  moment_loader_.reset();
}

void EmProfileService::Pump() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (moment_loader_) {
    return;
  }
  if (!CaptureEnabled()) {
    ambient_wait_.Stop();
    return;
  }
  for (;;) {
    while (QueuedMoment* front = queue_.Front()) {
      if (PageAdmitted(*front)) {
        break;
      }
      DiscardFront();
    }
    QueuedMoment* front = queue_.Front();
    if (!front) {
      ambient_wait_.Stop();
      return;
    }
    scoped_refptr<network::SharedURLLoaderFactory> factory = Factory();
    const GURL url = caller_.origin.Resolve(kMomentsPath);
    if (!factory || !url.is_valid()) {
      DiscardQueue();
      return;
    }
    if (front->ambient) {
      const base::TimeTicks now = base::TimeTicks::Now();
      base::TimeTicks ready;
      const AmbientAction action = ambient_gate_.NextAction(
          front->flight, front->retried, now, &ready);
      if (action == AmbientAction::kDrop) {
        DiscardFront();
        continue;
      }
      if (action == AmbientAction::kWait) {
        ambient_wait_.Start(
            FROM_HERE, ready - now,
            base::BindOnce(&EmProfileService::Pump, base::Unretained(this)));
        return;
      }
      if (action == AmbientAction::kSend) {
        NoteAmbientUpload(front->flight);
      } else {
        // A retry of this body. The owned id, if any, belongs to a later
        // body and keeps its reservation.
        ambient_gate_.NoteAttempt(now);
      }
    } else {
      TrackSelection(*front, /*started=*/true);
    }
    ambient_wait_.Stop();
    const uint64_t epoch = moment_epoch_;
    auto request = Request(url, "POST");
    moment_loader_ =
        network::SimpleURLLoader::Create(std::move(request), kTraffic);
    moment_loader_->AttachStringForUpload(front->body, "application/json");
    moment_loader_->SetTimeoutDuration(kRequestTimeout);
    moment_loader_->SetAllowHttpErrorResults(true);
    moment_loader_->DownloadToString(
        factory.get(),
        base::BindOnce(&EmProfileService::OnMoment, weak_factory_.GetWeakPtr(),
                       epoch),
        kMaxMomentResponseBytes);
    return;
  }
}

void EmProfileService::OnMoment(uint64_t epoch,
                                std::optional<std::string> body) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (epoch != moment_epoch_ || !moment_loader_) {
    if (body) {
      Wipe(&*body);
    }
    return;
  }
  const int net_error = moment_loader_->NetError();
  const network::mojom::URLResponseHead* head = moment_loader_->ResponseInfo();
  const int http = head && head->headers ? head->headers->response_code() : 0;
  moment_loader_.reset();
  std::string error;
  if (body) {
    error = IngressErrorCode(*body);
    Wipe(&*body);
  }
  if (http == 409 && error == "em_disabled") {
    NoteHostOff();
    RefreshSettings();
    return;
  }
  if (http == 401 ||
      (http == 403 &&
       (error == "scope_mismatch" || error == "not_admitted"))) {
    LoseScope();
    RefreshSettings();
    return;
  }
  QueuedMoment* front = queue_.Front();
  if (!front) {
    return;
  }
  const IngressDisposition disposition = ClassifyIngress(net_error, http);
  if (disposition == IngressDisposition::kAccept) {
    DiscardFront();
    Pump();
    return;
  }
  if (disposition == IngressDisposition::kRetry && !front->retried &&
      PageAdmitted(*front)) {
    front->retried = true;
    Pump();
    return;
  }
  DiscardFront();
  Pump();
}

void EmProfileService::PostRevoke(std::string_view tab_id,
                                  int generation,
                                  std::string_view reason,
                                  bool all) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!caller_context_) {
    return;
  }
  std::optional<std::string> json =
      BuildRevokeJson(tab_id, generation, reason, all);
  if (!json) {
    return;
  }
  scoped_refptr<network::SharedURLLoaderFactory> factory = Factory();
  const GURL url = caller_.origin.Resolve(kRevokePath);
  if (!factory || !url.is_valid()) {
    Wipe(&*json);
    return;
  }
  if (revokes_.size() >= kMaxRevokes) {
    revokes_.erase(revokes_.begin());
  }
  auto request = Request(url, "POST");
  RevokeInFlight inflight;
  inflight.id = next_revoke_id_++;
  inflight.loader =
      network::SimpleURLLoader::Create(std::move(request), kTraffic);
  inflight.loader->AttachStringForUpload(std::move(*json), "application/json");
  inflight.loader->SetTimeoutDuration(kRequestTimeout);
  inflight.loader->SetAllowHttpErrorResults(true);
  const uint64_t id = inflight.id;
  network::SimpleURLLoader* raw = inflight.loader.get();
  revokes_.push_back(std::move(inflight));
  raw->DownloadToString(
      factory.get(),
      base::BindOnce(&EmProfileService::OnRevoke, weak_factory_.GetWeakPtr(),
                     id),
      kMaxRevokeResponseBytes);
}

void EmProfileService::OnRevoke(uint64_t id, std::optional<std::string> body) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (body) {
    Wipe(&*body);
  }
  std::erase_if(revokes_, [id](const RevokeInFlight& item) {
    return item.id == id;
  });
}

scoped_refptr<network::SharedURLLoaderFactory> EmProfileService::Factory()
    const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!profile_) {
    return nullptr;
  }
  content::StoragePartition* partition =
      profile_->GetDefaultStoragePartition();
  if (!partition) {
    return nullptr;
  }
  return partition->GetURLLoaderFactoryForBrowserProcess();
}

std::unique_ptr<network::ResourceRequest> EmProfileService::Request(
    const GURL& url,
    const char* method) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = url;
  request->method = method;
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->redirect_mode = network::mojom::RedirectMode::kError;
  request->load_flags = net::LOAD_BYPASS_PROXY | net::LOAD_DISABLE_CACHE;
  if (caller_context_) {
    request->headers.SetHeader("Authorization", "Bearer " + caller_.bearer);
    request->headers.SetHeader("X-Principal", caller_.principal);
    request->headers.SetHeader("X-Workspace", caller_.workspace);
  }
  return request;
}

void EmProfileService::SetCorrespondenceNotices(bool enabled) {
  if (std::exchange(notice_correspondence_, enabled) == enabled) {
    return;
  }
  ++correspondence_epoch_;
  if (!enabled && queue_.Front() && queue_.Front()->correspondence_epoch != 0) {
    CancelMoment();
    DiscardFront();
  }
}

void EmProfileService::StopStream(bool keep_selection) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ++stream_epoch_;
  stream_loader_.reset();
  if (!keep_selection) {
    selection_uploads_.clear();
    ear_unread_.clear();
  }
  stream_live_ = false;
  stream_connecting_ = false;
  SetCorrespondenceNotices(false);
  ClearStreamParse();
}

bool EmProfileService::StartStream(bool keep_selection) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  StopStream(keep_selection);
  if (!positive_ || !CallerCurrent() || !IsLoopbackEngine(caller_.origin)) {
    return false;
  }
  scoped_refptr<network::SharedURLLoaderFactory> factory = Factory();
  const GURL url = caller_.origin.Resolve(kStreamPath);
  if (!factory || !url.is_valid()) {
    return false;
  }
  stream_bind_epoch_ = stream_epoch_;
  stream_connecting_ = true;
  const uint64_t epoch = stream_bind_epoch_;
  auto request = Request(url, "GET");
  stream_loader_ = network::SimpleURLLoader::Create(std::move(request), kTraffic);
  stream_loader_->SetAllowHttpErrorResults(true);
  stream_loader_->SetOnResponseStartedCallback(base::BindOnce(
      &EmProfileService::OnStreamResponse, weak_factory_.GetWeakPtr(), epoch));
  stream_loader_->DownloadAsStream(factory.get(), this);
  return true;
}

bool EmProfileService::StreamScopeCurrent() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // positive_ is false during a settings re-read. The stream still belongs
  // to the bound scope, so an em_state Off in that window is honored.
  // Installing a different caller always destroys the old loader first.
  return stream_loader_ && stream_bind_epoch_ == stream_epoch_ &&
         CallerCurrent();
}

void EmProfileService::ClearStreamParse() {
  Wipe(&stream_line_);
  Wipe(&stream_event_);
  Wipe(&stream_data_);
  stream_line_overflow_ = false;
  stream_frame_unsafe_ = false;
}

void EmProfileService::TrackSelection(const QueuedMoment& item, bool started) {
  const auto document = moment_documents_.find(item.moment_id);
  if (document == moment_documents_.end()) {
    return;
  }
  auto existing = std::ranges::find(selection_uploads_, item.moment_id,
                                    &SelectionUpload::moment_id);
  if (existing != selection_uploads_.end()) {
    if (started && !existing->started) {
      existing->started = true;
      existing->expires = base::TimeTicks::Now() + kSelectionResultsLifetime;
    }
    return;
  }
  if (selection_uploads_.size() == kMaxSelectionUploads) {
    selection_uploads_.pop_front();
  }
  selection_uploads_.push_back({
      .moment_id = item.moment_id,
      .tab_id = item.tab_id,
      .generation = item.generation,
      .selection_sha256 = item.selection_sha256,
      .document = document->second,
      .expires = base::TimeTicks::Now() + kSelectionResultsLifetime,
      .offers = {},
      .opened = {},
      .routed_to_ear = {},
      .started = started,
  });
}

void EmProfileService::DeliverSelectionResult(SelectionResult result) {
  const auto now = base::TimeTicks::Now();
  std::erase_if(selection_uploads_, [&](const SelectionUpload& upload) {
    return upload.expires <= now || !upload.document.AsRenderFrameHostIfValid();
  });
  auto upload = std::ranges::find(selection_uploads_, result.moment_id,
                                  &SelectionUpload::moment_id);
  if (upload == selection_uploads_.end() || !upload->started) {
    return;
  }
  const auto page = pages_.find(upload->tab_id);
  if (page == pages_.end() || page->second.generation != upload->generation ||
      !SameDocument(page->second.document, upload->document)) {
    return;
  }
#if BUILDFLAG(IS_MAC)
  if (workspace_session_ &&
      (!page->second.eligible ||
       !page->second.eligible.Run(upload->generation,
                                  page->second.document_key))) {
    return;
  }
#endif
  if (result.offer) {
    auto& ids = upload->offers;
    if (ids.size() >= 3 ||
        std::ranges::find(ids, result.offer->id) != ids.end()) {
      return;
    }
    ids.push_back(result.offer->id);
    const auto& measurements = result.offer->measurements;
    if (measurements &&
        (measurements->generation != upload->generation ||
         measurements->selection_sha256 != upload->selection_sha256)) {
      result.offer->measurements.reset();
    }
  }
  selection_listeners_.Notify(upload->document, result);
  if (!result.offer) {
    return;
  }
  upload = std::ranges::find(selection_uploads_, result.moment_id,
                             &SelectionUpload::moment_id);
  if (upload != selection_uploads_.end() &&
      (!upload->presented ||
       result.offer->placement == SelectionPlacement::kEar ||
       !result.offer->card)) {
    CountEarOffer(*upload, result.offer->id);
    Notify();
  }
}

bool EmProfileService::ConsumeStream(std::string_view chunk) {
  for (char c : chunk) {
    if (c == '\r') {
      continue;
    }
    if (c != '\n') {
      if (stream_line_.size() >= kMaxStreamLine) {
        stream_line_overflow_ = true;
        continue;
      }
      stream_line_.push_back(c);
      continue;
    }
    if (stream_line_overflow_) {
      stream_frame_unsafe_ = true;
    } else if (stream_line_.empty()) {
      if (!FinishStreamFrame()) {
        return false;
      }
    } else {
      const std::string_view line = TrimView(stream_line_);
      if (base::StartsWith(line, "event:")) {
        stream_event_ = std::string(TrimView(line.substr(6)));
        if (stream_event_ != "em_state" &&
            !IsSelectionResultEvent(stream_event_)) {
          Wipe(&stream_data_);
        }
      } else if (base::StartsWith(line, "data:")) {
        const bool keep = stream_event_.empty() || stream_event_ == "em_state" ||
                          IsSelectionResultEvent(stream_event_);
        if (keep) {
          const std::string_view payload = TrimView(line.substr(5));
          if (stream_data_.size() + payload.size() + 1 > kMaxStreamLine) {
            stream_frame_unsafe_ = true;
          } else {
            if (!stream_data_.empty()) {
              stream_data_.push_back('\n');
            }
            stream_data_.append(payload);
          }
        }
      }
    }
    Wipe(&stream_line_);
    stream_line_overflow_ = false;
  }
  return stream_loader_ != nullptr;
}

bool EmProfileService::FinishStreamFrame() {
  const bool named = !stream_event_.empty();
  const std::string event = named ? stream_event_ : std::string("message");
  std::string data = std::move(stream_data_);
  const bool unsafe = stream_frame_unsafe_;
  stream_event_.clear();
  stream_data_.clear();
  stream_frame_unsafe_ = false;
  // A line too long to be the contract's em_state fails closed when this
  // frame is em_state or the name never arrived. A named other event is
  // discarded above.
  if (unsafe && (!named || event == "em_state")) {
    Wipe(&data);
    NoteOff();
    return false;
  }
  if (event != "em_state") {
    if (!unsafe && stream_live_ && StreamScopeCurrent()) {
      if (auto result = ParseSelectionResult(event, data)) {
        DeliverSelectionResult(std::move(*result));
      }
    }
    Wipe(&data);
    return stream_loader_ != nullptr;
  }
  if (!StreamScopeCurrent()) {
    Wipe(&data);
    StopStream();
    Notify();
    return false;
  }
  if (unsafe || data.size() > kMaxSettingsFrame) {
    Wipe(&data);
    NoteOff();
    return false;
  }
  const SettingsRead read = ParseSettingsBody(200, data);
  Wipe(&data);
  if (!IsPositiveSettings(read)) {
    NoteOff();
    return false;
  }
  const bool notice_revoked =
      notice_correspondence_ && !read.notice_correspondence;
  SetCorrespondenceNotices(read.notice_correspondence);
  if (!stream_live_) {
    stream_live_ = true;
    stream_connecting_ = false;
    reconnect_attempts_left_ = 0;
    Notify();
  }
  if (notice_revoked) {
    Pump();
  }
  return stream_loader_ != nullptr;
}

void EmProfileService::OnStreamResponse(
    uint64_t epoch,
    const GURL& final_url,
    const network::mojom::URLResponseHead& head) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (epoch == stream_bind_epoch_) {
    VLOG(1) << "EM stream HTTP response: "
            << (head.headers ? head.headers->response_code() : 0);
  }
  (void)final_url;
  // A stale callback belongs to a loader this scope already dropped. Stopping
  // again would tear down a stream the new scope just opened.
  if (epoch != stream_epoch_) {
    return;
  }
  if (!StreamScopeCurrent()) {
    StopStream();
    Notify();
    return;
  }
  const int http = head.headers ? head.headers->response_code() : 0;
  if (http != 200) {
    NoteOff();
  }
}

void EmProfileService::OnDataReceived(std::string_view string_piece,
                                      base::OnceClosure resume) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (stream_bind_epoch_ != stream_epoch_) {
    return;
  }
  if (!StreamScopeCurrent()) {
    StopStream();
    Notify();
    return;
  }
  if (!ConsumeStream(string_piece)) {
    return;
  }
  std::move(resume).Run();
}

void EmProfileService::OnComplete(bool success) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  (void)success;
  if (stream_bind_epoch_ != stream_epoch_) {
    return;
  }
  // The next settings read and the replacement stream must each confirm On.
  RecoverAfterStreamGap();
}

void EmProfileService::OnRetry(base::OnceClosure start_retry) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // A loader retry is also a gap. Discard the retry closure and recheck
  // settings before opening a replacement stream.
  (void)start_retry;
  if (stream_bind_epoch_ != stream_epoch_) {
    return;
  }
  RecoverAfterStreamGap();
}

}  // namespace magican::em
