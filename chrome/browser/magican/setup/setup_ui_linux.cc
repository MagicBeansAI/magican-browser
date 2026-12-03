// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// The setup checklist on Linux (P7-linux L14,
// plans/work/out/design-C1impl-p7-linux.md §1 and C1's 4 Dec approval). The
// same page and message protocol as setup_ui_mac.mm, with Linux rows
// (setup_linux_rules.h): nothing here opens System Settings, relaunches the
// browser or offers the macOS runtime flows (Run and Connect stay macOS).

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/base_paths.h"
#include "base/check.h"
#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/path_service.h"
#include "base/task/thread_pool.h"
#include "base/values.h"
#include "chrome/browser/magican/os/linux/bus_name_linux.h"
#include "chrome/browser/magican/os/linux/login_item_linux.h"
#include "chrome/browser/magican/os/login_item_mutation.h"
#include "chrome/browser/magican/setup/setup_constants.h"
#include "chrome/browser/magican/setup/setup_linux_os.h"
#include "chrome/browser/magican/setup/setup_linux_rules.h"
#include "chrome/browser/magican/setup/setup_resources.h"
#include "chrome/browser/magican/setup/setup_shared.h"
#include "chrome/browser/magican/setup/setup_ui.h"
#include "chrome/browser/profiles/profile.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "content/public/common/url_constants.h"
#include "url/gurl.h"

namespace magican::setup {
namespace {

using Grant = os::PermissionGrant;

constexpr char kSecretServiceName[] = "org.freedesktop.secrets";

LinuxSetupOs& RegisteredOs() {
  static LinuxSetupOs adapters;
  return adapters;
}

bool IsExecutableFile(const base::FilePath& path) {
  int mode = 0;
  return base::PathExists(path) && !base::DirectoryExists(path) &&
         base::GetPosixFilePermissions(path, &mode) &&
         (mode & base::FILE_PERMISSION_EXECUTE_BY_USER) != 0;
}

std::string CredentialStoreStatus() {
  const os::BusNameState state = os::ProbeBusName(kSecretServiceName);
  return CredentialStoreWord(
      /*bus_known=*/state != os::BusNameState::kNoBus,
      /*owned=*/state == os::BusNameState::kOwned,
      /*activatable=*/state == os::BusNameState::kActivatable);
}

std::string CuaDriverStatus() {
  std::unique_ptr<base::Environment> environment = base::Environment::Create();
  const std::string path_env = environment->GetVar("PATH").value_or("");
  base::FilePath home;
  base::PathService::Get(base::DIR_HOME, &home);
  const std::vector<base::FilePath> directories =
      CuaDriverDirectories(home, path_env);
  return CuaDriverWord(directories, &IsExecutableFile);
}

std::string LoginItemStatus() {
  const os::OsResult<bool> enabled = os::BrowserLoginItem().Enabled();
  return LoginItemWord(enabled ? std::optional<bool>(*enabled) : std::nullopt);
}

// The start-at-login button: flips the autostart entry, on a MayBlock worker,
// and says what happened. Only ever reached by an explicit click.
std::string ToggleLoginItem() {
  const os::OsResult<bool> enabled = os::BrowserLoginItem().Enabled();
  if (!enabled) {
    return kLoginItemFailedMessage;
  }
  const bool turn_on = !*enabled;
  if (!os::BrowserLoginItemMutation().SetEnabled(turn_on)) {
    return kLoginItemFailedMessage;
  }
  return turn_on ? kLoginItemOnMessage : kLoginItemOffMessage;
}

// Reads every row on a MayBlock worker: the adapters may talk to the session
// bus or the display. No row prompts and none changes anything.
base::DictValue ReadLinuxStatus(LinuxSetupOs adapters) {
  base::DictValue result;
  for (const LinuxRow& row : LinuxRows()) {
    switch (row.source) {
      case LinuxRowSource::kPermission:
        result.Set(row.id, adapters.status
                               ? PermissionWord(adapters.status->Read(row.kind))
                               : std::string("unknown"));
        break;
      case LinuxRowSource::kCredentialStore:
        result.Set(row.id, CredentialStoreStatus());
        break;
      case LinuxRowSource::kCuaDriver:
        result.Set(row.id, CuaDriverStatus());
        break;
      case LinuxRowSource::kLoginItem:
        result.Set(row.id, LoginItemStatus());
        break;
    }
  }
  return result;
}

}  // namespace

void SetLinuxSetupOs(LinuxSetupOs adapters) {
  RegisteredOs() = adapters;
}

void RegisterLinuxSetupOs() {
  // MERGE POINT with wt/p7-linux-ax (L6, L8). That branch adds
  // os::LinuxPermissionStatus() (os/linux/permission_status_linux.h, in
  // //chrome/browser/magican/os/linux:linux) and
  // os::CreateLinuxPermissionRequest() (os/linux/permission_request_linux.h,
  // in //chrome/browser/magican/os:permission_request). The merge replaces
  // this body with exactly:
  //
  //   static const base::NoDestructor<std::unique_ptr<os::PermissionRequest>>
  //       request(os::CreateLinuxPermissionRequest());
  //   SetLinuxSetupOs({.status = &os::LinuxPermissionStatus(),
  //                    .request = request->get()});
  //
  // with those two headers included here, "base/no_destructor.h" added, and
  // "//chrome/browser/magican/os/linux:linux" added to :setup's Linux deps.
  // Nothing else in setup or startup changes.
}

SetupUI::SetupUI(content::WebUI* web_ui) : content::WebUIController(web_ui) {
  auto* profile = LocalProfile(web_ui->GetWebContents()->GetBrowserContext());
  if (!profile) {
    return;
  }
  AddSetupSource(profile, kSetupHost);

  if (kSetupJs.empty()) {
    return;
  }
  for (const auto& [message, action] : {
           std::pair{"status", Action::kStatus},
           std::pair{"openSettings", Action::kOpenSettings},
           std::pair{"probe", Action::kProbe},
           std::pair{"skip", Action::kSkip},
       }) {
    web_ui->RegisterMessageCallback(
        message,
        base::BindRepeating(&SetupUI::Handle, base::Unretained(this), action));
  }
  // No "relaunch" and no "openRuntimeFlow": no Linux row needs a restart, and
  // Run and Connect are macOS flows.
}

SetupUI::~SetupUI() = default;

void SetupUI::Handle(Action action, const base::ListValue& args) {
  auto* frame = SetupFrame(web_ui());
  auto* profile = LocalProfile(web_ui()->GetWebContents()->GetBrowserContext());
  if (!frame || !profile) {
    return;
  }
  if (busy_) {
    web_ui()->CallJavascriptFunctionUnsafe("magicanSetupBusy");
    return;
  }
  if (action == Action::kStatus && args.empty()) {
    message_.clear();
    ReadStatus();
    return;
  }
  const bool skip = action == Action::kSkip && args.empty();
  const LinuxRow* row = args.size() == 1 && args[0].is_string()
                            ? FindLinuxRow(args[0].GetString())
                            : nullptr;
  if (!skip && (!row || action == Action::kStatus)) {
    return;
  }
  // Every action is an explicit click on the checklist document. The
  // Accessibility row changes the whole desktop session, so nothing but a
  // click may reach it.
  if (!frame->ConsumeTransientUserActivation()) {
    message_ = "Click a checklist action to continue.";
    ReadStatus();
    return;
  }
  message_.clear();
  if (skip) {
    profile->GetPrefs()->ClearPref(kPendingPref);
    web_ui()->GetWebContents()->ClosePage();
    return;
  }
  CHECK(row);
  switch (action) {
    case Action::kOpenSettings:
      // There is no System Settings pane per app on Linux.
      message_ =
          "Linux keeps no per-app permission settings. Use the row's own "
          "button, or your desktop's settings.";
      ReadStatus();
      break;
    case Action::kProbe: {
      const LinuxSetupOs& adapters = RegisteredOs();
      if (row->source == LinuxRowSource::kLoginItem) {
        busy_ = true;
        if (!base::ThreadPool::PostTaskAndReplyWithResult(
                FROM_HERE,
                {base::MayBlock(),
                 base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
                base::BindOnce(&ToggleLoginItem),
                base::BindOnce(&SetupUI::FinishLoginItemToggle,
                               weak_factory_.GetWeakPtr()))) {
          message_ = kLoginItemFailedMessage;
          busy_ = false;
          ReadStatus();
        }
        break;
      }
      if (!row->request) {
        ReadStatus();
        break;
      }
      if (!adapters.request ||
          adapters.request->Availability() != os::OsAvailability::kSupported) {
        message_ = "This desktop session cannot be asked from here.";
        ReadStatus();
        break;
      }
      busy_ = true;
      // Replies on the UI sequence.
      adapters.request->Request(
          row->kind, base::BindOnce(&SetupUI::FinishRequest,
                                    weak_factory_.GetWeakPtr(),
                                    std::string(row->id)));
      break;
    }
    case Action::kSkip: {
      auto* prefs = profile->GetPrefs();
      auto rows = prefs->GetDict(kSkippedPref).Clone();
      if (rows.FindBool(row->id).value_or(false)) {
        rows.Remove(row->id);
      } else {
        rows.Set(row->id, true);
      }
      prefs->SetDict(kSkippedPref, std::move(rows));
      ReadStatus();
      break;
    }
    case Action::kRelaunch:
    case Action::kStatus:
      ReadStatus();
      break;
  }
}

void SetupUI::ReadStatus() {
  busy_ = true;
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&ReadLinuxStatus, RegisteredOs()),
          base::BindOnce(&SetupUI::Reply, weak_factory_.GetWeakPtr()))) {
    message_ = "The permission status check could not start.";
    Reply({});
  }
}

void SetupUI::FinishRequest(std::string row,
                            os::OsResult<os::PermissionGrant> grant) {
  const bool granted = grant == Grant::kGranted;
  if (row == kAccessibilityRowId) {
    message_ =
        granted ? kAccessibilityEnabledMessage : kAccessibilityFailedMessage;
  } else if (!granted) {
    message_ = "The request did not complete.";
  }
  ReadStatus();
}

void SetupUI::FinishLoginItemToggle(std::string message) {
  message_ = std::move(message);
  ReadStatus();
}

void SetupUI::Reply(base::DictValue status) {
  busy_ = false;
  auto* profile = LocalProfile(web_ui()->GetWebContents()->GetBrowserContext());
  if (!profile || !SetupFrame(web_ui())) {
    return;
  }
  base::DictValue notes;
  base::ListValue skipped;
  const auto& saved = profile->GetPrefs()->GetDict(kSkippedPref);
  for (const LinuxRow& row : LinuxRows()) {
    notes.Set(row.id, std::string(row.note));
    if (saved.FindBool(row.id).value_or(false)) {
      skipped.Append(row.id);
    }
  }
  web_ui()->CallJavascriptFunctionUnsafe(
      "magicanSetupStatus", base::DictValue()
                                .Set("permissions", std::move(status))
                                .Set("error", message_)
                                .Set("resumed", std::string())
                                .Set("skipped", std::move(skipped))
                                .Set("notes", std::move(notes)));
}

SetupUIConfig::SetupUIConfig()
    : content::DefaultWebUIConfig<SetupUI>(content::kChromeUIScheme,
                                           kSetupHost) {}

bool SetupUIConfig::IsWebUIEnabled(content::BrowserContext* context) {
  return LocalProfile(context) != nullptr;
}

}  // namespace magican::setup
