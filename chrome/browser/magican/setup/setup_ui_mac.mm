// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/setup/setup_ui.h"

#include <CoreGraphics/CoreGraphics.h>
#include <CoreServices/CoreServices.h>
#import <Foundation/Foundation.h>

#include <memory>
#include <string_view>
#include <utility>

#include "base/apple/scoped_cftyperef.h"
#include "base/check.h"
#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/no_destructor.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/thread_pool.h"
#include "base/uuid.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/magican/edge/edge_service.h"
#if defined(MAGICAN_SETUP_WITH_BAND3)
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/helpers/helper_permissions.h"
#endif
#include "chrome/browser/magican/os/input.h"
#include "chrome/browser/magican/os/permission_request.h"
#include "chrome/browser/magican/os/url_handler_mac.h"
#include "chrome/browser/magican/runtime/lifecycle_commands.h"
#include "chrome/browser/magican/runtime/lifecycle_message_handler.h"
#include "chrome/browser/magican/setup/setup_constants.h"
#include "chrome/browser/magican/setup/setup_resources.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/common/referrer.h"
#include "content/public/common/url_constants.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "ui/base/base_window.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/geometry/rect.h"
#include "url/gurl.h"
#include "url/url_constants.h"

namespace magican::setup {
namespace {

enum class Probe { kNone, kInputMonitoring, kMessages };

struct Row {
  std::string_view id;
  NSString* __unsafe_unretained pane;
  Probe probe = Probe::kNone;
  bool relaunch = false;
};

const Row kRows[] = {
    {"browser_accessibility", @"Privacy_Accessibility"},
    {"browser_screen_recording", @"Privacy_ScreenCapture", Probe::kNone, true},
    {"browser_input_monitoring", @"Privacy_ListenEvent",
     Probe::kInputMonitoring, true},
    {"browser_full_disk_access", @"Privacy_AllFiles", Probe::kNone, true},
    {"browser_automation_messages", @"Privacy_Automation", Probe::kMessages},
    {"browser_automation_reminders", @"Privacy_Automation"},
    {"helper_microphone", @"Privacy_Microphone"},
    {"helper_speech_recognition", @"Privacy_SpeechRecognition"},
    {"helper_accessibility", @"Privacy_Accessibility"},
    {"helper_screen_recording", @"Privacy_ScreenCapture", Probe::kNone, true},
    {"backend_screen_recording", @"Privacy_ScreenCapture"},
    {"backend_full_disk_access", @"Privacy_AllFiles"},
    {"backend_automation", @"Privacy_Automation"},
    {"backend_camera", @"Privacy_Camera"},
    {"cua_accessibility", @"Privacy_Accessibility"},
    {"cua_screen_recording", @"Privacy_ScreenCapture"},
};

const Row* FindRow(std::string_view id) {
  for (const auto& row : kRows) {
    if (id == row.id) {
      return &row;
    }
  }
  return nullptr;
}

Profile* LocalProfile(content::BrowserContext* context) {
  auto* profile = context ? Profile::FromBrowserContext(context) : nullptr;
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord()
             ? profile
             : nullptr;
}

std::string_view Resource(std::string_view path) {
  if (path.empty()) {
    return kSetupHtml;
  }
  if (path == "setup.js") {
    return kSetupJs;
  }
  if (path == "setup.css") {
    return kSetupCss;
  }
  return {};
}

using Grant = os::PermissionGrant;

std::string PermissionWord(const os::OsResult<Grant>& grant) {
  if (grant == Grant::kGranted) {
    return "granted";
  }
  if (grant == Grant::kMissing) {
    return "missing";
  }
  return "unknown";
}

CGEventRef IgnoreEvent(CGEventTapProxy, CGEventType, CGEventRef event, void*) {
  return event;
}

class SetupInput final : public os::Input {
 public:
  os::OsAvailability Availability() const override {
    return os::OsAvailability::kSupported;
  }

  os::OsResult<Grant> ReadMonitoring() const override {
    return CGPreflightListenEventAccess() ? Grant::kGranted : Grant::kMissing;
  }

  os::OsResult<Grant> ProbeMonitoring() const override {
    base::apple::ScopedCFTypeRef<CFMachPortRef> tap(CGEventTapCreate(
        kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionListenOnly,
        CGEventMaskBit(kCGEventFlagsChanged), &IgnoreEvent, nullptr));
    if (tap) {
      // Never attach a source or deliver keyboard events to the browser.
      CFMachPortInvalidate(tap.get());
    }
    return ReadMonitoring();
  }
};

class SetupPermissionRequest final : public os::PermissionRequest {
 public:
  os::OsAvailability Availability() const override {
    return os::OsAvailability::kSupported;
  }

  void Request(os::PermissionKind kind, Reply reply) override {
    if (kind != os::PermissionKind::kMessagesAutomation) {
      PermissionRequest::Request(kind, std::move(reply));
      return;
    }
    std::move(reply).Run(ProbeMessages());
  }

 private:
  static Grant ProbeMessages() {
    constexpr char kMessagesBundleId[] = "com.apple.iChat";
    AEAddressDesc target = {typeNull, nullptr};
    if (AECreateDesc(typeApplicationBundleID, kMessagesBundleId,
                     sizeof(kMessagesBundleId) - 1, &target) != noErr) {
      return Grant::kUnknown;
    }
    // Request permission for this one target. No Apple Event is sent and no
    // Messages data is read. macOS returns unknown here if Messages is closed.
    const OSStatus status = AEDeterminePermissionToAutomateTarget(
        &target, typeWildCard, typeWildCard, true);
    AEDisposeDesc(&target);
    if (status == noErr) {
      return Grant::kGranted;
    }
    if (status == errAEEventNotPermitted) {
      return Grant::kMissing;
    }
    return Grant::kUnknown;
  }
};

#if defined(MAGICAN_SETUP_WITH_BAND3)
std::string_view StatusWord(std::string_view value) {
  return value == "granted" || value == "missing" ? value : "unknown";
}
#endif

base::DictValue ReadBand3Status() {
#if defined(MAGICAN_SETUP_WITH_BAND3)
  @autoreleasepool {
    const auto statuses = credential::CreateMacTccStatus()->Read();
    auto result =
        base::DictValue()
            .Set("browser_accessibility", StatusWord(statuses.accessibility))
            .Set("browser_screen_recording",
                 StatusWord(statuses.screen_recording))
            .Set("browser_full_disk_access",
                 StatusWord(statuses.full_disk_access))
            .Set("browser_input_monitoring",
                 PermissionWord(SetupInput().ReadMonitoring()));
    const auto helper = magican::helpers::ReadHelperPermissions();
    for (const auto& [row, permission] : {
             std::pair{"helper_microphone", "microphone"},
             std::pair{"helper_speech_recognition", "speech_recognition"},
             std::pair{"helper_accessibility", "accessibility"},
             std::pair{"helper_screen_recording", "screen_recording"},
         }) {
      if (const auto* word = helper.FindString(permission)) {
        result.Set(row, StatusWord(*word));
      }
    }
    return result;
  }
#else
  return {};
#endif
}

std::string RunProbe(Probe probe) {
  if (probe == Probe::kInputMonitoring) {
    return PermissionWord(SetupInput().ProbeMonitoring());
  }
  if (probe == Probe::kMessages) {
    os::OsResult<Grant> result = Grant::kUnknown;
    // The Messages adapter completes inline on this existing MayBlock task.
    SetupPermissionRequest().Request(
        os::PermissionKind::kMessagesAutomation,
        base::BindOnce(
            [](os::OsResult<Grant>* result, os::OsResult<Grant> grant) {
              *result = std::move(grant);
            },
            &result));
    return PermissionWord(result);
  }
  return "unknown";
}

const std::string& BrowserRunId() {
  static const base::NoDestructor<std::string> run_id(
      base::Uuid::GenerateRandomV4().AsLowercaseString());
  return *run_id;
}

content::RenderFrameHost* SetupFrame(content::WebUI* web_ui) {
  auto* frame = web_ui->GetWebContents()->GetPrimaryMainFrame();
  return frame && frame->GetLastCommittedURL() == GURL(kSetupUrl) ? frame
                                                                  : nullptr;
}

// The checklist's primary main frame on kSetupUrl with any fragment, as
// the #runtime screen is.
content::RenderFrameHost* SetupDocumentFrame(content::WebUI* web_ui) {
  auto* frame = web_ui->GetWebContents()->GetPrimaryMainFrame();
  return frame && frame == web_ui->GetRenderFrameHost() &&
                 frame->GetLastCommittedURL().GetWithoutRef() == GURL(kSetupUrl)
             ? frame
             : nullptr;
}

// The three built-in resources on `host`, with the setup pages' CSP. The
// runtime pages read nothing over the network themselves: every read goes
// through the browser (connect-src 'none').
void AddSetupSource(Profile* profile, const char* host) {
  auto* source = content::WebUIDataSource::CreateAndAdd(profile, host);
  source->SetRequestFilter(
      base::BindRepeating(
          [](const std::string& path) { return !Resource(path).empty(); }),
      base::BindRepeating([](const std::string& path,
                             content::WebUIDataSource::GotDataCallback reply) {
        std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
            std::string(Resource(path))));
      }));
  // Svelte instantiates its compiled templates through innerHTML. Scripts
  // come from the three built-in resources on this dedicated WebUI origin.
  source->DisableTrustedTypesCSP();
  using Directive = network::mojom::CSPDirectiveName;
  source->OverrideContentSecurityPolicy(Directive::ScriptSrc,
                                        "script-src 'self';");
  source->OverrideContentSecurityPolicy(Directive::ConnectSrc,
                                        "connect-src 'none';");
  source->OverrideContentSecurityPolicy(Directive::FrameSrc,
                                        "frame-src 'none';");
}

// The Connect page's primary main frame, on its own URL.
content::RenderFrameHost* ConnectFrame(content::WebUI* web_ui) {
  auto* frame = web_ui->GetWebContents()->GetPrimaryMainFrame();
  return frame && frame == web_ui->GetRenderFrameHost() &&
                 frame->GetLastCommittedURL().GetWithoutRef() ==
                     GURL(kConnectSetupUrl)
             ? frame
             : nullptr;
}

// finish_setup's hand-off (LifecycleMessageHandler::OpenHandoff): the
// server's /setup in a normal tabbed window of the page's profile, never in
// the setup popup.
void OpenHandoffInTabs(content::WebContents* page, const GURL& url) {
  auto* profile = LocalProfile(page->GetBrowserContext());
  if (!profile) {
    return;
  }
  NavigateParams params(profile, url, ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  Navigate(&params);
}

}  // namespace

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
           std::pair{"relaunch", Action::kRelaunch},
           std::pair{"skip", Action::kSkip},
       }) {
    web_ui->RegisterMessageCallback(
        message,
        base::BindRepeating(&SetupUI::Handle, base::Unretained(this), action));
  }
  // The #runtime screen's two choices. The checklist itself invokes no
  // runtime command: each flow has its own page and allowlist (P4-setup-
  // split; C2 review I-1).
  web_ui->RegisterMessageCallback(
      "openRuntimeFlow", base::BindRepeating(&SetupUI::HandleOpenRuntimeFlow,
                                             base::Unretained(this)));
}

SetupUI::~SetupUI() = default;

void SetupUI::HandleOpenRuntimeFlow(const base::ListValue& args) {
  auto* frame = SetupDocumentFrame(web_ui());
  if (!frame || args.size() != 1 || !args[0].is_string()) {
    return;
  }
  const std::string& flow = args[0].GetString();
  const char* url = flow == "run"       ? kRunSetupUrl
                    : flow == "connect" ? kConnectSetupUrl
                                        : nullptr;
  if (!url || !frame->ConsumeTransientUserActivation()) {
    return;
  }
  web_ui()->GetWebContents()->GetController().LoadURL(
      GURL(url), content::Referrer(), ui::PAGE_TRANSITION_AUTO_TOPLEVEL,
      std::string());
}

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
  const Row* row = args.size() == 1 && args[0].is_string()
                       ? FindRow(args[0].GetString())
                       : nullptr;
  if (!skip && (!row || action == Action::kStatus)) {
    return;
  }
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
    case Action::kOpenSettings: {
      const GURL url(base::SysNSStringToUTF8(
          [@"x-apple.systempreferences:com.apple.preference.security?"
              stringByAppendingString:row->pane]));
      if (!os::BrowserUrlHandler().Open(url)) {
        message_ = "Could not open System Settings.";
      }
      if (row->probe == Probe::kMessages) {
        messages_status_ = "unknown";
      }
      ReadStatus();
      break;
    }
    case Action::kProbe:
      if (row->probe != Probe::kNone) {
        busy_ = true;
        if (!base::ThreadPool::PostTaskAndReplyWithResult(
                FROM_HERE,
                {base::MayBlock(),
                 base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
                base::BindOnce(&RunProbe, row->probe),
                base::BindOnce(&SetupUI::FinishProbe,
                               weak_factory_.GetWeakPtr(),
                               std::string(row->id)))) {
          message_ = "The permission check could not start.";
          Reply({});
        }
      } else {
        ReadStatus();
      }
      break;
    case Action::kRelaunch:
      if (row->relaunch) {
        busy_ = true;
        profile->GetPrefs()->SetDict(
            kPendingPref,
            base::DictValue().Set("row", row->id).Set("run", BrowserRunId()));
        profile->GetPrefs()->CommitPendingWrite(
            base::BindOnce(&SetupUI::Relaunch, weak_factory_.GetWeakPtr()));
      } else {
        ReadStatus();
      }
      break;
    case Action::kSkip: {
      auto* prefs = profile->GetPrefs();
      auto rows = prefs->GetDict(kSkippedPref).Clone();
      if (rows.FindBool(row->id).value_or(false)) {
        rows.Remove(row->id);
      } else {
        rows.Set(row->id, true);
        const auto* verifying = prefs->GetDict(kPendingPref).FindString("row");
        if (verifying && *verifying == row->id) {
          prefs->ClearPref(kPendingPref);
        }
      }
      prefs->SetDict(kSkippedPref, std::move(rows));
      ReadStatus();
      break;
    }
    case Action::kStatus:
      break;
  }
}

void SetupUI::ReadStatus() {
  busy_ = true;
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock()}, base::BindOnce(&ReadBand3Status),
          base::BindOnce(&SetupUI::Reply, weak_factory_.GetWeakPtr()))) {
    message_ = "The permission status check could not start.";
    Reply({});
  }
}

void SetupUI::FinishProbe(std::string row, std::string status) {
  if (row == "browser_automation_messages") {
    messages_status_ = status;
    if (status == "unknown") {
      message_ =
          "Could not verify Messages access. Keep Messages open and try again.";
    }
  }
  ReadStatus();
}

void SetupUI::Reply(base::DictValue status) {
  busy_ = false;
  auto* profile = LocalProfile(web_ui()->GetWebContents()->GetBrowserContext());
  if (!profile || !SetupFrame(web_ui())) {
    return;
  }
  status.Set("browser_automation_messages", messages_status_);
  auto* prefs = profile->GetPrefs();
  const auto& pending = prefs->GetDict(kPendingPref);
  const auto* row = pending.FindString("row");
  const auto* run = pending.FindString("run");
  std::string resumed;
  if (row && run && FindRow(*row) && *run != BrowserRunId()) {
    resumed = *row;
    if (const auto* word = status.FindString(resumed);
        word && *word == "granted") {
      prefs->ClearPref(kPendingPref);
    }
  }
  base::ListValue skipped;
  const auto& saved = prefs->GetDict(kSkippedPref);
  for (const auto& candidate : kRows) {
    if (saved.FindBool(candidate.id).value_or(false)) {
      skipped.Append(candidate.id);
    }
  }
  web_ui()->CallJavascriptFunctionUnsafe(
      "magicanSetupStatus", base::DictValue()
                                .Set("permissions", std::move(status))
                                .Set("error", message_)
                                .Set("resumed", std::move(resumed))
                                .Set("skipped", std::move(skipped)));
}

void SetupUI::Relaunch() {
  busy_ = false;
  if (SetupFrame(web_ui())) {
    chrome::AttemptRestart();
  }
}

SetupUIConfig::SetupUIConfig()
    : content::DefaultWebUIConfig<SetupUI>(content::kChromeUIScheme,
                                           kSetupHost) {}

bool SetupUIConfig::IsWebUIEnabled(content::BrowserContext* context) {
  return LocalProfile(context) != nullptr;
}

RuntimeSetupUI::RuntimeSetupUI(content::WebUI* web_ui, Flow flow)
    : content::WebUIController(web_ui) {
  auto* profile = LocalProfile(web_ui->GetWebContents()->GetBrowserContext());
  if (!profile) {
    return;
  }
  const bool run = flow == Flow::kRun;
  AddSetupSource(profile, run ? kRunSetupHost : kConnectSetupHost);
  if (kSetupJs.empty()) {
    return;
  }
  // Tauri `invoke` for the runtime lifecycle (P2-02 D1), this flow's
  // commands and placements only.
  if (run) {
    web_ui->AddMessageHandler(
        std::make_unique<runtime::LifecycleMessageHandler>(
            GURL(kRunSetupUrl), runtime::kRunPageCommands,
            runtime::kRunPlacements, &OpenHandoffInTabs));
  } else {
    web_ui->AddMessageHandler(
        std::make_unique<runtime::LifecycleMessageHandler>(
            GURL(kConnectSetupUrl), runtime::kConnectPageCommands,
            runtime::kConnectPlacements, &OpenHandoffInTabs));
    web_ui->RegisterMessageCallback(
        "edgeStatus", base::BindRepeating(&RuntimeSetupUI::HandleEdgeStatus,
                                          base::Unretained(this)));
    for (const auto& [message, action] : {
             std::pair{"edgeOpenDevices", EdgeAction::kOpenDevices},
             std::pair{"edgeConfirm", EdgeAction::kConfirm},
             std::pair{"edgeCancel", EdgeAction::kCancel},
             std::pair{"edgeHttps", EdgeAction::kHttps},
             std::pair{"edgePeer", EdgeAction::kPeer},
         }) {
      web_ui->RegisterMessageCallback(
          message, base::BindRepeating(&RuntimeSetupUI::HandleEdgeAction,
                                       base::Unretained(this), action));
    }
  }
}

RuntimeSetupUI::~RuntimeSetupUI() = default;

void RuntimeSetupUI::HandleEdgeStatus(const base::ListValue& args) {
  if (args.empty()) {
    SendEdgeStatus();
  }
}

void RuntimeSetupUI::SendEdgeStatus() {
  if (!ConnectFrame(web_ui())) {
    return;
  }
  auto* profile = LocalProfile(web_ui()->GetWebContents()->GetBrowserContext());
  if (profile) {
    // Origin, flags and a fixed message: no ticket, token or header value.
    web_ui()->CallJavascriptFunctionUnsafe("magicanEdgeStatus",
                                           edge::GetPublicEdgeStatus(*profile));
  }
}

void RuntimeSetupUI::HandleEdgeAction(EdgeAction action,
                                      const base::ListValue& args) {
  auto* frame = ConnectFrame(web_ui());
  if (!args.empty() || !frame || !frame->ConsumeTransientUserActivation()) {
    return;
  }
  auto* profile = LocalProfile(web_ui()->GetWebContents()->GetBrowserContext());
  edge::EdgeService* service =
      profile ? edge::GetEdgeSettingsService(*profile) : nullptr;
  if (!service) {
    SendEdgeStatus();
    return;
  }
  switch (action) {
    case EdgeAction::kOpenDevices:
      // The server's own Devices page, in a normal tab: the user signs in
      // there and opens the one-time magican://connect link, which the
      // browser routes to EdgeService (RouteEdgeEnrollmentFromPage). The
      // link never passes through this page.
      if (const GURL url = service->GetEnrollmentSettingsUrl();
          url.is_valid() && url.SchemeIs(url::kHttpsScheme)) {
        OpenHandoffInTabs(web_ui()->GetWebContents(), url);
      }
      break;
    case EdgeAction::kConfirm:
      service->ConfirmEnrollment();
      break;
    case EdgeAction::kCancel:
      service->CancelEnrollment();
      break;
    case EdgeAction::kHttps:
      service->SelectHttpsTransport();
      break;
    case EdgeAction::kPeer:
      service->SelectIrohTransport();
      break;
  }
  SendEdgeStatus();
}

RunSetupUI::RunSetupUI(content::WebUI* web_ui)
    : RuntimeSetupUI(web_ui, Flow::kRun) {}

ConnectSetupUI::ConnectSetupUI(content::WebUI* web_ui)
    : RuntimeSetupUI(web_ui, Flow::kConnect) {}

RunSetupUIConfig::RunSetupUIConfig()
    : content::DefaultWebUIConfig<RunSetupUI>(content::kChromeUIScheme,
                                              kRunSetupHost) {}

bool RunSetupUIConfig::IsWebUIEnabled(content::BrowserContext* context) {
  return LocalProfile(context) != nullptr;
}

ConnectSetupUIConfig::ConnectSetupUIConfig()
    : content::DefaultWebUIConfig<ConnectSetupUI>(content::kChromeUIScheme,
                                                  kConnectSetupHost) {}

bool ConnectSetupUIConfig::IsWebUIEnabled(content::BrowserContext* context) {
  return LocalProfile(context) != nullptr;
}

void ShowSetupWindow(Profile* profile) {
  if (!LocalProfile(profile)) {
    return;
  }
  auto* collection = ProfileBrowserCollection::GetForProfile(profile);
  bool found = false;
  collection->ForEach([&found](BrowserWindowInterface* window) {
    auto* tabs = window->GetTabStripModel();
    for (int index = 0; tabs && index < tabs->count(); ++index) {
      const auto* tab = tabs->GetWebContentsAt(index);
      if (tab->GetLastCommittedURL() == GURL(kSetupUrl) ||
          tab->GetVisibleURL() == GURL(kSetupUrl) ||
          tab->GetVisibleURL() == GURL(kSetupAlias)) {
        tabs->ActivateTabAt(index);
        window->GetWindow()->Show();
        window->GetWindow()->Activate();
        found = true;
        return false;
      }
    }
    return true;
  });
  if (found) {
    return;
  }
  BrowserWindowCreateParams params(BrowserWindowInterface::TYPE_POPUP, profile,
                                   /*from_user_gesture=*/true);
  params.initial_bounds = gfx::Rect(860, 760);
  auto* window = CreateBrowserWindow(std::move(params));
  NavigateParams navigate(window, GURL(kSetupUrl),
                          ui::PAGE_TRANSITION_AUTO_BOOKMARK);
  navigate.disposition = WindowOpenDisposition::kNewForegroundTab;
  navigate.window_action = NavigateParams::WindowAction::kShowWindow;
  Navigate(&navigate);
}

}  // namespace magican::setup
