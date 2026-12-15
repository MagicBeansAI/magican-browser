// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/vibedev_tab_history.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/check.h"
#include "base/check_op.h"
#include "base/functional/bind.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/unguessable_token.h"
#include "chrome/browser/magican/startup/vibedev_navigation_transition.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "net/base/url_util.h"
#include "ui/base/base_window.h"
#include "ui/base/page_transition_types.h"
#include "url/gurl.h"

namespace magican::startup {

namespace {

GURL ClearTerminalSelectors(const GURL& studio) {
  std::vector<std::string_view> keep;
  bool had_terminal_selector = false;
  for (auto parameter : base::SplitStringPiece(
           studio.query(), "&", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL)) {
    const auto key = base::UnescapeURLComponent(
        parameter.substr(0, parameter.find('=')), base::UnescapeRule::NORMAL);
    if (key == "terminal" || key == "terminal_session") {
      had_terminal_selector = true;
      continue;
    }
    keep.push_back(parameter);
  }
  if (!had_terminal_selector) {
    return studio;
  }
  GURL::Replacements replacements;
  const std::string query = base::JoinString(keep, "&");
  replacements.SetQueryStr(query);
  return studio.ReplaceComponents(replacements);
}

struct WorkspaceKey {
  GURL engine;
  uint64_t route_revision;
  std::string principal;
  std::string workspace;
  std::string sign_in_set;
  std::string generation;

  bool operator==(const WorkspaceKey&) const = default;
};

WorkspaceKey KeyFor(const WorkspaceWindowSession& session) {
  const auto& roster = session.roster();
  const auto& workspace = session.workspace();
  return {roster.engine, roster.route_revision, roster.login_scope.principal,
          workspace.id,  workspace.sign_in_set, workspace.generation};
}

class VibeDevTabHistory
    : public content::WebContentsObserver,
      public content::WebContentsUserData<VibeDevTabHistory> {
 public:
  ~VibeDevTabHistory() override = default;

  bool Matches(const WorkspaceWindowSession& session,
               std::string_view project) const {
    return scope_ && *scope_ == KeyFor(session) && project_ == project;
  }

  void Bind(const WorkspaceWindowSession& session, std::string_view project) {
    if (!Matches(session, project)) {
      Clear();
      scope_ = KeyFor(session);
      project_ = project;
    }
    const auto* entry = web_contents()->GetController().GetLastCommittedEntry();
    if (entry && IsVibeDevProjectUrl(entry->GetURL(), project_)) {
      studio_entry_ = entry->GetUniqueID();
    }
  }

  void Track(content::NavigationHandle& navigation,
             const WorkspaceWindowSession& session,
             std::optional<gfx::Point> mode_pill) {
    const auto* entry = web_contents()->GetController().GetLastCommittedEntry();
    if (Matches(session, project_) && entry && studio_entry_ &&
        entry->GetUniqueID() == *studio_entry_ &&
        IsVibeDevProjectUrl(entry->GetURL(), project_) &&
        navigation.IsInPrimaryMainFrame() && !navigation.IsSameDocument()) {
      go_navigation_ = navigation.GetNavigationId();
      go_pill_in_window_.reset();
      if (mode_pill) {
        if (const auto* window = OwningWindow()) {
          go_pill_in_window_ =
              *mode_pill - window->GetBounds().OffsetFromOrigin();
        }
      }
      MaybeStartVibeDevNavigationTransition(navigation, session, mode_pill);
    }
  }

  bool IsAway() const { return away_; }

  std::optional<int> FindStudioEntry() const {
    if (!studio_entry_) {
      return std::nullopt;
    }
    auto& controller = web_contents()->GetController();
    for (int index = 0; index < controller.GetEntryCount(); ++index) {
      const auto* entry = controller.GetEntryAtIndex(index);
      if (entry && entry->GetUniqueID() == *studio_entry_ &&
          IsVibeDevProjectUrl(entry->GetURL(), project_)) {
        return index;
      }
    }
    return std::nullopt;
  }

 private:
  friend class content::WebContentsUserData<VibeDevTabHistory>;

  explicit VibeDevTabHistory(content::WebContents* contents)
      : WebContentsObserver(contents), WebContentsUserData(*contents) {
    if (auto* tab = tabs::TabInterface::MaybeGetFromContents(contents)) {
      insertion_ = tab->RegisterDidInsert(base::BindRepeating(
          &VibeDevTabHistory::DidInsert, base::Unretained(this)));
    }
  }

  void DidInsert(tabs::TabInterface* tab) {
    auto* window = tab->GetBrowserWindowInterface();
    const auto session = window ? WorkspaceSessionForWindow(*window) : nullptr;
    if (!session || !Matches(*session, project_)) {
      Clear();
    }
  }

  const ui::BaseWindow* OwningWindow() const {
    auto* tab = tabs::TabInterface::MaybeGetFromContents(web_contents());
    auto* browser = tab ? tab->GetBrowserWindowInterface() : nullptr;
    return browser ? browser->GetWindow() : nullptr;
  }

  void DidStartNavigation(content::NavigationHandle* navigation) override {
    if (!away_ || !studio_entry_ || !navigation->IsInPrimaryMainFrame() ||
        navigation->IsSameDocument() || navigation->IsRendererInitiated() ||
        navigation->GetNavigationEntryOffset() >= 0 ||
        !(navigation->GetPageTransition() & ui::PAGE_TRANSITION_FORWARD_BACK)) {
      return;
    }
    const auto* target = navigation->GetNavigationEntry();
    const auto* source =
        web_contents()->GetController().GetLastCommittedEntry();
    if (!target || target->GetUniqueID() != studio_entry_ ||
        !IsVibeDevProjectUrl(target->GetURL(), project_) || !source ||
        (source->GetUniqueID() != go_entry_ &&
         source->GetMainFrameDocumentSequenceNumber() !=
             go_document_sequence_)) {
      return;
    }

    auto* tab = tabs::TabInterface::MaybeGetFromContents(web_contents());
    auto* browser = tab ? tab->GetBrowserWindowInterface() : nullptr;
    const auto session =
        browser ? WorkspaceSessionForWindow(*browser) : nullptr;
    if (!session || !Matches(*session, project_)) {
      return;
    }
    std::optional<gfx::Point> mode_pill;
    if (const auto* window = browser->GetWindow();
        window && go_pill_in_window_) {
      mode_pill = *go_pill_in_window_ + window->GetBounds().OffsetFromOrigin();
    }
    MaybeStartVibeDevReturnTransition(*navigation, *session, mode_pill,
                                      *studio_entry_);
  }

  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (!scope_ || !navigation->IsInPrimaryMainFrame()) {
      return;
    }
    const bool tracked_go = go_navigation_ == navigation->GetNavigationId();
    if (tracked_go) {
      go_navigation_.reset();
    }
    if (!navigation->HasCommitted()) {
      return;
    }
    const auto* entry = web_contents()->GetController().GetLastCommittedEntry();
    if (!entry || navigation->IsErrorPage()) {
      Clear();
      return;
    }
    const int entry_id = entry->GetUniqueID();
    const int64_t document_sequence = entry->GetMainFrameDocumentSequenceNumber();
    if (IsVibeDevProjectUrl(entry->GetURL(), project_)) {
      if (studio_entry_ != entry_id) {
        go_entry_.reset();
        go_document_sequence_.reset();
        go_pill_in_window_.reset();
      }
      studio_entry_ = entry_id;
      away_ = false;
    } else if (tracked_go) {
      go_entry_ = entry_id;
      go_document_sequence_ =
          document_sequence > 0 ? std::make_optional(document_sequence)
                                : std::nullopt;
      away_ = true;
    } else {
      // A fragment or pushState can create another history entry for the
      // same destination document. Retain that excursion, including Forward
      // to one of its entries, without matching a later visit by URL.
      const bool same_go_document = go_document_sequence_ == document_sequence;
      const bool history_navigation =
          navigation->GetPageTransition() & ui::PAGE_TRANSITION_FORWARD_BACK;
      if ((away_ && navigation->IsSameDocument() && same_go_document) ||
          (history_navigation && (go_entry_ == entry_id || same_go_document))) {
        away_ = true;
        return;
      }
      Clear();
    }
  }

  void Clear() {
    scope_.reset();
    project_.clear();
    studio_entry_.reset();
    go_navigation_.reset();
    go_entry_.reset();
    go_document_sequence_.reset();
    go_pill_in_window_.reset();
    away_ = false;
  }

  std::optional<WorkspaceKey> scope_;
  std::string project_;
  std::optional<int> studio_entry_;
  std::optional<int64_t> go_navigation_;
  std::optional<int> go_entry_;
  std::optional<int64_t> go_document_sequence_;
  std::optional<gfx::Point> go_pill_in_window_;
  bool away_ = false;
  base::CallbackListSubscription insertion_;

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(VibeDevTabHistory);

}  // namespace

bool IsVibeDevProjectUrl(const GURL& url, std::string_view project) {
  std::string selected;
  return chrome::IsPackagedMagicanUiUrl(url) && url.path() == "/vibe" &&
         net::GetValueForKeyInQuery(url, "project", &selected) &&
         selected == project;
}

GURL VibeDevProjectUrl(std::string_view project, std::string_view task) {
  const GURL url(base::StrCat({chrome::kPackagedMagicanUiOrigin, "/vibe"}));
  const GURL project_url = net::AppendQueryParameter(url, "project", project);
  return VibeDevStudioDestination(project_url, task, /*show_preview=*/false);
}

GURL VibeDevStudioDestination(const GURL& studio,
                              std::string_view task,
                              bool show_preview,
                              std::string_view diff_request_id) {
  if (task.empty()) {
    return studio;
  }
  const GURL without_terminal = ClearTerminalSelectors(studio);
  const bool had_terminal = without_terminal != studio;
  const GURL run_url =
      net::AppendOrReplaceQueryParameter(without_terminal, "task", task);
  if (show_preview) {
    // An explicit Preview takes precedence over a previous Diff landing.
    const GURL without_diff =
        net::AppendOrReplaceQueryParameter(run_url, "diff", std::nullopt);
    const GURL preview =
        net::AppendOrReplaceQueryParameter(without_diff, "stage", "preview");
    return net::AppendOrReplaceQueryParameter(
        preview, "n", base::UnguessableToken::Create().ToString());
  }
  std::string stage;
  const bool had_preview =
      net::GetValueForKeyInQuery(run_url, "stage", &stage) && stage == "preview";
  const GURL without_preview = had_preview
      ? net::AppendOrReplaceQueryParameter(run_url, "stage", std::nullopt)
      : run_url;
  if (!diff_request_id.empty()) {
    const GURL diff = net::AppendOrReplaceQueryParameter(
        without_preview, "diff", diff_request_id);
    // A repeated click is a fresh landing in the same pinned Studio tab.
    return net::AppendOrReplaceQueryParameter(
        diff, "n", base::UnguessableToken::Create().ToString());
  }
  std::string old_diff;
  const bool had_diff = net::GetValueForKeyInQuery(run_url, "diff", &old_diff);
  if (!had_preview && !had_diff && !had_terminal) {
    return run_url;
  }
  const GURL ordinary = had_diff
      ? net::AppendOrReplaceQueryParameter(without_preview, "diff", std::nullopt)
      : without_preview;
  return net::AppendOrReplaceQueryParameter(ordinary, "n", std::nullopt);
}

GURL VibeDevTerminalDestination(std::string_view project,
                                std::string_view task,
                                std::string_view terminal_thread,
                                std::string_view terminal_session) {
  DCHECK(!task.empty());
  DCHECK_EQ(terminal_thread, "vibedev");
  DCHECK(!terminal_session.empty());
  const GURL terminal = net::AppendQueryParameter(
      VibeDevProjectUrl(project, task), "terminal", terminal_thread);
  const GURL exact =
      net::AppendQueryParameter(terminal, "terminal_session", terminal_session);
  // A second click opens the drawer again in the same pinned Studio tab.
  return net::AppendQueryParameter(exact, "n",
                                   base::UnguessableToken::Create().ToString());
}

void BindVerifiedVibeDevTab(content::WebContents& contents,
                            const WorkspaceWindowSession& session,
                            std::string_view project) {
  VibeDevTabHistory::GetOrCreateForWebContents(&contents)->Bind(session,
                                                                project);
}

void TrackVibeDevGo(content::NavigationHandle& navigation,
                    const WorkspaceWindowSession& session,
                    std::optional<gfx::Point> mode_pill) {
  if (auto* history =
          VibeDevTabHistory::FromWebContents(navigation.GetWebContents())) {
    history->Track(navigation, session, mode_pill);
  }
}

bool IsVerifiedVibeDevTab(content::WebContents& contents,
                          const WorkspaceWindowSession& session,
                          std::string_view project) {
  const auto* history = VibeDevTabHistory::FromWebContents(&contents);
  return history && history->Matches(session, project);
}

bool IsVibeDevGoExcursion(content::WebContents& contents,
                          const WorkspaceWindowSession& session,
                          std::string_view project) {
  const auto* history = VibeDevTabHistory::FromWebContents(&contents);
  return history && history->Matches(session, project) && history->IsAway();
}

bool ReturnToVerifiedVibeDevTab(content::WebContents& contents,
                                const WorkspaceWindowSession& session,
                                std::string_view project,
                                std::string_view task,
                                bool show_preview,
                                std::string_view diff_request_id,
                                std::string_view terminal_thread,
                                std::string_view terminal_session) {
  auto* history = VibeDevTabHistory::FromWebContents(&contents);
  auto& controller = contents.GetController();
  if (!history || !history->Matches(session, project) || !history->IsAway() ||
      controller.GetPendingEntry()) {
    return false;
  }
  const auto index = history->FindStudioEntry();
  if (task.empty() && index) {
    controller.GoToIndex(*index);
    return true;
  }
  auto* entry = index ? controller.GetEntryAtIndex(*index) : nullptr;
  const GURL target =
      terminal_thread.empty()
          ? VibeDevStudioDestination(
                entry ? entry->GetURL() : VibeDevProjectUrl(project, {}), task,
                show_preview, diff_request_id)
          : VibeDevTerminalDestination(project, task, terminal_thread,
                                       terminal_session);
  if (entry && target == entry->GetURL()) {
    controller.GoToIndex(*index);
    return true;
  }
  content::NavigationController::LoadURLParams params(target);
  params.transition_type = ui::PAGE_TRANSITION_AUTO_BOOKMARK;
  controller.LoadURLWithParams(params);
  return true;
}

}  // namespace magican::startup
