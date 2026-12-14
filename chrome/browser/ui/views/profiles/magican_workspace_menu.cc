// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/profiles/magican_workspace_menu.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/task/thread_pool.h"
#include "base/unguessable_token.h"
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
#include "ui/base/window_open_disposition.h"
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

base::DictValue Snapshot(
    const MenuOwner& owner,
    const WorkspaceRoster& roster,
    const std::vector<startup::WorkspaceTrashRow>& trash,
    bool trash_available) {
  base::ListValue rows;
  for (const auto& row : roster.rows) {
    auto entry = base::DictValue()
                     .Set("id", row.id)
                     .Set("display_name", row.label)
                     .Set("sign_in_set", row.sign_in_set)
                     // The generation the person saw; a sign-in change names it.
                     .Set("generation", row.generation)
                     .Set("color_rgb", static_cast<int>(row.color_rgb))
                     .Set("display_order", static_cast<int>(rows.size()))
                     .Set("is_default", row.id == "default");
    rows.Append(std::move(entry));
  }
  base::ListValue trash_rows;
  for (const auto& row : trash) {
    auto entry = base::DictValue()
                     .Set("id", row.workspace.id)
                     .Set("display_name", row.workspace.label)
                     .Set("generation", row.workspace.generation)
                     .Set("sign_in_set", row.workspace.sign_in_set)
                     .Set("color_rgb", static_cast<int>(row.workspace.color_rgb))
                     .Set("trashed_at", row.trashed_at)
                     .Set("purge_after", row.purge_after);
    if (row.sign_in_set_transferred_to) {
      entry.Set("sign_in_set_transferred_to",
                *row.sign_in_set_transferred_to);
    } else {
      entry.Set("sign_in_set_transferred_to", base::Value());
    }
    trash_rows.Append(std::move(entry));
  }
  auto snapshot = Success()
                      .Set("current",
                           owner.session ? owner.session->workspace().id : "default")
                      .Set("canGuest",
                           profiles::IsGuestModeEnabled(*owner.window->GetProfile()))
                      // Only published after a successful CanUseRoster check.
                      .Set("canCircle", true)
                      .Set("rows", std::move(rows))
                      .Set("trashAvailable", trash_available)
                      .Set("trash", std::move(trash_rows));
  if (!trash_available) {
    snapshot.Set("trashError",
                 "Trash could not be loaded. Workspace switching is still "
                 "available.");
  }
  return snapshot;
}

void FinishSnapshot(
    MenuOwner owner,
    content::WeakDocumentPtr document,
    WorkspaceRoster roster,
    WorkspaceMenuReply reply,
    std::optional<std::vector<startup::WorkspaceTrashRow>> trash) {
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
      !CanUseRoster(owner, roster) ||
      !startup::IsWorkspaceRosterEpochCurrent(roster)) {
    std::move(reply).Run(Failed(
        "Workspaces could not load. Refresh the menu to try again."));
    return;
  }
  const bool trash_available = trash.has_value();
  const std::vector<startup::WorkspaceTrashRow> empty_trash;
  std::move(reply).Run(Snapshot(owner, roster,
                                trash_available ? *trash : empty_trash,
                                trash_available));
}

void Activate(MenuOwner owner,
              content::WeakDocumentPtr document,
              std::string id,
              std::string expected_generation,
              base::UnguessableToken switch_request,
              WorkspaceMenuReply reply,
              std::optional<WorkspaceRoster> roster) {
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
      !IsCurrentWorkspaceSwitchRequest(switch_request)) {
    // Only a successfully committed Create or Restore supplies a generation.
    // Its result stays successful when a newer intent takes foreground focus.
    std::move(reply).Run(expected_generation.empty()
                             ? Failed("That workspace is unavailable.")
                             : Success());
    return;
  }
  if (!roster || !CanUseRoster(owner, *roster)) {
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
  if (!IsCurrentWorkspaceSwitchRequest(switch_request)) {
    return;
  }
  auto window = owner.window;
  if (auto widget = owner.widget) {
    widget->Close();
  }
  if (window && IsCurrentWorkspaceSwitchRequest(switch_request)) {
    ActivateWorkspace(*window, std::move(*roster), std::move(id));
  }
}

void FinishCreate(MenuOwner owner,
                  content::WeakDocumentPtr document,
                  std::string id,
                  base::UnguessableToken switch_request,
                  WorkspaceMenuReply reply,
                  startup::WorkspaceMenuCreation created) {
  if (created.status != 201 || created.generation.empty()) {
    std::move(reply).Run(Failed(
        created.status == 409
            ? "That workspace name is unavailable."
            : "Workspace creation failed. Check the name and try again."));
    return;
  }
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
      !IsCurrentWorkspaceSwitchRequest(switch_request)) {
    std::move(reply).Run(Success());
    return;
  }
  auto window = owner.window;
  ReadWorkspaceMenu(*window,
                    base::BindOnce(&Activate, std::move(owner), document,
                                   std::move(id), std::move(created.generation),
                                   switch_request, std::move(reply)));
}

void StartCreate(MenuOwner owner,
                 content::WeakDocumentPtr document,
                 std::string id,
                 std::string body,
                 base::UnguessableToken switch_request,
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
                         std::move(id), switch_request,
                         std::move(task_reply)))) {
    std::move(refused_reply)
        .Run(Failed("Workspace creation could not start. Try creating the "
                    "workspace again."));
  }
}

void FinishRestore(MenuOwner owner,
                   content::WeakDocumentPtr document,
                   std::string id,
                   std::string expected_generation,
                   base::UnguessableToken switch_request,
                   WorkspaceMenuReply reply,
                   startup::WorkspaceMenuRestore restored) {
  if (restored.status != 200 || restored.generation != expected_generation) {
    std::move(reply).Run(Failed(
        restored.status == 409
            ? "That workspace is no longer in the trash."
            : "Workspace restore failed. Refresh the menu and try again."));
    return;
  }
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
      !IsCurrentWorkspaceSwitchRequest(switch_request)) {
    std::move(reply).Run(Success());
    return;
  }
  auto window = owner.window;
  ReadWorkspaceMenu(
      *window, base::BindOnce(&Activate, std::move(owner), document,
                              std::move(id), std::move(expected_generation),
                              switch_request, std::move(reply)));
}

void StartRestore(MenuOwner owner,
                  content::WeakDocumentPtr document,
                  std::string id,
                  std::string expected_generation,
                  base::UnguessableToken switch_request,
                  WorkspaceMenuReply reply,
                  std::optional<WorkspaceRoster> roster) {
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) || !roster ||
      !CanUseRoster(owner, *roster)) {
    std::move(reply).Run(Failed("Workspace authorization is unavailable."));
    return;
  }
  auto [task_reply, refused_reply] = base::SplitOnceCallback(std::move(reply));
  auto task = base::BindOnce(&startup::RestoreWorkspaceFromMenu,
                             std::move(*roster), id, expected_generation);
  auto done = base::BindOnce(&FinishRestore, std::move(owner), document,
                             std::move(id), std::move(expected_generation),
                             switch_request, std::move(task_reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          std::move(task), std::move(done))) {
    std::move(refused_reply)
        .Run(Failed("Workspace restore could not start. Try again."));
  }
}

// The replacement window is confirmed (or not) before the menu reports success
// or closes. On failure the stale window, this menu and the confirmed request
// all stay, so the same request id can be retried.
void FinishDetachReopen(MenuOwner owner,
                        content::WeakDocumentPtr document,
                        WorkspaceMenuReply reply,
                        bool reopened) {
  const bool current = owner.IsCurrent(document.AsRenderFrameHostIfValid());
  if (!reopened) {
    if (current) {
      std::move(reply).Run(Failed(
          "This workspace now has its own sign-ins, but its new window did "
          "not open. Try again; this window stays open until it does."));
    }
    return;
  }
  if (current) {
    std::move(reply).Run(Success());
  }
  if (owner.widget) {
    owner.widget->Close();
  }
}

// Settles exactly `request_id`, the request this round trip sent, never
// whatever the window holds by then.
void FinishDetach(MenuOwner owner,
                  content::WeakDocumentPtr document,
                  std::string request_id,
                  WorkspaceMenuReply reply,
                  startup::WorkspaceMenuDetach detached) {
  const bool receipt_ok =
      detached.status == 200 && detached.receipt && owner.session &&
      startup::IsReceiptForDetach(owner.session->workspace(),
                                  *detached.receipt);
  if (!receipt_ok) {
    const bool refused = detached.status == 400 || detached.status == 404 ||
                         detached.status == 409;
    // Without a receipt the engine may still have committed, so the window
    // keeps the confirmed request for an exact retry.
    if (owner.window) {
      SettleWorkspaceDetach(*owner.window, request_id,
                            refused
                                ? startup::WorkspaceDetachOutcome::kRefused
                                : startup::WorkspaceDetachOutcome::kNoReceipt);
    }
    std::move(reply).Run(Failed(
        detached.status == 409
            ? "This workspace's sign-ins changed. Close the menu, reopen it "
              "and try again."
            : detached.status == 400 || detached.status == 404
                  ? "This workspace cannot use its own sign-ins from here."
                  : "The engine could not finish that. Try again; the request "
                    "is safe to repeat."));
    return;
  }
  // The engine has already committed the new set, so reopen even if the menu
  // document went away. The menu replies and closes only after a window on the
  // new set is open.
  auto window = owner.window;
  if (!window) {
    return;
  }
  ReopenWorkspaceAfterDetach(
      *window, std::move(request_id), std::move(*detached.receipt),
      base::BindOnce(&FinishDetachReopen, std::move(owner), document,
                     std::move(reply)));
}

void StartDetach(MenuOwner owner,
                 content::WeakDocumentPtr document,
                 std::string id,
                 std::string request_id,
                 std::string expected_generation,
                 std::string expected_sign_in_set,
                 WorkspaceMenuReply reply,
                 std::optional<WorkspaceRoster> roster) {
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) || !roster ||
      !CanUseRoster(owner, *roster)) {
    std::move(reply).Run(Failed("Workspace authorization is unavailable."));
    return;
  }
  const auto row =
      std::ranges::find(roster->rows, id, &startup::WorkspaceRow::id);
  if (row == roster->rows.end() || row->generation != expected_generation) {
    std::move(reply).Run(Failed(
        "This workspace's sign-ins changed. Close the menu, reopen it and "
        "try again."));
    return;
  }
  // Only the window's own binding is ever sent, so replaying the recorded
  // request below is exactly what this confirmation asked for.
  if (!owner.session || owner.session->workspace().id != id ||
      owner.session->workspace().generation != expected_generation ||
      owner.session->workspace().sign_in_set != expected_sign_in_set) {
    std::move(reply).Run(Failed(
        "This workspace's sign-ins changed. Close the menu, reopen it and "
        "try again."));
    return;
  }
  // Recorded before the engine call, against the window's own binding, so a
  // lost response or a failed reopen can still be recovered with that id. One
  // unresolved request per window: while it runs nothing else is sent, and
  // afterwards a later confirmation replays it (same workspace, generation and
  // previous set, which the caller already checked against the binding)
  // instead of replacing it, so its receipt is never lost.
  auto window = owner.window;
  auto authorized = AuthorizeWorkspaceDetach(*window, std::move(request_id));
  if (!authorized) {
    std::move(reply).Run(
        Failed("A sign-in change from this window is still running. Wait for "
               "it to finish, then try again."));
    return;
  }
  auto sent_id = authorized->request_id;
  auto [task_reply, refused_reply] = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&startup::DetachWorkspaceSignInsFromMenu,
                         std::move(*roster), std::move(authorized->binding.id),
                         authorized->request_id,
                         std::move(authorized->binding.generation),
                         std::move(authorized->binding.sign_in_set)),
          base::BindOnce(&FinishDetach, std::move(owner), document, sent_id,
                         std::move(task_reply)))) {
    // Nothing reached the engine: end this round trip, keep the request.
    if (window) {
      SettleWorkspaceDetach(*window, sent_id,
                            startup::WorkspaceDetachOutcome::kNoReceipt);
    }
    std::move(refused_reply)
        .Run(Failed("The sign-in change could not start. Try again."));
  }
}

// The menu of a window whose general roster read was refused. If the window
// holds a confirmed detach and its row has already moved to another set,
// replay exactly that request: with the row moved, the engine can only return
// the stored receipt or refuse (workspace_registry.rs:569-584), and the old
// window closes only after the new one is open.
void ResumeDetach(MenuOwner owner,
                  content::WeakDocumentPtr document,
                  startup::AuthorizedWorkspaceDetach authorized,
                  WorkspaceMenuReply reply,
                  std::optional<WorkspaceRoster> roster) {
  const bool moved =
      roster && std::ranges::any_of(roster->rows, [&](const auto& row) {
        return startup::IsDetachRecoveryRow(authorized, row) &&
               row.sign_in_set != authorized.binding.sign_in_set;
      });
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) || !moved) {
    std::move(reply).Run(
        Failed("Workspaces could not load. Refresh the menu to try again."));
    return;
  }
  auto binding = std::move(authorized.binding);
  StartDetach(
      std::move(owner), document, std::move(binding.id),
      std::move(authorized.request_id), std::move(binding.generation),
      std::move(binding.sign_in_set),
      base::BindOnce(
          [](WorkspaceMenuReply reply, base::DictValue result) {
            // This document asked for a roster, not a sign-in change.
            std::move(reply).Run(
                result.FindBool("ok").value_or(false)
                    ? Failed("This workspace now uses its own sign-ins and has "
                             "reopened on them.")
                    : std::move(result));
          },
          std::move(reply)),
      std::move(roster));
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

void FinishCircleWheel(MenuOwner owner,
                       content::WeakDocumentPtr document,
                       const WorkspaceRoster& roster,
                       WorkspaceMenuReply reply,
                       std::optional<GURL> viewer) {
  if (!viewer || !owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
      (owner.session && !owner.session->current()) ||
      !startup::IsWorkspaceRosterEpochCurrent(roster)) {
    std::move(reply).Run(Failed("This handoff is no longer available."));
    return;
  }
  owner.window->OpenGURL(*viewer, WindowOpenDisposition::NEW_FOREGROUND_TAB);
  std::move(reply).Run(Success());
  if (owner.widget) {
    owner.widget->Close();
  }
}

void TakeCircleWheel(MenuOwner owner,
                     content::WeakDocumentPtr document,
                     std::string body,
                     WorkspaceMenuReply reply,
                     std::optional<WorkspaceRoster> roster) {
  if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
      (owner.session && !owner.session->current()) || !roster ||
      !CanUseRoster(owner, *roster)) {
    std::move(reply).Run(Failed("Circle authorization is unavailable."));
    return;
  }
  auto replies = base::SplitOnceCallback(std::move(reply));
  auto task = base::BindOnce(&startup::LaunchCircleWheel, *roster,
                             owner.session, std::move(body));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          std::move(task),
          base::BindOnce(&FinishCircleWheel, std::move(owner), document,
                         std::move(*roster), std::move(replies.first)))) {
    std::move(replies.second).Run(Failed("The handoff could not be opened."));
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
                auto authorized =
                    !roster &&
                            owner.IsCurrent(document.AsRenderFrameHostIfValid())
                        ? AuthorizedDetachForWindow(*owner.window)
                        : std::nullopt;
                if (authorized) {
                  auto window = owner.window;
                  ReadWorkspaceRosterForDetach(
                      *window, base::BindOnce(&ResumeDetach, std::move(owner),
                                              document, std::move(*authorized),
                                              std::move(reply)));
                  return;
                }
                std::move(reply).Run(
                    Failed("Workspaces could not load. Refresh the menu to try "
                           "again."));
                return;
              }
              auto [task_reply, refused_reply] =
                  base::SplitOnceCallback(std::move(reply));
              if (!base::ThreadPool::PostTaskAndReplyWithResult(
                      FROM_HERE,
                      {base::MayBlock(), base::WithBaseSyncPrimitives(),
                       base::TaskPriority::USER_VISIBLE},
                      base::BindOnce(&startup::ReadWorkspaceTrashFromMenu,
                                     *roster),
                      base::BindOnce(&FinishSnapshot, owner, document, *roster,
                                     std::move(task_reply)))) {
                if (owner.IsCurrent(document.AsRenderFrameHostIfValid()) &&
                    CanUseRoster(owner, *roster) &&
                    startup::IsWorkspaceRosterEpochCurrent(*roster)) {
                  std::move(refused_reply)
                      .Run(Snapshot(owner, *roster, {}, false));
                }
              }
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
  if (command == "workspaceMenuTakeWheel") {
    const auto* request = args.FindString("request_id");
    const auto* execution = args.FindString("execution_id");
    if (args.size() != 2 || !request ||
        !base::Uuid::ParseLowercase(*request).is_valid() || !execution ||
        execution->empty() || execution->size() > 160) {
      std::move(reply).Run(Failed("Choose a current browser handoff."));
      return;
    }
    auto body = base::WriteJson(args);
    if (!body) {
      std::move(reply).Run(Failed("Choose a current browser handoff."));
      return;
    }
    auto window = owner.window;
    ReadWorkspaceMenu(
        *window, base::BindOnce(&TakeCircleWheel, std::move(owner), document,
                                std::move(*body), std::move(reply)));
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
    const auto switch_request = BeginWorkspaceSwitchRequest();
    ReadWorkspaceMenu(
        *window,
        base::BindOnce(&StartCreate, std::move(owner), document, *slug,
                       std::move(*body), switch_request, std::move(reply)));
    return;
  }
  const auto* action = args.FindString("action");
  if (command != "workspaceMenuAction" || !action) {
    std::move(reply).Run(Failed("Unknown workspace action."));
    return;
  }
  if (*action == "restore") {
    const auto* id = args.FindString("workspace");
    const auto* generation = args.FindString("expected_generation");
    if (!id || !generation || args.size() != 3 || id->empty() ||
        id->size() > 32 || generation->empty() || generation->size() > 64) {
      std::move(reply).Run(Failed("Invalid workspace restore selection."));
      return;
    }
    auto window = owner.window;
    const auto switch_request = BeginWorkspaceSwitchRequest();
    ReadWorkspaceMenu(
        *window, base::BindOnce(&StartRestore, std::move(owner), document, *id,
                                *generation, switch_request, std::move(reply)));
    return;
  }
  if (*action == "detach") {
    const auto* id = args.FindString("workspace");
    const auto* request_id = args.FindString("request_id");
    const auto* generation = args.FindString("expected_generation");
    const auto* sign_in_set = args.FindString("expected_sign_in_set");
    if (!id || !request_id || !generation || !sign_in_set ||
        args.size() != 5 || id->empty() || id->size() > 32 ||
        *id == "default" ||
        !base::Uuid::ParseLowercase(*request_id).is_valid() ||
        generation->empty() || generation->size() > 64 ||
        sign_in_set->empty() || sign_in_set->size() > 32) {
      std::move(reply).Run(Failed("Invalid sign-in change."));
      return;
    }
    // Only the open workspace window, and only the row it was opened on: a
    // window already bound to an older generation or set refuses here.
    if (!owner.session || owner.session->workspace().id != *id ||
        owner.session->workspace().generation != *generation ||
        owner.session->workspace().sign_in_set != *sign_in_set) {
      std::move(reply).Run(Failed(
          "This workspace's sign-ins changed. Close the menu, reopen it and "
          "try again."));
      return;
    }
    auto window = owner.window;
    const auto authorized = AuthorizedDetachForWindow(*window);
    auto start = base::BindOnce(&StartDetach, std::move(owner), document, *id,
                                *request_id, *generation, *sign_in_set,
                                std::move(reply));
    // Only an exact retry of the request this window already sent may read a
    // roster whose row moved to the new set; every other request keeps the
    // general stale-window guard (CanUseWorkspaceRoster).
    if (authorized &&
        startup::IsAuthorizedDetachRetry(*authorized, *request_id, *id,
                                         *generation, *sign_in_set)) {
      ReadWorkspaceRosterForDetach(*window, std::move(start));
    } else {
      ReadWorkspaceMenu(*window, std::move(start));
    }
    return;
  }
  if (*action == "activate") {
    const auto* id = args.FindString("workspace");
    if (!id || args.size() != 2 || id->empty() || id->size() > 32) {
      std::move(reply).Run(Failed("Invalid workspace selection."));
      return;
    }
    auto window = owner.window;
    const auto switch_request = BeginWorkspaceSwitchRequest();
    ReadWorkspaceMenu(
        *window,
        base::BindOnce(&Activate, std::move(owner), document, *id,
                       std::string(), switch_request, std::move(reply)));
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
  auto clear_sheet = base::BindRepeating(set_sheet, false);
  startup::RegisterWorkspaceMenu(
      contents,
      base::BindRepeating(
          &InvokeMenu, MenuOwner{browser.GetWeakPtr(), widget.GetWeakPtr(),
                                 startup::WorkspaceSessionForWindow(browser),
                                 std::move(set_sheet)}),
      std::move(clear_sheet));
}

}  // namespace magican
