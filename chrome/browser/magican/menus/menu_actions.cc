// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/menu_actions.h"

#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/magican/menus/contextual_assist_dom.h"
#include "chrome/browser/magican/menus/host_gateway_client.h"
#include "chrome/browser/magican/menus/menus_bridge.h"
#include "content/public/browser/render_frame_host.h"

namespace magican::menus {

namespace {

void OnAskContext(MenuClick click, std::optional<base::DictValue> context) {
  std::optional<base::DictValue> payload =
      BuildAskPayload(click, context ? &*context : nullptr);
  if (!payload) {
    // A secure field, or nothing to assist with: the extension returned
    // without posting (contextual_assist_menu.js:122-124, :129).
    return;
  }
  PostContextualAssistOpen(std::move(*payload));
}

}  // namespace

void RunAskFromMenu(MenuClick click, content::GlobalRenderFrameHostId frame) {
  content::RenderFrameHost* host = content::RenderFrameHost::FromID(frame);
  // Only the automation profile's pages are read, as only its pages had the
  // extension's content script.
  if (!host || !IsAutomationProfile(host->GetBrowserContext())) {
    return;
  }
  RunAssistScriptInFrame(host, AssistScript::kContext, kFrameAnswerTimeout,
                         base::BindOnce(&OnAskContext, std::move(click)));
}

void RunAskAboutPage(MenuClick click) {
  std::optional<base::DictValue> payload = BuildAskPagePayload(click);
  if (!payload) {
    return;
  }
  PostContextualAssistOpen(std::move(*payload));
}

void RunSaveSelectionToNotes(MenuClick click) {
  // One id per click, so Magician files a resent capture once
  // (notes_capture_menu.js:59-69).
  std::optional<base::DictValue> payload = BuildNotesPayload(
      click, base::Uuid::GenerateRandomV4().AsLowercaseString());
  if (!payload) {
    // The selection vanished between the right-click and the dispatch
    // (notes_capture_menu.js:73-77).
    return;
  }
  AutomationLink* link = GetAutomationLink();
  if (!link || !link->SendControlEvent(kSaveSelectionToNotesEvent, *payload)) {
    LOG(WARNING) << "magican menus: Magician has no control connection open, "
                    "so the selection was not saved to Notes";
  }
}

}  // namespace magican::menus
