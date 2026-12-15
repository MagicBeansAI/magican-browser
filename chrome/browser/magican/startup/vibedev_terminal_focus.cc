// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/vibedev_terminal_focus.h"

#include "base/callback_list.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "build/build_config.h"
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/startup/workspace_session.h"
#elif BUILDFLAG(IS_LINUX)
#include <string>

#include "chrome/browser/magican/startup/linux_workspace_window_session.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "content/public/browser/web_contents_user_data.h"
#include "net/base/url_util.h"
#endif
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/document_user_data.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/base_window.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::startup {
namespace {

#if BUILDFLAG(IS_LINUX)
class BoundStudioTerminal
    : public content::WebContentsUserData<BoundStudioTerminal> {
 public:
  bool Matches(const BrowserWindowInterface& window, const GURL& url) const {
    std::string project;
    return LinuxWorkspaceWindowSession::CurrentKey(window) == key_ &&
           net::GetValueForKeyInQuery(url, "project", &project) &&
           project == project_;
  }

 private:
  friend class content::WebContentsUserData<BoundStudioTerminal>;
  BoundStudioTerminal(content::WebContents* contents,
                      const base::UnguessableToken& key,
                      std::string_view project)
      : WebContentsUserData(*contents), key_(key), project_(project) {}

  const base::UnguessableToken key_;
  const std::string project_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(BoundStudioTerminal);
#endif

BrowserWindowInterface* TerminalWindow(content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* tab =
      contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!window || window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !window->GetProfile()->IsRegularProfile() ||
      window->GetProfile()->IsOffTheRecord() || window->IsDeleteScheduled()) {
    return nullptr;
  }
#if BUILDFLAG(IS_MAC)
  if (RequiresWorkspaceWindowSession(*window) &&
      !WorkspaceSessionForWindow(*window)) {
    return nullptr;
  }
#elif BUILDFLAG(IS_LINUX)
  const auto* init = BrowserInitState::From(window);
  if (!init) {
    return nullptr;
  }
  if (init->RequiresMagicanWorkspaceSession()) {
    const auto* pin = BoundStudioTerminal::FromWebContents(contents);
    if (!pin || !pin->Matches(*window, frame.GetLastCommittedURL())) {
      return nullptr;
    }
  }
#endif
  return window;
}

bool IsFocusedPrimaryFrame(content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* view = frame.GetView();
  return contents && contents->GetFocusedFrame() == &frame && view &&
         view->HasFocus() && !contents->GetController().GetPendingEntry();
}

class VibeDevTerminalDocument
    : public content::DocumentUserData<VibeDevTerminalDocument>,
      public content::WebContentsObserver {
 public:
  ~VibeDevTerminalDocument() override = default;

  void Claim(BrowserWindowInterface& window, const GURL& url) {
    owner_ = window.GetWeakPtr();
    url_ = url;
  }

  void Clear() {
    owner_.reset();
    url_ = GURL();
  }

  bool Owns(BrowserWindowInterface& window, const GURL& url) const {
    return owner_.get() == &window && url_ == url;
  }

 private:
  friend class content::DocumentUserData<VibeDevTerminalDocument>;

  explicit VibeDevTerminalDocument(content::RenderFrameHost* frame)
      : DocumentUserData(frame),
        WebContentsObserver(content::WebContents::FromRenderFrameHost(frame)) {
    if (auto* tab = tabs::TabInterface::MaybeGetFromContents(web_contents())) {
      deactivation_ = tab->RegisterWillDeactivate(
          base::BindRepeating([](VibeDevTerminalDocument* document,
                                 tabs::TabInterface*) { document->Clear(); },
                              base::Unretained(this)));
      detachment_ = tab->RegisterWillDetach(base::BindRepeating(
          [](VibeDevTerminalDocument* document, tabs::TabInterface*,
             tabs::TabInterface::DetachReason) { document->Clear(); },
          base::Unretained(this)));
    }
  }

  void DidStartNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame()) {
      Clear();
    }
  }
  void OnWebContentsLostFocus(content::RenderWidgetHost*) override { Clear(); }
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override {
    Clear();
  }

  base::WeakPtr<BrowserWindowInterface> owner_;
  GURL url_;
  base::CallbackListSubscription deactivation_;
  base::CallbackListSubscription detachment_;

  DOCUMENT_USER_DATA_KEY_DECL();
};

DOCUMENT_USER_DATA_KEY_IMPL(VibeDevTerminalDocument);

}  // namespace

#if BUILDFLAG(IS_LINUX)
void BindLinuxWorkspaceStudioTerminal(content::WebContents& contents,
                                      const base::UnguessableToken& key,
                                      std::string_view project) {
  BoundStudioTerminal::CreateForWebContents(&contents, key, project);
}
#endif

bool IsVibeDevTerminalDocument(content::RenderFrameHost& frame) {
  const GURL& url = frame.GetLastCommittedURL();
  return base::FeatureList::IsEnabled(
             chrome::features::kMagicanVibeDevTerminalKeys) &&
         frame.IsActive() && frame.IsInPrimaryMainFrame() &&
         !frame.IsErrorDocument() && !frame.GetParentOrOuterDocument() &&
         frame.GetWebUI() && chrome::IsPackagedMagicanUiUrl(url) &&
         frame.GetLastCommittedOrigin().IsSameOriginWith(url) &&
         url.path() == "/vibe" && TerminalWindow(frame);
}

bool ReportVibeDevTerminalFocus(content::RenderFrameHost& frame, bool focused) {
  if (auto* document = VibeDevTerminalDocument::GetForCurrentDocument(&frame)) {
    document->Clear();
  }
  if (!IsVibeDevTerminalDocument(frame)) {
    return false;
  }
  auto* window = TerminalWindow(frame);
  if (!focused) {
    return true;
  }
  if (!window || !window->GetWindow() || !window->GetWindow()->IsActive() ||
      !IsFocusedPrimaryFrame(frame)) {
    return false;
  }
  VibeDevTerminalDocument::GetOrCreateForCurrentDocument(&frame)->Claim(
      *window, frame.GetLastCommittedURL());
  return true;
}

bool ShouldYieldVibeDevTerminalShortcut(BrowserWindowInterface& window,
                                        const ui::Accelerator& accelerator) {
  constexpr int kKeyModifiers = ui::EF_COMMAND_DOWN | ui::EF_CONTROL_DOWN |
                                ui::EF_ALT_DOWN | ui::EF_SHIFT_DOWN |
                                ui::EF_FUNCTION_DOWN | ui::EF_ALTGR_DOWN |
                                ui::EF_MOD3_DOWN;
  const int modifiers = accelerator.modifiers() & kKeyModifiers;
#if BUILDFLAG(IS_LINUX)
  // The browser reserves these Ctrl chords on Linux. Let xterm receive the
  // normal control bytes while a Studio terminal owns focus. Meta still
  // supplies Studio's clear and find actions when the desktop delivers it.
  const bool yields = modifiers == ui::EF_CONTROL_DOWN ||
                      modifiers == ui::EF_COMMAND_DOWN;
#else
  const bool yields = modifiers == ui::EF_COMMAND_DOWN;
#endif
  if (!base::FeatureList::IsEnabled(
          chrome::features::kMagicanVibeDevTerminalKeys) ||
      !yields ||
      (accelerator.key_code() != ui::VKEY_K &&
       accelerator.key_code() != ui::VKEY_F) ||
      !window.GetWindow() || !window.GetWindow()->IsActive() ||
      !window.GetTabStripModel()) {
    return false;
  }
  auto* contents = window.GetTabStripModel()->GetActiveWebContents();
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  const auto* document =
      frame ? VibeDevTerminalDocument::GetForCurrentDocument(frame) : nullptr;
  return document && IsVibeDevTerminalDocument(*frame) &&
         document->Owns(window, frame->GetLastCommittedURL()) &&
         IsFocusedPrimaryFrame(*frame);
}

}  // namespace magican::startup
