// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/vibedev_project_tabs.h"

#include <algorithm>
#include <string>
#include <vector>

#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican/runtime/port_check.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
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

// A loopback URL can reach a remote engine through a local forwarder. The
// actual native Magician executable must own the port on this machine.
std::optional<uint32_t> NativeEngineListener(const GURL& engine) {
  const int port = engine.EffectiveIntPort();
  if (!engine.SchemeIsHTTPOrHTTPS() ||
      (engine.host() != "127.0.0.1" && engine.host() != "localhost") ||
      port <= 0 || port > 65535) {
    return std::nullopt;
  }
  const auto prefix = runtime::InstallPrefix(runtime::HomeDirectory());
  if (prefix.empty()) {
    return std::nullopt;
  }
  const auto expected =
      base::MakeAbsoluteFilePath(prefix.AppendASCII("magician.bin"));
  if (expected.empty()) {
    return std::nullopt;
  }
  const auto engine_port = static_cast<uint16_t>(port);
  const runtime::ContainerPublish endpoint{engine_port, engine_port,
                                           runtime::PublishAddress::kLoopback};
  auto conflicts = runtime::SystemPortOps().Check(base::span_from_ref(endpoint));
  if (conflicts.size() != 1 || conflicts[0].holders.size() != 1) {
    return std::nullopt;
  }
  const auto& holder = conflicts[0].holders.front();
  if (!holder.pid || holder.executable != expected) {
    return std::nullopt;
  }
  return holder.pid;
}

enum class ProjectTabMatch { kNone, kAddress, kPinned, kVerified };

struct ProjectTabCandidate {
  int index = TabStripModel::kNoTab;
  ProjectTabMatch match = ProjectTabMatch::kNone;
};

ProjectTabCandidate FindProject(TabStripModel& tabs,
                                const startup::WorkspaceWindowSession& session,
                                std::string_view project_id) {
  ProjectTabCandidate best;
  for (int index = 0; index < tabs.count(); ++index) {
    auto* contents = tabs.GetWebContentsAt(index);
    if (!contents || contents->IsBeingDestroyed()) {
      continue;
    }
    if (startup::IsVerifiedVibeDevTab(*contents, session, project_id)) {
      return {index, ProjectTabMatch::kVerified};
    }

    // Browser navigation inserts the tab before it commits. Include this
    // address in lookup, below already verified or pinned candidates.
    const auto* pending = contents->GetController().GetPendingEntry();
    const auto* frame = contents->GetPrimaryMainFrame();
    if (!pending && (!frame || frame->IsErrorDocument())) {
      continue;
    }
    const GURL& url = pending ? pending->GetURL()
                              : contents->GetLastCommittedURL();
    if (!startup::IsVibeDevProjectUrl(url, project_id)) {
      continue;
    }
    const auto match = tabs.IsTabPinned(index) ? ProjectTabMatch::kPinned
                                              : ProjectTabMatch::kAddress;
    if (match > best.match) {
      best = {index, match};
    }
  }
  return best;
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

bool IsVibeDevSelector(std::string_view value) {
  return !value.empty() && value.size() <= 128 &&
         std::ranges::all_of(value, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
         });
}

bool IsVibeDevDiffRequestId(std::string_view value) {
  return !value.empty() && value.size() <= 256 &&
         std::ranges::all_of(value, [](char c) {
           // The Studio resolves this opaque selector against the run.
           return c >= '!' && c <= '~';
         });
}

bool IsInVibeDevStudioScope(const startup::WorkspaceWindowSession& session,
                            const startup::Scope& scope) {
  return !scope.principal.empty() && !scope.workspace.empty() &&
         session.roster().login_scope.principal == scope.principal &&
         session.workspace().id == scope.workspace;
}

std::optional<size_t> PickVibeDevStudioWindow(
    base::span<const VibeDevStudioWindowRank> windows) {
  std::optional<size_t> holder;
  std::optional<size_t> front;
  std::optional<size_t> hidden;
  for (size_t index = 0; index < windows.size(); ++index) {
    const auto& window = windows[index];
    if (!window.in_scope) {
      continue;
    }
    if (window.project > 0 &&
        (!holder || window.project > windows[*holder].project)) {
      holder = index;
    }
    if (window.on_screen && !front) {
      front = index;
    }
    if (!hidden) {
      hidden = index;
    }
  }
  if (holder) {
    return holder;
  }
  if (front) {
    return front;
  }
  return hidden;
}

BrowserWindowInterface* FindVibeDevStudioWindow(Profile& profile,
                                                const startup::Scope& scope,
                                                std::string_view project_id) {
  std::vector<BrowserWindowInterface*> windows;
  std::vector<VibeDevStudioWindowRank> ranks;
  GlobalBrowserCollection::GetInstance()->ForEach(
      [&](BrowserWindowInterface* candidate) {
        const ui::BaseWindow* window = candidate->GetWindow();
        if (candidate->GetProfile() != &profile ||
            candidate->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
            candidate->IsDeleteScheduled() || !window ||
            !candidate->GetTabStripModel()) {
          return true;
        }
        const auto session = startup::WorkspaceSessionForWindow(*candidate);
        if (!session) {
          return true;
        }
        // Bind the scope before ranking. Another workspace's window is not
        // even searched for the project, so it cannot outrank this scope.
        const bool in_scope = IsInVibeDevStudioScope(*session, scope);
        const auto match =
            in_scope ? FindProject(*candidate->GetTabStripModel(), *session,
                                   project_id)
                     : ProjectTabCandidate();
        windows.push_back(candidate);
        ranks.push_back({.in_scope = in_scope,
                         .project = static_cast<int>(match.match),
                         .on_screen =
                             window->IsVisible() && !window->IsMinimized()});
        return true;
      },
      BrowserCollection::Order::kActivation);
  const auto index = PickVibeDevStudioWindow(ranks);
  return index ? windows[*index] : nullptr;
}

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

GURL internal::ParseVerifiedVibeDevPreviewUrl(std::string_view response,
                                            int engine_port,
                                            base::Uuid* verified_generation) {
  const auto body = base::JSONReader::ReadDict(response, base::JSON_PARSE_RFC);
  if (!body || !body->FindBool("ready").value_or(false)) {
    return GURL();
  }
  const auto* local_url = body->FindString("local_url");
  const auto port = body->FindInt("port");
  const auto* listener = body->FindDict("verified_listener");
  if (!local_url || !port || !listener || *port < 1 || *port > 65535 ||
      *port == engine_port) {
    return GURL();
  }

  const GURL preview(*local_url);
  const auto* origin = listener->FindString("origin");
  const auto* generation = listener->FindString("generation");
  const auto generation_id =
      generation ? base::Uuid::ParseLowercase(*generation) : base::Uuid();
  if (!preview.is_valid() || !preview.SchemeIsHTTPOrHTTPS() ||
      preview.host() != "localhost" || preview.EffectiveIntPort() != *port ||
      preview.path() != "/" || preview.has_query() || preview.has_ref() ||
      preview.has_username() || preview.has_password() || !origin ||
      GURL(*origin) != preview || !generation_id.is_valid()) {
    return GURL();
  }
  if (verified_generation) {
    *verified_generation = generation_id;
  }
  return preview;
}

std::optional<VerifiedVibeDevPreview> ReadVibeDevLocalPreview(
    const startup::WorkspaceWindowSession& session,
    std::string_view project_id) {
  if (!IsVibeDevSelector(project_id) || !session.current()) {
    return std::nullopt;
  }
  const GURL& engine = session.roster().engine;
  const auto process = NativeEngineListener(engine);
  if (!process) {
    return std::nullopt;
  }
  const auto reply = session.Request(
      "GET", base::StrCat({"/api/magician/v2/vibedev/projects/", project_id,
                          "/preview?verify_listener=true"}),
      {});
  if (!reply || reply->status != 200 || reply->body.size() > 128 * 1024) {
    return std::nullopt;
  }
  base::Uuid generation;
  GURL preview = internal::ParseVerifiedVibeDevPreviewUrl(
      reply->body, engine.EffectiveIntPort(), &generation);
  if (!preview.is_valid() || NativeEngineListener(engine) != process ||
      !session.current()) {
    return std::nullopt;
  }
  return VerifiedVibeDevPreview{std::move(preview), generation, *process};
}

std::optional<CommittedVibeDevPreviewProof> LookupCommittedVibeDevPreview(
    const startup::WorkspaceRoster& roster,
    const startup::WorkspaceWindowSession* session,
    const GURL& origin,
    base::Time navigation_start) {
  const auto& engine = roster.engine;
  if ((session && (&session->roster() != &roster || !session->current())) ||
      navigation_start.is_null() || !origin.SchemeIsHTTPOrHTTPS() ||
      origin.host() != "localhost" ||
      origin.EffectiveIntPort() == engine.EffectiveIntPort()) {
    return std::nullopt;
  }
  const auto process = NativeEngineListener(engine);
  if (!process) {
    return std::nullopt;
  }
  const GURL url = net::AppendQueryParameter(
      engine.Resolve("/api/magician/v2/vibedev/preview/listener"),
      "origin", origin.spec());
  const auto reply = session
                         ? session->Request("GET", url.PathForRequest(), {})
                         : startup::ReadPersonalPreviewListener(roster, url);
  if (!reply || reply->status != 200 || reply->body.size() > 8192 ||
      NativeEngineListener(engine) != process ||
      (session ? !session->current()
               : !startup::IsWorkspaceRosterCurrent(roster))) {
    return std::nullopt;
  }
  const auto body = base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  const auto* match = body ? body->FindDict("match") : nullptr;
  const auto* project = match ? match->FindString("project_id") : nullptr;
  const auto* listener = match ? match->FindDict("listener") : nullptr;
  const auto* reported_origin = listener ? listener->FindString("origin") : nullptr;
  const auto* generation =
      listener ? listener->FindString("generation") : nullptr;
  const auto generation_id =
      generation ? base::Uuid::ParseLowercase(*generation) : base::Uuid();
  const auto first_sample =
      listener ? listener->FindDouble("observed_since_ms") : std::nullopt;
  if (!project || !IsVibeDevSelector(*project) || !reported_origin ||
      GURL(*reported_origin) != origin || !generation_id.is_valid() ||
      !first_sample || *first_sample <= 0 ||
      base::Time::FromMillisecondsSinceUnixEpoch(*first_sample) >
          navigation_start) {
    return std::nullopt;
  }
  return CommittedVibeDevPreviewProof{*project, generation_id, *process,
                                      base::TimeTicks::Now()};
}

bool OpenVibeDevProjectTab(BrowserWindowInterface& source,
                           const startup::WorkspaceWindowSession& session,
                           std::string_view project_id,
                           std::string_view task_id,
                           bool show_preview,
                           std::string_view diff_request_id,
                           std::string_view terminal_thread,
                           std::string_view terminal_session) {
  if ((terminal_thread.empty() != terminal_session.empty()) ||
      (!terminal_session.empty() &&
       (terminal_thread != "vibedev" || !IsVibeDevSelector(terminal_session) ||
        show_preview || !diff_request_id.empty() || task_id.empty())) ||
      (show_preview && task_id.empty()) ||
      (!diff_request_id.empty() &&
       (show_preview || task_id.empty() ||
        !IsVibeDevDiffRequestId(diff_request_id))) ||
      !SharesProjectScope(source, source, session)) {
    return false;
  }
  BrowserWindowInterface* owner = nullptr;
  ProjectTabCandidate best;
  GlobalBrowserCollection::GetInstance()->ForEach(
      [&](BrowserWindowInterface* candidate) {
        if (SharesProjectScope(*candidate, source, session)) {
          const auto match =
              FindProject(*candidate->GetTabStripModel(), session, project_id);
          if (match.match > best.match) {
            best = match;
            owner = candidate;
          }
        }
        return best.match != ProjectTabMatch::kVerified;
      },
      BrowserCollection::Order::kCreation);
  const auto source_ref = source.GetWeakPtr();
  const auto owner_ref = owner ? owner->GetWeakPtr() : source_ref;
  base::WeakPtr<content::WebContents> target_contents;
  const auto destination = [&](const GURL& studio) {
    return terminal_thread.empty()
               ? startup::VibeDevStudioDestination(
                     studio, task_id, show_preview, diff_request_id)
               : startup::VibeDevTerminalDestination(
                     project_id, task_id, terminal_thread, terminal_session);
  };
  if (!owner) {
    const GURL url = destination(startup::VibeDevProjectUrl(project_id, {}));
    auto* contents = chrome::AddSelectedTabWithURL(
        &source, url, ui::PAGE_TRANSITION_AUTO_BOOKMARK);
    if (!contents) {
      return false;
    }
    target_contents = contents->GetWeakPtr();
  } else {
    auto* contents = owner->GetTabStripModel()->GetWebContentsAt(best.index);
    target_contents = contents->GetWeakPtr();
    auto& controller = contents->GetController();
    const auto* pending = controller.GetPendingEntry();
    if (pending && !startup::IsVibeDevProjectUrl(pending->GetURL(), project_id)) {
      // Keep the canonical tab while Go is in flight. A second request must
      // neither create a duplicate nor interrupt the original navigation.
      return false;
    }
    if (startup::IsVibeDevGoExcursion(*contents, session, project_id)) {
      if (!startup::ReturnToVerifiedVibeDevTab(
              *contents, session, project_id, task_id, show_preview,
              diff_request_id, terminal_thread, terminal_session)) {
        return false;
      }
    } else {
      const auto* entry = pending ? pending : controller.GetLastCommittedEntry();
      if (!entry || !startup::IsVibeDevProjectUrl(entry->GetURL(), project_id)) {
        return false;
      }
      if (!task_id.empty()) {
        const GURL target = destination(entry->GetURL());
        if (target != entry->GetURL()) {
          content::NavigationController::LoadURLParams params(target);
          params.transition_type = ui::PAGE_TRANSITION_AUTO_BOOKMARK;
          controller.LoadURLWithParams(params);
        }
      }
    }
  }
  if (!source_ref || !owner_ref || !target_contents ||
      startup::WorkspaceSessionForWindow(*source_ref).get() != &session ||
      !SharesProjectScope(*owner_ref, *source_ref, session)) {
    return false;
  }
  owner = owner_ref.get();
  auto* tabs = owner->GetTabStripModel();
  int index = tabs->GetIndexOfWebContents(target_contents.get());
  if (index == TabStripModel::kNoTab) {
    return false;
  }
  startup::BindVerifiedVibeDevTab(*target_contents, session, project_id);
  index = tabs->SetTabPinned(index, true);
  tabs->ActivateTabAt(index);
  owner->GetWindow()->Show();
  owner->GetWindow()->Activate();
  return true;
}

}  // namespace magican
