// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/profiles/magican_workspace_menu.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/task/thread_pool.h"
#include "base/uuid.h"
#include "chrome/browser/magican/startup/workspace_menu_document.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/profiles/profile_window.h"
#include "chrome/browser/profiles/profiles_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/chrome_pages.h"
#include "chrome/browser/ui/views/profiles/magican_workspace_switcher.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/weak_document_ptr.h"
#include "ui/views/widget/widget.h"

namespace magican {
namespace {

using startup::WorkspaceMenuReply;
using startup::WorkspaceRoster;
using startup::WorkspaceWindowSession;

struct MenuOwner {
  base::WeakPtr<BrowserWindowInterface> window;
  base::WeakPtr<views::Widget> widget;
  scoped_refptr<WorkspaceWindowSession> session;
  base::RepeatingCallback<void(bool)> set_sheet;

  bool IsCurrent(content::RenderFrameHost* frame) const {
    return frame && startup::GetWorkspaceMenu(*frame) && window && widget &&
           widget->IsVisible() && !widget->IsClosed() &&
           !window->IsDeleteScheduled() && WorkspaceSwitcherEnabled(*window) &&
           (!startup::RequiresWorkspaceWindowSession(*window) || session) &&
           startup::WorkspaceSessionForWindow(*window) == session;
  }
};

base::DictValue Failed(std::string_view message) {
  return base::DictValue().Set("ok", false).Set("error", message);
}

base::DictValue Success() {
  return base::DictValue().Set("ok", true);
}

bool CanUseRoster(const MenuOwner& owner, const WorkspaceRoster& roster) {
  if (!roster.ticket.current()) {
    return false;
  }
  if (!owner.session) {
    return roster.login_scope.workspace == "default";
  }
  const auto& old = owner.session->roster();
  const auto row = std::ranges::find(roster.rows, owner.session->workspace().id,
                                     &startup::WorkspaceRow::id);
  return old.login_scope.principal == roster.login_scope.principal &&
         old.route_revision == roster.route_revision &&
         row != roster.rows.end() &&
         row->generation == owner.session->workspace().generation;
}

base::DictValue Snapshot(const MenuOwner& owner,
                         const WorkspaceRoster& roster) {
  base::ListValue rows;
  for (const auto& row : roster.rows) {
    auto entry = base::DictValue()
                     .Set("id", row.id)
                     .Set("display_name", row.label)
                     .Set("sign_in_set", row.sign_in_set)
                     .Set("color_rgb", static_cast<int>(row.color_rgb))
                     .Set("display_order", static_cast<int>(rows.size()))
                     .Set("is_default", row.id == "default");
    rows.Append(std::move(entry));
  }
  return Success()
      .Set("current", owner.session ? owner.session->workspace().id : "default")
      .Set("canGuest",
           profiles::IsGuestModeEnabled(*owner.window->GetProfile()))
      // Only published after a successful CanUseRoster check.
      .Set("canCircle", true)
      .Set("rows", std::move(rows));
}

void Activate(MenuOwner owner,
              content::WeakDocumentPtr document,
              std::string id,
              std::string expected_generation,
              WorkspaceMenuReply reply,
              std::optional<WorkspaceRoster> roster) {
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) || !roster ||
      !CanUseRoster(owner, *roster)) {
    std::move(reply).Run(Failed("That workspace is unavailable."));
    return;
  }
  const auto row =
      std::ranges::find(roster->rows, id, &startup::WorkspaceRow::id);
  if (row == roster->rows.end() || (!expected_generation.empty() &&
                                    row->generation != expected_generation)) {
    std::move(reply).Run(Failed("That workspace is unavailable."));
    return;
  }
  std::move(reply).Run(Success());
  auto window = owner.window;
  owner.widget->Close();
  if (window) {
    ActivateWorkspace(*window, std::move(*roster), std::move(id));
  }
}

void FinishCreate(MenuOwner owner,
                  content::WeakDocumentPtr document,
                  std::string id,
                  WorkspaceMenuReply reply,
                  startup::WorkspaceMenuCreation created) {
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
      created.status != 201 || created.generation.empty()) {
    std::move(reply).Run(Failed(
        created.status == 409
            ? "That workspace name is unavailable."
            : "Workspace creation failed. Check the name and try again."));
    return;
  }
  auto window = owner.window;
  ReadWorkspaceMenu(
      *window,
      base::BindOnce(&Activate, std::move(owner), document, std::move(id),
                     std::move(created.generation), std::move(reply)));
}

void StartCreate(MenuOwner owner,
                 content::WeakDocumentPtr document,
                 std::string id,
                 std::string body,
                 WorkspaceMenuReply reply,
                 std::optional<WorkspaceRoster> roster) {
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) || !roster ||
      !CanUseRoster(owner, *roster)) {
    std::move(reply).Run(Failed("Workspace authorization is unavailable."));
    return;
  }
  auto [task_reply, refused_reply] = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&startup::CreateWorkspaceFromMenu, std::move(*roster),
                         std::move(body)),
          base::BindOnce(&FinishCreate, std::move(owner), document,
                         std::move(id), std::move(task_reply)))) {
    std::move(refused_reply)
        .Run(Failed("Workspace creation could not start. Try creating the "
                    "workspace again."));
  }
}

void FinishCircleRead(MenuOwner owner,
                      content::WeakDocumentPtr document,
                      const WorkspaceRoster& roster,
                      WorkspaceMenuReply reply,
                      std::optional<base::DictValue> snapshot) {
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
      (owner.session && !owner.session->current()) || !snapshot ||
      !startup::IsWorkspaceRosterEpochCurrent(roster)) {
    std::move(reply).Run(Failed("Circle could not be loaded."));
    return;
  }
  std::move(reply).Run(Success().Set("circle", std::move(*snapshot)));
}

void ReadCircle(MenuOwner owner,
                content::WeakDocumentPtr document,
                WorkspaceMenuReply reply,
                std::optional<WorkspaceRoster> roster) {
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
      (owner.session && !owner.session->current()) || !roster ||
      !CanUseRoster(owner, *roster)) {
    std::move(reply).Run(Failed("Circle authorization is unavailable."));
    return;
  }
  auto [task_reply, refused_reply] = base::SplitOnceCallback(std::move(reply));
  auto task = base::BindOnce(&startup::ReadCircleFromWorkspaceMenu, *roster,
                             owner.session);
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          std::move(task),
          base::BindOnce(&FinishCircleRead, std::move(owner), document,
                         std::move(*roster), std::move(task_reply)))) {
    std::move(refused_reply).Run(Failed("Circle could not be loaded."));
  }
}

void FinishShare(MenuOwner owner,
                 content::WeakDocumentPtr document,
                 std::optional<WorkspaceRoster> roster,
                 WorkspaceMenuReply reply,
                 startup::WorkspaceSignInMigration migration) {
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) || !roster ||
      migration.status != 200) {
    std::move(reply).Run(Failed("That sign-in change is no longer current."));
    return;
  }
  MigrateWorkspaceSignIns(
      *owner.window, std::move(*roster), std::move(migration),
      base::BindOnce(
          [](MenuOwner owner, WorkspaceMenuReply reply, bool migrated) {
            if (migrated && owner.widget) {
              owner.widget->Close();
            }
            std::move(reply).Run(migrated ? Success()
                                          : Failed("The workspace data could not be moved."));
          },
          std::move(owner), std::move(reply)));
}

void StartShare(MenuOwner owner,
                content::WeakDocumentPtr document,
                std::string workspace_id,
                std::string share_with,
                std::string body,
                WorkspaceMenuReply reply,
                std::optional<WorkspaceRoster> roster) {
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) || !roster ||
      !CanUseRoster(owner, *roster)) {
    std::move(reply).Run(Failed("Workspace authorization is unavailable."));
    return;
  }
  auto worker_roster = *roster;
  auto [task_reply, refused_reply] = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&startup::ShareWorkspaceSignIns, std::move(worker_roster),
                         std::move(workspace_id), std::move(share_with),
                         std::move(body)),
          base::BindOnce(&FinishShare, std::move(owner), document,
                         std::move(*roster), std::move(task_reply)))) {
    std::move(refused_reply)
        .Run(Failed("The sign-in change could not start. Try again."));
  }
}

void InvokeMenu(MenuOwner owner,
                content::RenderFrameHost& frame,
                std::string_view command,
                base::DictValue args,
                WorkspaceMenuReply reply) {
  if (!owner.IsCurrent(&frame)) {
    std::move(reply).Run(Failed("The workspace menu is no longer open."));
    return;
  }
  const auto document = frame.GetWeakDocumentPtr();
  if (command == "workspaceMenuSnapshot" && args.empty()) {
    auto window = owner.window;
    ReadWorkspaceMenu(
        *window,
        base::BindOnce(
            [](MenuOwner owner, content::WeakDocumentPtr document,
               WorkspaceMenuReply reply,
               std::optional<WorkspaceRoster> roster) {
              if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
                  !roster || !CanUseRoster(owner, *roster)) {
                std::move(reply).Run(
                    Failed("Workspaces could not load. Refresh the menu to try "
                           "again."));
                return;
              }
              std::move(reply).Run(Snapshot(owner, *roster));
            },
            std::move(owner), document, std::move(reply)));
    return;
  }

  if (command == "workspaceMenuSheet") {
    const auto visible = args.FindBool("visible");
    if (!visible || args.size() != 1 ||
        (*visible && !frame.ConsumeTransientUserActivation())) {
      std::move(reply).Run(Failed("Select a sheet in the workspace menu."));
      return;
    }
    owner.set_sheet.Run(*visible);
    std::move(reply).Run(Success());
    return;
  }

  if (!frame.ConsumeTransientUserActivation()) {
    std::move(reply).Run(Failed("Select an action in the workspace menu."));
    return;
  }
  if (command == "workspaceMenuCircle" && args.empty()) {
    owner.set_sheet.Run(true);
    auto window = owner.window;
    ReadWorkspaceMenu(*window,
                      base::BindOnce(&ReadCircle, std::move(owner), document,
                                     std::move(reply)));
    return;
  }
  if (command == "workspaceMenuCreate") {
    const auto* slug = args.FindString("slug");
    const auto* request_id = args.FindString("request_id");
    const auto* label = args.FindString("display_name");
    constexpr std::string_view kFields[] = {
        "slug",      "display_name", "description", "request_id",
        "color_rgb", "share_with",   "sign_ins"};
    const bool matches_fields =
        std::ranges::all_of(args, [&](const auto& item) {
          return std::ranges::contains(kFields, item.first);
        });
    auto body = matches_fields ? base::WriteJson(args) : std::nullopt;
    if (!slug || slug->empty() || slug->size() > 32 || !label ||
        label->empty() || !request_id ||
        !base::Uuid::ParseLowercase(*request_id).is_valid() || !body ||
        body->size() > 4096) {
      std::move(reply).Run(Failed("Invalid workspace details."));
      return;
    }
    auto window = owner.window;
    ReadWorkspaceMenu(
        *window, base::BindOnce(&StartCreate, std::move(owner), document, *slug,
                                std::move(*body), std::move(reply)));
    return;
  }
  const auto* action = args.FindString("action");
  if (command != "workspaceMenuAction" || !action) {
    std::move(reply).Run(Failed("Unknown workspace action."));
    return;
  }
  if (*action == "activate") {
    const auto* id = args.FindString("workspace");
    if (!id || args.size() != 2 || id->empty() || id->size() > 32) {
      std::move(reply).Run(Failed("Invalid workspace selection."));
      return;
    }
    auto window = owner.window;
    ReadWorkspaceMenu(*window,
                      base::BindOnce(&Activate, std::move(owner), document, *id,
                                     std::string(), std::move(reply)));
    return;
  }
  if (*action == "share") {
    const auto* id = args.FindString("workspace");
    const auto* share_with = args.FindString("share_with");
    const auto* source_generation = args.FindString("expected_source_generation");
    const auto* source_set = args.FindString("expected_source_set");
    const auto* destination_generation =
        args.FindString("expected_destination_generation");
    const auto* destination_set = args.FindString("expected_destination_set");
    if (!id || !share_with || !source_generation || !source_set ||
        !destination_generation || !destination_set ||
        args.FindBool("confirm_retire_own_set") != true || args.size() != 8) {
      std::move(reply).Run(Failed("Confirm the exact sign-in change first."));
      return;
    }
    auto body = args.Clone();
    body.Remove("action");
    body.Remove("workspace");
    auto window = owner.window;
    ReadWorkspaceMenu(*window,
                      base::BindOnce(&StartShare, std::move(owner), document,
                                     std::move(*id), std::move(*share_with),
                                     base::WriteJson(body).value_or(std::string()),
                                     std::move(reply)));
    return;
  }
  if (args.size() != 1 ||
      (*action != "close" && *action != "you" && *action != "devices-sync" &&
       *action != "circle" && *action != "guest") ||
      (*action == "guest" &&
       !profiles::IsGuestModeEnabled(*owner.window->GetProfile()))) {
    std::move(reply).Run(Failed("That workspace action is unavailable."));
    return;
  }
  if (*action == "circle") {
    auto window = owner.window;
    ReadWorkspaceMenu(
        *window,
        base::BindOnce(
            [](MenuOwner owner, content::WeakDocumentPtr document,
               WorkspaceMenuReply reply,
               std::optional<WorkspaceRoster> roster) {
              if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
                  !roster || !CanUseRoster(owner, *roster)) {
                std::move(reply).Run(
                    Failed("Workspace authorization is unavailable."));
                return;
              }
              auto window = owner.window;
              std::move(reply).Run(Success());
              if (owner.widget) {
                owner.widget->Close();
              }
              if (window) {
                chrome::ShowMagicanWorkspaceSettings(
                    window.get(),
                    chrome::MagicanWorkspaceSettingsSection::kCircle);
              }
            },
            std::move(owner), document, std::move(reply)));
    return;
  }
  const std::string selected = *action;
  std::move(reply).Run(Success());
  owner.widget->Close();
  if (selected == "guest") {
    profiles::SwitchToGuestProfile();
  } else if (owner.window && selected != "close") {
    using Section = chrome::MagicanWorkspaceSettingsSection;
    Section section = Section::kDevices;
    if (selected == "you") {
      section = Section::kYou;
    }
    chrome::ShowMagicanWorkspaceSettings(owner.window.get(), section);
  }
}

}  // namespace

void BindPackagedWorkspaceMenu(BrowserWindowInterface& browser,
                               views::Widget& widget,
                               content::WebContents& contents,
                               base::RepeatingCallback<void(bool)> set_sheet) {
  startup::RegisterWorkspaceMenu(
      contents,
      base::BindRepeating(
          &InvokeMenu, MenuOwner{browser.GetWeakPtr(), widget.GetWeakPtr(),
                                 startup::WorkspaceSessionForWindow(browser),
                                 std::move(set_sheet)}));
}

}  // namespace magican
