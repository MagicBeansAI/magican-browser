// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/magican_menu_observer.h"

#include <utility>

#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/magican/menus/assist_payloads.h"
#include "chrome/browser/magican/menus/menu_actions.h"
#include "chrome/browser/magican/menus/thread_ask_handler.h"
#include "chrome/browser/magican/menus/menus_bridge.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/grit/generated_resources.h"
#include "components/renderer_context_menu/render_view_context_menu_proxy.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/base_window.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/gfx/geometry/rect.h"

namespace magican::menus {

namespace {

// The extension's `tab` for a click in `contents`, plus the window centre
// (contextual_assist_menu.js:97-118).
void FillTabFields(content::WebContents* contents, MenuClick& click) {
  if (!contents) {
    return;
  }
  // A menu inside a guest (the PDF viewer) still belongs to the tab around
  // it, which is the `tab` the extension got.
  contents = contents->GetOutermostWebContents();
  click.tab_title = contents->GetTitle();
  click.tab_url = contents->GetLastCommittedURL();
  const SessionID tab_id = sessions::SessionTabHelper::IdForTab(contents);
  if (tab_id.is_valid()) {
    click.tab_id = tab_id.id();
  }
  const SessionID window_id =
      sessions::SessionTabHelper::IdForWindowContainingTab(contents);
  if (window_id.is_valid()) {
    click.window_id = window_id.id();
  }
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  BrowserWindowInterface* window =
      tab ? tab->GetBrowserWindowInterface() : nullptr;
  ui::BaseWindow* base_window = window ? window->GetWindow() : nullptr;
  if (!base_window) {
    // The host gateway falls back to the monitor centre.
    return;
  }
  const gfx::Rect bounds = base_window->GetBounds();
  if (bounds.width() > 0 && bounds.height() > 0) {
    click.anchor_x = bounds.x() + bounds.width() / 2.0;
    click.anchor_y = bounds.y() + bounds.height() / 2.0;
  }
}

}  // namespace

MagicanMenuObserver::MagicanMenuObserver(RenderViewContextMenuProxy* proxy)
    : proxy_(proxy) {}

MagicanMenuObserver::~MagicanMenuObserver() = default;

// static
bool MagicanMenuObserver::ShouldShow(content::BrowserContext* context) {
  return IsNativeAutomationEnabled() && IsAutomationProfile(context);
}

void MagicanMenuObserver::InitMenu(const content::ContextMenuParams& params) {
  params_.emplace(params);
  const bool ask = ShowsAskItem(params);
  const bool ask_page = ShowsAskPageItem(params);
  const bool notes = ShowsNotesItem(params);
  if (!ask && !ask_page && !notes) {
    return;
  }
  if (ask || ask_page) {
    if (auto* frame = proxy_->GetRenderFrameHost()) {
      ask_document_ = frame->GetWeakDocumentPtr();
    }
  }
  // Extension items start after a separator too.
  proxy_->AddSeparator();
  if (ask) {
    proxy_->AddMenuItem(
        IDC_CONTENT_CONTEXT_MAGICAN_ASK,
        l10n_util::GetStringUTF16(IDS_CONTENT_CONTEXT_MAGICAN_ASK));
  }
  if (ask_page) {
    proxy_->AddMenuItem(
        IDC_CONTENT_CONTEXT_MAGICAN_ASK_PAGE,
        l10n_util::GetStringUTF16(IDS_CONTENT_CONTEXT_MAGICAN_ASK_PAGE));
  }
  if (notes) {
    proxy_->AddMenuItem(
        IDC_CONTENT_CONTEXT_MAGICAN_SAVE_TO_NOTES,
        l10n_util::GetStringUTF16(IDS_CONTENT_CONTEXT_MAGICAN_SAVE_TO_NOTES));
  }
}

bool MagicanMenuObserver::IsCommandIdSupported(int command_id) {
  return command_id == IDC_CONTENT_CONTEXT_MAGICAN_ASK ||
         command_id == IDC_CONTENT_CONTEXT_MAGICAN_ASK_PAGE ||
         command_id == IDC_CONTENT_CONTEXT_MAGICAN_SAVE_TO_NOTES;
}

bool MagicanMenuObserver::IsCommandIdEnabled(int command_id) {
  return IsCommandIdSupported(command_id);
}

void MagicanMenuObserver::ExecuteCommand(int command_id) {
  // The automation profile may have been unloaded or replaced since the menu
  // opened.
  if (!params_ || !ShouldShow(proxy_->GetBrowserContext())) {
    return;
  }
  MenuClick click;
  click.selection_text = params_->selection_text;
  click.document = ask_document_;
  click.editable = params_->is_editable;
  click.page_url = params_->page_url;
  click.frame_url = params_->frame_url;
  FillTabFields(proxy_->GetWebContents(), click);

  switch (command_id) {
    case IDC_CONTENT_CONTEXT_MAGICAN_ASK: {
      // The frame the menu opened in (the extension's info.frameId).
      content::RenderFrameHost* frame = proxy_->GetRenderFrameHost();
      if (!click.selection_text.empty() &&
          ThreadAskHandler::TryOpen(proxy_->GetWebContents(), frame,
                                    /*require_selection=*/true)) {
        return;
      }
      RunAskFromMenu(std::move(click), frame
                                           ? frame->GetGlobalId()
                                           : content::GlobalRenderFrameHostId());
      return;
    }
    case IDC_CONTENT_CONTEXT_MAGICAN_ASK_PAGE:
      if (ThreadAskHandler::TryOpen(proxy_->GetWebContents(), nullptr,
                                    /*require_selection=*/false)) {
        return;
      }
      RunAskAboutPage(std::move(click));
      return;
    case IDC_CONTENT_CONTEXT_MAGICAN_SAVE_TO_NOTES:
      RunSaveSelectionToNotes(std::move(click));
      return;
    default:
      return;
  }
}

}  // namespace magican::menus
