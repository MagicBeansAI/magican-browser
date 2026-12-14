// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/menu_actions.h"

#include <cstdint>
#include <optional>
#include <utility>

#include "base/functional/bind.h"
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
// path remains only on explicit legacy hosts, mirroring
// AllowsLegacyThreadEntry(). The capture may refuse (secure field, Web
// Store, capture feature off); the Thread Ask's floor route no-ops the same
// way, and the panel is not a fallback once the floor owns the Ask.
bool RouteAskToFloor(const MenuClick& click,
                     content::RenderFrameHost* selection_frame) {
  if (!chrome::PackagedMagicanFloorOwnsChat(chrome::GetMagicanUiOrigin())) {
    return false;
  }
  auto* document = click.document.AsRenderFrameHostIfValid();
  auto* contents =
      document ? content::WebContents::FromRenderFrameHost(document) : nullptr;
  if (contents) {
    ThreadAskHandler::TryOpen(contents, selection_frame,
                              /*require_selection=*/false);
  }
  return true;
}

void OnSaveContext(MenuClick click,
                   content::GlobalRenderFrameHostId frame_id,
                   int64_t navigation_id,
                   std::optional<base::DictValue> context) {
  auto* frame = click.document.AsRenderFrameHostIfValid();
  if (!frame || !Admitted(click, frame, frame_id, navigation_id, context)) {
    LOG(WARNING) << "magican menus: could not confirm the field is not "
                    "secure, so the selection was not saved";
    return;
  }
  const std::string capture_id =
      base::Uuid::GenerateRandomV4().AsLowercaseString();
  std::optional<base::DictValue> payload = BuildNotesPayload(click, capture_id);
  if (!payload) {
    return;
  }
  AutomationLink* link = GetAutomationLink();
  const auto* text = payload->FindString("text");
  if (link && text && link->HasVerifiedControlConnection() &&
      TrackSelectionSaveReceipt(*frame, capture_id, *text)) {
    payload->Set("receipt_requested", true);
  }
  if (!link || !link->SendControlEvent(kSaveSelectionToNotesEvent, *payload)) {
    LOG(WARNING) << "magican menus: no Magician control connection took the "
                    "event, so the selection was not saved to Notes";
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

void RunMenuWritingAction(MenuClick click,
                          content::GlobalRenderFrameHostId frame,
                          std::string action_id,
                          bool page) {
  if (action_id.empty()) {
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
  RunAssistScriptInFrame(
      host, AssistScript::kContext, kAskContextTimeout,
      base::BindOnce(&OnSaveContext, std::move(click), frame_id, navigation_id));
}

}  // namespace magican::menus
