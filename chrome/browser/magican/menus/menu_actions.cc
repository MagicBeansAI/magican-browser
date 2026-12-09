// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/menu_actions.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/menus/contextual_assist_control.h"
#include "chrome/browser/magican/menus/contextual_assist_dom.h"
#include "chrome/browser/magican/menus/host_gateway_client.h"
#include "chrome/browser/magican/menus/menu_reachability.h"
#include "chrome/browser/magican/menus/menus_bridge.h"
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
                  std::optional<base::DictValue> context) {
  auto* frame = click.document.AsRenderFrameHostIfValid();
  // Fail closed: the menu's saved selection may come from a password field
  // or a region the page marked private, and only the page script can tell
  // (contextual_assist_context.js:50-56, :128-147). Without its affirmative
  // "not secure" answer (no answer in time, a frame it cannot run in, a
  // script error), nothing is sent.
  if (!frame || !context ||
      !Admitted(click, frame, frame_id, navigation_id, context)) {
    LOG(WARNING) << "magican menus: could not confirm the field is not "
                    "secure, so Ask sent nothing";
    return;
  }
  std::optional<base::DictValue> payload = BuildAskPayload(click, &*context);
  if (!payload) {
    // A secure field, or nothing to assist with: the extension returned
    // without posting (contextual_assist_menu.js:122-124, :129).
    return;
  }
  if (!action_id.empty()) {
    payload->Set("actionId", action_id);
    payload->Set("display", "menu");
  }
  PostMenuOpen(std::move(*payload), *frame);
}

void RunSelectionAssist(MenuClick click,
                        content::GlobalRenderFrameHostId frame,
                        std::string action_id) {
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
                     std::move(action_id)));
}

void WipeSecret(std::string& secret) {
  if (secret.capacity() > secret.size()) {
    secret.resize(secret.capacity(), '\0');
  }
  std::ranges::fill(secret, '\0');
  secret.clear();
}

// The pool reply owns the token until the UI thread sends it. Destruction
// wipes it, including when shutdown drops the reply.
struct WipingToken {
  std::optional<std::string> token;
  WipingToken() = default;
  explicit WipingToken(std::optional<std::string> value)
      : token(std::move(value)) {}
  WipingToken(WipingToken&&) = default;
  WipingToken& operator=(WipingToken&&) = default;
  WipingToken(const WipingToken&) = delete;
  ~WipingToken() {
    if (token) {
      WipeSecret(*token);
    }
  }
};

void DeliverNotes(base::DictValue payload, WipingToken token) {
  if (token.token && !token.token->empty()) {
    payload.Set("session_token", std::move(*token.token));
  }
  AutomationLink* link = GetAutomationLink();
  const bool sent =
      link && link->SendControlEvent(kSaveSelectionToNotesEvent, payload);
  if (std::string* field = payload.FindString("session_token")) {
    WipeSecret(*field);
  }
  if (!sent) {
    LOG(WARNING) << "magican menus: no Magician control connection took the "
                    "event, so the selection was not saved to Notes";
  }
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
  std::optional<base::DictValue> payload = BuildNotesPayload(
      click, base::Uuid::GenerateRandomV4().AsLowercaseString());
  if (!payload) {
    return;
  }
#if BUILDFLAG(IS_LINUX)
  const base::TaskTraits traits{base::MayBlock(),
                                base::WithBaseSyncPrimitives(),
                                base::TaskPriority::USER_VISIBLE,
                                base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN};
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, traits,
      base::BindOnce([] { return WipingToken(ReadPresentedEngineSession()); }),
      base::BindOnce(&DeliverNotes, std::move(*payload)));
#elif BUILDFLAG(IS_MAC)
  const base::TaskTraits traits{base::MayBlock(),
                                base::TaskPriority::USER_VISIBLE,
                                base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN};
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, traits,
      base::BindOnce([] { return WipingToken(ReadPresentedEngineSession()); }),
      base::BindOnce(&DeliverNotes, std::move(*payload)));
#else
  DeliverNotes(std::move(*payload), WipingToken());
#endif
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

void RunAskFromMenu(MenuClick click, content::GlobalRenderFrameHostId frame) {
  RunSelectionAssist(std::move(click), frame, std::string());
}

void RunAskAboutPage(MenuClick click) {
  auto* frame = click.document.AsRenderFrameHostIfValid();
  if (!MayReadMenuSource(frame) ||
      click.frame_url != frame->GetLastCommittedURL()) {
    return;
  }
  std::optional<base::DictValue> payload = BuildAskPagePayload(click);
  if (!payload) {
    return;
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
  RunSelectionAssist(std::move(click), frame, std::move(action_id));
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
