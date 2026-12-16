// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/profiles/magican_workspace_menu.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/memory/ref_counted.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/unguessable_token.h"
#include "base/uuid.h"
#include "chrome/browser/magican/startup/workspace_menu_document.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_window.h"
#include "chrome/browser/profiles/profiles_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/chrome_pages.h"
#include "chrome/browser/ui/dialogs/browser_dialogs.h"
#include "chrome/browser/ui/views/profiles/magican_workspace_switcher.h"
#include "content/public/browser/document_user_data.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/weak_document_ptr.h"
#include "ui/base/models/dialog_model.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/base/window_open_disposition.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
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
  auto snapshot =
      Success()
          .Set("current",
               owner.session ? owner.session->workspace().id : "default")
          .Set("canGuest",
               profiles::IsGuestModeEnabled(*owner.window->GetProfile()))
          // Only published after a successful CanUseRoster check.
          .Set("canCircle", true)
          .Set("canReassign", !!owner.session)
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

class CircleForgetDocument
    : public content::DocumentUserData<CircleForgetDocument> {
 public:
  ~CircleForgetDocument() override { live->data.store(false); }

  const scoped_refptr<startup::CustodyLiveness> live =
      base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
  bool pending = false;

 private:
  friend class content::DocumentUserData<CircleForgetDocument>;
  explicit CircleForgetDocument(content::RenderFrameHost* frame)
      : DocumentUserData(frame) {}

  DOCUMENT_USER_DATA_KEY_DECL();
};

DOCUMENT_USER_DATA_KEY_IMPL(CircleForgetDocument);

bool CanForgetFromRoster(const MenuOwner& owner,
                         const WorkspaceRoster& roster) {
  if (!CanUseRoster(owner, roster) ||
      !startup::IsWorkspaceRosterEpochCurrent(roster)) {
    return false;
  }
  if (!owner.session) {
    return roster.login_owner.path == owner.window->GetProfile()->GetPath();
  }
  const auto& workspace = owner.session->workspace();
  const auto row =
      std::ranges::find(roster.rows, workspace.id, &startup::WorkspaceRow::id);
  return owner.session->current() && row != roster.rows.end() &&
         row->sign_in_set == workspace.sign_in_set;
}

void ConfirmCircleForget(MenuOwner owner,
                         content::WeakDocumentPtr document,
                         WorkspaceRoster roster,
                         startup::CircleForgetTarget target,
                         base::TimeTicks deadline,
                         WorkspaceMenuReply reply) {
  auto* frame = document.AsRenderFrameHostIfValid();
  auto* state =
      frame ? CircleForgetDocument::GetForCurrentDocument(frame) : nullptr;
  if (!state || !owner.IsCurrent(frame) ||
      !CanForgetFromRoster(owner, roster) ||
      base::TimeTicks::Now() >= deadline) {
    std::move(reply).Run(
        Failed("This Mac's pairing could not be confirmed. Refresh Circle."));
    return;
  }
  auto [settled, unavailable] = base::SplitOnceCallback(std::move(reply));
  auto live = state->live;
  auto task = base::BindOnce(
      [](WorkspaceRoster roster, scoped_refptr<WorkspaceWindowSession> session,
         startup::CircleForgetTarget target,
         scoped_refptr<startup::CustodyLiveness> live,
         base::TimeTicks deadline) {
        return startup::ForgetCircleDevice(roster, std::move(session), target,
                                           *live, deadline);
      },
      roster, owner.session, std::move(target), std::move(live), deadline);
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          std::move(task),
          base::BindOnce(
              [](MenuOwner owner, content::WeakDocumentPtr document,
                 WorkspaceRoster roster, WorkspaceMenuReply reply,
                 startup::CircleForgetResult result) {
                if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
                    !CanForgetFromRoster(owner, roster)) {
                  std::move(reply).Run(
                      Failed("Refresh Circle to check the Mac's status."));
                  return;
                }
                switch (result) {
                  case startup::CircleForgetResult::kForgotten:
                    std::move(reply).Run(Success());
                    return;
                  case startup::CircleForgetResult::kChanged:
                    std::move(reply).Run(
                        Failed("This Mac's pairing changed. Refresh Circle."));
                    return;
                  case startup::CircleForgetResult::kUnconfirmed:
                    std::move(reply).Run(
                        Failed("Forget could not be confirmed. Refresh Circle "
                               "before trying again."));
                    return;
                }
              },
              std::move(owner), document, std::move(roster),
              std::move(settled)))) {
    std::move(unavailable).Run(Failed("Forget could not start."));
  }
}

void ShowCircleForgetConfirmation(
    MenuOwner owner,
    content::WeakDocumentPtr document,
    WorkspaceRoster roster,
    WorkspaceMenuReply reply,
    std::optional<startup::CircleForgetTarget> target) {
  if (!target || !owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
      !CanForgetFromRoster(owner, roster)) {
    std::move(reply).Run(
        Failed("This Mac is no longer available to forget. Refresh Circle."));
    return;
  }
  auto* bubble = owner.widget->widget_delegate()->AsBubbleDialogDelegate();
  if (!bubble) {
    std::move(reply).Run(Failed("The workspace menu is no longer open."));
    return;
  }
  const auto label =
      base::CollapseWhitespace(base::UTF8ToUTF16(target->label), false);
  if (label.empty()) {
    std::move(reply).Run(Failed("The Mac's name could not be read."));
    return;
  }

  // Keep the originating menu document alive while the browser-owned modal
  // takes focus. A close or reload still retires that document and its grant.
  auto [accepted, cancelled] = base::SplitOnceCallback(std::move(reply));
  auto committed = base::MakeRefCounted<base::RefCountedData<bool>>(false);
  auto modal =
      ui::DialogModel::Builder()
          .SetTitle(u"Forget this Mac?")
          .AddParagraph(ui::DialogModelLabel(label))
          .AddParagraph(ui::DialogModelLabel(
              u"Its sync and sign-in access will be revoked. To use it again, "
              u"pair it with Magican."))
          .AddOkButton(
              base::BindOnce(
                  [](scoped_refptr<base::RefCountedData<bool>> committed,
                     base::OnceClosure accept) {
                    committed->data = true;
                    std::move(accept).Run();
                  },
                  committed,
                  base::BindOnce(&ConfirmCircleForget, owner, document,
                                 std::move(roster), std::move(*target),
                                 base::TimeTicks::Now() + base::Minutes(1),
                                 std::move(accepted))),
              ui::DialogModel::Button::Params().SetLabel(u"Forget"))
          .AddCancelButton(base::DoNothing())
          .OverrideDefaultButton(ui::mojom::DialogButton::kCancel)
          .SetEnableInputProtection(true)
          .SetDialogDestroyingCallback(base::BindOnce(
              [](std::unique_ptr<
                     views::BubbleDialogDelegate::CloseOnDeactivatePin>,
                 scoped_refptr<base::RefCountedData<bool>> committed,
                 WorkspaceMenuReply reply) {
                if (!committed->data) {
                  std::move(reply).Run(
                      Failed("Forget cancelled.").Set("cancelled", true));
                }
              },
              bubble->PreventCloseOnDeactivate(), committed,
              std::move(cancelled)))
          .Build();
  chrome::ShowBrowserModal(owner.window.get(), std::move(modal));
}

void StartCircleForget(MenuOwner owner,
                       content::WeakDocumentPtr document,
                       std::string device_id,
                       std::string generation,
                       WorkspaceMenuReply reply,
                       std::optional<WorkspaceRoster> roster) {
  if (!roster || !owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
      !CanForgetFromRoster(owner, *roster)) {
    std::move(reply).Run(Failed("Circle authorization is unavailable."));
    return;
  }
  auto [loaded, unavailable] = base::SplitOnceCallback(std::move(reply));
  auto read =
      base::BindOnce(&startup::ReadCircleForgetTarget, *roster, owner.session,
                     std::move(device_id), std::move(generation));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          std::move(read),
          base::BindOnce(&ShowCircleForgetConfirmation, std::move(owner),
                         document, std::move(*roster), std::move(loaded)))) {
    std::move(unavailable)
        .Run(Failed("This Mac's pairing could not be loaded."));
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

enum class CircleHandoffCommand { kDesktops, kSend, kState };

struct CircleHandoffSelection {
  startup::CircleHandoffTarget target;
  std::string attempt_key;
};

std::optional<CircleHandoffSelection> ParseCircleHandoffSelection(
    const base::DictValue& args) {
  const auto* request = args.FindString("request_id");
  const auto* execution = args.FindString("execution_id");
  const auto* device = args.FindString("peer_device_id");
  const auto* key = args.FindString("idempotency_key");
  const auto valid_id = [](const std::string* id) {
    return id && !id->empty() && id->size() <= 256 && base::IsStringUTF8(*id) &&
           std::ranges::none_of(
               *id, [](unsigned char c) { return c < 32 || c == 127; });
  };
  if (args.size() != 4 || !valid_id(request) || !valid_id(execution) ||
      !valid_id(device) || !key ||
      !base::Uuid::ParseLowercase(*key).is_valid()) {
    return std::nullopt;
  }
  return CircleHandoffSelection{{*request, *execution, *device}, *key};
}

class CircleHandoffDocument
    : public content::DocumentUserData<CircleHandoffDocument> {
 public:
  struct Attempt {
    startup::CircleHandoffTarget target;
    WorkspaceRoster roster;
    std::optional<startup::CircleHandoffInvitation> invitation;
  };

  ~CircleHandoffDocument() override { live->data.store(false); }

  const scoped_refptr<startup::CustodyLiveness> live =
      base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
  std::map<std::string, Attempt> attempts;

 private:
  friend class content::DocumentUserData<CircleHandoffDocument>;
  explicit CircleHandoffDocument(content::RenderFrameHost* frame)
      : DocumentUserData(frame) {}

  DOCUMENT_USER_DATA_KEY_DECL();
};

DOCUMENT_USER_DATA_KEY_IMPL(CircleHandoffDocument);

base::DictValue CircleHandoffRefused() {
  return base::DictValue().Set("ok", false);
}

base::DictValue CircleHandoffSent(
    const std::optional<startup::CircleHandoffInvitation>& invitation) {
  const int64_t left =
      invitation ? (invitation->expires_at - base::TimeTicks::Now()).InSeconds()
                 : 0;
  if (left < 1) {
    return CircleHandoffRefused();
  }
  return Success().Set("expires_in", static_cast<int>(left));
}

bool CircleHandoffOwnerCurrent(const MenuOwner& owner,
                               content::RenderFrameHost* frame,
                               const WorkspaceRoster& roster) {
  return owner.IsCurrent(frame) && CanUseRoster(owner, roster) &&
         (!owner.session || owner.session->current()) &&
         startup::IsWorkspaceRosterEpochCurrent(roster);
}

bool SameCircleHandoffOwner(const WorkspaceRoster& original,
                            const WorkspaceRoster& current) {
  return startup::IsWorkspaceRosterEpochCurrent(original) &&
         original.login_owner.stable_id == current.login_owner.stable_id &&
         original.engine == current.engine &&
         original.route_revision == current.route_revision &&
         original.login_scope == current.login_scope;
}

struct CircleHandoffReply {
  base::DictValue projection;
  std::optional<startup::CircleHandoffInvitation> invitation;
};

CircleHandoffReply DispatchCircleHandoff(
    const WorkspaceRoster& roster,
    scoped_refptr<WorkspaceWindowSession> session,
    scoped_refptr<startup::CustodyLiveness> live,
    CircleHandoffCommand command,
    std::optional<CircleHandoffSelection> selection,
    std::optional<startup::CircleHandoffInvitation> invitation) {
  switch (command) {
    case CircleHandoffCommand::kDesktops: {
      auto desktops =
          startup::ReadCircleHandoffDesktops(roster, session.get(), *live);
      return {desktops ? Success().Set("desktops", std::move(*desktops))
                       : CircleHandoffRefused(),
              std::nullopt};
    }
    case CircleHandoffCommand::kSend:
      return {CircleHandoffRefused(),
              startup::SendCircleHandoffInvitation(roster, session.get(), *live,
                                                   selection->target)};
    case CircleHandoffCommand::kState: {
      auto state = startup::ReadCircleHandoffInviteState(
          roster, session.get(), *live, selection->target, *invitation);
      return {state ? Success().Set("state", *state) : CircleHandoffRefused(),
              std::nullopt};
    }
  }
  return {CircleHandoffRefused(), std::nullopt};
}

void FinishCircleHandoff(MenuOwner owner,
                         content::WeakDocumentPtr document,
                         const WorkspaceRoster& roster,
                         CircleHandoffCommand command,
                         std::optional<CircleHandoffSelection> selection,
                         WorkspaceMenuReply reply,
                         CircleHandoffReply result) {
  auto* frame = document.AsRenderFrameHostIfValid();
  if (!CircleHandoffOwnerCurrent(owner, frame, roster)) {
    std::move(reply).Run(CircleHandoffRefused());
    return;
  }
  if (command != CircleHandoffCommand::kDesktops) {
    auto* state = CircleHandoffDocument::GetForCurrentDocument(frame);
    if (!state) {
      std::move(reply).Run(CircleHandoffRefused());
      return;
    }
    auto attempt = state->attempts.find(selection->attempt_key);
    if (attempt == state->attempts.end() ||
        attempt->second.target != selection->target ||
        !SameCircleHandoffOwner(attempt->second.roster, roster)) {
      std::move(reply).Run(CircleHandoffRefused());
      return;
    }
    if (command == CircleHandoffCommand::kSend) {
      attempt->second.invitation = std::move(result.invitation);
      std::move(reply).Run(CircleHandoffSent(attempt->second.invitation));
      return;
    }
  }
  std::move(reply).Run(std::move(result.projection));
}

void StartCircleHandoff(MenuOwner owner,
                        content::WeakDocumentPtr document,
                        CircleHandoffCommand command,
                        std::optional<CircleHandoffSelection> selection,
                        WorkspaceMenuReply reply,
                        std::optional<WorkspaceRoster> roster) {
  auto* frame = document.AsRenderFrameHostIfValid();
  if (!roster || !CircleHandoffOwnerCurrent(owner, frame, *roster)) {
    std::move(reply).Run(CircleHandoffRefused());
    return;
  }

  auto* state = CircleHandoffDocument::GetOrCreateForCurrentDocument(frame);
  std::optional<startup::CircleHandoffInvitation> invitation;
  if (selection) {
    auto attempt = state->attempts.find(selection->attempt_key);
    if (attempt != state->attempts.end()) {
      if (attempt->second.target != selection->target ||
          !SameCircleHandoffOwner(attempt->second.roster, *roster)) {
        std::move(reply).Run(CircleHandoffRefused());
        return;
      }
      invitation = attempt->second.invitation;
      if (command == CircleHandoffCommand::kSend) {
        std::move(reply).Run(CircleHandoffSent(invitation));
        return;
      }
    }
    if (command == CircleHandoffCommand::kState) {
      if (!invitation) {
        std::move(reply).Run(CircleHandoffRefused());
        return;
      }
    } else {
      // Reserve before dispatch. A pending or ambiguous reply cannot cause a
      // second POST, and the native entry cannot be evicted and replayed.
      if (state->attempts.size() >= 64) {
        std::move(reply).Run(CircleHandoffRefused());
        return;
      }
      state->attempts.emplace(selection->attempt_key,
                              CircleHandoffDocument::Attempt{
                                  selection->target, *roster, std::nullopt});
    }
  }

  auto [task_reply, refused_reply] = base::SplitOnceCallback(std::move(reply));
  auto task =
      base::BindOnce(&DispatchCircleHandoff, *roster, owner.session,
                     state->live, command, selection, std::move(invitation));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          std::move(task),
          base::BindOnce(&FinishCircleHandoff, std::move(owner), document,
                         std::move(*roster), command, std::move(selection),
                         std::move(task_reply)))) {
    std::move(refused_reply).Run(CircleHandoffRefused());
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

  if (command == "workspaceMenuHandoffDesktops" ||
      command == "workspaceMenuSendHandoff" ||
      command == "workspaceMenuHandoffInviteState") {
    const bool desktops = command == "workspaceMenuHandoffDesktops";
    const bool status = command == "workspaceMenuHandoffInviteState";
    auto selection =
        desktops ? std::nullopt : ParseCircleHandoffSelection(args);
    if ((desktops ? !args.empty() : !selection) ||
        (!status && !frame.ConsumeTransientUserActivation())) {
      std::move(reply).Run(CircleHandoffRefused());
      return;
    }
    const auto operation = desktops ? CircleHandoffCommand::kDesktops
                           : status ? CircleHandoffCommand::kState
                                    : CircleHandoffCommand::kSend;
    auto window = owner.window;
    ReadWorkspaceMenu(
        *window,
        base::BindOnce(&StartCircleHandoff, std::move(owner), document,
                       operation, std::move(selection), std::move(reply)));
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
  if (command == "workspaceMenuForgetMac") {
    const auto* device_id = args.FindString("device_id");
    const auto* generation = args.FindString("forget_generation");
    if (args.size() != 2 || !device_id || device_id->empty() ||
        device_id->size() > 160 || !generation || generation->size() != 64) {
      std::move(reply).Run(Failed("Select a stale Mac in Circle."));
      return;
    }
    auto* state = CircleForgetDocument::GetOrCreateForCurrentDocument(&frame);
    if (state->pending) {
      std::move(reply).Run(Failed("A confirmation is already open."));
      return;
    }
    state->pending = true;
    auto complete = base::BindOnce(
        [](content::WeakDocumentPtr document, WorkspaceMenuReply reply,
           base::DictValue result) {
          if (auto* frame = document.AsRenderFrameHostIfValid()) {
            if (auto* state =
                    CircleForgetDocument::GetForCurrentDocument(frame)) {
              state->pending = false;
            }
          }
          std::move(reply).Run(std::move(result));
        },
        document, std::move(reply));
    auto window = owner.window;
    ReadWorkspaceMenu(
        *window, base::BindOnce(&StartCircleForget, std::move(owner), document,
                                *device_id, *generation, std::move(complete)));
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
  if (*action == "reassign") {
    const auto* id = args.FindString("workspace");
    const auto* generation = args.FindString("expected_generation");
    if (!owner.session || !id || !generation || args.size() != 3 ||
        id->empty() || id->size() > 32 || generation->empty() ||
        generation->size() > 64) {
      std::move(reply).Run(Failed("Choose a destination workspace."));
      return;
    }
    auto window = owner.window;
    ReadWorkspaceMenu(
        *window,
        base::BindOnce(
            [](MenuOwner owner, content::WeakDocumentPtr document,
               std::string id, std::string generation, WorkspaceMenuReply reply,
               std::optional<WorkspaceRoster> roster) {
              if (!owner.IsCurrent(document.AsRenderFrameHostIfValid()) ||
                  !roster || !CanUseRoster(owner, *roster)) {
                std::move(reply).Run(Failed("That workspace is unavailable."));
                return;
              }
              ReassignWorkspaceWindow(
                  *owner.window, std::move(*roster), id, generation,
                  base::BindOnce(
                      [](WorkspaceMenuReply reply, bool moved) {
                        std::move(reply).Run(
                            moved ? Success()
                                  : Failed("Couldn’t move this window. Its "
                                           "original tabs are still open."));
                      },
                      std::move(reply)));
            },
            std::move(owner), document, *id, *generation, std::move(reply)));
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
