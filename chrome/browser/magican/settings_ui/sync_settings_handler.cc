// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/sync_settings_handler.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversion_utils.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/thread_pool.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/browser/magican/settings_ui/sync_settings_state.h"
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/magican/iroh/pipe_supervisor.h"
#include "chrome/browser/magican/sync/magican_sync_endpoint.h"
#include "chrome/browser/magican/sync/magican_sync_hub.h"
#include "chrome/browser/magican/sync/magican_sync_key.h"
#include "chrome/browser/magican/sync/magican_sync_key_store.h"
#include "chrome/browser/magican/sync/magican_sync_passphrase.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"
#include "chrome/browser/magican/sync/magican_sync_routes.h"
#include "chrome/browser/magican/sync/magican_sync_service.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/sync/device_info_sync_service_factory.h"
#include "components/prefs/pref_service.h"
#include "components/sync/base/pref_names.h"
#include "components/sync_device_info/device_info.h"
#include "components/sync_device_info/device_info_sync_service.h"
#include "components/sync_device_info/device_info_tracker.h"
#include "components/sync_device_info/local_device_info_provider.h"
#include "content/public/browser/browser_thread.h"
#include "content/public/browser/render_frame_host.h"

namespace magican::settings_ui {
namespace {

constexpr base::TimeDelta kHubTimeout = base::Seconds(20);
constexpr size_t kMaxLabelChars = 80;
constexpr size_t kMaxProfileNameChars = 100;
constexpr size_t kMaxSyncCodeChars = 128;
constexpr size_t kMaxPrefsBytes = 2 * 1024 * 1024;

// Stored on a temporary routes object and never placed in a request path.
constexpr char kUnsentSyncProfileId[] =
    "sp_00000000000000000000000000000000";
// SupportsUserData keys are compared by address.
constexpr char kCreatingProfileKey[] = "magican.sync.creating_profile";

constexpr char kNotAllowed[] = "This Mac is not allowed to manage sync.";
constexpr char kUnreachable[] = "Couldn't reach the Magician.";
constexpr char kUnreadable[] =
    "Another profile's sync settings could not be read, so this Mac will not "
    "join that sync profile.";
constexpr char kJoinInProgress[] =
    "Another browser profile is already joining that sync profile.";
constexpr char kAlreadyMapped[] =
    "Another browser profile is already using that sync profile.";

bool ProfileCreationAllowed() {
  return CanCreateSyncBrowserProfile(
      g_browser_process ? g_browser_process->local_state() : nullptr);
}

bool MappingStillFree(Profile& self, const std::string& id) {
  if (!g_browser_process || !g_browser_process->profile_manager()) {
    return false;
  }
  for (Profile* other :
       g_browser_process->profile_manager()->GetLoadedProfiles()) {
    if (!other || !other->IsRegularProfile() || other->IsOffTheRecord() ||
        other->GetPath() == self.GetPath()) {
      continue;
    }
    if (std::optional<magican::sync::SyncSettings> settings =
            magican::sync::ReadSyncSettings(*other->GetPrefs());
        settings && settings->sync_profile_id == id) {
      return false;
    }
  }
  if (std::optional<magican::sync::SyncSettings> own =
          magican::sync::ReadSyncSettings(*self.GetPrefs());
      own && own->sync_profile_id != id) {
    return false;
  }
  return true;
}

struct Occupant {
  std::string name;
  std::string profile_id;
};

struct Scan {
  bool unreadable = false;
  std::vector<Occupant> occupants;
};

struct DiskId {
  bool unreadable = false;
  std::string profile_id;
};

base::DictValue Ok() {
  return base::DictValue().Set("ok", true);
}

base::DictValue Fail(std::string_view error) {
  return SettingsUiError(error);
}

std::string HttpFailure(const magican::sync::HubResponse& response) {
  if (response.http_status == 401) {
    return kNotAllowed;
  }
  if (response.http_status > 0) {
    return base::StrCat({"The Magician refused the request (HTTP ",
                         base::NumberToString(response.http_status), ")."});
  }
  return kUnreachable;
}

std::optional<std::string> NormalizedText(std::string_view raw, size_t max_chars) {
  const std::string copy(raw);
  const std::string_view trimmed =
      base::TrimWhitespaceASCII(copy, base::TRIM_ALL);
  if (trimmed.empty()) {
    return std::nullopt;
  }
  size_t chars = 0;
  for (size_t i = 0; i < trimmed.size();) {
    base_icu::UChar32 code_point = 0;
    if (!base::ReadUnicodeCharacter(trimmed, &i, &code_point) ||
        code_point < 0x20 || (code_point >= 0x7F && code_point <= 0x9F)) {
      return std::nullopt;
    }
    ++chars;
    ++i;
    if (chars > max_chars) {
      return std::nullopt;
    }
  }
  return std::string(trimmed);
}

const char* RouteName(magican::sync::SyncRoute route) {
  return route == magican::sync::SyncRoute::kLocal ? magican::sync::kRouteLocal
                                                   : magican::sync::kRoutePipe;
}

bool RouteAvailable(magican::sync::SyncRoute route) {
  if (route == magican::sync::SyncRoute::kLocal) {
    return magican::sync::GetLocalSyncEndpoint().has_value();
  }
  std::optional<magican::edge::EdgeSyncPipeAccess> access =
      magican::edge::GetSyncPipeAccess();
  return access && access->lease && access->lease->IsLive();
}

std::string RouteUnavailable(magican::sync::SyncRoute route) {
  return route == magican::sync::SyncRoute::kLocal
             ? "The Magician on this Mac is not connected."
             : "The device pipe is not connected.";
}

std::optional<magican::sync::SyncRoute> RouteFromString(std::string_view route) {
  if (route == magican::sync::kRouteLocal) {
    return magican::sync::SyncRoute::kLocal;
  }
  if (route == magican::sync::kRoutePipe) {
    return magican::sync::SyncRoute::kPipe;
  }
  return std::nullopt;
}

// The saved route once this profile is mapped. Before that, the route the
// page chose. Never the other one.
base::expected<magican::sync::SyncRoute, std::string> ChosenRoute(
    Profile& profile,
    const base::DictValue& args) {
  if (std::optional<magican::sync::SyncSettings> saved =
          magican::sync::ReadSyncSettings(*profile.GetPrefs())) {
    if (!RouteAvailable(saved->route)) {
      return base::unexpected(RouteUnavailable(saved->route));
    }
    return saved->route;
  }
  const std::string* route = args.FindString("route");
  std::optional<magican::sync::SyncRoute> parsed =
      route ? RouteFromString(*route) : std::nullopt;
  if (!parsed) {
    return base::unexpected(std::string("Choose where this profile syncs."));
  }
  if (!RouteAvailable(*parsed)) {
    return base::unexpected(RouteUnavailable(*parsed));
  }
  return *parsed;
}

scoped_refptr<magican::sync::MagicanSyncRoutes> RoutesFor(
    magican::sync::SyncRoute route) {
  magican::sync::SyncSettings settings;
  settings.sync_profile_id = kUnsentSyncProfileId;
  settings.route = route;
  auto routes =
      base::MakeRefCounted<magican::sync::MagicanSyncRoutes>(std::move(settings));
  routes->Refresh();
  return routes;
}

void EnableSync(PrefService& prefs, const magican::sync::SyncSettings& settings) {
  // The id and the route first. A crash before the local-sync pref is set
  // cannot fall through to folder-based local sync.
  if (prefs.GetString(magican::sync::kSyncProfileIdPref) !=
          settings.sync_profile_id ||
      prefs.GetString(magican::sync::kSyncRoutePref) !=
          RouteName(settings.route)) {
    prefs.ClearPref(syncer::prefs::kMagicanSyncHistory);
    prefs.ClearPref(syncer::prefs::kMagicanSyncPasswords);
    prefs.ClearPref(syncer::prefs::kMagicanSyncExtensions);
    prefs.ClearPref(syncer::prefs::kMagicanExtensionCatalogInventory);
  }
  prefs.SetString(magican::sync::kSyncProfileIdPref, settings.sync_profile_id);
  prefs.SetString(magican::sync::kSyncRoutePref, RouteName(settings.route));
  prefs.SetBoolean(syncer::prefs::kEnableLocalSyncBackend, true);
}

void DisableSync(PrefService& prefs) {
  // The local-sync pref first, so a crash cannot leave folder-based local
  // sync on with the Magican id already cleared.
  prefs.SetBoolean(syncer::prefs::kEnableLocalSyncBackend, false);
  prefs.ClearPref(magican::sync::kSyncProfileIdPref);
  prefs.ClearPref(magican::sync::kSyncRoutePref);
  prefs.ClearPref(syncer::prefs::kMagicanSyncHistory);
  prefs.ClearPref(syncer::prefs::kMagicanSyncPasswords);
  prefs.ClearPref(syncer::prefs::kMagicanSyncExtensions);
  prefs.ClearPref(syncer::prefs::kMagicanExtensionCatalogInventory);
  // Sync off abandons any owed fresh-set apply; the notice must not survive.
  prefs.ClearPref(magican::sync::kFreshSetApplyPendingPref);
}

bool RelaunchPending(Profile& profile) {
  const PrefService& prefs = *profile.GetPrefs();
  const bool enabled = prefs.GetBoolean(syncer::prefs::kEnableLocalSyncBackend);
  std::optional<magican::sync::SyncSettings> desired =
      magican::sync::ReadSyncSettings(prefs);
  std::optional<magican::sync::SyncSettings> active =
      magican::sync::ActiveSyncSettings(profile);
  const bool desired_on = enabled && desired.has_value();
  if (!desired_on && !active) {
    return false;
  }
  if (desired_on != active.has_value()) {
    return true;
  }
  return desired->sync_profile_id != active->sync_profile_id ||
         desired->route != active->route;
}

std::optional<magican::sync::SyncSettings> ParseProfileObject(
    const base::DictValue& dict,
    std::string* id,
    std::string* label,
    int* members) {
  const std::string* raw_id = dict.FindString("id");
  const std::string* raw_label = dict.FindString("label");
  const std::optional<int> raw_members = dict.FindInt("members");
  if (!raw_id || !magican::sync::IsValidSyncProfileId(*raw_id) || !raw_label ||
      !raw_members || *raw_members < 0) {
    return std::nullopt;
  }
  if (id) {
    *id = *raw_id;
  }
  if (label) {
    *label = *raw_label;
  }
  if (members) {
    *members = *raw_members;
  }
  magican::sync::SyncSettings settings;
  settings.sync_profile_id = *raw_id;
  return settings;
}

DiskId ReadProfileId(const base::FilePath& profile_path) {
  DiskId result;
  const base::FilePath file = profile_path.AppendASCII("Preferences");
  if (!base::PathExists(file)) {
    return result;
  }
  std::string contents;
  if (!base::ReadFileToStringWithMaxSize(file, &contents, kMaxPrefsBytes)) {
    result.unreadable = true;
    return result;
  }
  std::optional<base::Value> parsed =
      base::JSONReader::Read(contents, base::JSON_PARSE_RFC);
  if (!parsed || !parsed->is_dict()) {
    result.unreadable = true;
    return result;
  }
  const base::DictValue* magican = parsed->GetDict().FindDict("magican");
  const base::DictValue* sync =
      magican ? magican->FindDict("sync") : nullptr;
  const std::string* id = sync ? sync->FindString("profile_id") : nullptr;
  if (id && magican::sync::IsValidSyncProfileId(*id)) {
    result.profile_id = *id;
  }
  return result;
}

std::string ProfileName(ProfileAttributesStorage& storage,
                        const base::FilePath& path) {
  if (ProfileAttributesEntry* entry =
          storage.GetProfileAttributesWithPath(path)) {
    return base::UTF16ToUTF8(entry->GetName());
  }
  return path.BaseName().AsUTF8Unsafe();
}

void ScanOthers(base::WeakPtr<Profile> self,
                base::OnceCallback<void(Scan)> done) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  Scan known;
  if (!self || !g_browser_process || !g_browser_process->profile_manager()) {
    known.unreadable = true;
    std::move(done).Run(std::move(known));
    return;
  }
  ProfileManager* manager = g_browser_process->profile_manager();
  ProfileAttributesStorage& storage = manager->GetProfileAttributesStorage();
  const base::FilePath self_path = self->GetPath();
  std::vector<base::FilePath> loaded;
  for (Profile* profile : manager->GetLoadedProfiles()) {
    if (!profile || !profile->IsRegularProfile() || profile->IsOffTheRecord()) {
      continue;
    }
    loaded.push_back(profile->GetPath());
    if (profile->GetPath() == self_path) {
      continue;
    }
    // In-memory prefs win over the file, which may not be flushed yet.
    if (std::optional<magican::sync::SyncSettings> settings =
            magican::sync::ReadSyncSettings(*profile->GetPrefs())) {
      known.occupants.push_back(
          Occupant{ProfileName(storage, profile->GetPath()),
                   settings->sync_profile_id});
    }
  }
  std::vector<base::FilePath> unread;
  for (ProfileAttributesEntry* entry : storage.GetAllProfilesAttributes()) {
    if (!entry || entry->GetPath() == self_path) {
      continue;
    }
    bool already = false;
    for (const base::FilePath& path : loaded) {
      if (path == entry->GetPath()) {
        already = true;
        break;
      }
    }
    if (!already) {
      unread.push_back(entry->GetPath());
    }
  }
  if (unread.empty()) {
    std::move(done).Run(std::move(known));
    return;
  }
  // The reply owns `done`. If the pool refuses the task, the bind is
  // destroyed without running and this holder can still answer.
  struct ScanDone : public base::RefCounted<ScanDone> {
    base::OnceCallback<void(Scan)> done;

   private:
    friend class base::RefCounted<ScanDone>;
    ~ScanDone() = default;
  };
  auto scan_done = base::MakeRefCounted<ScanDone>();
  scan_done->done = std::move(done);
  auto task_paths = unread;
  const bool posted = base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](std::vector<base::FilePath> paths) {
            std::vector<DiskId> ids;
            ids.reserve(paths.size());
            for (const base::FilePath& path : paths) {
              ids.push_back(ReadProfileId(path));
            }
            return ids;
          },
          std::move(task_paths)),
      base::BindOnce(
          [](Scan known, std::vector<base::FilePath> paths,
             scoped_refptr<ScanDone> scan_done, std::vector<DiskId> ids) {
            if (paths.size() != ids.size()) {
              known.unreadable = true;
              std::move(scan_done->done).Run(std::move(known));
              return;
            }
            ProfileManager* manager =
                g_browser_process ? g_browser_process->profile_manager()
                                  : nullptr;
            for (size_t i = 0; i < ids.size(); ++i) {
              if (ids[i].unreadable) {
                known.unreadable = true;
                continue;
              }
              if (!ids[i].profile_id.empty() && manager) {
                known.occupants.push_back(Occupant{
                    ProfileName(manager->GetProfileAttributesStorage(),
                                paths[i]),
                    ids[i].profile_id});
              }
            }
            std::move(scan_done->done).Run(std::move(known));
          },
          std::move(known), std::move(unread), scan_done));
  if (!posted && scan_done->done) {
    Scan failed;
    failed.unreadable = true;
    std::move(scan_done->done).Run(std::move(failed));
  }
}

std::optional<std::string> Conflict(const Scan& scan, std::string_view id) {
  if (scan.unreadable) {
    return std::string(kUnreadable);
  }
  for (const Occupant& occupant : scan.occupants) {
    if (occupant.profile_id == id) {
      return base::StrCat({"Used by ", occupant.name, "."});
    }
  }
  return std::nullopt;
}

class PendingHub : public base::RefCounted<PendingHub> {
 public:
  std::unique_ptr<magican::sync::HubRequest> request;

 private:
  friend class base::RefCounted<PendingHub>;
  ~PendingHub() = default;
};

std::string JoinPath(std::string_view id) {
  return base::StrCat(
      {"/api/magician/v2/browser-sync/", id, "/join"});
}

std::string LeavePath(std::string_view id) {
  return base::StrCat(
      {"/api/magician/v2/browser-sync/", id, "/leave"});
}

constexpr char kProfilesPath[] = "/api/magician/v2/browser-sync/profiles";

void ReplyProfiles(SettingsReply reply,
                   magican::sync::HubResponse response) {
  if (response.rejected || !response.json) {
    std::move(reply).Run(Fail(response.rejected ? kUnreachable
                                                : HttpFailure(response)));
    return;
  }
  const base::ListValue* profiles = response.json->FindList("profiles");
  if (!profiles) {
    std::move(reply).Run(Fail(kUnreachable));
    return;
  }
  base::ListValue out;
  for (const base::Value& item : *profiles) {
    if (!item.is_dict()) {
      continue;
    }
    std::string id;
    std::string label;
    int members = 0;
    if (!ParseProfileObject(item.GetDict(), &id, &label, &members)) {
      continue;
    }
    out.Append(base::DictValue()
                   .Set("id", id)
                   .Set("label", label)
                   .Set("members", members)
                   .Set("joined", item.GetDict().FindBool("joined").value_or(false)));
  }
  std::move(reply).Run(Ok().Set("profiles", std::move(out)));
}

void ListProfiles(Profile& profile, base::DictValue args, SettingsReply reply) {
  base::expected<magican::sync::SyncRoute, std::string> route =
      ChosenRoute(profile, args);
  if (!route.has_value()) {
    std::move(reply).Run(Fail(route.error()));
    return;
  }
  auto pending = base::MakeRefCounted<PendingHub>();
  pending->request = magican::sync::StartHubRequest(
      RoutesFor(*route), "GET", kProfilesPath, std::string(), kHubTimeout,
      base::BindOnce(
          [](scoped_refptr<PendingHub> pending, SettingsReply reply,
             magican::sync::HubResponse response) {
            pending->request.reset();
            ReplyProfiles(std::move(reply), std::move(response));
          },
          pending, std::move(reply)));
}

void CreateProfile(Profile& profile, base::DictValue args, SettingsReply reply) {
  const std::string* label = args.FindString("label");
  std::optional<std::string> normalized =
      label ? NormalizedText(*label, kMaxLabelChars) : std::nullopt;
  if (!normalized) {
    std::move(reply).Run(Fail("The name must be 1 to 80 characters."));
    return;
  }
  if (magican::sync::ReadSyncSettings(*profile.GetPrefs())) {
    std::move(reply).Run(
        Fail("Turn sync off before creating another sync profile."));
    return;
  }
  base::expected<magican::sync::SyncRoute, std::string> route =
      ChosenRoute(profile, args);
  if (!route.has_value()) {
    std::move(reply).Run(Fail(route.error()));
    return;
  }
  base::DictValue body;
  body.Set("label", *normalized);
  std::optional<std::string> json = base::WriteJson(body);
  if (!json) {
    std::move(reply).Run(Fail(kUnreachable));
    return;
  }
  auto pending = base::MakeRefCounted<PendingHub>();
  pending->request = magican::sync::StartHubRequest(
      RoutesFor(*route), "POST", kProfilesPath, std::move(*json), kHubTimeout,
      base::BindOnce(
          [](scoped_refptr<PendingHub> pending, SettingsReply reply,
             magican::sync::HubResponse response) {
            pending->request.reset();
            if (response.rejected || response.http_status != 201 ||
                !response.json) {
              std::move(reply).Run(
                  Fail(response.rejected ? kUnreachable : HttpFailure(response)));
              return;
            }
            std::string id;
            std::string label;
            int members = 0;
            if (!ParseProfileObject(*response.json, &id, &label, &members)) {
              std::move(reply).Run(Fail(kUnreachable));
              return;
            }
            std::move(reply).Run(Ok()
                                     .Set("id", id)
                                     .Set("label", label)
                                     .Set("members", members)
                                     .Set("joined", true));
          },
          pending, std::move(reply)));
}

void WriteMapped(base::WeakPtr<Profile> profile,
                 magican::sync::SyncRoute route,
                 std::string id,
                 SettingsReply reply,
                 magican::sync::HubResponse response) {
  if (!profile) {
    std::move(reply).Run(Fail("Sync is unavailable."));
    return;
  }
  if (response.rejected || response.http_status != 200 || !response.json) {
    std::move(reply).Run(
        Fail(response.rejected ? kUnreachable : HttpFailure(response)));
    return;
  }
  std::string got;
  if (!ParseProfileObject(*response.json, &got, nullptr, nullptr) ||
      got != id) {
    std::move(reply).Run(Fail(kUnreachable));
    return;
  }
  if (!MappingStillFree(*profile, id)) {
    std::move(reply).Run(Fail(kAlreadyMapped));
    return;
  }
  magican::sync::SyncSettings settings;
  settings.sync_profile_id = std::move(id);
  settings.route = route;
  EnableSync(*profile->GetPrefs(), settings);
  std::move(reply).Run(
      Ok().Set("pending_relaunch", true)
          .Set("message", "Relaunch Magican to start sync for this profile."));
}

void UseAfterScan(scoped_refptr<SyncIdHold> hold,
                  base::WeakPtr<Profile> profile,
                  magican::sync::SyncRoute route,
                  std::string id,
                  SettingsReply reply,
                  Scan scan) {
  if (!profile) {
    std::move(reply).Run(Fail("Sync is unavailable."));
    return;
  }
  if (std::optional<std::string> conflict = Conflict(scan, id)) {
    std::move(reply).Run(Fail(*conflict));
    return;
  }
  if (std::optional<magican::sync::SyncSettings> saved =
          magican::sync::ReadSyncSettings(*profile->GetPrefs())) {
    if (saved->sync_profile_id != id || saved->route != route) {
      std::move(reply).Run(
          Fail("Turn sync off before joining another sync profile."));
      return;
    }
  }
  auto pending = base::MakeRefCounted<PendingHub>();
  pending->request = magican::sync::StartHubRequest(
      RoutesFor(route), "POST", JoinPath(id), std::string(), kHubTimeout,
      base::BindOnce(
          [](scoped_refptr<PendingHub> pending, scoped_refptr<SyncIdHold> hold,
             base::WeakPtr<Profile> profile, magican::sync::SyncRoute route,
             std::string id, SettingsReply reply,
             magican::sync::HubResponse response) {
            pending->request.reset();
            DCHECK(hold);
            WriteMapped(std::move(profile), route, std::move(id),
                        std::move(reply), std::move(response));
          },
          pending, std::move(hold), std::move(profile), route, id,
          std::move(reply)));
}

void UseProfile(Profile& profile, base::DictValue args, SettingsReply reply) {
  const std::string* id = args.FindString("id");
  if (!id || !magican::sync::IsValidSyncProfileId(*id)) {
    std::move(reply).Run(Fail("That sync profile is not valid."));
    return;
  }
  base::expected<magican::sync::SyncRoute, std::string> route =
      ChosenRoute(profile, args);
  if (!route.has_value()) {
    std::move(reply).Run(Fail(route.error()));
    return;
  }
  scoped_refptr<SyncIdHold> hold = SyncIdHold::TryAcquire(*id);
  if (!hold) {
    std::move(reply).Run(Fail(kJoinInProgress));
    return;
  }
  ScanOthers(profile.GetWeakPtr(),
             base::BindOnce(&UseAfterScan, std::move(hold), profile.GetWeakPtr(),
                            *route, *id, std::move(reply)));
}

void CreateBrowserProfile(base::WeakPtr<Profile> requester,
                          base::FilePath requester_path,
                          magican::sync::SyncRoute route,
                          std::string id,
                          std::u16string name,
                          SettingsReply reply,
                          scoped_refptr<SyncIdHold> hold,
                          Profile* created) {
  DCHECK(hold);
  if (!created) {
    // Join already happened. Clear the flag so the user can try again.
    if (requester) {
      requester->RemoveUserData(kCreatingProfileKey);
    }
    std::move(reply).Run(Fail("The new browser profile could not be created."));
    return;
  }
  // Prefs set here do not affect this run: the sync service was already
  // built. The user relaunches.
  if (!MappingStillFree(*created, id)) {
    if (requester) {
      requester->RemoveUserData(kCreatingProfileKey);
    }
    std::move(reply).Run(Fail(kAlreadyMapped));
    return;
  }
  magican::sync::SyncSettings settings;
  settings.sync_profile_id = std::move(id);
  settings.route = route;
  EnableSync(*created->GetPrefs(), settings);
  RecordNewProfileRelaunch(requester_path);
  if (requester) {
    requester->RemoveUserData(kCreatingProfileKey);
  }
  std::move(reply).Run(
      Ok()
          .Set("pending_relaunch", true)
          .Set("new_profile_relaunch_pending", true));
}

struct CreatingFlag : public base::SupportsUserData::Data {};

void NewAfterJoin(base::WeakPtr<Profile> requester,
                  magican::sync::SyncRoute route,
                  std::string id,
                  std::u16string name,
                  SettingsReply reply,
                  scoped_refptr<SyncIdHold> hold,
                  magican::sync::HubResponse response) {
  if (!requester) {
    std::move(reply).Run(Fail("Sync is unavailable."));
    return;
  }
  if (response.rejected || response.http_status != 200 || !response.json) {
    requester->RemoveUserData(kCreatingProfileKey);
    std::move(reply).Run(
        Fail(response.rejected ? kUnreachable : HttpFailure(response)));
    return;
  }
  std::string got;
  if (!ParseProfileObject(*response.json, &got, nullptr, nullptr) ||
      got != id) {
    requester->RemoveUserData(kCreatingProfileKey);
    std::move(reply).Run(Fail(kUnreachable));
    return;
  }
  if (!ProfileCreationAllowed()) {
    requester->RemoveUserData(kCreatingProfileKey);
    std::move(reply).Run(Fail("New browser profiles are turned off."));
    return;
  }
  if (!MappingStillFree(*requester, id)) {
    requester->RemoveUserData(kCreatingProfileKey);
    std::move(reply).Run(Fail(kAlreadyMapped));
    return;
  }
  const base::FilePath requester_path = requester->GetPath();
  ProfileManager::CreateMultiProfileAsync(
      name, /*icon_index=*/0, /*is_hidden=*/false,
      base::BindOnce(&CreateBrowserProfile, std::move(requester), requester_path,
                     route, std::move(id), name, std::move(reply),
                     std::move(hold)));
}

void NewAfterScan(scoped_refptr<SyncIdHold> hold,
                  base::WeakPtr<Profile> requester,
                  magican::sync::SyncRoute route,
                  std::string id,
                  std::u16string name,
                  SettingsReply reply,
                  Scan scan) {
  if (!requester) {
    std::move(reply).Run(Fail("Sync is unavailable."));
    return;
  }
  if (std::optional<std::string> conflict = Conflict(scan, id)) {
    requester->RemoveUserData(kCreatingProfileKey);
    std::move(reply).Run(Fail(*conflict));
    return;
  }
  if (!ProfileCreationAllowed()) {
    requester->RemoveUserData(kCreatingProfileKey);
    std::move(reply).Run(Fail("New browser profiles are turned off."));
    return;
  }
  auto pending = base::MakeRefCounted<PendingHub>();
  pending->request = magican::sync::StartHubRequest(
      RoutesFor(route), "POST", JoinPath(id), std::string(), kHubTimeout,
      base::BindOnce(
          [](scoped_refptr<PendingHub> pending, scoped_refptr<SyncIdHold> hold,
             base::WeakPtr<Profile> requester, magican::sync::SyncRoute route,
             std::string id, std::u16string name, SettingsReply reply,
             magican::sync::HubResponse response) {
            pending->request.reset();
            NewAfterJoin(std::move(requester), route, std::move(id),
                         std::move(name), std::move(reply), std::move(hold),
                         std::move(response));
          },
          pending, std::move(hold), std::move(requester), route, id,
          std::move(name), std::move(reply)));
}

void NewBrowserProfile(Profile& profile,
                       base::DictValue args,
                       SettingsReply reply) {
  const std::string* id = args.FindString("id");
  const std::string* name = args.FindString("name");
  if (!id || !magican::sync::IsValidSyncProfileId(*id)) {
    std::move(reply).Run(Fail("That sync profile is not valid."));
    return;
  }
  std::optional<std::string> normalized =
      name ? NormalizedText(*name, kMaxProfileNameChars) : std::nullopt;
  if (!normalized) {
    std::move(reply).Run(Fail("The browser profile needs a name."));
    return;
  }
  if (std::optional<magican::sync::SyncSettings> saved =
          magican::sync::ReadSyncSettings(*profile.GetPrefs());
      saved && saved->sync_profile_id == *id) {
    std::move(reply).Run(
        Fail("This browser profile is already using that sync profile."));
    return;
  }
  if (profile.GetUserData(kCreatingProfileKey)) {
    std::move(reply).Run(Fail("A browser profile is already being created."));
    return;
  }
  if (!ProfileCreationAllowed()) {
    std::move(reply).Run(Fail("New browser profiles are turned off."));
    return;
  }
  base::expected<magican::sync::SyncRoute, std::string> route =
      ChosenRoute(profile, args);
  if (!route.has_value()) {
    std::move(reply).Run(Fail(route.error()));
    return;
  }
  scoped_refptr<SyncIdHold> hold = SyncIdHold::TryAcquire(*id);
  if (!hold) {
    std::move(reply).Run(Fail(kJoinInProgress));
    return;
  }
  profile.SetUserData(kCreatingProfileKey, std::make_unique<CreatingFlag>());
  ScanOthers(profile.GetWeakPtr(),
             base::BindOnce(&NewAfterScan, std::move(hold), profile.GetWeakPtr(),
                            *route, *id, base::UTF8ToUTF16(*normalized),
                            std::move(reply)));
}

void TurnOffAfterLeave(base::WeakPtr<Profile> profile,
                       bool leave_failed,
                       SettingsReply reply) {
  if (!profile) {
    std::move(reply).Run(Fail("Sync is unavailable."));
    return;
  }
  DisableSync(*profile->GetPrefs());
  base::DictValue result =
      Ok().Set("pending_relaunch", RelaunchPending(*profile));
  if (leave_failed) {
    result.Set("message",
               "Sync is off on this profile. The Magician may still list this "
               "Mac until it can be reached.");
  }
  std::move(reply).Run(std::move(result));
}

void TurnOff(Profile& profile, SettingsReply reply) {
  std::optional<magican::sync::SyncSettings> saved =
      magican::sync::ReadSyncSettings(*profile.GetPrefs());
  if (!saved) {
    DisableSync(*profile.GetPrefs());
    std::move(reply).Run(Ok().Set("pending_relaunch", RelaunchPending(profile)));
    return;
  }
  if (!RouteAvailable(saved->route)) {
    TurnOffAfterLeave(profile.GetWeakPtr(), /*leave_failed=*/true,
                      std::move(reply));
    return;
  }
  const std::string id = saved->sync_profile_id;
  auto pending = base::MakeRefCounted<PendingHub>();
  pending->request = magican::sync::StartHubRequest(
      RoutesFor(saved->route), "POST", LeavePath(id), std::string(), kHubTimeout,
      base::BindOnce(
          [](scoped_refptr<PendingHub> pending, base::WeakPtr<Profile> profile,
             SettingsReply reply, magican::sync::HubResponse response) {
            pending->request.reset();
            const bool failed = response.rejected || response.http_status != 200;
            TurnOffAfterLeave(std::move(profile), failed, std::move(reply));
          },
          pending, profile.GetWeakPtr(), std::move(reply)));
}

void CreateCodeAfterMembers(base::WeakPtr<Profile> profile,
                            SettingsReply reply,
                            magican::sync::HubResponse response) {
  if (!profile) {
    std::move(reply).Run(Fail("Sync is unavailable."));
    return;
  }
  std::optional<magican::sync::SyncSettings> saved =
      magican::sync::ReadSyncSettings(*profile->GetPrefs());
  if (!saved) {
    std::move(reply).Run(Fail("Turn sync on for this profile first."));
    return;
  }
  if (response.rejected || !response.json) {
    std::move(reply).Run(
        Fail(response.rejected ? kUnreachable : HttpFailure(response)));
    return;
  }
  const base::ListValue* profiles = response.json->FindList("profiles");
  int members = -1;
  if (profiles) {
    for (const base::Value& item : *profiles) {
      if (!item.is_dict()) {
        continue;
      }
      std::string id;
      int count = 0;
      if (ParseProfileObject(item.GetDict(), &id, nullptr, &count) &&
          id == saved->sync_profile_id) {
        members = count;
        break;
      }
    }
  }
  if (members != 1) {
    std::move(reply).Run(Fail(
        "Enter the sync code from the Mac that created this profile."));
    return;
  }
  magican::sync::CreateSyncKey(
      *profile,
      base::BindOnce(
          [](SettingsReply reply, std::optional<std::string> code) {
            if (!code) {
              std::move(reply).Run(
                  Fail("This Mac already holds a sync key for this profile."));
              return;
            }
            std::move(reply).Run(Ok().Set("code", std::move(*code)));
          },
          std::move(reply)));
}

void CreateCodeAfterKey(base::WeakPtr<Profile> profile,
                        magican::sync::SyncRoute route,
                        SettingsReply reply,
                        std::optional<magican::sync::StoredSyncKey> stored) {
  if (!profile) {
    std::move(reply).Run(Fail("Sync is unavailable."));
    return;
  }
  if (stored && stored->role == magican::sync::SyncKeyRole::kJoined) {
    std::move(reply).Run(
        Fail("This Mac joined with a sync code and cannot create a new one."));
    return;
  }
  if (stored && stored->role == magican::sync::SyncKeyRole::kCreated) {
    magican::sync::GetSyncCode(
        *profile,
        base::BindOnce(
            [](SettingsReply reply, std::optional<std::string> code) {
              if (!code) {
                std::move(reply).Run(Fail("The sync code is not available."));
                return;
              }
              std::move(reply).Run(Ok().Set("code", std::move(*code)));
            },
            std::move(reply)));
    return;
  }
  auto pending = base::MakeRefCounted<PendingHub>();
  pending->request = magican::sync::StartHubRequest(
      RoutesFor(route), "GET", kProfilesPath, std::string(), kHubTimeout,
      base::BindOnce(
          [](scoped_refptr<PendingHub> pending, base::WeakPtr<Profile> profile,
             SettingsReply reply, magican::sync::HubResponse response) {
            pending->request.reset();
            CreateCodeAfterMembers(std::move(profile), std::move(reply),
                                   std::move(response));
          },
          pending, std::move(profile), std::move(reply)));
}

void CreateCode(Profile& profile, SettingsReply reply) {
  std::optional<magican::sync::SyncSettings> saved =
      magican::sync::ReadSyncSettings(*profile.GetPrefs());
  if (!saved) {
    std::move(reply).Run(Fail("Turn sync on for this profile first."));
    return;
  }
  if (!RouteAvailable(saved->route)) {
    std::move(reply).Run(Fail(RouteUnavailable(saved->route)));
    return;
  }
  magican::sync::ReadSyncKey(
      saved->sync_profile_id,
      base::BindOnce(&CreateCodeAfterKey, profile.GetWeakPtr(), saved->route,
                     std::move(reply)));
}

void JoinCode(Profile& profile, base::DictValue args, SettingsReply reply) {
  const std::string* code = args.FindString("code");
  if (!code || code->empty() || code->size() > kMaxSyncCodeChars) {
    std::move(reply).Run(Fail("Enter the sync code from the other Mac."));
    return;
  }
  if (!magican::sync::ReadSyncSettings(*profile.GetPrefs())) {
    std::move(reply).Run(Fail("Turn sync on for this profile first."));
    return;
  }
  magican::sync::JoinWithSyncCode(
      profile, *code,
      base::BindOnce(
          [](SettingsReply reply, bool stored) {
            std::move(reply).Run(
                stored ? Ok()
                       : Fail("That sync code was not accepted. This Mac may "
                              "already hold a key for this profile."));
          },
          std::move(reply)));
}

void ShowCode(Profile& profile, SettingsReply reply) {
  magican::sync::GetSyncCode(
      profile,
      base::BindOnce(
          [](SettingsReply reply, std::optional<std::string> code) {
            if (!code) {
              std::move(reply).Run(
                  Fail("Only the Mac that created the sync code can show it."));
              return;
            }
            std::move(reply).Run(Ok().Set("code", std::move(*code)));
          },
          std::move(reply)));
}

void SetTypes(Profile& profile, const base::DictValue& args, SettingsReply reply) {
  if (args.Find("passwords") || args.Find("history") ||
      args.Find("priority_preferences")) {
    std::move(reply).Run(Fail("Passwords and history are not available yet."));
    return;
  }
  PrefService& prefs = *profile.GetPrefs();
  const std::optional<bool> bookmarks = args.FindBool("bookmarks");
  const std::optional<bool> tabs = args.FindBool("tabs");
  const std::optional<bool> preferences = args.FindBool("preferences");
  if (!bookmarks && !tabs && !preferences) {
    std::move(reply).Run(Fail("Choose bookmarks, open tabs or settings."));
    return;
  }
  if (bookmarks) {
    prefs.SetBoolean(magican::sync::kSyncBookmarksPref, *bookmarks);
  }
  if (tabs) {
    prefs.SetBoolean(magican::sync::kSyncTabsPref, *tabs);
  }
  if (preferences) {
    prefs.SetBoolean(magican::sync::kSyncPreferencesPref, *preferences);
  }
  std::move(reply).Run(Ok());
}

base::ListValue Devices(Profile& profile) {
  base::ListValue devices;
  syncer::DeviceInfoSyncService* service =
      DeviceInfoSyncServiceFactory::GetForProfile(&profile);
  if (!service || !service->GetDeviceInfoTracker()) {
    return devices;
  }
  const syncer::DeviceInfo* local = nullptr;
  if (syncer::LocalDeviceInfoProvider* provider =
          service->GetLocalDeviceInfoProvider()) {
    local = provider->GetLocalDeviceInfo();
  }
  for (const syncer::DeviceInfo* info :
       service->GetDeviceInfoTracker()->GetAllDeviceInfo()) {
    if (!info) {
      continue;
    }
    devices.Append(base::DictValue()
                       .Set("name", info->client_name())
                       .Set("this_device", info == local));
  }
  return devices;
}

void FinishState(base::WeakPtr<Profile> profile,
                 SettingsReply reply,
                 std::optional<magican::sync::StoredSyncKey> stored,
                 Scan scan) {
  if (!profile) {
    std::move(reply).Run(Fail("Sync is unavailable."));
    return;
  }
  const PrefService& prefs = *profile->GetPrefs();
  const std::optional<magican::sync::SyncSettings> saved =
      magican::sync::ReadSyncSettings(prefs);
  const bool enabled = prefs.GetBoolean(syncer::prefs::kEnableLocalSyncBackend);
  const bool on = enabled && saved.has_value();
  magican::sync::SyncStatus status = magican::sync::GetSyncStatus(*profile);
  const char* state = "off";
  switch (status.state) {
    case magican::sync::SyncStatus::State::kOff:
      state = "off";
      break;
    case magican::sync::SyncStatus::State::kStarting:
      state = "starting";
      break;
    case magican::sync::SyncStatus::State::kOk:
      state = "ok";
      break;
    case magican::sync::SyncStatus::State::kPaused:
      state = "paused";
      break;
    case magican::sync::SyncStatus::State::kUnreachable:
      state = "unreachable";
      break;
  }
  const char* role = "";
  if (stored && stored->role == magican::sync::SyncKeyRole::kCreated) {
    role = "created";
  } else if (stored && stored->role == magican::sync::SyncKeyRole::kJoined) {
    role = "joined";
  }
  base::ListValue occupants;
  for (const Occupant& occupant : scan.occupants) {
    occupants.Append(base::DictValue()
                         .Set("name", occupant.name)
                         .Set("profile_id", occupant.profile_id));
  }
  base::DictValue result =
      Ok()
          .Set("on", on)
          .Set("pending_relaunch", RelaunchPending(*profile))
          .Set("new_profile_relaunch_pending",
               HasNewProfileRelaunch(profile->GetPath()))
          .Set("profile_id", saved ? saved->sync_profile_id : std::string())
          .Set("route", saved ? std::string(RouteName(saved->route))
                              : std::string())
          .Set("local_available",
               RouteAvailable(magican::sync::SyncRoute::kLocal))
          .Set("pipe_available", RouteAvailable(magican::sync::SyncRoute::kPipe))
          .Set("bookmarks", prefs.GetBoolean(magican::sync::kSyncBookmarksPref))
          .Set("tabs", prefs.GetBoolean(magican::sync::kSyncTabsPref))
          .Set("preferences",
               prefs.GetBoolean(magican::sync::kSyncPreferencesPref))
          .Set("passwords",
               prefs.GetBoolean(syncer::prefs::kMagicanSyncPasswords))
          .Set("status", state)
          .Set("message", status.message)
          .Set("role", role)
          .Set("occupants", std::move(occupants))
          .Set("occupants_unreadable", scan.unreadable)
          .Set("profile_creation_allowed", ProfileCreationAllowed())
          .Set("fresh_set_apply_pending",
               prefs.GetBoolean(magican::sync::kFreshSetApplyPendingPref));
  if (magican::sync::ActiveSyncSettings(*profile)) {
    result.Set("devices", Devices(*profile));
  } else {
    result.Set("devices_note", "Devices appear after you relaunch.");
  }
  std::move(reply).Run(std::move(result));
}

void StateAfterScan(base::WeakPtr<Profile> profile,
                    SettingsReply reply,
                    std::optional<magican::sync::StoredSyncKey> stored,
                    Scan scan) {
  FinishState(std::move(profile), std::move(reply), std::move(stored),
              std::move(scan));
}

void GetState(Profile& profile, SettingsReply reply) {
  std::optional<magican::sync::SyncSettings> saved =
      magican::sync::ReadSyncSettings(*profile.GetPrefs());
  auto after_key = base::BindOnce(
      [](base::WeakPtr<Profile> profile, SettingsReply reply,
         std::optional<magican::sync::StoredSyncKey> stored) {
        if (!profile) {
          std::move(reply).Run(Fail("Sync is unavailable."));
          return;
        }
        ScanOthers(profile,
                   base::BindOnce(&StateAfterScan, profile, std::move(reply),
                                  std::move(stored)));
      },
      profile.GetWeakPtr(), std::move(reply));
  if (!saved) {
    std::move(after_key).Run(std::nullopt);
    return;
  }
  magican::sync::ReadSyncKey(saved->sync_profile_id, std::move(after_key));
}

}  // namespace

void HandleSyncSettingsCommand(content::RenderFrameHost& frame,
                               std::string_view command,
                               base::DictValue args,
                               SettingsReply reply) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  if (!profile || !profile->IsRegularProfile() || profile->IsOffTheRecord()) {
    std::move(reply).Run(Fail("Sync is unavailable."));
    return;
  }
  if (command == "syncGetState") {
    GetState(*profile, std::move(reply));
  } else if (command == "syncListProfiles") {
    ListProfiles(*profile, std::move(args), std::move(reply));
  } else if (command == "syncCreateProfile") {
    CreateProfile(*profile, std::move(args), std::move(reply));
  } else if (command == "syncUseProfile") {
    UseProfile(*profile, std::move(args), std::move(reply));
  } else if (command == "syncNewBrowserProfile") {
    NewBrowserProfile(*profile, std::move(args), std::move(reply));
  } else if (command == "syncTurnOff") {
    TurnOff(*profile, std::move(reply));
  } else if (command == "syncCreateCode") {
    CreateCode(*profile, std::move(reply));
  } else if (command == "syncJoinCode") {
    JoinCode(*profile, std::move(args), std::move(reply));
  } else if (command == "syncShowCode") {
    ShowCode(*profile, std::move(reply));
  } else if (command == "syncSetTypes") {
    SetTypes(*profile, args, std::move(reply));
  } else if (command == "syncDismissNewProfileRelaunch") {
    DismissNewProfileRelaunch(profile->GetPath());
    std::move(reply).Run(Ok());
  } else if (command == "syncDismissFreshSetApply") {
    // "Not now" on the fresh-set recovery notice. Only the notice pref goes;
    // the staged identity prefs stay so the owed apply still lands on the
    // relaunch (and the passphrase glue drops the pref once it has run).
    profile->GetPrefs()->ClearPref(magican::sync::kFreshSetApplyPendingPref);
    std::move(reply).Run(Ok());
  } else if (command == "syncRelaunch") {
    std::move(reply).Run(Ok());
    chrome::AttemptRestart();
  } else {
    std::move(reply).Run(Fail("Unknown sync command."));
  }
}

}  // namespace magican::settings_ui
