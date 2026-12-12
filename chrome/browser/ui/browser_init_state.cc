// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/browser_init_state.h"

#include <algorithm>
#include <string_view>

#include "base/strings/string_util.h"
#include "build/build_config.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "ui/base/unowned_user_data/unowned_user_data_host.h"

namespace {

bool IsMagicanScopeId(std::string_view id) {
  // Match the auth workspace registry's slug grammar.
  return !id.empty() && id.size() <= 32 && std::ranges::all_of(id, [](char c) {
    return base::IsAsciiLower(c) || base::IsAsciiDigit(c) || c == '_' ||
           c == '-';
  });
}

BrowserWindowCreateParams ValidateMagicanWorkspace(
    BrowserWindowCreateParams params) {
  if (params.type != BrowserWindowInterface::TYPE_NORMAL ||
      !params.profile->IsRegularProfile() || params.profile->IsOffTheRecord()) {
    params.magican_workspace.reset();
    params.magican_workspace_restore_hint.clear();
    return params;
  }

  auto& hint = params.magican_workspace_restore_hint;
  if (!IsMagicanScopeId(hint)) {
    hint.clear();
  }
  auto& binding = params.magican_workspace;
  if (binding && IsMagicanScopeId(binding->principal) &&
      IsMagicanScopeId(binding->workspace_id) &&
      !binding->sign_in_set_id.empty() && binding->color_rgb <= 0xffffff) {
    hint = binding->workspace_id;
  } else {
    binding.reset();
  }
  return params;
}

}  // namespace

DEFINE_USER_DATA(BrowserInitState);

// static
BrowserInitState* BrowserInitState::From(BrowserWindowInterface* browser) {
  return Get(browser->GetUnownedUserDataHost());
}

// static
const BrowserInitState* BrowserInitState::From(
    const BrowserWindowInterface* browser) {
  return Get(browser->GetUnownedUserDataHost());
}

BrowserInitState::BrowserInitState(BrowserWindowCreateParams params,
                                   ui::UnownedUserDataHost& host)
    : browser_window_create_params_(
          ValidateMagicanWorkspace(std::move(params))),
      omit_from_session_restore_(
          browser_window_create_params_.omit_from_session_restore),
      should_trigger_session_restore_(
          browser_window_create_params_.should_trigger_session_restore),
      override_bounds_(browser_window_create_params_.initial_bounds),
      initial_show_state_(browser_window_create_params_.initial_show_state),
      initial_workspace_(browser_window_create_params_.initial_workspace),
      initial_visible_on_all_workspaces_state_(
          browser_window_create_params_
              .initial_visible_on_all_workspaces_state),
      creation_source_(browser_window_create_params_.creation_source),
      initial_vertical_tab_strip_collapsed_(
          browser_window_create_params_.vertical_tab_strip_collapsed),
      initial_vertical_tab_strip_uncollapsed_width_(
          browser_window_create_params_.vertical_tab_strip_uncollapsed_width),
      initial_focused_tab_group_id_(
          browser_window_create_params_.focused_tab_group_id),
      scoped_unowned_user_data_(host, *this) {
  SetLeftLoomDock(browser_window_create_params_.left_loom_dock);
}

BrowserInitState::~BrowserInitState() = default;

void BrowserInitState::SetLeftLoomDock(std::string dock) {
  if (dock == "none" || dock == "loom" || dock == "tabs" || dock == "both") {
    left_loom_dock_ = std::move(dock);
  }
}
