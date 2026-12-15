// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/browser_init_state.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "ui/base/unowned_user_data/unowned_user_data_host.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/url_constants.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "url/origin.h"
#endif

namespace {

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
bool IsMagicanAppNavigationUrl(const GURL& url) {
  return url.SchemeIs(chrome::kMagicanScheme) ||
         chrome::IsPackagedMagicanUiUrl(url);
}
#endif

bool IsMagicanScopeId(std::string_view id) {
  // Match the auth workspace registry's slug grammar.
  return !id.empty() && id.size() <= 32 && std::ranges::all_of(id, [](char c) {
    return base::IsAsciiLower(c) || base::IsAsciiDigit(c) || c == '_' ||
           c == '-';
  });
}

using RestoreIdentity = BrowserInitState::MagicanWorkspaceRestoreIdentity;
using WorkspaceBinding = BrowserWindowCreateParams::MagicanWorkspaceBinding;

RestoreIdentity RestoreIdentityFor(const WorkspaceBinding& binding) {
  return {binding.principal, binding.workspace_id, binding.sign_in_set_id,
          binding.generation};
}

bool IsValidRestoreIdentity(const RestoreIdentity& identity) {
  return IsMagicanScopeId(identity.principal) &&
         IsMagicanScopeId(identity.workspace_id) &&
         !identity.sign_in_set_id.empty() &&
         identity.sign_in_set_id.size() <= 128 &&
         std::ranges::all_of(identity.sign_in_set_id, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '_' || c == '-';
         }) &&
         !identity.generation.empty() && identity.generation.size() <= 64 &&
         std::ranges::all_of(identity.generation, [](char c) {
           return base::IsAsciiPrintable(c);
         });
}

std::optional<RestoreIdentity> ReadWorkspaceRestoreReference(
    std::string_view reference,
    std::string_view expected_workspace) {
  if (reference.empty() || reference.size() > 512) {
    return std::nullopt;
  }
  const auto value = base::JSONReader::ReadDict(reference, base::JSON_PARSE_RFC);
  if (!value || value->size() != 4) {
    return std::nullopt;
  }
  const auto* principal = value->FindString("principal");
  const auto* workspace = value->FindString("workspace");
  const auto* sign_in_set = value->FindString("sign_in_set");
  const auto* generation = value->FindString("generation");
  if (!principal || !workspace || *workspace != expected_workspace ||
      !sign_in_set || !generation) {
    return std::nullopt;
  }
  RestoreIdentity identity{*principal, *workspace, *sign_in_set, *generation};
  if (!IsValidRestoreIdentity(identity)) {
    return std::nullopt;
  }
  return identity;
}

std::string WriteWorkspaceRestoreReference(const WorkspaceBinding& binding) {
  if (!IsValidRestoreIdentity(RestoreIdentityFor(binding))) {
    return {};
  }
  return base::WriteJson(base::DictValue()
                             .Set("principal", binding.principal)
                             .Set("workspace", binding.workspace_id)
                             .Set("sign_in_set", binding.sign_in_set_id)
                             .Set("generation", binding.generation))
      .value_or(std::string());
}

BrowserWindowCreateParams ValidateMagicanWorkspace(
    BrowserWindowCreateParams params) {
  const bool normal = params.type == BrowserWindowInterface::TYPE_NORMAL;
  const bool popup = params.type == BrowserWindowInterface::TYPE_POPUP ||
                     params.type == BrowserWindowInterface::TYPE_APP_POPUP ||
                     params.type == BrowserWindowInterface::TYPE_FLOATING;
  const bool regular =
      params.profile->IsRegularProfile() && !params.profile->IsOffTheRecord();
  if (!normal || !regular) {
    params.magican_workspace.reset();
    params.magican_workspace_session_key = {};
  }
  if ((!normal && !popup) || !regular) {
    params.magican_workspace_restore_hint.clear();
    params.magican_workspace_restore_reference.clear();
    return params;
  }

  // Popups keep the opener's inert fence. Only normal windows can use a
  // verified reference to acquire a Workspace session.
  auto& hint = params.magican_workspace_restore_hint;
  auto& reference = params.magican_workspace_restore_reference;
  auto& binding = params.magican_workspace;
  if (binding && IsMagicanScopeId(binding->principal) &&
      IsMagicanScopeId(binding->workspace_id) &&
      !binding->sign_in_set_id.empty() && binding->color_rgb <= 0xffffff) {
    hint = binding->workspace_id;
    reference = WriteWorkspaceRestoreReference(*binding);
    return params;
  }

  binding.reset();
  if (!IsMagicanScopeId(hint)) {
    if (!hint.empty() || !reference.empty()) {
      // A damaged stored selection still requires a Workspace session.
      // Never validate its reference against the replacement hint.
      hint = "restore-unavailable";
    }
    reference.clear();
  } else if (!ReadWorkspaceRestoreReference(reference, hint)) {
    reference.clear();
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

// static
// A sign-in profile can back several Workspaces. URL reuse must stay in the
// initiating workspace even when those windows share cookies.
bool BrowserInitState::CanReuseMagicanWorkspaceTabs(
    const BrowserWindowInterface* source,
    const BrowserWindowInterface& candidate) {
  if (source == &candidate) {
    return true;
  }
  const auto* source_state = source ? BrowserInitState::From(source) : nullptr;
  const auto* candidate_state = BrowserInitState::From(&candidate);
  const bool source_scoped =
      source_state && source_state->RequiresMagicanWorkspaceSession();
  const bool candidate_scoped =
      candidate_state && candidate_state->RequiresMagicanWorkspaceSession();
  if (!source_scoped || !candidate_scoped) {
    return !source_scoped && !candidate_scoped;
  }
  // A slug alone can survive a Workspace being removed and recreated.
  const auto source_identity =
      source_state->magican_workspace_restore_identity();
  return source_identity &&
         source_identity ==
             candidate_state->magican_workspace_restore_identity();
}

// static
bool BrowserInitState::CanTransferMagicanAppTab(
    const BrowserWindowInterface* source,
    const BrowserWindowInterface* target,
    content::WebContents& contents) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (source && source == target) {
    return true;
  }
  const auto* source_state = source ? From(source) : nullptr;
  const auto* target_state = target ? From(target) : nullptr;
  const bool personal_move =
      source_state && !source_state->RequiresMagicanWorkspaceSession() &&
      (!target ||
       (target_state && !target_state->RequiresMagicanWorkspaceSession()));

  const auto& controller = contents.GetController();
  const auto& committed_url = contents.GetLastCommittedURL();
  const auto* frame = contents.GetPrimaryMainFrame();
  const auto pins_window = [personal_move](const GURL& url) {
    // An installed app's native host owns the document in one exact window,
    // even in Personal. Packaged shell documents also require custody when
    // the move could change their Workspace.
    return chrome::IsMagicanInstalledAppUrl(url) ||
           (!personal_move && IsMagicanAppNavigationUrl(url));
  };
  const auto is_app_entry =
      [&pins_window](const content::NavigationEntry* entry) {
        return entry && (pins_window(entry->GetURL()) ||
                         pins_window(entry->GetVirtualURL()));
      };
  if (is_app_entry(controller.GetPendingEntry()) ||
      pins_window(committed_url) ||
      (frame && pins_window(frame->GetLastCommittedOrigin().GetURL()))) {
    return false;
  }
  // A live Personal document can be restored from the back-forward cache.
  // Keep its history in the originating custody even when another page is up.
  for (int i = 0; i < controller.GetEntryCount(); ++i) {
    if (is_app_entry(controller.GetEntryAtIndex(i))) {
      return false;
    }
  }
  return true;
#else
  return true;
#endif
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

std::optional<BrowserInitState::MagicanWorkspaceRestoreIdentity>
BrowserInitState::magican_workspace_restore_identity() const {
  return ReadWorkspaceRestoreReference(magican_workspace_restore_reference(),
                                       magican_workspace_restore_hint());
}

bool BrowserInitState::RestoreImportedMagicanWorkspace(
    MagicanWorkspaceRestoreIdentity identity) {
  if (RequiresMagicanWorkspaceSession() || !IsValidRestoreIdentity(identity)) {
    return false;
  }
  auto reference = base::WriteJson(base::DictValue()
                                       .Set("principal", identity.principal)
                                       .Set("workspace", identity.workspace_id)
                                       .Set("sign_in_set", identity.sign_in_set_id)
                                       .Set("generation", identity.generation));
  if (!reference || reference->size() > 512) {
    return false;
  }
  imported_workspace_hint_ = std::move(identity.workspace_id);
  imported_workspace_reference_ = std::move(*reference);
  workspace_fence_changed_.Notify();
  return true;
}

base::CallbackListSubscription BrowserInitState::ObserveMagicanWorkspaceFence(
    base::RepeatingClosure callback) {
  return workspace_fence_changed_.Add(std::move(callback));
}

bool BrowserInitState::AdoptRestoredMagicanWorkspace(
    WorkspaceBinding binding,
    base::UnguessableToken session_key) {
  if (browser_window_create_params_.type !=
          BrowserWindowInterface::TYPE_NORMAL ||
      !magican_paired_product_key().is_empty() ||
      magican_workspace() || session_key.is_empty() ||
      binding.color_rgb > 0xffffff ||
      magican_workspace_restore_identity() != RestoreIdentityFor(binding)) {
    return false;
  }
  restored_workspace_ = std::move(binding);
  restored_workspace_session_key_ = session_key;
  return true;
}

void BrowserInitState::RetireRestoredMagicanWorkspace(
    const base::UnguessableToken& session_key) {
  if (!restored_workspace_ || restored_workspace_session_key_ != session_key) {
    return;
  }
  restored_workspace_.reset();
  restored_workspace_session_key_ = {};
  workspace_fence_changed_.Notify();
}

void BrowserInitState::SetLeftLoomDock(std::string dock) {
  if (dock == "none" || dock == "loom" || dock == "tabs" || dock == "both") {
    left_loom_dock_ = std::move(dock);
  }
}
