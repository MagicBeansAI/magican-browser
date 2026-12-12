// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/vibedev_project_tabs.h"

#include <string>

#include "base/json/json_reader.h"
#include "base/strings/strcat.h"
#include "chrome/browser/magican/startup/vibedev_tab_history.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "net/base/url_util.h"
#include "ui/base/base_window.h"
#include "ui/base/page_transition_types.h"
#include "url/gurl.h"

namespace magican {
namespace {

int FindProject(TabStripModel& tabs,
                const startup::WorkspaceWindowSession& session,
                std::string_view project_id) {
  for (int index = 0; index < tabs.count(); ++index) {
    auto* contents = tabs.GetWebContentsAt(index);
    if (!contents || contents->IsBeingDestroyed()) {
      continue;
    }
    auto* pending = contents->GetController().GetPendingEntry();
    if (startup::IsVibeDevGoExcursion(*contents, session, project_id)) {
      return index;
    }
    if (pending) {
      // Browser navigation inserts the tab before it commits. Include it in
      // lookup so that the next explicit open can reuse the same tab.
      if (startup::IsVibeDevProjectUrl(pending->GetURL(), project_id)) {
        return index;
      }
      continue;
    }
    if (!contents->GetPrimaryMainFrame()->IsErrorDocument() &&
        startup::IsVibeDevProjectUrl(contents->GetLastCommittedURL(),
                                     project_id)) {
      return index;
    }
  }
  return TabStripModel::kNoTab;
}

bool SharesProjectScope(BrowserWindowInterface& candidate,
                        BrowserWindowInterface& source,
                        const startup::WorkspaceWindowSession& session) {
  if (candidate.GetProfile() != source.GetProfile() ||
      candidate.GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      candidate.IsDeleteScheduled() || !candidate.GetWindow() ||
      !candidate.GetTabStripModel()) {
    return false;
  }
  const auto other = startup::WorkspaceSessionForWindow(candidate);
  return other && other->roster().engine == session.roster().engine &&
         other->roster().route_revision == session.roster().route_revision &&
         other->roster().login_scope.principal ==
             session.roster().login_scope.principal &&
         other->workspace().id == session.workspace().id &&
         other->workspace().sign_in_set == session.workspace().sign_in_set &&
         other->workspace().generation == session.workspace().generation;
}

}  // namespace

bool CanOpenVibeDevProject(const startup::WorkspaceWindowSession& session,
                           std::string_view project_id,
                           std::string_view task_id) {
  auto reply = session.Request(
      "GET",
      task_id.empty() ? base::StrCat({"/api/magician/v2/vibedev/projects/",
                                      project_id, "/info"})
                      : base::StrCat({"/api/magician/v2/vibedev/projects/",
                                      project_id, "/continuation/", task_id}),
      {});
  if (!reply || reply->status != 200 || reply->body.size() > 128 * 1024) {
    return false;
  }
  const auto data =
      base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  const auto* verified_id = data ? data->FindString("project_id") : nullptr;
  const auto* verified_task = data ? data->FindString("task_id") : nullptr;
  return verified_id && *verified_id == project_id &&
         (task_id.empty() || (verified_task && *verified_task == task_id));
}

bool OpenVibeDevProjectTab(BrowserWindowInterface& source,
                           const startup::WorkspaceWindowSession& session,
                           std::string_view project_id,
                           std::string_view task_id) {
  if (!SharesProjectScope(source, source, session)) {
    return false;
  }
  BrowserWindowInterface* owner = nullptr;
  int index = TabStripModel::kNoTab;
  GlobalBrowserCollection::GetInstance()->ForEach(
      [&](BrowserWindowInterface* candidate) {
        if (SharesProjectScope(*candidate, source, session)) {
          index =
              FindProject(*candidate->GetTabStripModel(), session, project_id);
          if (index != TabStripModel::kNoTab) {
            owner = candidate;
            return false;
          }
        }
        return true;
      },
      BrowserCollection::Order::kCreation);
  if (!owner) {
    const GURL url = startup::VibeDevProjectUrl(project_id, task_id);
    auto* contents = chrome::AddSelectedTabWithURL(
        &source, url, ui::PAGE_TRANSITION_AUTO_BOOKMARK);
    if (!contents) {
      return false;
    }
    owner = &source;
    index = owner->GetTabStripModel()->GetIndexOfWebContents(contents);
    if (index == TabStripModel::kNoTab) {
      return false;
    }
  } else {
    auto* contents = owner->GetTabStripModel()->GetWebContentsAt(index);
    if (startup::IsVibeDevGoExcursion(*contents, session, project_id)) {
      if (!startup::ReturnToVerifiedVibeDevTab(*contents, session, project_id,
                                              task_id)) {
        return false;
      }
    } else if (!task_id.empty()) {
      auto& controller = contents->GetController();
      const auto* entry = controller.GetPendingEntry();
      if (!entry) {
        entry = controller.GetLastCommittedEntry();
      }
      if (!entry || !startup::IsVibeDevProjectUrl(entry->GetURL(), project_id)) {
        return false;
      }
      // Keep the Studio variant and other selectors when changing just the run.
      const GURL target =
          net::AppendOrReplaceQueryParameter(entry->GetURL(), "task", task_id);
      if (target != entry->GetURL()) {
        content::NavigationController::LoadURLParams params(target);
        params.transition_type = ui::PAGE_TRANSITION_AUTO_BOOKMARK;
        controller.LoadURLWithParams(params);
      }
    }
  }
  auto* tabs = owner->GetTabStripModel();
  auto* contents = tabs->GetWebContentsAt(index);
  startup::BindVerifiedVibeDevTab(*contents, session, project_id);
  index = tabs->SetTabPinned(index, true);
  tabs->ActivateTabAt(index);
  owner->GetWindow()->Show();
  owner->GetWindow()->Activate();
  return true;
}

}  // namespace magican
