// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/tabs/tab_overview_host.h"

#include <map>
#include <utility>

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/task/sequenced_task_runner.h"
#include "build/build_config.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/composer/composer_document.h"
#endif
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/purposes/purpose_strip.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/tabs/purpose_chip_row.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/page_transition_types.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/layout/fill_layout.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/purposes/cluster_loose_tabs.h"
#include "components/sessions/core/session_id.h"
#endif

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#endif

namespace magican {
namespace {

std::map<BrowserWindowInterface*, std::unique_ptr<TabOverviewHost>>& Hosts() {
  static base::NoDestructor<
      std::map<BrowserWindowInterface*, std::unique_ptr<TabOverviewHost>>>
      hosts;
  return *hosts;
}

tabs::TabInterface* FindSessionTab(TabStripModel& model, int32_t session_id) {
  for (int i = 0; i < model.count(); ++i) {
    tabs::TabInterface* tab = model.GetTabAtIndex(i);
    content::WebContents* contents = tab ? tab->GetContents() : nullptr;
    if (!contents) {
      continue;
    }
    if (sessions::SessionTabHelper::IdForTab(contents).id() == session_id) {
      return tab;
    }
  }
  return nullptr;
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
mojom::ComposerMode AskAcrossComposerMode(
    tab_groups::TabGroupPurposeKind kind) {
  switch (kind) {
    case tab_groups::TabGroupPurposeKind::kThread:
      return mojom::ComposerMode::kGo;
    case tab_groups::TabGroupPurposeKind::kTask:
      return mojom::ComposerMode::kDo;
    case tab_groups::TabGroupPurposeKind::kLesson:
      return mojom::ComposerMode::kTeach;
    case tab_groups::TabGroupPurposeKind::kLoose:
      break;
  }
  return mojom::ComposerMode::kGo;
}

// One fresh grant per askable rail group. Tickets minted for an earlier
// snapshot of this window are revoked first, so a republished snapshot can
// never be asked across with a stale membership. Groups larger than
// AskAcrossTicketStore::kMaxMembers mint no ticket, so they publish no grant
// and the web action stays hidden for them.
std::vector<purposes::AskAcrossGrant> MintAskAcrossGrants(
    BrowserWindowInterface& window,
    base::span<const purposes::PurposeTab> tabs,
    TabStripModel& model) {
  std::vector<purposes::AskAcrossGrant> grants;
  purposes::AskAcrossTicketStore& store = purposes::GetAskAcrossTicketStore();
  store.RevokeWindow(&window);
  const purposes::PurposeStripLayout layout =
      purposes::LayoutPurposeStrip(tabs);
  for (const purposes::PurposeGroup& group : layout.groups) {
    const std::optional<tab_groups::TabGroupPurposeKind> kind =
        purposes::AskablePurposeKind(group.kind);
    if (!kind) {
      continue;
    }
    std::vector<purposes::AskAcrossMember> members;
    for (int32_t id : group.session_ids) {
      tabs::TabInterface* tab = FindSessionTab(model, id);
      content::WebContents* contents = tab ? tab->GetContents() : nullptr;
      content::RenderFrameHost* frame =
          contents ? contents->GetPrimaryMainFrame() : nullptr;
      if (frame) {
        members.push_back({id, frame->GetNavigationId()});
      }
    }
    std::string ticket = store.Mint(&window, window.GetProfile(), *kind,
                                    group.id, std::move(members),
                                    base::TimeTicks::Now());
    if (ticket.empty()) {
      continue;
    }
    purposes::AskAcrossGrant grant;
    grant.kind = *kind;
    grant.purpose_id = group.id;
    grant.session_ids = group.session_ids;
    grant.ticket = std::move(ticket);
    grants.push_back(std::move(grant));
  }
  return grants;
}
#endif

gfx::Rect OverviewBounds(BrowserView* browser_view) {
  constexpr int kWidth = 760;
  constexpr int kHeight = 640;
  const gfx::Rect window =
      browser_view->GetWidget()->GetWindowBoundsInScreen();
  return gfx::Rect(window.x() + (window.width() - kWidth) / 2,
                   window.y() + (window.height() - kHeight) / 2, kWidth,
                   kHeight);
}

}  // namespace

void TabOverviewHost::Show(BrowserWindowInterface* browser) {
  if (!browser) {
    return;
  }
  Profile* profile = browser->GetProfile();
  if (!profile || !profile->IsRegularProfile() || profile->IsOffTheRecord()) {
    return;
  }
  BrowserView* browser_view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!browser_view || !browser_view->GetWidget()) {
    return;
  }
  auto& hosts = Hosts();
  const auto it = hosts.find(browser);
  if (it != hosts.end() && !it->second->closing_ && it->second->widget_) {
    it->second->Publish();
    it->second->widget_->Activate();
    return;
  }
  // make_unique cannot call the private constructor. Show can.
  auto host =
      std::unique_ptr<TabOverviewHost>(new TabOverviewHost(browser_view));
  TabOverviewHost* raw = host.get();
  hosts[browser] = std::move(host);
  raw->Open();
}

void TabOverviewHost::ShowLastActive() {
  if (GlobalBrowserCollection* windows = GlobalBrowserCollection::GetInstance()) {
    Show(windows->GetLastActiveBrowser());
  }
}

TabOverviewHost* TabOverviewHost::GetForTesting(BrowserWindowInterface* browser) {
  const auto it = Hosts().find(browser);
  if (it == Hosts().end() || it->second->closing_) {
    return nullptr;
  }
  return it->second.get();
}

void TabOverviewHost::CloseForTesting() {
  if (widget_) {
    widget_->Close();
  }
}

TabOverviewHost::TabOverviewHost(BrowserView* browser_view)
    : browser_view_(browser_view), browser_(browser_view->browser()) {}

TabOverviewHost::~TabOverviewHost() {
  browser_widget_observation_.Reset();
  if (web_contents()) {
    Observe(nullptr);
  }
}

std::u16string TabOverviewHost::GetWindowTitle() const {
  return u"Tab overview";
}

views::View* TabOverviewHost::GetContentsView() {
  return contents_;
}

void TabOverviewHost::Open() {
  if (views::FocusManager* focus =
          browser_view_->GetWidget()->GetFocusManager()) {
    focus_.SetView(focus->GetFocusedView());
  }
  browser_widget_observation_.Observe(browser_view_->GetWidget());

  auto contents = std::make_unique<views::View>();
  contents->SetLayoutManager(std::make_unique<views::FillLayout>());
  web_view_ = contents->AddChildView(
      std::make_unique<views::WebView>(browser_->GetProfile()));
  contents_ = SetContentsView(std::move(contents));

  widget_ = std::make_unique<views::Widget>();
  views::Widget::InitParams params(
      views::Widget::InitParams::CLIENT_OWNS_WIDGET,
      views::Widget::InitParams::TYPE_WINDOW);
  params.delegate = this;
  params.parent = browser_view_->GetWidget()->GetNativeView();
  params.name = "TabOverview";
  params.bounds = OverviewBounds(browser_view_);
  widget_->Init(std::move(params));
  widget_->MakeCloseSynchronous(
      base::BindOnce(&TabOverviewHost::OnClose, base::Unretained(this)));
  Publish();
  widget_->Show();
  widget_->Activate();
  web_view_->RequestFocus();
}

namespace {

purposes::LooseFilingOffer FilingOffer(const TabStripModel& model) {
  purposes::LooseFilingOffer offer;
#if BUILDFLAG(IS_MAC)
  offer.reason = purposes::LooseFilingDeclineReason(model);
  offer.available = offer.reason.empty();
#else
  // ClusterLooseTabs is Mac-only in purposes/BUILD.gn. The button must not
  // look live on Linux, where ApplyConfirmLoose does not cluster.
  offer.available = false;
  offer.reason = "Filing matches is not available on this computer.";
#endif
  return offer;
}

}  // namespace

void TabOverviewHost::Publish() {
  if (!browser_ || !web_view_ || closing_) {
    return;
  }
  TabStripModel* model = browser_->GetTabStripModel();
  if (!model) {
    return;
  }
  const std::vector<purposes::PurposeTab> tabs = CollectPurposeTabs(*model);
  // The group-wide Ask is live again (review r2 follow-up): the snapshot
  // publishes one fresh single-use grant per askable rail group, minted with
  // the group's exact live membership. Consumption still revalidates every
  // recorded member (navigation and AI admission in this window) and the
  // complete current group before the floor draft is staged.
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  const std::vector<purposes::AskAcrossGrant> grants =
      MintAskAcrossGrants(*browser_, tabs, *model);
  document_url_ = purposes::OverviewDocumentUrl(tabs, FilingOffer(*model),
                                                grants);
#else
  document_url_ = purposes::OverviewDocumentUrl(tabs, FilingOffer(*model));
#endif
  last_fragment_ = std::string(document_url_.ref());
  content::WebContents* contents = web_view_->GetWebContents(document_url_);
  if (!contents) {
    return;
  }
  if (!web_contents()) {
#if BUILDFLAG(IS_MAC)
    magican::theme::AssociateThemeWindow(*contents, *browser_);
    purposes::RegisterOverviewHost(*contents, *browser_);
#endif
    Observe(contents);
  }
  content::NavigationController::LoadURLParams params(document_url_);
  params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  contents->GetController().LoadURLWithParams(params);
}

void TabOverviewHost::DidFinishNavigation(
    content::NavigationHandle* navigation_handle) {
  if (!navigation_handle->HasCommitted() ||
      !navigation_handle->IsInPrimaryMainFrame() || closing_) {
    return;
  }
  const GURL& url = navigation_handle->GetURL();
  if (!chrome::IsPackagedMagicanUiUrl(url) || url.path() != "/tab-overview") {
    return;
  }
  if (url.ref() == last_fragment_) {
    return;
  }
  last_fragment_ = std::string(url.ref());
  HandleRequest(url);
}

void TabOverviewHost::HandleRequest(const GURL& url) {
  const purposes::OverviewRequest request =
      purposes::ParseOverviewFragment(url.ref());
  switch (request.kind) {
    case purposes::OverviewRequestKind::kOpen:
    case purposes::OverviewRequestKind::kIgnore:
      return;
    case purposes::OverviewRequestKind::kLeaveLoose:
      Publish();
      return;
    case purposes::OverviewRequestKind::kConfirmLoose:
      ApplyConfirmLoose();
      Publish();
      return;
    case purposes::OverviewRequestKind::kRest:
      ApplyRest(request.session_id);
      Publish();
      return;
    case purposes::OverviewRequestKind::kFocus:
      if (ApplyFocus(request.session_id)) {
        ScheduleCloseFromDocument();
      } else {
        Publish();
      }
      return;
    case purposes::OverviewRequestKind::kAskAcross:
      ApplyAskAcross(request.ticket);
      return;
    case purposes::OverviewRequestKind::kClose:
      ScheduleCloseFromDocument();
      return;
  }
}

void TabOverviewHost::ApplyRest(int32_t session_id) {
  TabStripModel* model = browser_ ? browser_->GetTabStripModel() : nullptr;
  if (!model) {
    return;
  }
  tabs::TabInterface* tab = FindSessionTab(*model, session_id);
  content::WebContents* contents = tab ? tab->GetContents() : nullptr;
  if (!tab || !contents) {
    return;
  }
  purposes::PurposeTab record;
  record.session_id = session_id;
  record.pinned = tab->IsPinned();
  record.discarded = contents->WasDiscarded();
  if (!purposes::CanRestTab(record)) {
    return;
  }
  // Discard keeps the tab, its session id, and its saved group.
  if (TabListInterface* list = TabListInterface::From(browser_)) {
    list->DiscardTab(tab->GetHandle());
  }
}

bool TabOverviewHost::ApplyFocus(int32_t session_id) {
  TabStripModel* model = browser_ ? browser_->GetTabStripModel() : nullptr;
  if (!model) {
    return false;
  }
  tabs::TabInterface* tab = FindSessionTab(*model, session_id);
  if (!tab) {
    return false;
  }
  const int index = model->GetIndexOfTab(tab);
  if (index == TabStripModel::kNoTab) {
    return false;
  }
  // Let the browser restore focus for the selected tab when it reactivates.
  focus_.SetView(nullptr);
  model->ActivateTabAt(index);
  return true;
}

void TabOverviewHost::ScheduleCloseFromDocument() {
  // Closing destroys the document's WebContents. Leave its navigation callback
  // first, and allow the browser to close or replace this host in the meantime.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&TabOverviewHost::CloseFromDocument,
                                weak_factory_.GetWeakPtr()));
}

void TabOverviewHost::CloseFromDocument() {
  if (widget_ && !closing_) {
    widget_->Close();
  }
}

void TabOverviewHost::ConfirmLooseForTesting() {
  ApplyConfirmLoose();
  Publish();
}

#if BUILDFLAG(IS_MAC)
// The filing job can outlive the window. Look the window up again instead
// of keeping the pointer that started the job.
void TabOverviewHost::PublishOverviewIfOpen(SessionID session) {
  GlobalBrowserCollection* windows = GlobalBrowserCollection::GetInstance();
  if (!windows) {
    return;
  }
  BrowserWindowInterface* browser = windows->FindBrowserWithID(session);
  if (!browser) {
    return;
  }
  const auto it = Hosts().find(browser);
  if (it == Hosts().end() || it->second->closing_) {
    return;
  }
  it->second->Publish();
}
#endif

void TabOverviewHost::ApplyConfirmLoose() {
#if BUILDFLAG(IS_MAC)
  TabStripModel* model = browser_ ? browser_->GetTabStripModel() : nullptr;
  if (model && purposes::CanClusterLooseTabs(*model)) {
    const SessionID session = browser_->GetSessionID();
    purposes::ClusterLooseTabs(
        *model,
        base::BindOnce(&TabOverviewHost::PublishOverviewIfOpen, session));
  }
#else
  // ClusterLooseTabs is Mac-only in purposes/BUILD.gn. Confirm is still a
  // separate action from opening. Linux does not cluster until that helper
  // exists on Linux.
#endif
}

void TabOverviewHost::ApplyAskAcross(std::string_view ticket) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  TabStripModel* model = browser_ ? browser_->GetTabStripModel() : nullptr;
  if (!browser_ || !model) {
    return;
  }
  // Single use and bound to this window and profile; a presented ticket is
  // burned whatever the revalidation outcome, so it cannot be retried.
  purposes::AskAcrossTicketEntry entry;
  if (!purposes::GetAskAcrossTicketStore().Consume(
          ticket, browser_, browser_->GetProfile(), base::TimeTicks::Now(),
          entry)) {
    Publish();
    return;
  }
  // Same-window membership, document revision and AI admission: every
  // recorded member must still be a live tab in this window showing the
  // recorded navigation, and none may be marked No AI.
  for (const purposes::AskAcrossMember& member : entry.members) {
    tabs::TabInterface* tab = FindSessionTab(*model, member.session_id);
    content::WebContents* contents = tab ? tab->GetContents() : nullptr;
    content::RenderFrameHost* frame =
        contents && !contents->WasDiscarded()
            ? contents->GetPrimaryMainFrame()
            : nullptr;
    if (!frame || frame->GetNavigationId() != member.navigation_id ||
        NoAiTab(contents)) {
      Publish();
      return;
    }
  }
  // Membership drift since mint: the overview observes its own document, so
  // reassigning a tab's purpose — or joining another tab to the group —
  // refreshes neither the recorded navigation ids nor the overview. The
  // complete current group must match the minted set exactly.
  if (!purposes::AskAcrossMembershipCurrent(entry, CollectPurposeTabs(*model))) {
    Publish();
    return;
  }
  // One reviewed draft; the user types the ask. Never submits a run. The
  // purpose id is a record, capped so the prefill stays a bounded draft.
  std::string purpose = entry.purpose_id;
  if (purpose.size() > 128) {
    purpose.resize(128);
  }
  const std::string text = "Ask across " + purpose + " (" +
                           std::to_string(entry.members.size()) + " tabs): ";
  // The exact admitted group rides with the draft as typed members — the
  // same {session_id, navigation_id} pairs just revalidated above — not just
  // the prefill text. The store caps the list at kMaxMembers, so this stays
  // bounded.
  std::vector<composer::AskAcrossDraftMember> members;
  members.reserve(entry.members.size());
  for (const purposes::AskAcrossMember& member : entry.members) {
    members.push_back({member.session_id, member.navigation_id});
  }
  composer::OpenAskAcrossFloorDraft(
      *browser_, text, AskAcrossComposerMode(entry.kind), std::move(members),
      base::BindOnce(&TabOverviewHost::OnAskAcrossDraftReply,
                     weak_factory_.GetWeakPtr()));
#else
  // The composer staging path is Mac/Linux-only (composer/BUILD.gn), so no
  // grants are minted elsewhere and nothing here can stage a draft.
  Publish();
#endif
}

void TabOverviewHost::OnAskAcrossDraftReply(bool delivered) {
  if (closing_) {
    return;
  }
  if (delivered) {
    ScheduleCloseFromDocument();
  } else {
    Publish();
  }
}

void TabOverviewHost::RestoreFocus() {
  if (views::View* view = focus_.view()) {
    view->RequestFocus();
  }
  if (browser_view_ && browser_view_->GetWidget() &&
      !browser_view_->GetWidget()->IsClosed()) {
    browser_view_->GetWidget()->Activate();
  }
}

void TabOverviewHost::OnClose(views::Widget::ClosedReason reason) {
  if (closing_) {
    return;
  }
  closing_ = true;
  RestoreFocus();
  BrowserWindowInterface* browser = browser_;
  TabOverviewHost* self = this;
  widget_.reset();
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](BrowserWindowInterface* browser, TabOverviewHost* self) {
                       auto& hosts = Hosts();
                       const auto it = hosts.find(browser);
                       if (it != hosts.end() && it->second.get() == self) {
                         hosts.erase(it);
                       }
                     },
                     browser, self));
}

void TabOverviewHost::OnWidgetDestroying(views::Widget* widget) {
  if (!browser_view_ || widget != browser_view_->GetWidget()) {
    return;
  }
  browser_widget_observation_.Reset();
  browser_view_ = nullptr;
  if (widget_ && !closing_) {
    widget_->Close();
  }
}

void TabOverviewHost::WidgetIsZombie(views::Widget* widget) {
  if (widget == widget_.get()) {
    OnClose(views::Widget::ClosedReason::kUnspecified);
  }
}

}  // namespace magican
