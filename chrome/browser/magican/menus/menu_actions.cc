// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/menu_actions.h"

#include <cstdint>
#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/logging.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/menus/contextual_assist_control.h"
#include "chrome/browser/magican/menus/contextual_assist_dom.h"
#include "chrome/browser/magican/menus/host_gateway_client.h"
#include "chrome/browser/magican/menus/menus_bridge.h"
#include "chrome/browser/magican/menus/thread_ask_handler.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"

#if BUILDFLAG(IS_MAC)
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#endif

namespace magican::menus {

namespace {

// The extension awaited its content script with no deadline
// (contextual_assist_menu.js:121). A deadline is still needed here, so it is
// generous; past it the frame counts as unverified.
constexpr base::TimeDelta kAskContextTimeout = base::Seconds(2);

bool MayReadMenuSource(content::RenderFrameHost* frame) {
  auto* contents =
      frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
  return contents && !NoAiTab(contents->GetOutermostWebContents());
}

void PostMenuOpen(base::DictValue payload, content::RenderFrameHost& frame) {
  if (!MayReadMenuSource(&frame)) {
    return;
  }
#if BUILDFLAG(IS_MAC)
  auto token = PrepareContextualAssistMenuProbe(frame, payload);
  if (!token) {
    return;
  }
  PostContextualAssistOpen(
      base::DictValue().Set("browserAssistProbe", std::move(*token)));
#else
  PostContextualAssistOpen(std::move(payload));
#endif
}

bool Admitted(const MenuClick& click,
              content::RenderFrameHost* frame,
              content::GlobalRenderFrameHostId frame_id,
              int64_t navigation_id,
              const std::optional<base::DictValue>& context) {
  const bool same_document = frame && frame->GetGlobalId() == frame_id;
  const bool same_navigation =
      frame && frame->GetNavigationId() == navigation_id;
  const bool url_still_matches =
      frame && (click.frame_url.is_empty() ||
                click.frame_url == frame->GetLastCommittedURL());
  const std::optional<bool> secure =
      context ? context->FindBool("secure") : std::nullopt;
  return SelectionProbeAdmits(MayReadMenuSource(frame), same_document,
                              same_navigation, url_still_matches, secure);
}

void OnAskContext(MenuClick click,
                  content::GlobalRenderFrameHostId frame_id,
                  int64_t navigation_id,
                  std::string action_id,
                  bool open_menu,
                  std::optional<base::DictValue> context) {
  auto* frame = click.document.AsRenderFrameHostIfValid();
  const bool same_document = frame && frame->GetGlobalId() == frame_id;
  const bool same_navigation =
      frame && frame->GetNavigationId() == navigation_id;
  const bool url_still_matches =
      frame && (click.frame_url.is_empty() ||
                click.frame_url == frame->GetLastCommittedURL());
  const std::optional<bool> secure =
      context ? context->FindBool("secure") : std::nullopt;
  // An explicit secure answer posts a quiet refusal. Field text, the title,
  // and the page and frame locations stay out. A frame that no longer
  // matches sends nothing. Every other failure still posts admission-failed.
  if (secure == true) {
    if (!MayReadMenuSource(frame) || !same_document || !same_navigation ||
        !url_still_matches) {
      return;
    }
    auto refusal = BuildAdmissionFailurePayload(click);
    if (refusal) {
      refusal->Set("state", "secure");
      refusal->Set("display", "menu");
      refusal->Remove("windowTitle");
      refusal->Remove("url");
      refusal->Remove("frameUrl");
      PostMenuOpen(std::move(*refusal), *frame);
    }
    return;
  }
  if (frame && context &&
      Admitted(click, frame, frame_id, navigation_id, context)) {
    std::optional<base::DictValue> payload = BuildAskPayload(click, &*context);
    if (!payload) {
      // Nothing to assist with. An explicit secure answer already opened
      // above (contextual_assist_menu.js:122-124, :129).
      return;
    }
    if (!action_id.empty()) {
      payload->Set("actionId", action_id);
    }
    if (open_menu || !action_id.empty()) {
      payload->Set("display", "menu");
    }
    PostMenuOpen(std::move(*payload), *frame);
    return;
  }
  // The frame is still this document, but the answer was missing or not
  // admitted. Tell the menu, without the selection.
  if (!same_document || !same_navigation || !url_still_matches) {
    LOG(WARNING) << "magican menus: could not confirm the field is not "
                    "secure, so Ask sent nothing";
    return;
  }
  std::optional<base::DictValue> failure = BuildAdmissionFailurePayload(click);
  if (!failure) {
    return;
  }
  failure->Set("display", "menu");
  failure->Set("retryAction", action_id);
  failure->Set("retryEditable", click.editable);
  PostMenuOpen(std::move(*failure), *frame);
}

void RunSelectionAssist(MenuClick click,
                        content::GlobalRenderFrameHostId frame,
                        std::string action_id,
                        bool open_menu) {
  auto* host = click.document.AsRenderFrameHostIfValid();
  if (!MayReadMenuSource(host) || host->GetGlobalId() != frame ||
      (!click.frame_url.is_empty() &&
       click.frame_url != host->GetLastCommittedURL())) {
    return;
  }
  const content::GlobalRenderFrameHostId frame_id = host->GetGlobalId();
  const int64_t navigation_id = host->GetNavigationId();
  RunAssistScriptInFrame(
      host, AssistScript::kContext, kAskContextTimeout,
      base::BindOnce(&OnAskContext, std::move(click), frame_id, navigation_id,
                     std::move(action_id), open_menu));
}

// The packaged floor owns chat (PackagedMagicanFloorOwnsChat; the side panel
// coordinator's UsesFloorChat() wraps the same check). On the floor the page
// and selection Ask entries belong to the Composer, so they route through
// the same capture/claim plumbing as the native Thread Ask instead of
// posting a contextual-assist open to the desktop Assist panel; that panel
// path remains only where the floor does not own chat. A capture that
// refuses after it starts (secure field, a selection that did not answer)
// shows the coordinator's Ask-unavailable toast; one that cannot start
// (Web Store, capture feature off) no-ops. The panel is not a fallback once
// the floor owns the Ask.
bool RouteAskToFloor(const MenuClick& click,
                     content::RenderFrameHost* selection_frame,
                     bool require_selection = false,
                     std::string draft_prompt = {}) {
  if (!chrome::PackagedMagicanFloorOwnsChat(chrome::GetMagicanUiOrigin())) {
    return false;
  }
  auto* document = click.document.AsRenderFrameHostIfValid();
  auto* contents =
      document ? content::WebContents::FromRenderFrameHost(document) : nullptr;
  if (contents) {
    ThreadAskHandler::TryOpen(contents, selection_frame, require_selection,
                              draft_prompt);
  }
  return true;
}

void SaveSelectionOverControlConnection(content::RenderFrameHost& frame,
                                        const std::string& capture_id,
                                        base::DictValue payload) {
  AutomationLink* link = GetAutomationLink();
  const auto* text = payload.FindString("text");
  if (link && text && link->HasVerifiedControlConnection() &&
      TrackSelectionSaveReceipt(frame, capture_id, *text)) {
    payload.Set("receipt_requested", true);
  }
  if (!link || !link->SendControlEvent(kSaveSelectionToNotesEvent, payload)) {
    LOG(WARNING) << "magican menus: no Magician control connection took the "
                    "event, so the selection was not saved to Notes";
  }
}

#if BUILDFLAG(IS_MAC)
tabs::TabInterface* SelectionTab(content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  return contents ? tabs::TabInterface::MaybeGetFromContents(contents)
                  : nullptr;
}

void SaveSelectionInWindow(
    base::WeakPtr<BrowserWindowInterface> window,
    scoped_refptr<startup::WorkspaceWindowSession> session,
    content::RenderFrameHost& frame,
    const std::string& capture_id,
    base::DictValue payload) {
  auto* tab = SelectionTab(frame);
  if (!window || window->IsDeleteScheduled() || !tab ||
      tab->GetBrowserWindowInterface() != window.get() ||
      startup::WorkspaceSessionForWindow(*window) != session) {
    return;
  }
  if (!session) {
    if (!startup::RequiresWorkspaceWindowSession(*window)) {
      SaveSelectionOverControlConnection(frame, capture_id, std::move(payload));
    }
    return;
  }
  if (!window->IsActive() || window->GetActiveTabInterface() != tab ||
      tab->GetContents()->GetController().GetPendingEntry()) {
    return;
  }
  auto body = base::WriteJson(payload);
  if (!body) {
    return;
  }
  const auto* text = payload.FindString("text");
  if (text) {
    TrackSelectionSaveReceipt(frame, capture_id, *text);
  }
  auto write = base::BindOnce(
      [](scoped_refptr<startup::WorkspaceWindowSession> session,
         std::string body, const std::string& capture_id) {
        const auto response =
            session->Request("POST", "/api/magician/v2/notes/capture-selection",
                             std::move(body));
        const auto receipt = response && response->status == 200
                                 ? base::JSONReader::ReadDict(
                                       response->body, base::JSON_PARSE_RFC)
                                 : std::nullopt;
        const auto* id = receipt ? receipt->FindString("capture_id") : nullptr;
        const auto* drop = receipt ? receipt->FindString("drop_id") : nullptr;
        return id && *id == capture_id && drop &&
               *drop == "excerpt:" + capture_id;
      },
      session, std::move(*body), capture_id);
  auto finish = base::BindOnce(
      [](base::WeakPtr<BrowserWindowInterface> window,
         scoped_refptr<startup::WorkspaceWindowSession> session,
         const std::string& capture_id, bool saved) {
        if (saved && window && !window->IsDeleteScheduled() &&
            startup::WorkspaceSessionForWindow(*window) == session) {
          CompleteSelectionSaveReceipt(capture_id);
        }
      },
      std::move(window), std::move(session), capture_id);
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
      std::move(write), std::move(finish));
}
#endif

using SelectionSaver = base::OnceCallback<
    void(content::RenderFrameHost&, const std::string&, base::DictValue)>;

void OnSaveContext(MenuClick click,
                   content::GlobalRenderFrameHostId frame_id,
                   int64_t navigation_id,
                   SelectionSaver save,
                   std::optional<base::DictValue> context) {
  auto* frame = click.document.AsRenderFrameHostIfValid();
  if (!frame || !Admitted(click, frame, frame_id, navigation_id, context)) {
    LOG(WARNING) << "magican menus: could not confirm the field is not "
                    "secure, so the selection was not saved";
    return;
  }
  const std::string capture_id =
      base::Uuid::GenerateRandomV4().AsLowercaseString();
  if (auto payload = BuildNotesPayload(click, capture_id)) {
    std::move(save).Run(*frame, capture_id, std::move(*payload));
  }
}

}  // namespace

bool SelectionProbeAdmits(bool may_read,
                          bool same_document,
                          bool same_navigation,
                          bool url_still_matches,
                          std::optional<bool> secure) {
  return may_read && same_document && same_navigation && url_still_matches &&
         secure.has_value() && !secure.value();
}

void RunAskFromMenu(MenuClick click,
                    content::GlobalRenderFrameHostId frame,
                    bool open_menu) {
  if (RouteAskToFloor(click, click.document.AsRenderFrameHostIfValid())) {
    return;
  }
  RunSelectionAssist(std::move(click), frame, std::string(), open_menu);
}

void RunAskAboutPage(MenuClick click, bool open_menu) {
  if (RouteAskToFloor(click, /*selection_frame=*/nullptr)) {
    return;
  }
  auto* frame = click.document.AsRenderFrameHostIfValid();
  if (!MayReadMenuSource(frame) ||
      click.frame_url != frame->GetLastCommittedURL()) {
    return;
  }
  std::optional<base::DictValue> payload = BuildAskPagePayload(click);
  if (!payload) {
    return;
  }
  if (open_menu) {
    payload->Set("display", "menu");
  }
  PostMenuOpen(std::move(*payload), *frame);
}

const char* WritingActionDraftPrompt(std::string_view action_id) {
  if (action_id == "summarize") {
    return "Summarize this selection";
  }
  if (action_id == "summarize_page") {
    return "Summarize this page";
  }
  if (action_id == "rewrite") {
    return "Rewrite this selection";
  }
  if (action_id == "shorten") {
    return "Shorten this selection";
  }
  if (action_id == "clarify") {
    return "Clarify this selection";
  }
  if (action_id == "draft_reply") {
    return "Draft a reply to this selection";
  }
  return "";
}

void RunMenuWritingAction(MenuClick click,
                          content::GlobalRenderFrameHostId frame,
                          std::string action_id,
                          bool page) {
  if (action_id.empty()) {
    return;
  }
  // On the packaged floor, Summarize, Rewrite, Shorten, Clarify, Reply and
  // Summarize page hand their exact reviewed prompt and captured page or
  // selection to the one Composer bar instead of opening the separate
  // desktop Assist panel. Selection-only commands require a live selection;
  // the Assist catalog actionId path below remains only on explicit legacy
  // hosts.
  if (RouteAskToFloor(
          click, page ? nullptr : click.document.AsRenderFrameHostIfValid(),
          /*require_selection=*/!page, WritingActionDraftPrompt(action_id))) {
    return;
  }
  if (page) {
    auto* host = click.document.AsRenderFrameHostIfValid();
    if (!MayReadMenuSource(host) ||
        click.frame_url != host->GetLastCommittedURL()) {
      return;
    }
    std::optional<base::DictValue> payload = BuildAskPagePayload(click);
    if (!payload) {
      return;
    }
    payload->Set("actionId", action_id);
    payload->Set("display", "menu");
    PostMenuOpen(std::move(*payload), *host);
    return;
  }
  RunSelectionAssist(std::move(click), frame, std::move(action_id),
                     /*open_menu=*/true);
}

void RunSaveSelectionToNotes(MenuClick click) {
  auto* host = click.document.AsRenderFrameHostIfValid();
  if (!MayReadMenuSource(host) ||
      (!click.frame_url.is_empty() &&
       click.frame_url != host->GetLastCommittedURL())) {
    return;
  }
  const content::GlobalRenderFrameHostId frame_id = host->GetGlobalId();
  const int64_t navigation_id = host->GetNavigationId();
#if BUILDFLAG(IS_MAC)
  auto* tab = SelectionTab(*host);
  auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!window || window->IsDeleteScheduled()) {
    return;
  }
  auto session = startup::WorkspaceSessionForWindow(*window);
  if (!session && startup::RequiresWorkspaceWindowSession(*window)) {
    return;
  }
  SelectionSaver save = base::BindOnce(
      &SaveSelectionInWindow, window->GetWeakPtr(), std::move(session));
#else
  SelectionSaver save = base::BindOnce(&SaveSelectionOverControlConnection);
#endif
  RunAssistScriptInFrame(
      host, AssistScript::kContext, kAskContextTimeout,
      base::BindOnce(&OnSaveContext, std::move(click), frame_id, navigation_id,
                     std::move(save)));
}

}  // namespace magican::menus
