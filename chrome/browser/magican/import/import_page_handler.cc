// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/import/import_page_handler.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <utility>

#include "base/check.h"
#include "base/feature_list.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/scoped_refptr.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/thread_pool.h"
#include "base/timer/timer.h"
#include "base/types/pass_key.h"
#include "base/uuid.h"
#include "chrome/browser/affiliations/affiliation_service_factory.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/importer/chromium_import_ledger.h"
#include "chrome/browser/importer/chromium_profile_discovery.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/browser/magican/import/import_constants.h"
#include "chrome/browser/magican/import/safari_import_platform.h"
#include "chrome/browser/magican/import/safari_zip_import_client.h"
#include "chrome/browser/magican/welcome/welcome_window.h"
#include "chrome/browser/password_manager/factories/profile_password_store_factory.h"
#include "chrome/browser/profiles/keep_alive/profile_keep_alive_types.h"
#include "chrome/browser/profiles/keep_alive/scoped_profile_keep_alive.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/shell_integration.h"
#include "chrome/common/importer/chromium_browser_registry.h"
#include "components/password_manager/core/browser/import/password_importer.h"
#include "components/password_manager/core/browser/password_store/password_store_interface.h"
#include "components/password_manager/core/browser/ui/saved_passwords_presenter.h"
#include "components/password_manager/core/common/password_manager_pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/sync/base/pref_names.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "third_party/zlib/google/zip_reader.h"
#include "ui/base/page_transition_types.h"
#include "ui/shell_dialogs/select_file_policy.h"
#include "ui/shell_dialogs/selected_file_info.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican {

namespace {

using browser_import::ErrorCode;
using browser_import::ImportPlan;
using browser_import::ImportRun;
using browser_import::ImportRunRegistry;
using browser_import::PasswordChoice;
using browser_import::PlannedRun;
using browser_import::TargetInfo;
using browser_import::TargetKind;
using user_data_importer::SourceProfile;

constexpr char kInvokeMessage[] = "magicanInvoke";
constexpr char kChromiumSourcePrefix[] = "chromium:";
constexpr char kSafariSource[] = "safari";
constexpr char kSafariResumeUrl[] = "chrome://magican-import/#safari";

void RestartForSafari(Profile& profile, const GURL& resume_url) {
  if (resume_url == browser_import::SafariImportFromWelcomeUrl()) {
    welcome::PrepareWelcomeImportRelaunch(profile);
  }
  chrome::AttemptRestart();
}

// A home page is shown, never followed; longer ones are not sent.
constexpr size_t kMaxHomePageDisplayLength = 2048;

enum class Method {
  kGetSources,
  kScanSource,
  kGetPlan,
  kStart,
  kCancel,
  kGetSession,
  kResolvePasswordConflicts,
  kSetDefaultBrowser,
  kPickFile,
  kOpenDiskAccessSettings,
  kRelaunchAndResume,
  kStartCsv,
  kDeleteCsv,
};

struct MethodRow {
  std::string_view name;
  Method method;
};

constexpr MethodRow kMethods[] = {
    {"import_get_sources", Method::kGetSources},
    {"import_scan_source", Method::kScanSource},
    {"import_get_plan", Method::kGetPlan},
    {"import_start", Method::kStart},
    {"import_cancel", Method::kCancel},
    {"import_get_session", Method::kGetSession},
    {"import_resolve_password_conflicts", Method::kResolvePasswordConflicts},
    {"import_set_default_browser", Method::kSetDefaultBrowser},
    {"import_pick_file", Method::kPickFile},
    {"import_passwords_csv", Method::kStartCsv},
    {"import_delete_file", Method::kDeleteCsv},
    {"import_open_full_disk_access_settings", Method::kOpenDiskAccessSettings},
    {"import_relaunch_and_resume", Method::kRelaunchAndResume},
};

std::optional<Method> FindMethod(std::string_view name) {
  for (const MethodRow& row : kMethods) {
    if (row.name == name) {
      return row.method;
    }
  }
  return std::nullopt;
}

struct CsvFileIdentity {
  dev_t device;
  ino_t inode;
  off_t size;
  base::Time modified;
  base::Time changed;

  bool operator==(const CsvFileIdentity&) const = default;
};

std::optional<CsvFileIdentity> ReadCsvFileIdentity(const base::FilePath& path) {
  struct stat info;
  if (lstat(path.value().c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
    return std::nullopt;
  }
  return CsvFileIdentity{info.st_dev, info.st_ino, info.st_size,
                         base::Time::FromTimeSpec(info.st_mtimespec),
                         base::Time::FromTimeSpec(info.st_ctimespec)};
}

bool CheckPickedFile(const base::FilePath& path, bool zip_file) {
  constexpr int64_t kMaxZipBytes = 512 * 1024 * 1024;
  constexpr size_t kMaxZipEntries = 1024;
  base::File::Info info;
  if (!path.IsAbsolute() || !base::GetFileInfo(path, &info) ||
      info.is_directory || base::IsLink(path) || info.size <= 0) {
    return false;
  }
  if (!zip_file) {
    return true;
  }
  zip::ZipReader reader;
  if (info.size > kMaxZipBytes || !reader.Open(path)) {
    return false;
  }
  size_t entries = 0;
  int64_t bytes = 0;
  while (const auto* entry = reader.Next()) {
    if (++entries > kMaxZipEntries || entry->is_unsafe ||
        entry->original_size < 0 ||
        entry->original_size > kMaxZipBytes - bytes) {
      return false;
    }
    bytes += entry->original_size;
  }
  return reader.ok() && entries > 0;
}

base::DictValue ProfileValue(const SourceProfile& profile) {
  return base::DictValue()
      .Set("id", browser_import::SourceProfileId(profile))
      .Set("name", base::UTF16ToUTF8(profile.profile))
      .Set("account_label", "")
      .Set("last_used", true)
      .Set("last_imported_ms", base::Value())
      .Set("items", browser_import::ItemsToList(profile.services_supported));
}

// Worker thread: file reads and app lookups only, never the keychain.
ImportPageHandler::Discovery Discover() {
  ImportPageHandler::Discovery discovery;
  discovery.default_browser_bundle_id = importer::GetDefaultBrowserBundleId();
  discovery.profiles = importer::DetectChromiumProfiles(
      importer::GetDefaultChromiumImportRoot(),
      base::FeatureList::IsEnabled(importer::kMagicanImportUnconfirmedBrowsers),
      discovery.default_browser_bundle_id,
      base::BindRepeating(&importer::IsBundleRunning));
  discovery.safari_disk_access = browser_import::ReadSafariFullDiskAccess();
  if (auto safari =
          browser_import::DiscoverSafariProfile(discovery.safari_disk_access)) {
    discovery.profiles.push_back(std::move(*safari));
  }
  return discovery;
}

// The plan shows the home page as text. A URL with a user name or password
// is not sent at all (A.4), and the display is bounded.
std::optional<std::string> HomePageForDisplay(const GURL& url) {
  if (url.has_username() || url.has_password() ||
      url.spec().size() > kMaxHomePageDisplayLength) {
    return std::nullopt;
  }
  return url.spec();
}

// Worker thread: what the plan needs from disk and the system, right now
// (A.4: get_plan re-reads `running`).
ImportPlan ReadPlanFacts(ImportPlan plan) {
  const importer::ChromiumBrowserInfo* browser =
      importer::FindChromiumBrowser(plan.browser_id);
  plan.source_running =
      plan.browser_id == kSafariSource
          ? importer::IsBundleRunning("com.apple.Safari")
          : browser && importer::IsBundleRunning(browser->bundle_id);
  plan.keychain_item =
      browser ? std::string(browser->keychain_service) : std::string();
  for (PlannedRun& run : plan.runs) {
    if (!(run.items & user_data_importer::HOME_PAGE)) {
      continue;
    }
    if (std::optional<GURL> home_page =
            importer::ReadChromiumProfileHomePage(run.source.source_path)) {
      run.home_page_url = HomePageForDisplay(*home_page);
    }
  }
  plan.offer_default_browser =
      shell_integration::GetDefaultBrowser() != shell_integration::IS_DEFAULT;
  return plan;
}

std::string SourceIdFor(std::string_view browser_id) {
  return base::StrCat({kChromiumSourcePrefix, browser_id});
}

}  // namespace

struct ImportPageHandler::CsvImport {
  CsvImport(base::ScopedClosureRunner lease,
            std::string token,
            base::FilePath path)
      : lease(std::move(lease)),
        token(std::move(token)),
        path(std::move(path)) {}

  base::ScopedClosureRunner lease;
  const std::string token;
  const base::FilePath path;
  const std::string id = base::Uuid::GenerateRandomV4().AsLowercaseString();
  std::optional<CsvFileIdentity> identity;
  std::unique_ptr<ScopedProfileKeepAlive> profile_keep_alive;
  std::unique_ptr<password_manager::SavedPasswordsPresenter> presenter;
  std::unique_ptr<password_manager::PasswordImporter> importer;
  std::vector<int> offered_conflicts;
  base::OneShotTimer choice_timeout;
  bool deleting = false;
};

ImportPageHandler::Discovery::Discovery() = default;
ImportPageHandler::Discovery::Discovery(Discovery&&) = default;
ImportPageHandler::Discovery& ImportPageHandler::Discovery::operator=(
    Discovery&&) = default;
ImportPageHandler::Discovery::~Discovery() = default;

ImportPageHandler::ImportPageHandler(Profile* profile)
    : profile_(profile), profile_path_(profile->GetPath()) {
  ImportRunRegistry::Get().AddPage(this);
}

ImportPageHandler::~ImportPageHandler() {
  CloseFileDialog();
  // The last page closing resolves waiting conflicts (keeping saved
  // passwords).
  ImportRunRegistry::Get().RemovePage(this);
}

void ImportPageHandler::RegisterMessages() {
  web_ui()->RegisterMessageCallback(
      kInvokeMessage, base::BindRepeating(&ImportPageHandler::HandleInvoke,
                                          base::Unretained(this)));
  web_ui()->RegisterMessageCallback(
      "magicanImportReturnToWelcome",
      base::BindRepeating(&ImportPageHandler::HandleReturnToWelcome,
                          base::Unretained(this)));
}

void ImportPageHandler::HandleReturnToWelcome(const base::ListValue& args) {
  auto* frame = PageFrame();
  if (!args.empty() || !frame || !frame->IsActive()) {
    return;
  }
  const GURL& url = frame->GetLastCommittedURL();
  const bool relaunched = url == browser_import::SafariImportFromWelcomeUrl();
  if ((!relaunched && url != browser_import::ImportFromWelcomeUrl()) ||
      !frame->ConsumeTransientUserActivation()) {
    return;
  }
  if (relaunched) {
    welcome::ResumeWelcomeAfterImport(*profile_);
  } else {
    welcome::FocusWelcomeWindow(*profile_);
  }
}

void ImportPageHandler::OnJavascriptDisallowed() {
  // A reload or navigation: replies in flight are dropped, and the next
  // document starts without discovery, plan or picked state. A running
  // import and its waiting conflicts stay (import_get_session).
  weak_factory_.InvalidateWeakPtrs();
  CloseFileDialog();
  Observe(nullptr);
  picked_files_.clear();
  csv_.reset();
  discovered_.clear();
  default_browser_bundle_id_.clear();
  safari_disk_access_ = "unknown";
  plan_.reset();
}

const base::FilePath& ImportPageHandler::GetPageProfilePath() const {
  return profile_path_;
}

browser_import::ImportRun* ImportPageHandler::OwnRun(
    const std::string* import_id) {
  ImportRun* run = ImportRunRegistry::Get().current();
  if (!run || run->owner_profile_path() != profile_path_ ||
      (import_id && run->import_id() != *import_id)) {
    return nullptr;
  }
  return run;
}

void ImportPageHandler::OnImportEvent(std::string_view name,
                                      const base::DictValue& payload) {
  if (IsJavascriptAllowed() && PageFrame()) {
    FireWebUIListener(name, payload);
  }
}

content::RenderFrameHost* ImportPageHandler::PageFrame() {
  content::RenderFrameHost* frame = web_ui()->GetRenderFrameHost();
  if (!frame || frame != web_ui()->GetWebContents()->GetPrimaryMainFrame() ||
      !frame->GetLastCommittedOrigin().IsSameOriginWith(
          url::Origin::Create(GURL(browser_import::kImportUrl)))) {
    return nullptr;
  }
  return frame;
}

void ImportPageHandler::Reject(const base::Value& callback_id, ErrorCode code) {
  RejectJavascriptCallback(callback_id, browser_import::MakeRejection(code));
}

void ImportPageHandler::HandleInvoke(const base::ListValue& args) {
  content::RenderFrameHost* frame = PageFrame();
  // Without the page's frame or a callback id there is no one to answer.
  if (!frame || args.empty() || !args[0].is_string()) {
    return;
  }
  AllowJavascript();
  const base::Value& callback_id = args[0];
  if (args.size() < 2 || args.size() > 3 || !args[1].is_string()) {
    Reject(callback_id, ErrorCode::kNotAvailable);
    return;
  }
  std::optional<Method> method = FindMethod(args[1].GetString());
  if (!method) {
    Reject(callback_id, ErrorCode::kNotAvailable);
    return;
  }
  // `args` is always a dictionary when present (A.1).
  const base::DictValue no_args;
  const base::DictValue* method_args = &no_args;
  if (args.size() == 3) {
    method_args = args[2].GetIfDict();
    if (!method_args) {
      Reject(callback_id, ErrorCode::kBadArguments);
      return;
    }
  }

  switch (*method) {
    case Method::kGetSources:
      GetSources(callback_id.Clone());
      return;
    case Method::kScanSource:
      ScanSource(callback_id, *method_args);
      return;
    case Method::kGetPlan:
      GetPlan(callback_id.Clone(), *method_args);
      return;
    case Method::kStart:
      Start(callback_id, *method_args, frame);
      return;
    case Method::kCancel:
      CancelImport(callback_id, *method_args);
      return;
    case Method::kGetSession:
      GetSession(callback_id);
      return;
    case Method::kResolvePasswordConflicts:
      ResolveConflicts(callback_id, *method_args, frame);
      return;
    case Method::kSetDefaultBrowser:
      SetDefaultBrowser(callback_id, frame);
      return;
    case Method::kPickFile:
      PickFile(callback_id.Clone(), *method_args, frame);
      return;
    case Method::kOpenDiskAccessSettings:
      if (!frame->ConsumeTransientUserActivation()) {
        Reject(callback_id, ErrorCode::kNeedsUserActivation);
      } else if (!browser_import::OpenFullDiskAccessSettings()) {
        Reject(callback_id, ErrorCode::kInternal);
      } else {
        ResolveJavascriptCallback(callback_id, base::DictValue());
      }
      return;
    case Method::kRelaunchAndResume:
      RelaunchAndResume(callback_id, frame);
      return;
    case Method::kStartCsv:
      StartCsv(callback_id.Clone(), *method_args, frame);
      return;
    case Method::kDeleteCsv:
      DeleteCsv(callback_id.Clone(), *method_args, frame);
      return;
  }
}

void ImportPageHandler::RelaunchAndResume(const base::Value& callback_id,
                                         content::RenderFrameHost* frame) {
  if (!frame->ConsumeTransientUserActivation()) {
    Reject(callback_id, ErrorCode::kNeedsUserActivation);
    return;
  }
  if (ImportRunRegistry::Get().IsBusy()) {
    Reject(callback_id, ErrorCode::kBusy);
    return;
  }
  ResolveJavascriptCallback(callback_id, base::DictValue());
  content::WebContents* contents = web_ui()->GetWebContents();
  const GURL& current = contents->GetLastCommittedURL();
  const GURL welcome_resume = browser_import::SafariImportFromWelcomeUrl();
  const bool from_welcome =
      current == browser_import::ImportFromWelcomeUrl() ||
      current == welcome_resume;
  const GURL resume = from_welcome ? welcome_resume : GURL(kSafariResumeUrl);
  if (current == resume) {
    RestartForSafari(*profile_, resume);
    return;
  }
  Observe(contents);
  contents->GetController().LoadURL(resume, content::Referrer(),
                                    ui::PAGE_TRANSITION_LINK, std::string());
}

void ImportPageHandler::DidFinishNavigation(
    content::NavigationHandle* navigation) {
  if (!navigation->IsInPrimaryMainFrame()) {
    return;
  }
  Observe(nullptr);
  const GURL& url = navigation->GetURL();
  if (navigation->HasCommitted() && !navigation->IsErrorPage() &&
      (url == GURL(kSafariResumeUrl) ||
       url == browser_import::SafariImportFromWelcomeUrl())) {
    RestartForSafari(*profile_, url);
  }
}

void ImportPageHandler::PickFile(base::Value callback_id,
                                 const base::DictValue& args,
                                 content::RenderFrameHost* frame) {
  const std::string* kind = args.FindString("kind");
  if (!kind || (*kind != "safari_zip" && *kind != "bookmarks_html" &&
                *kind != "passwords_csv")) {
    Reject(callback_id, ErrorCode::kBadArguments);
    return;
  }
  if (file_dialog_) {
    Reject(callback_id, ErrorCode::kBusy);
    return;
  }
  if (!frame->ConsumeTransientUserActivation()) {
    Reject(callback_id, ErrorCode::kNeedsUserActivation);
    return;
  }
  auto dialog = ui::SelectFileDialog::Create(this, nullptr);
  if (!dialog) {
    Reject(callback_id, ErrorCode::kInternal);
    return;
  }
  ui::SelectFileDialog::FileTypeInfo types;
  if (*kind == "safari_zip") {
    types.extensions = {{"zip"}};
  } else if (*kind == "bookmarks_html") {
    types.extensions = {{"html", "htm"}};
  } else {
    types.extensions = {{"csv"}};
  }
  file_kind_ = *kind;
  file_callback_ = std::move(callback_id);
  file_dialog_ = dialog;
  dialog->SelectFile(ui::SelectFileDialog::SELECT_OPEN_FILE, u"",
                     base::FilePath(), &types, 1, "",
                     web_ui()->GetWebContents()->GetTopLevelNativeWindow());
}

void ImportPageHandler::CloseFileDialog() {
  if (file_dialog_) {
    file_dialog_->ListenerDestroyed();
    file_dialog_.reset();
  }
  file_callback_ = base::Value();
  file_kind_.clear();
}

void ImportPageHandler::FileSelectionCanceled() {
  [[maybe_unused]] const auto dialog = file_dialog_;
  base::Value callback_id = std::move(file_callback_);
  CloseFileDialog();
  if (IsJavascriptAllowed() && PageFrame()) {
    ResolveJavascriptCallback(callback_id,
                              base::DictValue().Set("cancelled", true));
  }
}

void ImportPageHandler::FileSelected(const ui::SelectedFileInfo& file,
                                     int index) {
  [[maybe_unused]] const auto dialog = file_dialog_;
  base::Value callback_id = std::move(file_callback_);
  const std::string kind = file_kind_;
  const base::FilePath path = file.path();
  CloseFileDialog();
  const auto extension = base::ToLowerASCII(path.Extension());
  const bool zip = kind == "safari_zip";
  const bool accepted = zip ? extension == ".zip"
                        : kind == "bookmarks_html"
                            ? (extension == ".html" || extension == ".htm")
                            : extension == ".csv";
  if (!accepted) {
    Reject(callback_id, ErrorCode::kFileUnreadable);
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce(&CheckPickedFile, path, zip),
      base::BindOnce(&ImportPageHandler::OnPickedFileChecked,
                     weak_factory_.GetWeakPtr(), std::move(callback_id), kind,
                     path));
}

void ImportPageHandler::OnPickedFileChecked(base::Value callback_id,
                                            std::string kind,
                                            base::FilePath path,
                                            bool valid) {
  if (!valid) {
    Reject(callback_id, ErrorCode::kFileUnreadable);
    return;
  }
  // Each document keeps its most recent file of each kind. Retain the CSV
  // token while an import still holds it for conflict resolution or deletion.
  std::erase_if(picked_files_, [&](const auto& entry) {
    return entry.second.kind == kind && (!csv_ || entry.first != csv_->token);
  });
  const std::string token = base::Uuid::GenerateRandomV4().AsLowercaseString();
  auto [found, inserted] =
      picked_files_.try_emplace(token, PickedFile{kind, path, std::nullopt});
  CHECK(inserted);
  base::DictValue answer;
  answer.Set("cancelled", false);
  answer.Set("file", base::DictValue()
                         .Set("token", token)
                         .Set("kind", kind)
                         .Set("display_name", path.BaseName().AsUTF8Unsafe()));
  if (kind == "passwords_csv") {
    answer.Set("source", base::Value());
  } else {
    const bool zip = kind == "safari_zip";
    SourceProfile& profile = found->second.source.emplace();
    profile.importer_type = zip ? user_data_importer::TYPE_UNKNOWN
                                : user_data_importer::TYPE_BOOKMARKS_FILE;
    profile.importer_name = zip ? u"Safari export" : u"Bookmarks HTML";
    profile.profile = profile.importer_name;
    profile.source_path = std::move(path);
    profile.browser_id = zip ? "safari-zip" : "bookmarks-html";
    profile.profile_dir = zip ? "zip" : "html";
    profile.last_used = true;
    profile.services_supported =
        zip ? browser_import::kSafariZipItems : user_data_importer::FAVORITES;
    base::ListValue profiles;
    profiles.Append(ProfileValue(profile));
    answer.Set("source",
               base::DictValue()
                   .Set("id", base::StrCat({"file:", token}))
                   .Set("kind", kind)
                   .Set("browser_id", profile.browser_id)
                   .Set("name", base::UTF16ToUTF8(profile.importer_name))
                   .Set("is_default_browser", false)
                   .Set("running", false)
                   .Set("profiles", std::move(profiles))
                   .Set("last_imported_ms", base::Value())
                   .Set("full_disk_access", base::Value())
                   .Set("keychain_item", base::Value()));
  }
  ResolveJavascriptCallback(callback_id, answer);
}

void ImportPageHandler::StartCsv(base::Value callback_id,
                                 const base::DictValue& args,
                                 content::RenderFrameHost* frame) {
  const auto* token = args.FindString("file_token");
  const auto* target_id = args.FindString("target_profile_id");
  if (!token || !target_id) {
    Reject(callback_id, ErrorCode::kBadArguments);
    return;
  }
  auto file = picked_files_.find(*token);
  if (file == picked_files_.end() || file->second.kind != "passwords_csv") {
    Reject(callback_id, ErrorCode::kFileUnreadable);
    return;
  }
  const auto targets = ListTargets();
  const auto target = std::ranges::find(targets, *target_id, &TargetInfo::id);
  if (target == targets.end()) {
    Reject(callback_id, ErrorCode::kBadArguments);
    return;
  }
  if (!frame->ConsumeTransientUserActivation()) {
    Reject(callback_id, ErrorCode::kNeedsUserActivation);
    return;
  }
  if (csv_ && (csv_->deleting || csv_->lease)) {
    Reject(callback_id, ErrorCode::kBusy);
    return;
  }
  // Starting another CSV abandons the conflict choices from this document.
  csv_.reset();
  auto lease = ImportRunRegistry::Get().ReserveCsv();
  if (!lease) {
    Reject(callback_id, ErrorCode::kBusy);
    return;
  }
  csv_ =
      std::make_unique<CsvImport>(std::move(lease), *token, file->second.path);
  ProfileManager* manager =
      g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (target->current) {
    BeginCsv(std::move(callback_id), profile_);
  } else if (manager && manager->GetProfileByPath(target->path)) {
    BeginCsv(std::move(callback_id), manager->GetProfileByPath(target->path));
  } else if (!manager || !manager->LoadProfileByPath(
                             target->path, /*incognito=*/false,
                             base::BindOnce(&ImportPageHandler::BeginCsv,
                                            weak_factory_.GetWeakPtr(),
                                            callback_id.Clone()))) {
    csv_.reset();
    Reject(callback_id, ErrorCode::kInternal);
  }
}

void ImportPageHandler::BeginCsv(base::Value callback_id, Profile* target) {
  if (target && target->IsRegularProfile() && !target->IsOffTheRecord()) {
    csv_->profile_keep_alive = ScopedProfileKeepAlive::TryAcquire(
        target, ProfileKeepAliveOrigin::kMagicanImport);
  }
  const char* const policy =
      password_manager::prefs::kCredentialsEnableService;
  if (!csv_->profile_keep_alive ||
      (target->GetPrefs()->IsManagedPreference(policy) &&
       !target->GetPrefs()->GetBoolean(policy))) {
    csv_.reset();
    Reject(callback_id, ErrorCode::kNotAvailable);
    return;
  }
  auto store = ProfilePasswordStoreFactory::GetForProfile(
      target, ServiceAccessType::EXPLICIT_ACCESS);
  if (!store) {
    csv_.reset();
    Reject(callback_id, ErrorCode::kInternal);
    return;
  }
  csv_->presenter = std::make_unique<password_manager::SavedPasswordsPresenter>(
      AffiliationServiceFactory::GetForProfile(target), std::move(store),
      nullptr);
  csv_->importer =
      std::make_unique<password_manager::PasswordImporter>(*csv_->presenter);
  csv_->presenter->Init(base::BindOnce(&ImportPageHandler::ImportCsvFile,
                                       weak_factory_.GetWeakPtr(),
                                       std::move(callback_id)));
}

void ImportPageHandler::ImportCsvFile(base::Value callback_id) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce(&ReadCsvFileIdentity, csv_->path),
      base::BindOnce(
          [](base::WeakPtr<ImportPageHandler> self, base::Value callback_id,
             std::optional<CsvFileIdentity> identity) {
            if (!self) {
              return;
            }
            if (!identity) {
              self->csv_.reset();
              self->Reject(callback_id, ErrorCode::kFileUnreadable);
              return;
            }
            self->csv_->identity = identity;
            self->csv_->importer->Import(
                self->csv_->path,
                password_manager::PasswordForm::Store::kProfileStore,
                base::BindOnce(&ImportPageHandler::OnCsvResult, self,
                               std::move(callback_id), /*resolving=*/false));
          },
          weak_factory_.GetWeakPtr(), std::move(callback_id)));
}

void ImportPageHandler::OnCsvResult(
    base::Value callback_id,
    bool resolving,
    const password_manager::ImportResults& results) {
  using ImportResults = password_manager::ImportResults;
  browser_import::ProgressRow row;
  row.run_id = "csv";
  row.item = user_data_importer::PASSWORDS;
  base::ListValue conflicts;
  csv_->lease.RunAndReset();
  if (results.status == ImportResults::CONFLICTS) {
    row.state = browser_import::RowState::kNeedsChoice;
    for (const auto& entry : results.displayed_entries) {
      csv_->offered_conflicts.push_back(entry.id);
      conflicts.Append(base::DictValue()
                           .Set("id", entry.id)
                           .Set("site", entry.url)
                           .Set("username", entry.username));
    }
    csv_->choice_timeout.Start(FROM_HERE, base::Minutes(5),
                               base::BindOnce(
                                   [](base::WeakPtr<ImportPageHandler> self) {
                                     if (self) {
                                       self->csv_.reset();
                                     }
                                   },
                                   weak_factory_.GetWeakPtr()));
  } else {
    if (results.status == ImportResults::SUCCESS) {
      row.state = browser_import::RowState::kDone;
      if (results.number_imported > 0) {
        profile_->GetPrefs()->SetBoolean(importer::kBrowserImportCompletedPref,
                                         true);
      }
      row.counts.emplace();
      row.counts->imported = results.number_imported;
      row.counts->imported_includes_existing = true;
      row.counts->failed = results.displayed_entries.size();
      row.counts->read =
          results.number_imported + results.displayed_entries.size();
    } else {
      row.state = browser_import::RowState::kFailed;
      row.error = results.status == ImportResults::IO_ERROR
                      ? browser_import::ItemError::kSourceUnreadable
                      : browser_import::ItemError::kSourceMalformed;
    }
  }
  const bool deletable =
      results.status == ImportResults::SUCCESS &&
      results.displayed_entries.empty() && csv_->identity &&
      csv_->importer->IsState(password_manager::PasswordImporter::kFinished);
  base::DictValue answer;
  answer.Set("row", row.ToValue());
  answer.Set("deletable", deletable);
  if (!resolving) {
    answer.Set("import_id", csv_->id);
    answer.Set("conflicts", std::move(conflicts));
  }
  ResolveJavascriptCallback(callback_id, answer);
}

void ImportPageHandler::DeleteCsv(base::Value callback_id,
                                  const base::DictValue& args,
                                  content::RenderFrameHost* frame) {
  const auto* token = args.FindString("file_token");
  if (!token || !csv_ || csv_->token != *token || !csv_->importer ||
      !csv_->identity || csv_->deleting ||
      !csv_->importer->IsState(password_manager::PasswordImporter::kFinished)) {
    Reject(callback_id, ErrorCode::kFileUnreadable);
    return;
  }
  if (!frame->ConsumeTransientUserActivation()) {
    Reject(callback_id, ErrorCode::kNeedsUserActivation);
    return;
  }
  csv_->deleting = true;
  csv_->importer->DeleteFile(
      base::BindRepeating(
          [](CsvFileIdentity identity, const base::FilePath& path) {
            if (ReadCsvFileIdentity(path) != identity) {
              return false;
            }
            return unlink(path.value().c_str()) == 0;
          },
          *csv_->identity),
      base::BindOnce(&ImportPageHandler::OnCsvDeleted,
                     weak_factory_.GetWeakPtr(), std::move(callback_id)));
}

void ImportPageHandler::OnCsvDeleted(base::Value callback_id, bool deleted) {
  if (deleted) {
    picked_files_.erase(csv_->token);
    csv_.reset();
  } else {
    csv_->deleting = false;
  }
  ResolveJavascriptCallback(callback_id,
                            base::DictValue().Set("deleted", deleted));
}

// import_get_sources ----------------------------------------------------------

void ImportPageHandler::GetSources(base::Value callback_id) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&Discover),
      base::BindOnce(&ImportPageHandler::OnDiscovered,
                     weak_factory_.GetWeakPtr(), std::move(callback_id)));
}

void ImportPageHandler::OnDiscovered(base::Value callback_id,
                                     Discovery discovery) {
  discovered_ = std::move(discovery.profiles);
  default_browser_bundle_id_ = std::move(discovery.default_browser_bundle_id);
  safari_disk_access_ = std::move(discovery.safari_disk_access);
  ResolveJavascriptCallback(callback_id, SourcesValue());
}

base::DictValue ImportPageHandler::SourcesValue() const {
  const PrefService& prefs = *profile_->GetPrefs();
  base::ListValue sources;
  std::vector<std::string> browser_order;
  for (const SourceProfile& profile : discovered_) {
    if (std::ranges::find(browser_order, profile.browser_id) ==
        browser_order.end()) {
      browser_order.push_back(profile.browser_id);
    }
  }
  for (const std::string& browser_id : browser_order) {
    const importer::ChromiumBrowserInfo* browser =
        importer::FindChromiumBrowser(browser_id);
    if (!browser) {
      continue;
    }
    base::ListValue profiles;
    base::Time source_last_import;
    bool running = false;
    for (const SourceProfile& profile : discovered_) {
      if (profile.browser_id != browser_id) {
        continue;
      }
      running |= profile.source_running;
      std::optional<importer::ChromiumImportLedgerEntry> ledger =
          importer::ReadChromiumImportLedgerEntry(
              prefs, importer::MakeChromiumImportSourceKey(
                         profile.browser_id, profile.profile_dir));
      const base::Time last_import =
          ledger ? ledger->last_import : base::Time();
      source_last_import = std::max(source_last_import, last_import);
      profiles.Append(
          base::DictValue()
              .Set("id", browser_import::SourceProfileId(profile))
              .Set("name", base::UTF16ToUTF8(profile.profile))
              .Set("account_label", base::UTF16ToUTF8(profile.account_label))
              .Set("last_used", profile.last_used)
              .Set("last_imported_ms", browser_import::TimeToValue(last_import))
              .Set("items",
                   browser_import::ItemsToList(profile.services_supported)));
    }
    sources.Append(
        base::DictValue()
            .Set("id", SourceIdFor(browser_id))
            .Set("kind", "chromium")
            .Set("browser_id", browser_id)
            .Set("name", browser->display_name)
            .Set("is_default_browser",
                 !default_browser_bundle_id_.empty() &&
                     base::EqualsCaseInsensitiveASCII(
                         browser->bundle_id, default_browser_bundle_id_))
            .Set("running", running)
            .Set("profiles", std::move(profiles))
            .Set("last_imported_ms",
                 browser_import::TimeToValue(source_last_import))
            .Set("full_disk_access", base::Value())
            .Set("keychain_item", browser->keychain_service));
  }

  base::ListValue safari_profiles;
  for (const SourceProfile& profile : discovered_) {
    if (profile.browser_id == kSafariSource) {
      safari_profiles.Append(ProfileValue(profile));
    }
  }
  sources.Append(base::DictValue()
                     .Set("id", kSafariSource)
                     .Set("kind", kSafariSource)
                     .Set("browser_id", kSafariSource)
                     .Set("name", "Safari")
                     .Set("is_default_browser",
                          default_browser_bundle_id_ == "com.apple.Safari")
                     .Set("running", false)
                     .Set("profiles", std::move(safari_profiles))
                     .Set("last_imported_ms", base::Value())
                     .Set("full_disk_access", safari_disk_access_)
                     .Set("keychain_item", base::Value()));

  base::ListValue targets;
  for (const TargetInfo& target : ListTargets()) {
    targets.Append(base::DictValue()
                       .Set("id", target.id)
                       .Set("name", target.name)
                       .Set("current", target.current));
  }
  return base::DictValue()
      .Set("sources", std::move(sources))
      .Set("targets", std::move(targets));
}

std::vector<TargetInfo> ImportPageHandler::ListTargets() const {
  std::vector<TargetInfo> targets;
  const base::FilePath& current_path = profile_path_;
  ProfileManager* manager =
      g_browser_process ? g_browser_process->profile_manager() : nullptr;
  bool has_current = false;
  if (manager) {
    for (ProfileAttributesEntry* entry :
         manager->GetProfileAttributesStorage()
             .GetAllProfilesAttributesSortedForDisplay()) {
      const bool current = entry->GetPath() == current_path;
      // Hidden, locked and throwaway profiles are not import targets.
      if (!current && (entry->IsOmitted() || entry->IsSigninRequired() ||
                       entry->IsEphemeral())) {
        continue;
      }
      has_current |= current;
      targets.push_back({.id = entry->GetPath().BaseName().AsUTF8Unsafe(),
                         .name = base::UTF16ToUTF8(entry->GetName()),
                         .path = entry->GetPath(),
                         .current = current});
    }
  }
  if (!has_current) {
    TargetInfo current;
    current.id = current_path.BaseName().AsUTF8Unsafe();
    current.name = current.id;
    current.path = current_path;
    current.current = true;
    targets.insert(targets.begin(), std::move(current));
  }
  return targets;
}

std::vector<SourceProfile> ImportPageHandler::ProfilesOfSource(
    std::string_view source_id) const {
  std::vector<SourceProfile> profiles;
  if (source_id == kSafariSource) {
    for (const SourceProfile& profile : discovered_) {
      if (profile.browser_id == kSafariSource) {
        profiles.push_back(profile);
      }
    }
    return profiles;
  }
  if (base::StartsWith(source_id, "file:")) {
    const auto file = picked_files_.find(source_id.substr(5));
    if (file != picked_files_.end() && file->second.source) {
      profiles.push_back(*file->second.source);
    }
    return profiles;
  }
  if (!base::StartsWith(source_id, kChromiumSourcePrefix)) {
    return profiles;
  }
  const std::string_view browser_id =
      source_id.substr(std::string_view(kChromiumSourcePrefix).size());
  for (const SourceProfile& profile : discovered_) {
    if (profile.browser_id == browser_id) {
      profiles.push_back(profile);
    }
  }
  return profiles;
}

// import_scan_source ----------------------------------------------------------

void ImportPageHandler::ScanSource(const base::Value& callback_id,
                                   const base::DictValue& args) {
  const std::string* source_id = args.FindString("source_id");
  std::vector<SourceProfile> profiles =
      source_id ? ProfilesOfSource(*source_id) : std::vector<SourceProfile>();
  if (profiles.empty()) {
    Reject(callback_id, ErrorCode::kUnknownSource);
    return;
  }
  // The importer has no counting pass: every count is unknown and left out
  // (A.4), rather than guessed.
  base::ListValue result;
  for (const SourceProfile& profile : profiles) {
    result.Append(
        base::DictValue()
            .Set("profile_id", browser_import::SourceProfileId(profile))
            .Set("counts", base::DictValue()));
  }
  ResolveJavascriptCallback(callback_id,
                            base::DictValue()
                                .Set("source_id", *source_id)
                                .Set("profiles", std::move(result)));
}

// import_get_plan -------------------------------------------------------------

void ImportPageHandler::GetPlan(base::Value callback_id,
                                const base::DictValue& args) {
  const std::string* source_id = args.FindString("source_id");
  std::vector<SourceProfile> profiles =
      source_id ? ProfilesOfSource(*source_id) : std::vector<SourceProfile>();
  if (profiles.empty()) {
    Reject(callback_id, ErrorCode::kUnknownSource);
    return;
  }
  const std::vector<TargetInfo> targets = ListTargets();
  base::expected<ImportPlan, ErrorCode> plan = browser_import::BuildImportPlan(
      args, *source_id, profiles, targets,
      base::Uuid::GenerateRandomV4().AsLowercaseString());
  if (!plan.has_value()) {
    Reject(callback_id, plan.error());
    return;
  }
  const uint64_t request = ++plan_requests_;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&ReadPlanFacts, std::move(*plan)),
      base::BindOnce(&ImportPageHandler::OnPlanReady,
                     weak_factory_.GetWeakPtr(), std::move(callback_id),
                     request));
}

void ImportPageHandler::OnPlanReady(base::Value callback_id,
                                    uint64_t request,
                                    ImportPlan plan) {
  plan.passwords_sync_enabled = PasswordsSyncEnabledForImport(plan);
  base::DictValue value = plan.ToValue();
  // A newer plan replaces this page's plan; an older answer arriving late
  // does not.
  if (request > plan_applied_) {
    plan_applied_ = request;
    plan_ = std::move(plan);
  }
  ResolveJavascriptCallback(callback_id, value);
}

bool ImportPageHandler::PasswordsSyncEnabledForImport(
    const ImportPlan& plan) const {
  auto* manager = g_browser_process->profile_manager();
  return manager && std::ranges::any_of(plan.runs, [&](const auto& run) {
    if (!(run.items & user_data_importer::PASSWORDS) ||
        run.target_kind == TargetKind::kNew) {
      return false;
    }
    auto* target = manager->GetProfileByPath(run.target_path);
    // A saved opt-in also matters while the engine is offline or locked.
    // The imported passwords can sync when the profile reconnects.
    return target && target->GetPrefs()->GetBoolean(
                         syncer::prefs::kMagicanSyncPasswords);
  });
}

bool ImportPageHandler::IsPlanCurrent(const ImportPlan& plan) const {
  const std::vector<TargetInfo> targets = ListTargets();
  const auto sources = ProfilesOfSource(plan.source_id);
  for (const PlannedRun& run : plan.runs) {
    const bool source_found =
        std::ranges::any_of(sources, [&run](const SourceProfile& profile) {
          return profile.browser_id == run.source.browser_id &&
                 profile.profile_dir == run.source.profile_dir &&
                 profile.source_path == run.source.source_path;
        });
    if (!source_found) {
      return false;
    }
    if (run.target_kind == TargetKind::kNew) {
      continue;
    }
    const bool target_found =
        std::ranges::any_of(targets, [&run](const TargetInfo& target) {
          return target.path == run.target_path &&
                 target.current == (run.target_kind == TargetKind::kCurrent);
        });
    if (!target_found) {
      return false;
    }
  }
  return true;
}

// import_start ----------------------------------------------------------------

void ImportPageHandler::Start(const base::Value& callback_id,
                              const base::DictValue& args,
                              content::RenderFrameHost* frame) {
  const std::string* plan_id = args.FindString("plan_id");
  const std::string* choice_name = args.FindString("passwords");
  const std::optional<PasswordChoice> choice =
      choice_name ? browser_import::PasswordChoiceFromName(*choice_name)
                  : std::nullopt;
  if (!plan_id || !choice) {
    Reject(callback_id, ErrorCode::kBadArguments);
    return;
  }
  // The click on the plan or consent step: a real user gesture on this
  // page's top-level frame, spent here so it can start one import only.
  if (!frame->ConsumeTransientUserActivation()) {
    Reject(callback_id, ErrorCode::kNeedsUserActivation);
    return;
  }
  if (!plan_ || plan_->plan_id != *plan_id || !IsPlanCurrent(*plan_) ||
      plan_->passwords_sync_enabled !=
          PasswordsSyncEnabledForImport(*plan_) ||
      (plan_->source_id == kSafariSource &&
       browser_import::ReadSafariFullDiskAccess() != "granted")) {
    Reject(callback_id, ErrorCode::kPlanStale);
    return;
  }
  const bool imports_passwords = plan_->ImportsPasswords();
  if (imports_passwords ? *choice == PasswordChoice::kNone
                        : *choice != PasswordChoice::kNone) {
    Reject(callback_id, ErrorCode::kBadArguments);
    return;
  }
  ImportRunRegistry& registry = ImportRunRegistry::Get();
  if (registry.IsBusy()) {
    Reject(callback_id, ErrorCode::kBusy);
    return;
  }

  // "Continue" on the consent step, verified above as a click on this page:
  // the only place a password session's pass key is made. "Skip passwords"
  // makes none, so no keychain can be read.
  std::optional<ImportRun::ConsentKey> consent;
  if (*choice == PasswordChoice::kConsented) {
    consent.emplace(base::PassKey<ImportPageHandler>());
  }
  ImportPlan plan = std::move(*plan_);
  plan_.reset();
  ImportRun* run = registry.StartRun(std::make_unique<ImportRun>(
      std::move(plan), profile_, std::move(consent), &registry));
  // Answered before the first event, which comes from a later task.
  ResolveJavascriptCallback(callback_id, base::DictValue()
                                             .Set("import_id", run->import_id())
                                             .Set("rows", run->RowsValue()));
}

// import_cancel, import_get_session -------------------------------------------

void ImportPageHandler::CancelImport(const base::Value& callback_id,
                                     const base::DictValue& args) {
  const std::string* import_id = args.FindString("import_id");
  ImportRun* run = import_id ? OwnRun(import_id) : nullptr;
  if (!run || (!run->IsRunning() && !run->HasPendingConflicts())) {
    Reject(callback_id, ErrorCode::kUnknownImport);
    return;
  }
  run->Cancel();
  ResolveJavascriptCallback(callback_id, base::DictValue());
}

void ImportPageHandler::GetSession(const base::Value& callback_id) {
  ImportRun* run = OwnRun(nullptr);
  base::Value session;
  if (run && (run->IsRunning() || run->HasPendingConflicts())) {
    session = base::Value(run->Snapshot());
  }
  ResolveJavascriptCallback(
      callback_id, base::DictValue().Set("session", std::move(session)));
}

// import_resolve_password_conflicts -------------------------------------------

void ImportPageHandler::ResolveConflicts(const base::Value& callback_id,
                                         const base::DictValue& args,
                                         content::RenderFrameHost* frame) {
  const std::string* import_id = args.FindString("import_id");
  const std::string* run_id = args.FindString("run_id");
  const base::ListValue* selected = args.FindList("selected_ids");
  if (!import_id || !run_id || !selected) {
    Reject(callback_id, ErrorCode::kBadArguments);
    return;
  }
  std::vector<int> ids;
  for (const base::Value& id : *selected) {
    if (!id.is_int() || id.GetInt() < 0) {
      Reject(callback_id, ErrorCode::kBadArguments);
      return;
    }
    if (std::ranges::find(ids, id.GetInt()) == ids.end()) {
      ids.push_back(id.GetInt());
    }
  }
  if (!frame->ConsumeTransientUserActivation()) {
    Reject(callback_id, ErrorCode::kNeedsUserActivation);
    return;
  }
  if (*run_id == "csv") {
    if (!csv_ || csv_->id != *import_id || csv_->offered_conflicts.empty()) {
      Reject(callback_id, ErrorCode::kUnknownImport);
      return;
    }
    for (int id : ids) {
      if (std::ranges::find(csv_->offered_conflicts, id) ==
          csv_->offered_conflicts.end()) {
        Reject(callback_id, ErrorCode::kBadArguments);
        return;
      }
    }
    auto lease = ImportRunRegistry::Get().ReserveCsv();
    if (!lease) {
      Reject(callback_id, ErrorCode::kBusy);
      return;
    }
    csv_->lease = std::move(lease);
    csv_->offered_conflicts.clear();
    csv_->choice_timeout.Stop();
    csv_->importer->ContinueImport(
        ids, base::BindOnce(&ImportPageHandler::OnCsvResult,
                            weak_factory_.GetWeakPtr(), callback_id.Clone(),
                            /*resolving=*/true));
    return;
  }
  ImportRun* run = OwnRun(import_id);
  if (!run) {
    Reject(callback_id, ErrorCode::kUnknownImport);
    return;
  }
  std::optional<ImportRun::ResolveError> error = run->ResolveConflicts(
      *run_id, ids,
      base::BindOnce(&ImportPageHandler::OnConflictsResolved,
                     weak_factory_.GetWeakPtr(), callback_id.Clone()));
  if (error) {
    Reject(callback_id, *error == ImportRun::ResolveError::kBadIds
                            ? ErrorCode::kBadArguments
                            : ErrorCode::kUnknownImport);
  }
}

void ImportPageHandler::OnConflictsResolved(
    base::Value callback_id,
    std::optional<base::DictValue> row) {
  if (!row) {
    Reject(callback_id, ErrorCode::kInternal);
    return;
  }
  // `deletable` is for the passwords CSV run (slice 15); never here.
  ResolveJavascriptCallback(
      callback_id,
      base::DictValue().Set("row", std::move(*row)).Set("deletable", false));
}

// import_set_default_browser --------------------------------------------------

void ImportPageHandler::SetDefaultBrowser(const base::Value& callback_id,
                                          content::RenderFrameHost* frame) {
  if (!frame->ConsumeTransientUserActivation()) {
    Reject(callback_id, ErrorCode::kNeedsUserActivation);
    return;
  }
  // macOS asks the user to confirm.
  base::MakeRefCounted<shell_integration::DefaultBrowserWorker>()
      ->StartSetAsDefault(base::DoNothing());
  ResolveJavascriptCallback(callback_id, base::DictValue());
}

}  // namespace magican
