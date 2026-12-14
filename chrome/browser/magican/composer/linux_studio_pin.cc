// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/composer/linux_studio_pin.h"

#include <algorithm>
#include <string>
#include <utility>

#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crypto/hash.h"
#include "net/base/url_util.h"
#include "ui/base/base_window.h"
#include "ui/base/page_transition_types.h"
#include "url/gurl.h"

namespace magican::composer {
namespace {

std::optional<std::string> ReadStudioBearer() {
  const auto origin = credential::ParseApiOrigin(chrome::kMagicianEngineOrigin);
  if (!origin) {
    return std::nullopt;
  }
  auto item = credential::CopyStoredSecret(
      credential::kEngineSessionService,
      credential::EngineKeychainAccount(*origin), /*allow_ui=*/false);
  if (!item.has_value() || !*item) {
    return std::nullopt;
  }
  auto bearer = credential::DecodeEngineSession(*origin, **item);
  std::ranges::fill(base::span(**item), '\0');
  return bearer.has_value() ? std::move(*bearer) : std::nullopt;
}

std::optional<edge::SelectedEngineRoute> StudioEngineRoute() {
  auto route = edge::ReadSelectedSettingsEngineRoute();
  // The Linux startup grant comes from this fixed loopback origin.
  if (!route || route->url != GURL(chrome::kMagicianEngineOrigin)) {
    return std::nullopt;
  }
  return route;
}

class LinuxStudioPin : public content::WebContentsUserData<LinuxStudioPin> {
 public:
  bool Matches(const startup::Scope& scope,
               uint64_t route_revision,
               std::string_view project) const {
    return scope_ == scope && route_revision_ == route_revision &&
           project_ == project;
  }

 private:
  friend class content::WebContentsUserData<LinuxStudioPin>;
  LinuxStudioPin(content::WebContents* tab,
                 startup::Scope scope,
                 uint64_t route_revision,
                 std::string project)
      : WebContentsUserData(*tab),
        scope_(std::move(scope)),
        route_revision_(route_revision),
        project_(std::move(project)) {}

  const startup::Scope scope_;
  const uint64_t route_revision_;
  const std::string project_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(LinuxStudioPin);

bool CanHostStudio(BrowserWindowInterface& window, const Profile* profile) {
  const auto* init = BrowserInitState::From(&window);
  return init && !init->RequiresMagicanWorkspaceSession() &&
         window.GetProfile() == profile && profile->IsRegularProfile() &&
         !profile->IsOffTheRecord() && !window.IsDeleteScheduled() &&
         window.GetType() == BrowserWindowInterface::TYPE_NORMAL &&
         window.GetTabStripModel() && window.GetWindow();
}

GURL StudioUrl(std::string_view project, std::string_view task) {
  GURL url = net::AppendQueryParameter(
      GURL(base::StrCat({chrome::kPackagedMagicanUiOrigin, "/vibe"})),
      "project", project);
  if (!task.empty()) {
    url = net::AppendQueryParameter(url, "task", task);
  }
  return url;
}

bool IsStudioProject(const GURL& url, std::string_view project) {
  std::string current;
  return chrome::IsPackagedMagicanUiUrl(url) && url.path() == "/vibe" &&
         net::GetValueForKeyInQuery(url, "project", &current) &&
         current == project;
}

}  // namespace

bool IsLinuxStudioSelector(std::string_view value) {
  return !value.empty() && value.size() <= 128 &&
         std::ranges::all_of(value, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
         });
}

std::optional<LinuxStudioAdmission> ReadLinuxStudioAdmission() {
  const auto route = StudioEngineRoute();
  auto bearer = route ? ReadStudioBearer() : std::nullopt;
  if (!bearer) {
    return std::nullopt;
  }
  const auto tag = crypto::hash::Sha256(*bearer);
  std::ranges::fill(*bearer, '\0');
  return LinuxStudioAdmission{tag, route->revision};
}

bool VerifyLinuxStudioProject(const LinuxStudioAdmission& admission,
                              const startup::Scope& scope,
                              std::string_view project,
                              std::string_view task) {
  const auto route = StudioEngineRoute();
  if (!route || route->revision != admission.route_revision ||
      !IsLinuxStudioSelector(project) ||
      (!task.empty() && !IsLinuxStudioSelector(task))) {
    return false;
  }
  auto bearer = ReadStudioBearer();
  if (!bearer) {
    return false;
  }
  const auto url = net::AppendQueryParameter(
      route->url.Resolve(
          task.empty() ? base::StrCat({"/api/magician/v2/vibedev/projects/",
                                       project, "/info"})
                       : base::StrCat({"/api/magician/v2/vibedev/projects/",
                                       project, "/continuation/", task})),
      "workspace", scope.workspace);
  const bool matches = crypto::hash::Sha256(*bearer) == admission.bearer_tag;
  const auto transport = credential::CreateDirectLoopbackFetchTransport();
  credential::OutboundHttp request;
  if (matches && transport &&
      settings::EngineRouteRevision() == route->revision) {
    request.method = "GET";
    request.url = url.spec();
    request.headers.emplace_back("authorization", "Bearer " + *bearer);
    request.headers.emplace_back("accept", "application/json");
  }
  std::ranges::fill(*bearer, '\0');
  if (request.headers.empty()) {
    return false;
  }
  const auto reply = transport->Send(request);
  std::ranges::fill(request.headers.front().second, '\0');
  if (!reply.has_value() || reply->status != 200 ||
      reply->body.size() > 128 * 1024 ||
      settings::EngineRouteRevision() != admission.route_revision ||
      ReadLinuxStudioAdmission() != admission) {
    return false;
  }
  const auto data =
      base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  const auto* returned_project =
      data ? data->FindString("project_id") : nullptr;
  const auto* returned_task = data ? data->FindString("task_id") : nullptr;
  return returned_project && *returned_project == project &&
         (task.empty() || (returned_task && *returned_task == task));
}

bool OpenLinuxStudioPin(BrowserWindowInterface& source,
                        const LinuxStudioAdmission& admission,
                        const startup::Scope& scope,
                        std::string_view project,
                        std::string_view task) {
  const auto* profile = source.GetProfile();
  if (!CanHostStudio(source, profile) ||
      settings::EngineRouteRevision() != admission.route_revision) {
    return false;
  }
  const auto key = reinterpret_cast<uintptr_t>(profile);
  auto& startup_session = startup::GetStartupSession();
  if (startup_session.VerifiedScope(key) != scope ||
      !startup_session.MatchesSessionBearerTag(key, admission.bearer_tag)) {
    return false;
  }
  BrowserWindowInterface* owner = &source;
  content::WebContents* target = nullptr;
  GlobalBrowserCollection::GetInstance()->ForEach(
      [&](BrowserWindowInterface* candidate) {
        if (!CanHostStudio(*candidate, profile)) {
          return true;
        }
        auto* tabs = candidate->GetTabStripModel();
        for (int index = 0; index < tabs->count(); ++index) {
          auto* contents = tabs->GetWebContentsAt(index);
          const auto* pin =
              contents ? LinuxStudioPin::FromWebContents(contents) : nullptr;
          if (pin && pin->Matches(scope, admission.route_revision, project)) {
            owner = candidate;
            target = contents;
            return false;
          }
        }
        return true;
      },
      BrowserCollection::Order::kCreation);

  auto owner_ref = owner->GetWeakPtr();
  const GURL destination = StudioUrl(project, task);
  base::WeakPtr<content::WebContents> target_ref;
  if (!target) {
    target = chrome::AddSelectedTabWithURL(owner, destination,
                                           ui::PAGE_TRANSITION_AUTO_BOOKMARK);
    if (!target || !owner_ref) {
      return false;
    }
    target_ref = target->GetWeakPtr();
    LinuxStudioPin::CreateForWebContents(
        target, scope, admission.route_revision, std::string(project));
  } else {
    target_ref = target->GetWeakPtr();
    auto& controller = target->GetController();
    const auto* pending = controller.GetPendingEntry();
    if (pending && !IsStudioProject(pending->GetURL(), project)) {
      return false;
    }
    const GURL visible =
        pending ? pending->GetURL() : target->GetLastCommittedURL();
    if ((!IsStudioProject(visible, project) || !task.empty()) &&
        visible != destination) {
      content::NavigationController::LoadURLParams params(destination);
      params.transition_type = ui::PAGE_TRANSITION_AUTO_BOOKMARK;
      controller.LoadURLWithParams(params);
    }
  }
  if (!owner_ref || !target_ref ||
      settings::EngineRouteRevision() != admission.route_revision ||
      startup_session.VerifiedScope(key) != scope ||
      !startup_session.MatchesSessionBearerTag(key, admission.bearer_tag)) {
    return false;
  }
  auto* tabs = owner_ref->GetTabStripModel();
  int index = tabs->GetIndexOfWebContents(target_ref.get());
  if (index == TabStripModel::kNoTab) {
    return false;
  }
  index = tabs->SetTabPinned(index, true);
  tabs->ActivateTabAt(index);
  owner_ref->GetWindow()->Show();
  owner_ref->GetWindow()->Activate();
  return true;
}

}  // namespace magican::composer
