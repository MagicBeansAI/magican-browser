// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/location_bar/doors_host.h"

#include <map>
#include <utility>

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/task/sequenced_task_runner.h"
#include "build/build_config.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/location_bar/doors_request.h"
#include "chrome/browser/ui/views/side_panel/magican/magican_side_panel_coordinator.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/site_instance.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/accelerators/accelerator_manager.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/layout/fill_layout.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/startup/doors_document.h"
#include "chrome/browser/ui/browser_init_state.h"
#endif

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#endif

namespace magican {
namespace {

std::map<BrowserWindowInterface*, std::unique_ptr<DoorsHost>>& Hosts() {
  static base::NoDestructor<
      std::map<BrowserWindowInterface*, std::unique_ptr<DoorsHost>>>
      hosts;
  return *hosts;
}

gfx::Rect DoorsBounds(BrowserView* browser_view) {
  constexpr int kWidth = 420;
  constexpr int kHeight = 520;
  const gfx::Rect window =
      browser_view->GetWidget()->GetWindowBoundsInScreen();
  return gfx::Rect(window.x() + (window.width() - kWidth) / 2,
                   window.y() + (window.height() - kHeight) / 2, kWidth,
                   kHeight);
}

}  // namespace

ui::Accelerator DoorsHost::LoomShortcut() {
  return ui::Accelerator(ui::VKEY_L, ui::EF_PLATFORM_ACCELERATOR |
                                         ui::EF_ALT_DOWN | ui::EF_SHIFT_DOWN);
}

bool DoorsHost::CloseIfOpen(BrowserWindowInterface* browser) {
  const auto it = Hosts().find(browser);
  if (it == Hosts().end() || it->second->closing_ || !it->second->widget_) {
    return false;
  }
  it->second->widget_->Close();
  return true;
}

void DoorsHost::Show(BrowserWindowInterface* browser) {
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
    it->second->widget_->Activate();
    if (it->second->web_view_) {
      it->second->web_view_->RequestFocus();
    }
    return;
  }
  // make_unique cannot call the private constructor. Show can.
  auto host = std::unique_ptr<DoorsHost>(new DoorsHost(browser_view));
  DoorsHost* raw = host.get();
  hosts[browser] = std::move(host);
  raw->Open();
}

DoorsHost* DoorsHost::GetForTesting(BrowserWindowInterface* browser) {
  const auto it = Hosts().find(browser);
  if (it == Hosts().end() || it->second->closing_) {
    return nullptr;
  }
  return it->second.get();
}

void DoorsHost::CloseForTesting() {
  if (widget_) {
    widget_->Close();
  }
}

DoorsHost::DoorsHost(BrowserView* browser_view)
    : browser_view_(browser_view), browser_(browser_view->browser()) {}

DoorsHost::~DoorsHost() = default;

std::u16string DoorsHost::GetWindowTitle() const {
  return u"Home";
}

views::View* DoorsHost::GetContentsView() {
  return contents_;
}

void DoorsHost::Open() {
  if (browser_view_ && browser_view_->GetWidget() &&
      browser_view_->GetWidget()->GetFocusManager()) {
    focus_.SetView(browser_view_->GetWidget()->GetFocusManager()->GetFocusedView());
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
  params.name = "Home";
  params.bounds = DoorsBounds(browser_view_);
  widget_->Init(std::move(params));
  if (browser_view_->HasLeftLoomShortcut()) {
    auto* focus_manager = widget_->GetFocusManager();
    focus_manager->RegisterAccelerator(
        LoomShortcut(), ui::AcceleratorManager::kNormalPriority, this);
    focus_manager->RegisterAccelerator(
        ui::Accelerator(ui::VKEY_ESCAPE, ui::EF_NONE),
        ui::AcceleratorManager::kNormalPriority, this);
    web_view_->SetAcceleratorHandling(
        views::WebContentsAcceleratorHandling::kEnabled);
    web_view_->SetOnEscCallback(base::BindRepeating(
        [](base::WeakPtr<DoorsHost> host) {
          return host && host->CloseForShortcut();
        },
        weak_factory_.GetWeakPtr()));
  }
  widget_->MakeCloseSynchronous(
      base::BindOnce(&DoorsHost::OnClose, base::Unretained(this)));
#if BUILDFLAG(IS_MAC)
  if (auto* init = BrowserInitState::From(browser_)) {
    // The renderer's initial identity belongs to this document. Reopen
    // with a fresh document if the window acquires a Workspace fence.
    workspace_fence_subscription_ =
        init->ObserveMagicanWorkspaceFence(base::BindRepeating(
            &DoorsHost::CloseFromDocument, weak_factory_.GetWeakPtr()));
  }
#endif
  LoadDocument();
  widget_->Show();
  widget_->Activate();
  web_view_->RequestFocus();
}

void DoorsHost::LoadDocument() {
  if (!browser_ || !web_view_ || closing_) {
    return;
  }
  document_url_ =
      GURL(std::string(chrome::kPackagedMagicanUiOrigin) + "/home");
  last_fragment_.clear();
  if (!web_contents()) {
    Profile* profile = browser_->GetProfile();
    content::WebContents::CreateParams create(profile);
    create.site_instance =
        content::SiteInstance::CreateForURL(profile, document_url_);
    create.main_frame_name = kFrameName;
    auto contents = content::WebContents::Create(create);
#if BUILDFLAG(IS_MAC)
    startup::RegisterDoorsDocument(*contents, *browser_);
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    magican::theme::AssociateThemeWindow(*contents, *browser_);
#endif
    Observe(contents.get());
    web_view_->SetOwnedWebContents(std::move(contents));
  }
  content::NavigationController::LoadURLParams params(document_url_);
  params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  web_contents()->GetController().LoadURLWithParams(params);
}

void DoorsHost::DidFinishNavigation(
    content::NavigationHandle* navigation_handle) {
  if (!navigation_handle->HasCommitted() ||
      !navigation_handle->IsSameDocument() ||
      !navigation_handle->IsInPrimaryMainFrame() || closing_) {
    return;
  }
  const GURL& url = navigation_handle->GetURL();
  if (!chrome::IsPackagedMagicanUiUrl(url) || url.path() != "/doors") {
    return;
  }
  if (url.ref() == last_fragment_) {
    return;
  }
  last_fragment_ = std::string(url.ref());
  if (auto* frame = navigation_handle->GetRenderFrameHost()) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&DoorsHost::DispatchRequest, weak_factory_.GetWeakPtr(),
                       frame->GetWeakDocumentPtr(), url));
  }
}

void DoorsHost::DispatchRequest(content::WeakDocumentPtr document, GURL url) {
  auto* frame = document.AsRenderFrameHostIfValid();
  if (closing_ || !frame || !frame->IsInPrimaryMainFrame() ||
      frame->GetLastCommittedURL() != url) {
    return;
  }
  HandleRequest(url);
}

void DoorsHost::HandleRequest(const GURL& url) {
  const DoorsRequest request = ParseDoorsFragment(url.ref());
  switch (request.kind) {
    case DoorsRequestKind::kOpen:
    case DoorsRequestKind::kIgnore:
      return;
    case DoorsRequestKind::kFocusLoom:
      FocusLoomFromDocument();
      return;
    case DoorsRequestKind::kOpenRoute:
      OpenRouteFromDocument(request.route);
      return;
    case DoorsRequestKind::kClose:
      CloseFromDocument();
      return;
  }
}

void DoorsHost::FocusLoomFromDocument() {
  if (closing_ || !browser_view_) {
    return;
  }
  // The admitted Doors document only requests this in Work or Power. Let
  // the popup relinquish focus before focusing the selected Loom host.
  focus_loom_on_close_ = true;
  CloseFromDocument();
}

void DoorsHost::OpenRouteFromDocument(std::string route) {
  if (closing_ || !browser_) {
    return;
  }
  const GURL url = DoorsRouteUrl(route);
  if (!url.is_valid()) {
    return;
  }
  // A new Magican tab. The web tab that was open stays in the strip.
  NavigateParams params(browser_, url, ui::PAGE_TRANSITION_LINK);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  ::Navigate(&params);
}

void DoorsHost::CloseFromDocument() {
  if (widget_ && !closing_) {
    widget_->Close();
  }
}

void DoorsHost::RestoreFocus() {
  if (!browser_view_ || !browser_view_->GetWidget() ||
      browser_view_->GetWidget()->IsClosed()) {
    return;
  }
  browser_view_->GetWidget()->Activate();
  if (views::View* view = focus_.view()) {
    if (view->IsDrawn()) {
      view->RequestFocus();
    } else {
      // The rail can reserve space while the popup is open, hiding its button.
      browser_view_->SetFocusToLocationBar(/*is_user_initiated=*/false);
    }
  }
}

void DoorsHost::OnClose(views::Widget::ClosedReason reason) {
  if (closing_) {
    return;
  }
  closing_ = true;
  weak_factory_.InvalidateWeakPtrs();
#if BUILDFLAG(IS_MAC)
  workspace_fence_subscription_ = {};
#endif
  BrowserWindowInterface* browser = browser_;
  DoorsHost* self = this;
  widget_.reset();
  RestoreFocus();
  if (focus_loom_on_close_ && browser_view_ &&
      BrowserView::ShouldUseLoomFallback(browser_view_->FocusLeftLoom())) {
    if (auto* coordinator = MagicanSidePanelCoordinator::From(browser_)) {
      coordinator->FocusLoom();
    }
  }
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](BrowserWindowInterface* browser, DoorsHost* self) {
                       auto& hosts = Hosts();
                       const auto it = hosts.find(browser);
                       if (it != hosts.end() && it->second.get() == self) {
                         hosts.erase(it);
                       }
                     },
                     browser, self));
}

void DoorsHost::OnWidgetDestroying(views::Widget* widget) {
  if (!browser_view_ || widget != browser_view_->GetWidget()) {
    return;
  }
  browser_widget_observation_.Reset();
  browser_view_ = nullptr;
  if (widget_ && !closing_) {
    widget_->Close();
  }
}

bool DoorsHost::AcceleratorPressed(const ui::Accelerator& accelerator) {
  return accelerator.IsRepeat() || CloseForShortcut();
}

bool DoorsHost::CloseForShortcut() {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&DoorsHost::CloseFromDocument,
                                weak_factory_.GetWeakPtr()));
  return true;
}

bool DoorsHost::CanHandleAccelerators() const {
  return widget_ && !closing_;
}

void DoorsHost::WidgetIsZombie(views::Widget* widget) {
  if (widget == widget_.get()) {
    OnClose(views::Widget::ClosedReason::kUnspecified);
  }
}

}  // namespace magican
