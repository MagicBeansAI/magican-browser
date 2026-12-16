// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_window.h"

#include <memory>
#include <optional>
#include <utility>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/magican/common/headless_gate.h"
#include "chrome/browser/magican/sync/magican_sync_prefs.h"
#include "chrome/browser/magican/welcome/welcome_constants.h"
#include "chrome/browser/magican/welcome/welcome_policy.h"
#include "chrome/browser/magican/welcome/welcome_ui.h"
#include "chrome/browser/magican_url.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_destroyer.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/input/native_web_keyboard_event.h"
#include "components/prefs/pref_service.h"
#include "components/version_info/version_info.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_delegate.h"
#include "content/public/common/content_switches.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/display/display.h"
#include "ui/display/screen.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_delegate.h"
#include "ui/views/widget/widget_observer.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::welcome {
namespace {

constexpr char kWindowKey[] = "magican.welcome.window";
constexpr char kContentsKey[] = "magican.welcome.contents";
bool preview_auto_opened = false;
FirstRunWelcomePolicy first_run_policy;

GURL HarnessSettingsUrl() {
  return chrome::GetMagicanUiOrigin().Resolve("/settings#harness-auth");
}

std::optional<GURL> DevUrl(const base::CommandLine& command_line) {
  if (!command_line.HasSwitch(kWelcomeDevUrlSwitch)) {
    return std::nullopt;
  }
#if defined(MAGICAN_ENABLE_WELCOME_DEV_URL)
  const GURL url(command_line.GetSwitchValueASCII(kWelcomeDevUrlSwitch));
  const GURL live_ui = chrome::GetMagicanUiOrigin();
  if (IsIsolatedWelcomePreviewUrl(url, live_ui)) {
    return url;
  }
#endif
  return std::nullopt;
}

bool CanShow(Profile& profile, const base::CommandLine& command_line) {
  return profile.IsRegularProfile() && !profile.IsOffTheRecord() &&
         !command_line.HasSwitch(switches::kTestType) &&
         !SkipDesktopSingletonWhenHeadless("Welcome");
}

gfx::Rect CenteredBounds() {
  auto* screen = display::Screen::Get();
  if (!screen) {
    return {};
  }
  gfx::Rect bounds =
      screen->GetDisplayNearestPoint(screen->GetCursorScreenPoint())
          .work_area();
  bounds.Inset(12);
  bounds.ClampToCenteredSize(gfx::Size(1040, 740));
  return bounds;
}

class WelcomeWindow;

class ContentsTag : public base::SupportsUserData::Data {
 public:
  explicit ContentsTag(base::WeakPtr<WelcomeWindow> window);
  ~ContentsTag() override;
  const base::WeakPtr<WelcomeWindow> window;
};

class WelcomeWindow : public base::SupportsUserData::Data,
                      public content::WebContentsDelegate,
                      public ProfileObserver,
                      public views::WidgetObserver {
 public:
  explicit WelcomeWindow(Profile& profile) : profile_(&profile) {
    profile_observation_.Observe(&profile);
  }

  ~WelcomeWindow() override { ResetWindow(); }

  static WelcomeWindow* FromContents(content::WebContents& contents) {
    auto* tag = static_cast<ContentsTag*>(contents.GetUserData(kContentsKey));
    return tag ? tag->window.get() : nullptr;
  }

  bool Show(const std::optional<GURL>& dev_url, bool resume_import = false,
            bool brand_update = false) {
    if (!profile_) {
      return false;
    }
    if (widget_ && !widget_->IsClosed()) {
      if (dev_url.has_value() != IsPreview()) {
        return false;
      }
      if (resume_import) brand_update_admitted_ = false;
      if (resume_import &&
          contents_->GetLastCommittedURL() != GURL(kWelcomeImportResumeUrl)) {
        LoadWindowUrl(GURL(kWelcomeImportResumeUrl));
      }
      widget_->Show();
      widget_->Activate();
      return true;
    }
    ResetWindow();
    const gfx::Rect bounds = CenteredBounds();
    if (bounds.IsEmpty()) {
      return false;
    }

    dev_origin_ = dev_url ? std::make_optional(url::Origin::Create(*dev_url))
                          : std::nullopt;
    Profile* context = profile_.get();
    if (dev_url) {
      preview_profile_ = profile_->GetOffTheRecordProfile(
          Profile::OTRProfileID::CreateUnique("MagicanWelcomePreview"),
          /*create_if_needed=*/true);
      if (!preview_profile_) {
        return false;
      }
      context = preview_profile_.get();
    }
    contents_ = content::WebContents::Create(
        content::WebContents::CreateParams(context));
    contents_->SetDelegate(this);
    contents_->SetUserData(kContentsKey, std::make_unique<ContentsTag>(
                                             weak_factory_.GetWeakPtr()));

    auto delegate = std::make_unique<views::WidgetDelegate>();
    delegate->SetTitle(u"Welcome to Magican");
    delegate->SetCanActivate(true);
    delegate->SetHasWindowSizeControls(false);
    auto view = std::make_unique<views::WebView>(context);
    view->SetWebContents(contents_.get());
    web_view_ = delegate->SetContentsView(std::move(view));
    delegate_ = std::move(delegate);

    views::Widget::InitParams params(
        views::Widget::InitParams::CLIENT_OWNS_WIDGET,
        views::Widget::InitParams::TYPE_WINDOW);
    params.name = "MagicanWelcome";
    params.remove_standard_frame = true;
    params.bounds = bounds;
    params.delegate = delegate_.get();

    widget_ = std::make_unique<views::Widget>();
    widget_->Init(std::move(params));
    widget_observation_.Observe(widget_.get());

    brand_update_admitted_ = !dev_url && brand_update && !resume_import;
    LoadWindowUrl(dev_url.value_or(
        GURL(resume_import ? kWelcomeImportResumeUrl :
             brand_update ? kWelcomeBrandUpdateUrl : kWelcomeUrl)));
    widget_->Show();
    web_view_->RequestFocus();
    return widget_->IsVisible();
  }

  bool IsAdmittedBrandUpdate() const {
    return brand_update_admitted_ && profile_ && IsPackaged() && contents_ &&
        widget_->IsVisible() && !contents_->GetController().GetPendingEntry() &&
        contents_->GetLastCommittedURL() == GURL(kWelcomeBrandUpdateUrl) &&
        HasPendingBrandUpdate(*profile_->GetPrefs());
  }

  void FinishBrandUpdate() {
    if (!IsAdmittedBrandUpdate()) return;
    brand_update_admitted_ = false;
    CompleteBrandUpdate(*profile_->GetPrefs());
    PostClose();
  }

  bool IsPreview() const { return dev_origin_.has_value(); }

  bool IsPackaged() const {
    return widget_ && !widget_->IsClosed() && !dev_origin_;
  }

  bool AllowNavigation(content::NavigationHandle& handle, bool is_start) {
    if (!handle.IsInPrimaryMainFrame()) {
      return false;
    }
    const auto& target = handle.GetURL();
    if (is_start && target != GURL(kWelcomeBrandUpdateUrl))
      brand_update_admitted_ = false;
    if (IsAllowedWindowUrl(target)) {
      return true;
    }
    if (is_start && handle.IsRendererInitiated() && handle.HasUserGesture() &&
        handle.GetInitiatorOrigin() &&
        handle.GetInitiatorOrigin()->IsSameOriginWith(GURL(kWelcomeUrl))) {
      MaybeOpenBrowserLink(target);
    }
    return false;
  }

  // OpenURLFromTab handles new dispositions. The navigation throttle handles
  // same-disposition renderer navigations and redirects before they commit.
  content::WebContents* OpenURLFromTab(
      content::WebContents* source,
      const content::OpenURLParams& params,
      base::OnceCallback<void(content::NavigationHandle&)>
          navigation_handle_callback) override {
    if (source != contents_.get()) {
      return nullptr;
    }
    if (params.disposition == WindowOpenDisposition::kCurrentTab &&
        IsAllowedWindowUrl(params.url)) {
      auto navigation = source->GetController().LoadURLWithParams(
          content::NavigationController::LoadURLParams(params));
      if (navigation && navigation_handle_callback) {
        std::move(navigation_handle_callback).Run(*navigation);
      }
      return source;
    }
    if (params.user_gesture) {
      MaybeOpenBrowserLink(params.url);
    }
    return nullptr;
  }

  bool IsWebContentsCreationOverridden(
      content::RenderFrameHost* opener,
      content::SiteInstance* source_site_instance,
      content::mojom::WindowContainerType window_container_type,
      const GURL& opener_url,
      const std::string& frame_name,
      const GURL& target_url) override {
    // The default CreateCustomWebContents returns null. No page in this
    // window, including a loopback fixture, can spawn another WebContents.
    return true;
  }

  void CloseContents(content::WebContents* source) override {
    if (source == contents_.get()) {
      PostClose();
    }
  }

  bool HandleKeyboardEvent(
      content::WebContents* source,
      const input::NativeWebKeyboardEvent& event) override {
    if (source != contents_.get() ||
        event.GetType() != blink::WebInputEvent::Type::kRawKeyDown) {
      return false;
    }
    if (event.windows_key_code == ui::VKEY_ESCAPE ||
        (event.windows_key_code == ui::VKEY_W &&
         (event.GetModifiers() & blink::WebInputEvent::kMetaKey))) {
      PostClose();
      return true;
    }
    return false;
  }

  void OnWidgetDestroying(views::Widget* widget) override {
    widget_observation_.Reset();
    web_view_ = nullptr;
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&WelcomeWindow::ReleaseClosedWindow,
                                  weak_factory_.GetWeakPtr()));
  }

  void OnProfileWillBeDestroyed(Profile* profile) override {
    profile_observation_.Reset();
    // The parent owns the still-live OTR context during profile teardown.
    profile_ = nullptr;
    ResetWindow();
  }

 private:
  void LoadWindowUrl(const GURL& url) {
    content::NavigationController::LoadURLParams load{url};
    load.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
    contents_->GetController().LoadURLWithParams(load);
  }

  bool IsAllowedWindowUrl(const GURL& target) const {
    if (dev_origin_) {
      return target.SchemeIsHTTPOrHTTPS() && !target.has_username() &&
             !target.has_password() && dev_origin_->IsSameOriginWith(target);
    }
    return target.GetWithoutRef() == GURL(kWelcomeUrl);
  }

  void MaybeOpenBrowserLink(const GURL& target) {
    if (!IsPackaged()) {
      return;
    }
    const GURL& current = contents_->GetLastCommittedURL();
    if (current != GURL(kWelcomeUrl) &&
        current != GURL(kWelcomeImportResumeUrl)) {
      return;
    }
    std::optional<WelcomeBrowserLink> admitted =
        AdmittedWelcomeBrowserLink(target, HarnessSettingsUrl());
    if (!admitted) {
      return;
    }
    GURL destination = std::move(admitted->destination);
    const bool closes_welcome = admitted->closes_welcome;
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&WelcomeWindow::OpenBrowserLink,
                                  weak_factory_.GetWeakPtr(),
                                  std::move(destination), closes_welcome));
  }

  void OpenBrowserLink(GURL destination, bool closes_welcome) {
    if (!profile_ || !IsPackaged()) {
      return;
    }
    // SwitchToTab ignores the fragment when matching an existing tab.
    // Keep the return-to-setup hint and the Finish import offer on a fresh tab.
    const bool finish_import =
        destination == GURL("chrome://newtab/#import-browser");
    const bool browse_with_resume =
        destination == GURL("chrome://newtab/#setup-running");
    if (browse_with_resume) {
      destination = GURL("magican://feed#setup-running");
    }
    PrefService& prefs = *profile_->GetPrefs();
    const auto first_days =
        finish_import ? PendingFirstDaysFeed(prefs) : std::nullopt;
    if (first_days) {
      destination = *first_days;
    }
    NavigateParams params(profile_.get(),
                          chrome::PublicMagicanAppUrl(destination),
                          ui::PAGE_TRANSITION_LINK);
    params.disposition = closes_welcome && !finish_import && !browse_with_resume
                             ? WindowOpenDisposition::kSwitchToTab
                             : WindowOpenDisposition::kNewForegroundTab;
    params.window_action = NavigateParams::WindowAction::kShowWindow;
    params.user_gesture = true;
    Navigate(&params);
    if ((first_days || browse_with_resume) &&
        !params.navigated_or_inserted_contents) {
      return;
    }
    if (first_days) {
      ConsumeNewDesktopLite(prefs);
    }
    if (closes_welcome) {
      Close();
    }
  }

  void PostClose() {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&WelcomeWindow::Close, weak_factory_.GetWeakPtr()));
  }

  void Close() {
    if (widget_ && !widget_->IsClosed()) {
      widget_->Close();
    }
  }

  void ReleaseClosedWindow() {
    if (widget_ && widget_->IsClosed()) {
      ResetWindow();
    }
  }

  void ResetWindow() {
    brand_update_admitted_ = false;
    weak_factory_.InvalidateWeakPtrs();
    widget_observation_.Reset();
    if (web_view_) {
      web_view_->SetWebContents(nullptr);
      web_view_ = nullptr;
    }
    widget_.reset();
    delegate_.reset();
    if (contents_) {
      contents_->SetDelegate(nullptr);
      contents_.reset();
    }
    Profile* preview = preview_profile_.get();
    preview_profile_ = nullptr;
    if (preview && profile_) {
      ProfileDestroyer::DestroyOTRProfileWhenAppropriate(preview);
    }
    dev_origin_.reset();
  }

  bool brand_update_admitted_ = false;
  raw_ptr<Profile> profile_;
  raw_ptr<Profile> preview_profile_ = nullptr;
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
  std::optional<url::Origin> dev_origin_;
  std::unique_ptr<content::WebContents> contents_;
  std::unique_ptr<views::WidgetDelegate> delegate_;
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<views::WebView> web_view_ = nullptr;
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      widget_observation_{this};
  base::WeakPtrFactory<WelcomeWindow> weak_factory_{this};
};

ContentsTag::ContentsTag(base::WeakPtr<WelcomeWindow> window)
    : window(std::move(window)) {}
ContentsTag::~ContentsTag() = default;

WelcomeWindow& GetOrCreateWindow(Profile& profile) {
  auto* window = static_cast<WelcomeWindow*>(profile.GetUserData(kWindowKey));
  if (!window) {
    auto owned = std::make_unique<WelcomeWindow>(profile);
    window = owned.get();
    profile.SetUserData(kWindowKey, std::move(owned));
  }
  return *window;
}

class WelcomeNavigationThrottle : public content::NavigationThrottle {
 public:
  explicit WelcomeNavigationThrottle(
      content::NavigationThrottleRegistry& registry)
      : content::NavigationThrottle(registry) {}

  ThrottleCheckResult WillStartRequest() override { return Check(true); }
  ThrottleCheckResult WillRedirectRequest() override { return Check(false); }
  ThrottleCheckResult WillCommitWithoutUrlLoader() override {
    return Check(true);
  }
  const char* GetNameForLogging() override { return "MagicanWelcome"; }

 private:
  ThrottleCheckResult Check(bool is_start) {
    auto& handle = *navigation_handle();
    auto* window = WelcomeWindow::FromContents(*handle.GetWebContents());
    return window && window->AllowNavigation(handle, is_start)
               ? PROCEED
               : CANCEL_AND_IGNORE;
  }
};

bool ShouldShowWelcomeOnStartup(Profile& profile,
                                const base::CommandLine& command_line,
                                bool allow_dev_preview) {
  if (!CanShow(profile, command_line) ||
      !AllowsWelcomeOnStartup(command_line)) {
    return false;
  }
  if (DevUrl(command_line)) {
    return allow_dev_preview && !preview_auto_opened;
  }
  return HasWelcomeAssets() &&
         (profile.GetPrefs()->GetBoolean(sync::kResumePairedBookmarkJoinPref) ||
          profile.GetPrefs()->GetBoolean(sync::kResumePairedJoinPlanPref) ||
          first_run_policy.ShouldShow(*profile.GetPrefs(), command_line) ||
          HasPendingBrandUpdate(*profile.GetPrefs()));
}

}  // namespace

void ShowWelcomeWindow(Profile& profile) {
  const auto& command_line = *base::CommandLine::ForCurrentProcess();
  if (!CanShow(profile, command_line)) {
    return;
  }
  const auto dev_url = DevUrl(command_line);
  auto& window = GetOrCreateWindow(profile);
  if (window.Show(dev_url) && !dev_url) {
    first_run_policy.MarkShown(*profile.GetPrefs(), command_line);
  }
}

bool ResumePackagedWelcomeWindow(Profile& profile) {
  const auto& command_line = *base::CommandLine::ForCurrentProcess();
  if (!CanShow(profile, command_line) || !HasWelcomeAssets() ||
      !GetOrCreateWindow(profile).Show(std::nullopt)) {
    return false;
  }
  first_run_policy.MarkShown(*profile.GetPrefs(), command_line);
  return true;
}

bool IsAdmittedBrandUpdateWindow(content::WebContents& contents) {
  auto* window = WelcomeWindow::FromContents(contents);
  return window && window->IsAdmittedBrandUpdate();
}

void CompleteBrandUpdateWindow(content::WebContents& contents) {
  auto* window = WelcomeWindow::FromContents(contents);
  if (window) window->FinishBrandUpdate();
}

void FocusWelcomeWindow(Profile& profile) {
  auto* window = static_cast<WelcomeWindow*>(profile.GetUserData(kWindowKey));
  if (window && window->IsPackaged()) {
    window->Show(std::nullopt);
  }
}

void PrepareWelcomeImportRelaunch(Profile& profile) {
  auto* window = static_cast<WelcomeWindow*>(profile.GetUserData(kWindowKey));
  if (window && window->IsPackaged()) {
    SetPendingWelcomeImportRelaunch(*profile.GetPrefs(), true);
  }
}

void ResumeWelcomeAfterImport(Profile& profile) {
  if (!HasPendingWelcomeImportRelaunch(*profile.GetPrefs())) {
    FocusWelcomeWindow(profile);
    return;
  }
  if (CanShow(profile, *base::CommandLine::ForCurrentProcess()) &&
      HasWelcomeAssets() &&
      GetOrCreateWindow(profile).Show(std::nullopt, /*resume_import=*/true)) {
    SetPendingWelcomeImportRelaunch(*profile.GetPrefs(), false);
  }
}

void PrepareFirstRunWelcome(Profile& profile,
                            const base::CommandLine& command_line,
                            bool is_first_run) {
  if (CanShow(profile, command_line)) {
    first_run_policy.Prepare(*profile.GetPrefs(), command_line, is_first_run);
  }
}

bool HandlesStartupFirstRun(Profile& profile,
                            const base::CommandLine& command_line,
                            bool allow_dev_preview) {
  if (!CanShow(profile, command_line) ||
      !AllowsWelcomeOnStartup(command_line)) {
    return false;
  }
  if (DevUrl(command_line)) {
    return allow_dev_preview && !preview_auto_opened;
  }
  // Keep stock first run suppressed after this profile has shown Welcome.
  return HasWelcomeAssets() &&
         first_run_policy.HandlesFirstRun(*profile.GetPrefs(), command_line);
}

void MaybeShowWelcomeOnStartup(Profile& profile,
                               const base::CommandLine& command_line,
                               bool allow_dev_preview) {
  if (CanShow(profile, command_line) && AllowsWelcomeOnStartup(command_line) &&
      !DevUrl(command_line)) {
    if (g_browser_process && g_browser_process->local_state()) {
      PrepareBrandUpdate(*profile.GetPrefs(), *g_browser_process->local_state(),
                         version_info::GetVersionNumber(),
                         version_info::GetLastChange());
    } else {
      PrepareBrandUpdate(*profile.GetPrefs(), version_info::GetVersionNumber(),
                         version_info::GetLastChange());
    }
  }
  if (!ShouldShowWelcomeOnStartup(profile, command_line, allow_dev_preview)) {
    return;
  }
  const auto dev_url = DevUrl(command_line);
  auto& window = GetOrCreateWindow(profile);
  const bool brand_update = !dev_url && HasPendingBrandUpdate(*profile.GetPrefs()) &&
      !profile.GetPrefs()->GetBoolean(sync::kResumePairedBookmarkJoinPref) &&
      !profile.GetPrefs()->GetBoolean(sync::kResumePairedJoinPlanPref) &&
      !first_run_policy.ShouldShow(*profile.GetPrefs(), command_line);
  if (!window.Show(dev_url, /*resume_import=*/false, brand_update)) {
    return;
  }
  if (dev_url) {
    preview_auto_opened = true;
  } else if (!brand_update) {
    profile.GetPrefs()->ClearPref(sync::kResumePairedBookmarkJoinPref);
    first_run_policy.MarkShown(*profile.GetPrefs(), command_line);
  }
}

void MaybeShowWelcomeForNativeWindow(Profile& profile) {
  // A native open is a fresh user action, not activation of a window
  // created by a forwarded startup command.
  MaybeShowWelcomeOnStartup(profile, *base::CommandLine::ForCurrentProcess(),
                            /*allow_dev_preview=*/false);
}

void MaybeAddWelcomeNavigationThrottle(
    content::NavigationThrottleRegistry& registry) {
  if (WelcomeWindow::FromContents(
          *registry.GetNavigationHandle().GetWebContents())) {
    registry.AddThrottle(std::make_unique<WelcomeNavigationThrottle>(registry));
  }
}

bool IsPackagedWelcomeWindow(content::WebContents& contents) {
  auto* window = WelcomeWindow::FromContents(contents);
  return window && window->IsPackaged();
}

bool IsWelcomePreviewWindow(content::WebContents& contents) {
  auto* window = WelcomeWindow::FromContents(contents);
  return window && window->IsPreview();
}

}  // namespace magican::welcome
