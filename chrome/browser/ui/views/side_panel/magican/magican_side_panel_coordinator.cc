// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/side_panel/magican/magican_side_panel_coordinator.h"

#include <utility>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "chrome/browser/magican/bind_ticket/bind_ticket_store.h"
#include "chrome/browser/performance_manager/public/side_panel_loading_policy.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/side_panel/side_panel_entry.h"
#include "chrome/browser/ui/side_panel/side_panel_entry_id.h"
#include "chrome/browser/ui/side_panel/side_panel_registry.h"
#include "chrome/browser/ui/side_panel/side_panel_ui.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/chrome_switches.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_delegate.h"
#include "content/public/browser/web_contents_user_data.h"
#include "third_party/blink/public/mojom/window_features/window_features.mojom.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/views/controls/webview/webview.h"
#include "url/origin.h"

namespace {

constexpr char kDefaultUiOrigin[] = "http://127.0.0.1:3002";
constexpr char kUiOriginSwitch[] = "magican-ui-origin";
constexpr char kSidePanelPath[] = "/side-panel";
constexpr char kEmptyTabFragment[] = "tab=";

class MagicanSidePanelTag
    : public content::WebContentsUserData<MagicanSidePanelTag> {
 public:
  explicit MagicanSidePanelTag(
      content::WebContents* web_contents,
      base::WeakPtr<MagicanSidePanelCoordinator> coordinator)
      : content::WebContentsUserData<MagicanSidePanelTag>(*web_contents),
        coordinator_(std::move(coordinator)) {}

  ~MagicanSidePanelTag() override = default;

  MagicanSidePanelCoordinator* coordinator() const {
    return coordinator_.get();
  }

  WEB_CONTENTS_USER_DATA_KEY_DECL();

 private:
  base::WeakPtr<MagicanSidePanelCoordinator> coordinator_;
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(MagicanSidePanelTag);

// Subclasses views::WebView so standard WebView delegate behavior
// (accelerators, auto-resize, focus) stays intact while confining link opens
// and popups to normal browser tabs.
class MagicanSidePanelWebView : public views::WebView {
  METADATA_HEADER(MagicanSidePanelWebView, views::WebView)

 public:
  MagicanSidePanelWebView(
      content::BrowserContext* browser_context,
      base::WeakPtr<MagicanSidePanelCoordinator> coordinator)
      : views::WebView(browser_context), coordinator_(std::move(coordinator)) {
    SetAcceleratorHandling(views::WebContentsAcceleratorHandling::kEnabled);
  }

  MagicanSidePanelWebView(const MagicanSidePanelWebView&) = delete;
  MagicanSidePanelWebView& operator=(const MagicanSidePanelWebView&) = delete;
  ~MagicanSidePanelWebView() override = default;

  // views::WebView (WebContentsDelegateViews):
  content::WebContents* OpenURLFromTab(
      content::WebContents* source,
      const content::OpenURLParams& params,
      base::OnceCallback<void(content::NavigationHandle&)>
          navigation_handle_callback) override {
    return coordinator_ ? coordinator_->HandleOpenURLFromTab(source, params)
                        : nullptr;
  }

  content::WebContents* AddNewContents(
      content::WebContents* source,
      std::unique_ptr<content::WebContents> new_contents,
      const GURL& target_url,
      WindowOpenDisposition disposition,
      const blink::mojom::WindowFeatures& window_features,
      bool user_gesture,
      bool* was_blocked) override {
    return coordinator_
               ? coordinator_->HandleAddNewContents(std::move(new_contents),
                                                    target_url, user_gesture)
               : nullptr;
  }

  void CloseContents(content::WebContents* source) override {
    if (coordinator_) {
      coordinator_->HandleCloseContents();
    }
  }

 private:
  base::WeakPtr<MagicanSidePanelCoordinator> coordinator_;
};

BEGIN_METADATA(MagicanSidePanelWebView)
END_METADATA

class MagicanSidePanelNavigationThrottle : public content::NavigationThrottle {
 public:
  explicit MagicanSidePanelNavigationThrottle(
      content::NavigationThrottleRegistry& registry)
      : content::NavigationThrottle(registry) {}

  MagicanSidePanelNavigationThrottle(
      const MagicanSidePanelNavigationThrottle&) = delete;
  MagicanSidePanelNavigationThrottle& operator=(
      const MagicanSidePanelNavigationThrottle&) = delete;
  ~MagicanSidePanelNavigationThrottle() override = default;

  // content::NavigationThrottle:
  ThrottleCheckResult WillStartRequest() override {
    return Check(/*is_start=*/true);
  }
  ThrottleCheckResult WillRedirectRequest() override {
    return Check(/*is_start=*/false);
  }
  ThrottleCheckResult WillCommitWithoutUrlLoader() override {
    return Check(/*is_start=*/true);
  }
  const char* GetNameForLogging() override {
    return "MagicanSidePanelNavigationThrottle";
  }

 private:
  ThrottleCheckResult Check(bool is_start) {
    content::NavigationHandle& handle = *navigation_handle();
    MagicanSidePanelTag* tag =
        MagicanSidePanelTag::FromWebContents(handle.GetWebContents());
    MagicanSidePanelCoordinator* coordinator =
        tag ? tag->coordinator() : nullptr;
    if (!coordinator || coordinator->AllowNavigation(handle, is_start)) {
      return PROCEED;
    }
    return CANCEL_AND_IGNORE;
  }
};

}  // namespace

DEFINE_USER_DATA(MagicanSidePanelCoordinator);

// static
MagicanSidePanelCoordinator* MagicanSidePanelCoordinator::From(
    BrowserWindowInterface* browser) {
  return browser ? Get(browser->GetUnownedUserDataHost()) : nullptr;
}

// static
bool MagicanSidePanelCoordinator::IsSupported(Profile* profile) {
  return profile && profile->IsRegularProfile() &&
         base::CommandLine::ForCurrentProcess()->HasSwitch(
             switches::kMagicanNativeAutomation);
}

// static
void MagicanSidePanelCoordinator::MaybeAddNavigationThrottle(
    content::NavigationThrottleRegistry& registry) {
  content::NavigationHandle& handle = registry.GetNavigationHandle();
  if (!handle.IsInPrimaryMainFrame() && !handle.IsInPrerenderedMainFrame()) {
    return;
  }
  if (!MagicanSidePanelTag::FromWebContents(handle.GetWebContents())) {
    return;
  }
  registry.AddThrottle(
      std::make_unique<MagicanSidePanelNavigationThrottle>(registry));
}

// static
GURL MagicanSidePanelCoordinator::ResolveUiOrigin(std::string_view raw_origin) {
  GURL origin(raw_origin);
  if (origin.is_valid() && origin.SchemeIsHTTPOrHTTPS() &&
      (origin.host() == "127.0.0.1" || origin.host() == "localhost") &&
      !origin.has_username() && !origin.has_password() &&
      origin.path() == "/" && !origin.has_query() && !origin.has_ref()) {
    return origin;
  }
  return GURL(kDefaultUiOrigin);
}

// static
bool MagicanSidePanelCoordinator::IsAllowedNavigationUrl(const GURL& ui_origin,
                                                         const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.has_username() ||
      url.has_password()) {
    return false;
  }
  return url::Origin::Create(ui_origin).IsSameOriginWith(url);
}

// static
std::optional<GURL> MagicanSidePanelCoordinator::FragmentPushTarget(
    const GURL& ui_origin,
    const GURL& committed,
    std::optional<std::string_view> pending_ref,
    std::string_view fragment) {
  if (!IsAllowedNavigationUrl(ui_origin, committed) ||
      (committed.path() != kSidePanelPath &&
       committed.path() != "/side-panel/") ||
      pending_ref.value_or(committed.ref()) == fragment) {
    return std::nullopt;
  }
  GURL::Replacements replacements;
  replacements.SetRefStr(fragment);
  return committed.ReplaceComponents(replacements);
}

// static
bool MagicanSidePanelCoordinator::IsBindTicketRequest(const GURL& ui_origin,
                                                      const GURL& committed) {
  return IsAllowedNavigationUrl(ui_origin, committed) &&
         (committed.path() == kSidePanelPath ||
          committed.path() == "/side-panel/") &&
         committed.ref() == "bind";
}

// static
std::string MagicanSidePanelCoordinator::AppendBindTicket(
    std::string_view tab_fragment,
    std::string_view ticket) {
  if (ticket.empty() || tab_fragment == kEmptyTabFragment) {
    return std::string(tab_fragment);
  }
  return base::StrCat({tab_fragment, "&ticket=", ticket});
}

// static
std::string MagicanSidePanelCoordinator::FormatTabFragment(
    const GURL& ui_origin,
    const GURL& committed_url,
    const GURL& visible_url,
    bool is_off_the_record,
    int tab_id) {
  if (is_off_the_record || tab_id <= 0) {
    return kEmptyTabFragment;
  }
  if (!committed_url.is_valid() || !committed_url.SchemeIsHTTPOrHTTPS()) {
    return kEmptyTabFragment;
  }
  if (url::Origin::Create(ui_origin).IsSameOriginWith(committed_url) ||
      magican::automation::IsMagicianUiUrl(committed_url) ||
      magican::automation::IsMagicianUiUrl(visible_url)) {
    return kEmptyTabFragment;
  }
  return base::StrCat({"tab=", base::NumberToString(tab_id)});
}

MagicanSidePanelCoordinator::MagicanSidePanelCoordinator(
    BrowserWindowInterface* browser)
    : browser_(browser),
      scoped_unowned_user_data_(browser->GetUnownedUserDataHost(), *this) {
  SidePanelRegistry::From(browser)->Register(std::make_unique<SidePanelEntry>(
      SidePanelEntry::Key(SidePanelEntry::Id::kMagican),
      base::BindRepeating(&MagicanSidePanelCoordinator::CreateMagicanWebView,
                          base::Unretained(this)),
      /*default_content_width_callback=*/base::NullCallback()));
  browser_->GetTabStripModel()->AddObserver(this);
}

MagicanSidePanelCoordinator::~MagicanSidePanelCoordinator() {
  if (TabStripModel* tab_strip_model = browser_->GetTabStripModel()) {
    tab_strip_model->RemoveObserver(this);
  }
  DetachObservedWebContents();
}

bool MagicanSidePanelCoordinator::AllowNavigation(
    content::NavigationHandle& handle,
    bool is_start) {
  const GURL& url = handle.GetURL();
  if (IsAllowedNavigationUrl(GetUiOrigin(), url)) {
    return true;
  }
  if ((handle.IsInPrimaryMainFrame() || handle.IsInPrerenderedMainFrame()) &&
      url.SchemeIsHTTPOrHTTPS()) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&MagicanSidePanelCoordinator::OpenInBrowserTab,
                                  weak_factory_.GetWeakPtr(), url,
                                  /*user_gesture=*/true));
  }
  return false;
}

void MagicanSidePanelCoordinator::OnTabStripModelChanged(
    TabStripModel* tab_strip_model,
    const TabStripModelChange& change,
    const TabStripSelectionChange& selection) {
  if (!selection.active_tab_changed()) {
    return;
  }
  UpdateTabFragment();
}

void MagicanSidePanelCoordinator::OnTabChangedAt(tabs::TabInterface* tab,
                                                 TabChangeType change_type) {
  if (!tab || !tab->IsActivated()) {
    return;
  }
  UpdateTabFragment();
}

content::WebContents* MagicanSidePanelCoordinator::HandleOpenURLFromTab(
    content::WebContents* source,
    const content::OpenURLParams& params) {
  if (params.disposition == WindowOpenDisposition::kCurrentTab &&
      IsAllowedNavigationUrl(GetUiOrigin(), params.url)) {
    source->GetController().LoadURLWithParams(
        content::NavigationController::LoadURLParams(params));
    return source;
  }
  if (params.url.is_valid() && params.url.SchemeIsHTTPOrHTTPS()) {
    OpenInBrowserTab(params.url, params.user_gesture);
  }
  return nullptr;
}

content::WebContents* MagicanSidePanelCoordinator::HandleAddNewContents(
    std::unique_ptr<content::WebContents> new_contents,
    const GURL& target_url,
    bool user_gesture) {
  NavigateParams params(browser_->GetProfile(), target_url,
                        ui::PAGE_TRANSITION_LINK);
  params.contents_to_insert = std::move(new_contents);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  params.user_gesture = user_gesture;
  ::Navigate(&params);
  return nullptr;
}

void MagicanSidePanelCoordinator::HandleCloseContents() {
  SidePanelUI* const side_panel_ui = SidePanelUI::From(browser_);
  if (side_panel_ui && side_panel_ui->IsSidePanelEntryShowing(
                           SidePanelEntry::Key(SidePanelEntry::Id::kMagican))) {
    side_panel_ui->Close();
  }
}

void MagicanSidePanelCoordinator::DidFinishNavigation(
    content::NavigationHandle* navigation_handle) {
  // Same-document commits count too: the panel's own fragment pushes, and
  // the client-side routing that brings the page back to /side-panel after
  // /login, which drops the hash (contract v1 §4.6).
  if (!navigation_handle || !navigation_handle->IsInPrimaryMainFrame()) {
    return;
  }
  // Our own push finishing, committed or cancelled, ends the coalescing;
  // the check then runs on whatever the panel now shows.
  const bool own_push =
      pending_push_id_ &&
      *pending_push_id_ == navigation_handle->GetNavigationId();
  if (own_push) {
    ClearPendingPush();
  }
  if (!navigation_handle->HasCommitted() && !own_push) {
    return;
  }
  // The page asks for a bind ticket by moving to #bind on the user's click
  // (contract v1 §4.6, amendment 7). Only a renderer-initiated same-document
  // commit that still carries the user's transient activation gets one; the
  // activation is consumed so one click mints one ticket. The re-check below
  // then pushes #tab=<id>&ticket=<hex>, or the plain fragment without it.
  // The request must come from the UI origin itself: activation reaches the
  // panel's main frame from a click in any of its subframes, and a frame or
  // an opened window of another origin must not mint (self r2 M1). A
  // request that mints nothing drops any earlier ticket, so the fragment
  // goes back to the plain #tab= (M2).
  if (navigation_handle->HasCommitted() &&
      navigation_handle->IsSameDocument() &&
      navigation_handle->IsRendererInitiated() &&
      IsBindTicketRequest(GetUiOrigin(), navigation_handle->GetURL())) {
    const std::optional<url::Origin>& initiator =
        navigation_handle->GetInitiatorOrigin();
    content::RenderFrameHost* const frame =
        navigation_handle->GetRenderFrameHost();
    if (initiator &&
        initiator->IsSameOriginWith(url::Origin::Create(GetUiOrigin())) &&
        frame && frame->ConsumeTransientUserActivation()) {
      MintBindTicket();
    } else {
      DropBindTicket();
    }
  }
  // Never navigate from inside DidFinishNavigation: a push that is
  // cancelled by a newer navigation finishes inside that navigation's start
  // (or inside FrameTree shutdown), and loading again there trips
  // NavigationController's re-entrancy CHECK (self-C2-p1panel-x3fix-r2,
  // Critical). The re-check runs as a task, against what the panel shows
  // then.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&MagicanSidePanelCoordinator::UpdateTabFragment,
                                weak_factory_.GetWeakPtr()));
}

void MagicanSidePanelCoordinator::WebContentsDestroyed() {
  ClearPendingPush();
  DropBindTicket();
  Observe(nullptr);
}

std::unique_ptr<views::View>
MagicanSidePanelCoordinator::CreateMagicanWebView(
    SidePanelEntryScope& scope) {
  DetachObservedWebContents();
  const GURL initial_url = BuildSidePanelUrl(CurrentTabFragment());

  auto web_view = std::make_unique<MagicanSidePanelWebView>(
      browser_->GetProfile(), weak_factory_.GetWeakPtr());
  content::WebContents* contents = web_view->GetWebContents(initial_url);
  MagicanSidePanelTag::CreateForWebContents(contents,
                                            weak_factory_.GetWeakPtr());
  Observe(contents);
  performance_manager::priority::MarkAsSidePanel(contents);
  web_view->LoadInitialURL(initial_url,
                           views::WebView::HttpsUpgradePolicy::kNoUpgrade);
  return web_view;
}

GURL MagicanSidePanelCoordinator::GetUiOrigin() const {
  return ResolveUiOrigin(
      base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(
          kUiOriginSwitch));
}

GURL MagicanSidePanelCoordinator::BuildSidePanelUrl(
    std::string_view fragment) const {
  GURL::Replacements replacements;
  replacements.SetPathStr(kSidePanelPath);
  replacements.SetRefStr(fragment);
  return GetUiOrigin().ReplaceComponents(replacements);
}

std::string MagicanSidePanelCoordinator::CurrentTabFragment() const {
  TabStripModel* const tab_strip_model = browser_->GetTabStripModel();
  content::WebContents* const active_contents =
      tab_strip_model ? tab_strip_model->GetActiveWebContents() : nullptr;
  if (!active_contents) {
    return kEmptyTabFragment;
  }
  Profile* const profile =
      Profile::FromBrowserContext(active_contents->GetBrowserContext());
  const bool is_off_the_record = !profile || profile->IsOffTheRecord();
  const int tab_id =
      sessions::SessionTabHelper::IdForTab(active_contents).id();
  const std::string fragment = FormatTabFragment(
      GetUiOrigin(), active_contents->GetLastCommittedURL(),
      active_contents->GetVisibleURL(), is_off_the_record, tab_id);
  if (!bind_ticket_.empty() && tab_id == bind_ticket_tab_) {
    return AppendBindTicket(fragment, bind_ticket_);
  }
  return fragment;
}

int MagicanSidePanelCoordinator::ActiveTabId() const {
  TabStripModel* const tab_strip_model = browser_->GetTabStripModel();
  content::WebContents* const active_contents =
      tab_strip_model ? tab_strip_model->GetActiveWebContents() : nullptr;
  return active_contents
             ? sessions::SessionTabHelper::IdForTab(active_contents).id()
             : 0;
}

void MagicanSidePanelCoordinator::MintBindTicket() {
  DropBindTicket();
  TabStripModel* const tab_strip_model = browser_->GetTabStripModel();
  content::WebContents* const active_contents =
      tab_strip_model ? tab_strip_model->GetActiveWebContents() : nullptr;
  if (!active_contents) {
    return;
  }
  Profile* const profile =
      Profile::FromBrowserContext(active_contents->GetBrowserContext());
  if (!profile || profile->IsOffTheRecord()) {
    return;
  }
  const int tab_id = sessions::SessionTabHelper::IdForTab(active_contents).id();
  // Only an eligible tab gets a ticket: the same rule as the fragment.
  if (FormatTabFragment(GetUiOrigin(), active_contents->GetLastCommittedURL(),
                        active_contents->GetVisibleURL(),
                        /*is_off_the_record=*/false,
                        tab_id) == kEmptyTabFragment) {
    return;
  }
  // The ticket is for the document the tab shows now (C1, 1 Dec 04:25);
  // bindTab refuses it once the tab shows another.
  content::RenderFrameHost* const main_frame =
      active_contents->GetPrimaryMainFrame();
  bind_ticket_ = magican::GetBindTicketStore().Mint(
      tab_id, profile,
      magican::BindTicketDocument{
          main_frame->GetNavigationId(),
          main_frame->GetLastCommittedOrigin().Serialize()},
      base::TimeTicks::Now());
  bind_ticket_tab_ = tab_id;
}

void MagicanSidePanelCoordinator::DropBindTicket() {
  // Only the fragment forgets it. The store keeps it: the page may already
  // have sent it with a start request, and Magician binds on the run's first
  // browser action, often after the user has switched tabs (C1, 1 Dec 04:25).
  // Single use, the 10 minute lifetime and the tab, profile and document
  // binding bound it instead.
  bind_ticket_.clear();
  bind_ticket_tab_ = 0;
}

void MagicanSidePanelCoordinator::UpdateTabFragment() {
  content::WebContents* const contents = web_contents();
  if (!contents) {
    return;
  }
  // A ticket is for the tab that was active at the click only.
  if (!bind_ticket_.empty() && ActiveTabId() != bind_ticket_tab_) {
    DropBindTicket();
  }
  // Compares with the committed ref, or with our own push still in flight
  // (FragmentPushTarget). Each push finishing re-runs this, so the fragment
  // converges on the active tab even when tab switches outrun the panel's
  // renderer.
  // While a push is in flight, compare with it instead: unchanged tab
  // notifications (a title update) must not restart a load that is still
  // recovering the panel (swap-X3-p1panel-fixes I2).
  std::optional<std::string_view> pending_ref;
  if (pending_push_id_) {
    pending_ref = pending_push_ref_;
  }
  const std::optional<GURL> next_url =
      FragmentPushTarget(GetUiOrigin(), contents->GetLastCommittedURL(),
                         pending_ref, CurrentTabFragment());
  if (!next_url) {
    return;
  }

  content::NavigationController::LoadURLParams params(*next_url);
  params.referrer = content::Referrer();
  params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  params.should_replace_current_entry = true;
  params.force_no_https_upgrade = true;
  base::WeakPtr<content::NavigationHandle> handle =
      contents->GetController().LoadURLWithParams(params);
  // A null handle means nothing started, so an earlier push still in
  // flight keeps its marker.
  if (handle) {
    pending_push_id_ = handle->GetNavigationId();
    pending_push_ref_ = std::string(next_url->ref());
  }
}

void MagicanSidePanelCoordinator::ClearPendingPush() {
  pending_push_id_.reset();
  pending_push_ref_.clear();
}

void MagicanSidePanelCoordinator::OpenInBrowserTab(const GURL& url,
                                                   bool user_gesture) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
    return;
  }
  NavigateParams params(browser_->GetProfile(), url, ui::PAGE_TRANSITION_LINK);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  params.user_gesture = user_gesture;
  ::Navigate(&params);
}

void MagicanSidePanelCoordinator::DetachObservedWebContents() {
  if (content::WebContents* contents = web_contents()) {
    contents->RemoveUserData(MagicanSidePanelTag::UserDataKey());
    Observe(nullptr);
  }
  ClearPendingPush();
  DropBindTicket();
}
