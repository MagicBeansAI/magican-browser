// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/server_settings_document.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/self_deleting.h"
#include "base/memory/weak_ptr.h"
#include "base/unguessable_token.h"
#include "base/uuid.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/drop_lite/drop_lite_document.h"
#include "chrome/browser/magican/settings_ui/settings_ui_service.h"
#if BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/composer/linux_studio_pin.h"
#include "chrome/browser/magican/startup/linux_workspace_window_session.h"
#include "chrome/browser/magican/startup/vibedev_terminal_focus.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/weak_document_ptr.h"
#endif
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/magican/purposes/purpose_strip.h"
#include "chrome/browser/magican/startup/doors_document.h"
#include "chrome/browser/magican/startup/workspace_menu_document.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/magican/welcome/welcome_window.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_feed_first_url.h"
#include "content/public/browser/navigation_controller.h"
#include "ui/base/base_window.h"
#endif
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/magican_settings.mojom.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/document_service.h"
#include "content/public/browser/document_user_data.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "url/origin.h"

namespace magican::settings_ui {
namespace {

constexpr char kUnavailable[] =
    R"({"ok":false,"error":"Magican Settings is unavailable"})";
constexpr char kBadArguments[] =
    R"({"ok":false,"error":"Invalid Magican Settings arguments"})";

#if BUILDFLAG(IS_LINUX)
BrowserWindowInterface* LinuxPackagedTabWindow(content::RenderFrameHost& frame);

base::WeakPtr<BrowserWindowInterface> LinuxDocumentOwner(
    content::RenderFrameHost& frame) {
  auto* window = LinuxPackagedTabWindow(frame);
  return window ? window->GetWeakPtr() : base::WeakPtr<BrowserWindowInterface>();
}
#endif

class AdmittedSettingsDocument final
    : public content::DocumentUserData<AdmittedSettingsDocument> {
 public:
  SettingsSurface surface() const { return surface_; }
#if BUILDFLAG(IS_MAC)
  const auto& workspace_key() const { return workspace_key_; }
#elif BUILDFLAG(IS_LINUX)
  BrowserWindowInterface* linux_window() const { return linux_window_.get(); }
  const auto& workspace_key() const { return workspace_key_; }
#endif

 private:
  friend class content::DocumentUserData<AdmittedSettingsDocument>;
  AdmittedSettingsDocument(content::RenderFrameHost* frame,
                           SettingsSurface surface)
      : DocumentUserData(frame),
        surface_(surface)
#if BUILDFLAG(IS_MAC)
        ,
        workspace_key_(WorkspaceDocumentKey(*frame))
#elif BUILDFLAG(IS_LINUX)
        ,
        linux_window_(LinuxDocumentOwner(*frame)),
        workspace_key_(linux_window_
                           ? startup::LinuxWorkspaceWindowSession::CurrentKey(*linux_window_)
                           : std::nullopt)
#endif
  {
  }

  const SettingsSurface surface_;
#if BUILDFLAG(IS_LINUX)
  const base::WeakPtr<BrowserWindowInterface> linux_window_;
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  const std::optional<base::UnguessableToken> workspace_key_;
#endif
  DOCUMENT_USER_DATA_KEY_DECL();
};

DOCUMENT_USER_DATA_KEY_IMPL(AdmittedSettingsDocument);

#if BUILDFLAG(IS_MAC)
// The standalone /loom page (not the rail document, which carries
// `left-loom=1`) in a normal window. Checked after the workspace surfaces, so a
// workspace window keeps its own admission.
bool IsLoomHandoffPage(content::RenderFrameHost& frame) {
  const auto& url = frame.GetLastCommittedURL();
  return IsActiveRegularPrimaryFrame(frame) && frame.GetWebUI() &&
         chrome::IsPackagedMagicanUiUrl(url) && url.path() == "/loom" &&
         url.query() != "left-loom=1" && !url.has_username() &&
         !url.has_password() &&
         frame.GetLastCommittedOrigin().IsSameOriginWith(url);
}

bool IsOverviewPresentationFrame(content::RenderFrameHost& frame) {
  return IsActiveRegularPrimaryFrame(frame) && frame.GetWebUI() &&
         purposes::IsOwnedOverviewDocument(frame);
}
#endif

#if BUILDFLAG(IS_LINUX)
BrowserWindowInterface* LinuxPackagedTabWindow(content::RenderFrameHost& frame) {
  const auto& url = frame.GetLastCommittedURL();
  if (!frame.IsActive() || frame.IsErrorDocument() ||
      !frame.IsInPrimaryMainFrame() || frame.GetParentOrOuterDocument() ||
      !frame.GetWebUI() || !chrome::IsPackagedMagicanUiUrl(url) ||
      !frame.GetLastCommittedOrigin().IsSameOriginWith(url)) {
    return nullptr;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  if (!contents || contents->GetPrimaryMainFrame() != &frame ||
      !profile || !profile->IsRegularProfile() || profile->IsOffTheRecord() ||
      contents->GetController().GetPendingEntry()) {
    return nullptr;
  }
  auto* window = GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(contents);
  return window && window->GetProfile() == profile &&
                 window->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
                 !window->IsDeleteScheduled() && BrowserInitState::From(window)
             ? window
             : nullptr;
}

base::DictValue LinuxWorkspaceIdentity(content::RenderFrameHost& frame) {
  auto* window = LinuxPackagedTabWindow(frame);
  if (!window) {
    return base::DictValue().Set("ok", false);
  }
  const auto* init = BrowserInitState::From(window);
  const bool required = init->RequiresMagicanWorkspaceSession();
  const bool bound =
      startup::LinuxWorkspaceWindowSession::CurrentKey(*window).has_value();
  auto result =
      base::DictValue().Set("ok", true).Set("required", required).Set("bound", bound);
  if (bound) {
    const auto& binding = *init->magican_workspace();
    result.Set("principal", binding.principal)
        .Set("workspace", binding.workspace_id);
  }
  return result;
}

base::DictValue LinuxWorkspaceError(bool authority_changed) {
  return base::DictValue()
      .Set("ok", false)
      .Set("error_code", authority_changed ? "workspace_authority_changed"
                                          : "workspace_request_unavailable");
}
#endif

std::optional<SettingsSurface> GetDocumentSurface(
    content::RenderFrameHost& frame) {
#if BUILDFLAG(IS_MAC)
  const auto& url = frame.GetLastCommittedURL();
  if (chrome::IsPackagedWelcomeResumeUrl(url) &&
      IsActiveRegularPrimaryFrame(frame) && frame.GetWebUI() &&
      frame.GetLastCommittedOrigin().IsSameOriginWith(url)) {
    return SettingsSurface::kWelcomeResume;
  }
  if (url == GURL(startup::kTapeKeepSheetUrl)) {
    return startup::GetTapeKeepSheetChannel(frame)
               ? std::make_optional(SettingsSurface::kTapeKeepSheet)
               : std::nullopt;
  }
  if (chrome::IsPackagedMagicanUiUrl(url) && url.path() == "/workspace-menu") {
    return startup::GetWorkspaceMenu(frame)
               ? std::make_optional(SettingsSurface::kWorkspaceMenu)
               : std::nullopt;
  }
  if (IsOverviewPresentationFrame(frame) ||
      startup::DoorsOwnerForDocument(frame)) {
    return SettingsSurface::kWorkspaceIdentityOnly;
  }
  if (composer::IsLoomConversationHost(frame)) {
    return SettingsSurface::kLoomConversation;
  }
  if (composer::IsPanelSearchConversationHost(frame)) {
    return SettingsSurface::kPanelSearchConversation;
  }
  if (const auto surface = GetSettingsSurface(frame)) {
    return surface;
  }
  if (IsLoomHandoffPage(frame)) {
    return SettingsSurface::kLoomHandoff;
  }
  if (IsHostedWorkspaceProductFrame(frame)) {
    return SettingsSurface::kHostedWorkspaceProduct;
  }
  if (IsPackagedWorkspaceIdentityFrame(frame) ||
      (IsActiveRegularPrimaryFrame(frame) && frame.GetWebUI() &&
       chrome::IsPackagedMagicanUiUrl(url) &&
       frame.GetLastCommittedOrigin().IsSameOriginWith(url) &&
       (startup::WorkspaceHostedViewOwner(frame) ||
        composer::HostedComposerWindow(frame) ||
        composer::IsProfileComposerPanel(frame)))) {
    return SettingsSurface::kWorkspaceIdentityOnly;
  }
  return std::nullopt;
#else
#if BUILDFLAG(IS_LINUX)
  auto* window = LinuxPackagedTabWindow(frame);
  if (window && BrowserInitState::From(window)->RequiresMagicanWorkspaceSession()) {
    return SettingsSurface::kWorkspace;
  }
  if (startup::IsVibeDevTerminalDocument(frame)) {
    return SettingsSurface::kVibeDevTerminal;
  }
#endif
  // Packaged Home can follow login or setup in the same document. Only
  // the drop-only object is admitted here. Its commands still recheck
  // the current Home/Feed path. A dev page must commit Home or Feed.
  if (drop_lite::DropLiteDocument::IsCandidate(frame) ||
      (chrome::IsPackagedMagicanUiUrl(frame.GetLastCommittedURL()) &&
       drop_lite::DropLiteDocument::IsTrustedDocument(frame))) {
    return SettingsSurface::kDropLite;
  }
#if BUILDFLAG(IS_LINUX)
  if (window) {
    return SettingsSurface::kWorkspaceIdentityOnly;
  }
#endif
  return std::nullopt;
#endif
}

bool CanUseServerSettings(content::RenderFrameHost& frame) {
  const auto surface = GetDocumentSurface(frame);
  const auto* document =
      AdmittedSettingsDocument::GetForCurrentDocument(&frame);
  if (!surface || !document || document->surface() != *surface) {
    return false;
  }
#if BUILDFLAG(IS_MAC)
  if (*surface == SettingsSurface::kWorkspace) {
    return document->workspace_key() == WorkspaceDocumentKey(frame);
  }
#elif BUILDFLAG(IS_LINUX)
  if (*surface == SettingsSurface::kWorkspace) {
    auto* window = LinuxPackagedTabWindow(frame);
    return window && window == document->linux_window() &&
           document->workspace_key() ==
               startup::LinuxWorkspaceWindowSession::CurrentKey(*window);
  }
#endif
  return true;
}

class SettingsNavigationObserver final
    : public content::WebContentsObserver,
      public content::WebContentsUserData<SettingsNavigationObserver> {
 private:
  friend class content::WebContentsUserData<SettingsNavigationObserver>;
  explicit SettingsNavigationObserver(content::WebContents* contents)
      : WebContentsObserver(contents), WebContentsUserData(*contents) {}

  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    // A same-document path change cannot convert a normal web page into a
    // privileged Settings document.
    if (!navigation->HasCommitted() || navigation->IsErrorPage() ||
        !navigation->IsInPrimaryMainFrame() || navigation->IsSameDocument()) {
      return;
    }
    auto* frame = navigation->GetRenderFrameHost();
    const auto surface = frame ? GetDocumentSurface(*frame) : std::nullopt;
    if (surface && *surface != SettingsSurface::kThisMac &&
        !AdmittedSettingsDocument::GetForCurrentDocument(frame)) {
#if BUILDFLAG(IS_MAC)
      if (*surface == SettingsSurface::kHostedWorkspaceProduct) {
        AdmitHostedWorkspaceProductDocument(*frame);
      }
#endif
      AdmittedSettingsDocument::CreateForCurrentDocument(frame, *surface);
    }
  }

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(SettingsNavigationObserver);

#if BUILDFLAG(IS_MAC)
// A packaged Settings document can reach Voice through the app router. Use
// its commit-time stamp only for the wake inventory and recheck the live path.
bool CanReadWakeInventory(content::RenderFrameHost& frame) {
  if (!IsPackagedVoiceSettingsFrame(frame)) {
    return false;
  }
  const auto* document =
      AdmittedSettingsDocument::GetForCurrentDocument(&frame);
  return document &&
         (document->surface() == SettingsSurface::kServerSettings ||
          document->surface() == SettingsSurface::kVoiceSettings ||
          (document->surface() == SettingsSurface::kWorkspace &&
           CanUseServerSettings(frame)));
}
#endif

bool CanBindSettingsDocument(content::RenderFrameHost& frame) {
#if BUILDFLAG(IS_MAC)
  if (CanReadWakeInventory(frame)) {
    return true;
  }
#endif
  return CanUseServerSettings(frame);
}

bool CanInvokeSettingsCommand(content::RenderFrameHost& frame,
                              bool wake_inventory) {
  if (wake_inventory) {
#if BUILDFLAG(IS_MAC)
    return CanReadWakeInventory(frame);
#else
    return false;
#endif
  }
  return CanUseServerSettings(frame);
}

#if BUILDFLAG(IS_MAC)
bool CanUsePackagedSpendDocument(content::RenderFrameHost& frame) {
  const auto* document =
      AdmittedSettingsDocument::GetForCurrentDocument(&frame);
  if (!document || !IsPackagedWorkspaceIdentityFrame(frame)) {
    return false;
  }
  const auto current = GetDocumentSurface(frame);
  if (document->surface() == SettingsSurface::kWorkspace ||
      current == SettingsSurface::kWorkspace) {
    return CanUseServerSettings(frame);
  }
  // Personal uses one app document as it moves between Feed, Work and
  // Attention. The dispatcher rechecks the live route and verified profile.
  return document->surface() == SettingsSurface::kWorkspaceIdentityOnly ||
         document->surface() == SettingsSurface::kDropLite ||
         document->surface() == SettingsSurface::kServerSettings ||
         document->surface() == SettingsSurface::kLocalLogin;
}

bool ResumeWelcomeFromSetupSurface(content::RenderFrameHost& frame) {
  const GURL& url = frame.GetLastCommittedURL();
  if (!IsActiveRegularPrimaryFrame(frame) || !frame.GetWebUI() ||
      (!chrome::IsPackagedWelcomeResumeUrl(url) &&
       !(chrome::IsPackagedMagicanUiUrl(url) && chrome::IsMagicanFeedPath(url))) ||
      !frame.GetLastCommittedOrigin().IsSameOriginWith(url)) {
    return false;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* browser =
      GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(contents);
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      browser->IsDeleteScheduled() || !browser->GetWindow() ||
      !browser->GetWindow()->IsActive() || !browser->GetTabStripModel() ||
      browser->GetTabStripModel()->GetActiveWebContents() != contents ||
      !frame.ConsumeTransientUserActivation()) {
    return false;
  }
  return welcome::ResumePackagedWelcomeWindow(
      *Profile::FromBrowserContext(frame.GetBrowserContext()));
}

// A packaged app page in the window's active tab asks the native Left Loom rail
// to open on a conversation or room (the standalone /loom handing over to the
// rail). No gesture is required, because the page asks as it loads, so the
// request is limited to the active tab of an active normal window, never the
// rail itself, and the window decides whether it has a rail to show.
bool OpenLoomRoomFromPage(content::RenderFrameHost& frame,
                          const std::string& session,
                          const std::string& thread) {
  const GURL& url = frame.GetLastCommittedURL();
  if (!IsActiveRegularPrimaryFrame(frame) || !chrome::IsPackagedMagicanUiUrl(url) ||
      !frame.GetLastCommittedOrigin().IsSameOriginWith(url) ||
      (url.path() == "/loom" && url.query() == "left-loom=1")) {
    return false;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* browser =
      GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(contents);
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      browser->IsDeleteScheduled() || !browser->GetWindow() ||
      !browser->GetWindow()->IsActive() || !browser->GetTabStripModel() ||
      browser->GetTabStripModel()->GetActiveWebContents() != contents) {
    return false;
  }
  auto* window = BrowserWindow::FindBrowserWindowWithWebContents(contents);
  return window && window->OpenLoomRoom(session, thread);
}
#endif

class ServerSettingsDocument final
    : public content::DocumentService<chrome::mojom::MagicanSettings> {
 public:
  ServerSettingsDocument(
      content::RenderFrameHost& frame,
      mojo::PendingReceiver<chrome::mojom::MagicanSettings> receiver,
      base::SelfDeletingPassKey key)
      : DocumentService(frame, std::move(receiver), key) {}

 private:
  ~ServerSettingsDocument() override {
    weak_factory_.InvalidateWeakPtrs();
    if (drop_document_) {
      drop_document_->Disconnect();
    }
  }

  void Probe(ProbeCallback reply) override {
    if (!CanUseServerSettings(render_frame_host())) {
      FinishProbe(std::move(reply), false);
      return;
    }
#if BUILDFLAG(IS_MAC)
    const auto surface = GetDocumentSurface(render_frame_host());
    if (surface == SettingsSurface::kWorkspaceMenu ||
        surface == SettingsSurface::kTapeKeepSheet ||
        surface == SettingsSurface::kWelcomeResume ||
        surface == SettingsSurface::kLoomHandoff ||
        surface == SettingsSurface::kWorkspaceIdentityOnly ||
        surface == SettingsSurface::kHostedWorkspaceProduct ||
        surface == SettingsSurface::kVoiceSettings ||
        surface == SettingsSurface::kVibeDevTerminal) {
      FinishProbe(std::move(reply), true);
      return;
    }
    CheckServerSettingsOrigin(
        render_frame_host(),
        base::BindOnce(&ServerSettingsDocument::FinishProbe,
                       weak_factory_.GetWeakPtr(), std::move(reply)));
#else
    FinishProbe(std::move(reply), true);
#endif
  }

  void FinishProbe(ProbeCallback reply, bool allowed) {
    const bool settings = allowed && CanUseServerSettings(render_frame_host());
#if BUILDFLAG(IS_MAC)
    const bool wake_inventory = CanReadWakeInventory(render_frame_host());
    const auto surface = settings ? GetDocumentSurface(render_frame_host())
                                  : std::nullopt;
    const bool workspace_identity_only =
        surface == SettingsSurface::kWorkspaceIdentityOnly ||
        surface == SettingsSurface::kVoiceSettings;
    const bool panel_search =
        surface == SettingsSurface::kPanelSearchConversation;
    const bool hosted_workspace_product =
        surface == SettingsSurface::kHostedWorkspaceProduct;
#else
    const bool wake_inventory = false;
    const bool workspace_identity_only = false;
    const bool panel_search = false;
    const bool hosted_workspace_product = false;
#endif
    settings_admitted_ |= settings;
    wake_inventory_admitted_ |= wake_inventory;
    std::move(reply).Run(settings, wake_inventory, workspace_identity_only,
                         panel_search, hosted_workspace_product);
  }

#if BUILDFLAG(IS_MAC)
  struct TapeSheetClaim {
    std::string ticket;
    std::string task;
    std::string execution;
    base::ScopedClosureRunner slot;
    SettingsReply closed;
    base::WeakPtr<BrowserWindowInterface> owner;
    bool presented = false;
  };

  void ReleaseTapeSheet() {
    auto claim = std::exchange(tape_sheet_, std::nullopt);
    if (!claim) {
      return;
    }
    claim->slot.RunAndReset();
    if (claim->closed) {
      std::move(claim->closed).Run(base::DictValue().Set("ok", true));
    }
  }

  bool IsTapeSheetSource() {
    auto& frame = render_frame_host();
    const GURL& url = frame.GetLastCommittedURL();
    return IsActiveRegularPrimaryFrame(frame) && frame.GetWebUI() &&
           chrome::IsPackagedMagicanUiUrl(url) &&
           frame.GetLastCommittedOrigin().IsSameOriginWith(url) &&
           (url.path() == "/work" || url.path() == "/work/" ||
            url.path() == "/chat" || url.path() == "/chat/");
  }

  void RunTapeSheetCommand(std::string_view command,
                           const base::DictValue& args,
                           SettingsReply reply) {
    const auto* ticket = args.FindString("ticket");
    const auto* task = args.FindString("task");
    const auto* execution = args.FindString("execution");
    if (args.size() != 3 || !ticket || ticket->size() != 36 ||
        !base::Uuid::ParseLowercase(*ticket).is_valid() || !task ||
        task->empty() || task->size() > 512 || !execution ||
        execution->empty() || execution->size() > 512) {
      std::move(reply).Run(SettingsUiError("Invalid Tape sheet identity"));
      return;
    }

    if (command != "beginTapeSheet") {
      if (!tape_sheet_ || *ticket != tape_sheet_->ticket ||
          *task != tape_sheet_->task || *execution != tape_sheet_->execution) {
        std::move(reply).Run(SettingsUiError("The Tape sheet is closed"));
      } else if (command == "presentTapeSheet") {
        auto* contents =
            content::WebContents::FromRenderFrameHost(&render_frame_host());
        auto owner = tape_sheet_->owner;
        auto* window =
            contents && owner && !owner->IsDeleteScheduled() &&
                    GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(
                        contents) == owner.get() &&
                    owner->GetWindow() && owner->GetWindow()->IsActive() &&
                    IsTapeSheetSource() &&
                    !contents->GetController().GetPendingEntry()
                ? BrowserWindow::FindBrowserWindowWithWebContents(contents)
                : nullptr;
        const std::string channel = base::UnguessableToken::Create().ToString();
        if (tape_sheet_->presented || !window ||
            !window->ShowMagicanTapeSheet(*contents, channel)) {
          std::move(reply).Run(SettingsUiError("The Tape sheet cannot open"));
          return;
        }
        tape_sheet_->presented = true;
        std::move(reply).Run(
            base::DictValue().Set("ok", true).Set("channel", channel));
      } else if (command == "endTapeSheet") {
        ReleaseTapeSheet();
        std::move(reply).Run(base::DictValue().Set("ok", true));
      } else if (tape_sheet_->closed) {
        std::move(reply).Run(
            SettingsUiError("Tape sheet observer already set"));
      } else {
        tape_sheet_->closed = std::move(reply);
      }
      return;
    }

    auto& frame = render_frame_host();
    if (tape_sheet_ || !IsTapeSheetSource()) {
      std::move(reply).Run(SettingsUiError("Tape sheet is unavailable"));
      return;
    }

    auto* contents = content::WebContents::FromRenderFrameHost(&frame);
    auto* browser =
        GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(contents);
    if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
        browser->IsDeleteScheduled() || !browser->GetWindow() ||
        !browser->GetWindow()->IsActive() ||
        contents->GetController().GetPendingEntry() ||
        !frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(SettingsUiError("Open Keep from the active Tape"));
      return;
    }

    auto* window = BrowserWindow::FindBrowserWindowWithWebContents(contents);
    auto slot =
        window ? window->AcquireMagicanTapeSheet(
                     *contents,
                     base::BindOnce(&ServerSettingsDocument::ReleaseTapeSheet,
                                    weak_factory_.GetWeakPtr()))
               : base::OnceClosure();
    if (!slot) {
      std::move(reply).Run(
          SettingsUiError("Close the other sheet to open Keep"));
      return;
    }

    tape_sheet_.emplace(TapeSheetClaim{
        .ticket = *ticket,
        .task = *task,
        .execution = *execution,
        .slot = base::ScopedClosureRunner(std::move(slot)),
        .closed = {},
        .owner = browser->GetWeakPtr(),
    });
    std::move(reply).Run(base::DictValue().Set("ok", true));
  }
#endif

  void Invoke(const std::string& command,
              const std::string& arguments_json,
              InvokeCallback reply) override {
    // The wake-inventory admission class also covers the managed install and
    // uninstall verbs: one voice-only document gate for the whole wake model.
    const bool wake_inventory =
        command == "getWakeModelInventory" || command == "installWakeModel" ||
        command == "uninstallWakeModel";
    const bool admitted = settings_admitted_ ||
                          (wake_inventory && wake_inventory_admitted_);
    bool can_invoke =
        CanInvokeSettingsCommand(render_frame_host(), wake_inventory);
#if BUILDFLAG(IS_MAC)
    if (IsPairedProductFrame(render_frame_host()) &&
        command != "workspaceIdentity" &&
        command != "workspacePairedProductStatus" &&
        command != "workspacePairedProductRead" &&
        command != "workspacePairedProductCreateChat" &&
        command != "workspacePairedProductPickAttachment" &&
        command != "workspacePairedProductSend" &&
        command != "workspacePairedProductEvents") {
      std::move(reply).Run(kUnavailable);
      return;
    }
    const bool confirm_spend = command == "confirmWorkspaceSpend";
    if (confirm_spend) {
      can_invoke = CanUsePackagedSpendDocument(render_frame_host());
    }
    // The same document can release its exact existing claim after a
    // same-document route change. This never admits a new claim.
    can_invoke |= tape_sheet_.has_value() && command == "endTapeSheet";
#endif
    if (!admitted || !can_invoke) {
      std::move(reply).Run(kUnavailable);
      return;
    }
    if (command.size() > 64 ||
        arguments_json.size() > credential::kMaxRequestFrameBytes) {
      std::move(reply).Run(kBadArguments);
      return;
    }
    auto args =
        base::JSONReader::ReadDict(arguments_json, base::JSON_PARSE_RFC);
    if (!args) {
      std::move(reply).Run(kBadArguments);
      return;
    }
#if BUILDFLAG(IS_MAC)
    if (confirm_spend) {
      RunSettingsUiCommand(
          render_frame_host(), command, std::move(*args),
          base::BindOnce(&ServerSettingsDocument::ReplyToSpend,
                         weak_factory_.GetWeakPtr(), std::move(reply)));
      return;
    }
#endif
    auto finish = base::BindOnce(&ServerSettingsDocument::Reply,
                                 weak_factory_.GetWeakPtr(), wake_inventory,
                                 std::move(reply));
#if BUILDFLAG(IS_MAC)
    if (wake_inventory) {
      RunSettingsUiCommand(render_frame_host(), command, std::move(*args),
                           std::move(finish));
      return;
    }
    const auto source = GetDocumentSurface(render_frame_host());
    if (source == SettingsSurface::kTapeKeepSheet) {
      const auto* channel =
          startup::GetTapeKeepSheetChannel(render_frame_host());
      if (command == "attachTapeKeepSheet" && args->empty() && channel) {
        std::move(finish).Run(
            base::DictValue().Set("ok", true).Set("channel", *channel));
      } else if (command == "workspaceIdentity" && args->empty() && channel) {
        std::move(finish).Run(base::DictValue()
                                  .Set("ok", true)
                                  .Set("required", true)
                                  .Set("bound", false)
                                  .Set("nativeView", "tape-keep-sheet"));
      } else {
        std::move(finish).Run(
            SettingsUiError("Only the Tape sheet is available"));
      }
      return;
    }
    if (source == SettingsSurface::kHostedWorkspaceProduct) {
      RunHostedWorkspaceProductCommand(render_frame_host(), command, *args,
                                       std::move(finish));
      return;
    }
    if (command == "beginTapeSheet" || command == "presentTapeSheet" ||
        command == "waitForTapeSheetClose" || command == "endTapeSheet") {
      RunTapeSheetCommand(command, *args, std::move(finish));
      return;
    }
    if (command == "workspaceIdentity" && args->empty()) {
      auto& frame = render_frame_host();
      const char* native_view = nullptr;
      if (source == SettingsSurface::kWorkspaceMenu) {
        native_view = "workspace-menu";
      } else if (IsOverviewPresentationFrame(frame)) {
        native_view = "tab-overview";
      }
      if (native_view) {
        // These native views render without either window credentials or
        // shared Personal credentials.
        std::move(finish).Run(base::DictValue()
                                  .Set("ok", true)
                                  .Set("required", true)
                                  .Set("bound", false)
                                  .Set("nativeView", native_view));
      } else {
        std::move(finish).Run(ReadPackagedWorkspaceIdentity(frame));
      }
      return;
    }
    if (command == "workspacePairedProductAvailable" ||
        command == "workspacePairedProductOpen" ||
        command == "workspacePairedProductStatus" ||
        command == "workspacePairedProductRead" ||
        command == "workspacePairedProductCreateChat" ||
        command == "workspacePairedProductPickAttachment" ||
        command == "workspacePairedProductSend" ||
        command == "workspacePairedProductEvents") {
      RunPairedProductWindowCommand(render_frame_host(), command, *args,
                                    std::move(finish));
      return;
    }
    if (source == SettingsSurface::kWorkspaceIdentityOnly ||
        source == SettingsSurface::kVoiceSettings) {
      std::move(finish).Run(
          SettingsUiError("Only workspace identity is available"));
      return;
    }
    if (source == SettingsSurface::kLoomHandoff &&
        command != "openLoomRoom") {
      std::move(finish).Run(base::DictValue().Set("ok", false));
      return;
    }
    if (command == "focusBar") {
      // The optional text is a lane hint, never a draft or a destination.
      const auto* lane = args->FindString("lane");
      const bool valid =
          args->empty() ||
          (args->size() == 1 && lane && lane->size() <= 800);
      // The packaged app is one document: this settings host binding
      // installed on /home or /feed survives the same-document move to
      // /chat, where the host route's feed admission refuses. Fall back to
      // the page admission for the chat family (AU1.shell.F7).
      auto& frame = render_frame_host();
      const bool chat_path =
          chrome::IsMagicanFloorFocusPath(frame.GetLastCommittedURL()) &&
          !chrome::IsMagicanFeedPath(frame.GetLastCommittedURL());
      const bool focused =
          valid && (composer::FocusComposerBarFromHost(frame) ||
                    (chat_path && composer::FocusComposerBarFromPage(frame)));
      std::move(finish).Run(base::DictValue().Set("ok", focused));
      return;
    }
    if (source == SettingsSurface::kLoomConversation ||
        source == SettingsSurface::kPanelSearchConversation) {
      const std::string_view allowed_command =
          source == SettingsSurface::kLoomConversation
              ? "loomSelectConversation"
              : "searchSelectConversation";
      const auto* kind = args->FindString("kind");
      const auto* id = args->FindString("id");
      if (command != allowed_command || !kind || !id ||
          args->size() != 2) {
        std::move(finish).Run(base::DictValue().Set("ok", false));
        return;
      }
      composer::SelectHostedConversation(
          render_frame_host(), *kind, *id,
          base::BindOnce(
              [](SettingsReply reply, bool accepted) {
                std::move(reply).Run(base::DictValue().Set("ok", accepted));
              },
              std::move(finish)));
      return;
    }
    if (command == "openSetupWindow") {
      const bool opened = args->empty() &&
                          ResumeWelcomeFromSetupSurface(render_frame_host());
      std::move(finish).Run(base::DictValue().Set("ok", opened));
      return;
    }
    if (source == SettingsSurface::kWelcomeResume) {
      std::move(finish).Run(base::DictValue().Set("ok", false));
      return;
    }
    if (command == "openLoomRoom") {
      const auto* session = args->FindString("session");
      const auto* thread = args->FindString("thread");
      const bool shaped = args->size() == (session ? 1u : 0u) + (thread ? 1u : 0u);
      const bool opened =
          shaped && OpenLoomRoomFromPage(render_frame_host(),
                                         session ? *session : std::string(),
                                         thread ? *thread : std::string());
      std::move(finish).Run(base::DictValue().Set("ok", opened));
      return;
    }
    if (command == "feedOpenComposerMode") {
      const auto* mode = args->FindString("mode");
      using Mode = magican::mojom::ComposerMode;
      const std::optional<Mode> parsed =
          !mode ? std::nullopt
          : *mode == "go"    ? std::optional<Mode>(Mode::kGo)
          : *mode == "do"    ? std::optional<Mode>(Mode::kDo)
          : *mode == "teach" ? std::optional<Mode>(Mode::kTeach)
                             : std::nullopt;
      if (!parsed || args->size() != 1) {
        std::move(finish).Run(base::DictValue().Set("ok", false));
        return;
      }
      composer::RequestComposerMode(
          render_frame_host(), *parsed,
          base::BindOnce(
              [](SettingsReply reply, bool accepted) {
                std::move(reply).Run(base::DictValue().Set("ok", accepted));
              },
              std::move(finish)));
      return;
    }
    if (command == "feedComposeRequest") {
      if (!args->empty()) {
        std::move(finish).Run(base::DictValue().Set("ok", false));
        return;
      }
      composer::OpenFeedQuickStart(
          render_frame_host(), "do", /*blank=*/true,
          base::BindOnce(
              [](SettingsReply reply, bool accepted) {
                std::move(reply).Run(base::DictValue().Set("ok", accepted));
              },
              std::move(finish)));
      return;
    }
    if (command == "feedReplyConversation" || command == "feedQuickStart" ||
        command == "feedOpenDraft") {
      const bool starter = command == "feedQuickStart";
      const bool draft = command == "feedOpenDraft";
      const auto* value =
          args->FindString(draft ? "text" : starter ? "mode" : "sessionId");
      const auto* draft_mode = draft ? args->FindString("mode") : nullptr;
      if (!value || args->size() != (draft && draft_mode ? 2u : 1u) ||
          (draft_mode && *draft_mode != "do" && *draft_mode != "teach")) {
        std::move(finish).Run(base::DictValue().Set("ok", false));
        return;
      }
      auto complete = base::BindOnce(
          [](SettingsReply reply, bool accepted) {
            std::move(reply).Run(base::DictValue().Set("ok", accepted));
          },
          std::move(finish));
      if (draft) {
        composer::OpenFeedDraft(render_frame_host(), *value,
                                draft_mode ? *draft_mode : "do",
                                std::move(complete));
      } else if (starter) {
        composer::OpenFeedQuickStart(render_frame_host(), *value,
                                     /*blank=*/false, std::move(complete));
      } else {
        composer::ReplyToFeedConversation(render_frame_host(), *value,
                                          std::move(complete));
      }
      return;
    }
#endif
#if BUILDFLAG(IS_LINUX)
    if (command == "openLinuxWorkspaceWindow") {
      OpenLinuxWorkspaceWindow(*args, std::move(finish));
      return;
    }
    if (command == "workspaceIdentity" && args->empty()) {
      std::move(finish).Run(LinuxWorkspaceIdentity(render_frame_host()));
      return;
    }
    const auto linux_surface = GetDocumentSurface(render_frame_host());
    if (command == "readVibeDevPreviewFrame" &&
        (linux_surface == SettingsSurface::kWorkspace ||
         linux_surface == SettingsSurface::kVibeDevTerminal)) {
      const auto* project = args->FindString("project");
      if (!project || args->size() != 1) {
        std::move(finish).Run(base::DictValue().Set("ok", false));
        return;
      }
      composer::ReadLinuxStudioPreview(render_frame_host(), *project,
                                       std::move(finish));
      return;
    }
    if (linux_surface == SettingsSurface::kWorkspace) {
      ReadLinuxWorkspace(command, *args, std::move(finish));
      return;
    }
    if (linux_surface == SettingsSurface::kVibeDevTerminal) {
      const auto focused = args->FindBool("focused");
      const bool accepted = command == "vibeTerminalFocus" &&
                            args->size() == 1 && focused.has_value() &&
                            startup::ReportVibeDevTerminalFocus(
                                render_frame_host(), *focused);
      std::move(finish).Run(base::DictValue().Set("ok", accepted));
      return;
    }
#endif
    if (GetDocumentSurface(render_frame_host()) == SettingsSurface::kDropLite) {
      if (!drop_lite::DropLiteDocument::IsCandidate(render_frame_host())) {
        std::move(finish).Run(
            base::DictValue()
                .Set("ok", false)
                .Set("error", "Lite is unavailable for this action"));
        return;
      }
      auto* drop = drop_lite::DropLiteDocument::GetOrCreateForCurrentDocument(
          &render_frame_host());
      drop_document_ = drop->GetWeakPtr();
      drop->Invoke(command, *args, std::move(finish));
      return;
    }
#if BUILDFLAG(IS_MAC)
    if (const auto* menu = startup::GetWorkspaceMenu(render_frame_host())) {
      // Dispatch can close the bubble and destroy the registered callback.
      auto invoke = *menu;
      invoke.Run(render_frame_host(), command, std::move(*args),
                 std::move(finish));
      return;
    }
    RunSettingsUiCommand(render_frame_host(), command, std::move(*args),
                         std::move(finish));
#else
    std::move(finish).Run(
        base::DictValue().Set("ok", false).Set("error", "Lite is unavailable"));
#endif
  }

#if BUILDFLAG(IS_LINUX)
  void OpenLinuxWorkspaceWindow(const base::DictValue& args,
                                SettingsReply reply) {
    auto& frame = render_frame_host();
    auto* source = LinuxPackagedTabWindow(frame);
    auto* contents = content::WebContents::FromRenderFrameHost(&frame);
    const auto& address = frame.GetLastCommittedURL();
    const auto* workspace = args.FindString("workspace");
    const auto* sign_in_set = args.FindString("signInSet");
    const auto* generation = args.FindString("generation");
    if (!source || !source->IsActive() || !contents ||
        !source->GetTabStripModel() ||
        source->GetTabStripModel()->GetActiveWebContents() != contents ||
        address.path() != "/settings" || args.size() != 3 || !workspace ||
        !sign_in_set || !generation ||
        !frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(LinuxWorkspaceError(/*authority_changed=*/false));
      return;
    }
    startup::LinuxWorkspaceWindowSession::OpenDedicatedWindow(
        *source, *workspace, *sign_in_set, *generation,
        base::BindRepeating(
            [](content::WeakDocumentPtr document,
               base::WeakPtr<BrowserWindowInterface> source,
               const GURL& address) {
              auto* frame = document.AsRenderFrameHostIfValid();
              if (!source || !frame ||
                  frame->GetLastCommittedURL() != address ||
                  LinuxPackagedTabWindow(*frame) != source.get() ||
                  !source->GetTabStripModel()) {
                return false;
              }
              return source->GetTabStripModel()->GetActiveWebContents() ==
                     content::WebContents::FromRenderFrameHost(frame);
            },
            frame.GetWeakDocumentPtr(), source->GetWeakPtr(), address),
        base::BindOnce(
            [](SettingsReply reply, bool opened) {
              std::move(reply).Run(base::DictValue().Set("ok", opened));
            },
            std::move(reply)));
  }

  void ReadLinuxWorkspace(const std::string& command,
                          const base::DictValue& args,
                          SettingsReply reply) {
    auto& frame = render_frame_host();
    auto* window = LinuxPackagedTabWindow(frame);
    const auto key = window
                         ? startup::LinuxWorkspaceWindowSession::CurrentKey(*window)
                         : std::nullopt;
    if (!key) {
      std::move(reply).Run(LinuxWorkspaceError(/*authority_changed=*/true));
      return;
    }
    const auto* method = args.FindString("method");
    const auto* path = args.FindString("path");
    if (command != "workspaceFetch" || !method || *method != "GET" || !path ||
        args.size() != 2 || pending_workspace_reads_ >= 4) {
      std::move(reply).Run(LinuxWorkspaceError(/*authority_changed=*/false));
      return;
    }

    ++pending_workspace_reads_;
    auto [completed, refused] = base::SplitOnceCallback(std::move(reply));
    if (!startup::LinuxWorkspaceWindowSession::StartRead(
            *window, *path,
            base::BindOnce(
                &ServerSettingsDocument::FinishLinuxWorkspaceRead,
                weak_factory_.GetWeakPtr(), frame.GetWeakDocumentPtr(),
                frame.GetLastCommittedURL(), window->GetWeakPtr(),
                *key, std::move(completed)))) {
      --pending_workspace_reads_;
      std::move(refused).Run(LinuxWorkspaceError(/*authority_changed=*/false));
    }
  }

  void FinishLinuxWorkspaceRead(
      content::WeakDocumentPtr document,
      const GURL& address,
      base::WeakPtr<BrowserWindowInterface> owner,
      const base::UnguessableToken& key,
      SettingsReply reply,
      std::optional<credential::InboundHttp> result) {
    --pending_workspace_reads_;
    auto* frame = document.AsRenderFrameHostIfValid();
    auto* window = frame ? LinuxPackagedTabWindow(*frame) : nullptr;
    if (!window || window != owner.get() ||
        startup::LinuxWorkspaceWindowSession::CurrentKey(*window) != key) {
      std::move(reply).Run(LinuxWorkspaceError(/*authority_changed=*/true));
      return;
    }
    if (!result || frame->GetLastCommittedURL() != address) {
      std::move(reply).Run(LinuxWorkspaceError(/*authority_changed=*/false));
      return;
    }
    std::move(reply).Run(base::DictValue()
                             .Set("ok", true)
                             .Set("status", result->status)
                             .Set("body", std::move(result->body)));
  }

  int pending_workspace_reads_ = 0;
#endif

  void Reply(bool wake_inventory,
             InvokeCallback reply,
             base::DictValue result) {
    if (!CanInvokeSettingsCommand(render_frame_host(), wake_inventory)) {
      std::move(reply).Run(kUnavailable);
      return;
    }
    std::move(reply).Run(base::WriteJson(result).value_or(kUnavailable));
  }

#if BUILDFLAG(IS_MAC)
  void ReplyToSpend(InvokeCallback reply, base::DictValue result) {
    if (!CanUsePackagedSpendDocument(render_frame_host())) {
      result = SettingsUiError(
          "The tab changed. Check the original run for the outcome.");
    }
    std::move(reply).Run(base::WriteJson(result).value_or(kUnavailable));
  }
#endif

  bool settings_admitted_ = false;
  bool wake_inventory_admitted_ = false;
  base::WeakPtr<drop_lite::DropLiteDocument> drop_document_;
#if BUILDFLAG(IS_MAC)
  std::optional<TapeSheetClaim> tape_sheet_;
#endif
  base::WeakPtrFactory<ServerSettingsDocument> weak_factory_{this};
};

}  // namespace

void ObserveSettingsNavigation(content::WebContents* contents) {
  auto* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (profile && profile->IsRegularProfile() && !profile->IsOffTheRecord()) {
    SettingsNavigationObserver::CreateForWebContents(contents);
  }
}

void BindServerSettings(
    content::RenderFrameHost* frame,
    mojo::PendingReceiver<chrome::mojom::MagicanSettings> receiver) {
  if (frame && CanBindSettingsDocument(*frame)) {
    base::MakeSelfDeleting<ServerSettingsDocument>(*frame, std::move(receiver));
  }
}

}  // namespace magican::settings_ui
