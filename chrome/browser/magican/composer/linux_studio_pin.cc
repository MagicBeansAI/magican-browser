// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/composer/linux_studio_pin.h"

#include <algorithm>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/functional/function_ref.h"
#include "base/json/json_reader.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/unguessable_token.h"
#include "base/uuid.h"
#include "chrome/browser/magican/browser_ui/vibedev_preview_frame.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/composer/linux_studio_listener.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/startup/linux_workspace_window_session.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/magican/startup/vibedev_terminal_focus.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/document_user_data.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crypto/hash.h"
#include "net/base/url_util.h"
#include "ui/base/base_window.h"
#include "ui/base/page_transition_types.h"
#include "url/gurl.h"
#include "url/origin.h"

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
    return admission_ && scope_ == scope &&
           admission_->route_revision == route_revision && project_ == project;
  }

  bool MatchesWorkspace(const base::UnguessableToken& workspace,
                        std::string_view project) const {
    return workspace_key_ == workspace && project_ == project;
  }

  const startup::Scope& scope() const { return scope_; }
  const LinuxStudioAdmission& admission() const { return *admission_; }
  void SetAdmission(const LinuxStudioAdmission& admission) {
    admission_ = admission;
  }

 private:
  friend class content::WebContentsUserData<LinuxStudioPin>;
  LinuxStudioPin(content::WebContents* tab,
                 startup::Scope scope,
                 LinuxStudioAdmission admission,
                 std::string project)
      : WebContentsUserData(*tab),
        scope_(std::move(scope)),
        admission_(admission),
        project_(std::move(project)) {}
  LinuxStudioPin(content::WebContents* tab,
                 base::UnguessableToken workspace_key,
                 std::string project)
      : WebContentsUserData(*tab),
        workspace_key_(workspace_key),
        project_(std::move(project)) {}

  const startup::Scope scope_;
  std::optional<LinuxStudioAdmission> admission_;
  const std::optional<base::UnguessableToken> workspace_key_;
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

GURL StudioUrl(std::string_view project,
               std::string_view task,
               bool show_preview,
               std::string_view diff_request = {},
               std::string_view terminal_thread = {},
               std::string_view terminal_session = {}) {
  GURL url = net::AppendQueryParameter(
      GURL(base::StrCat({chrome::kPackagedMagicanUiOrigin, "/vibe"})),
      "project", project);
  if (!task.empty()) {
    url = net::AppendQueryParameter(url, "task", task);
  }
  if (show_preview) {
    url = net::AppendQueryParameter(url, "stage", "preview");
  }
  if (!diff_request.empty()) {
    url = net::AppendQueryParameter(url, "diff", diff_request);
  }
  if (!terminal_thread.empty()) {
    url = net::AppendQueryParameter(url, "terminal", terminal_thread);
    if (!terminal_session.empty()) {
      url =
          net::AppendQueryParameter(url, "terminal_session", terminal_session);
    }
  }
  if (show_preview || !diff_request.empty() || !terminal_thread.empty()) {
    url = net::AppendQueryParameter(
        url, "n", base::UnguessableToken::Create().ToString());
  }
  return url;
}

bool IsStudioProject(const GURL& url, std::string_view project) {
  std::string current;
  return chrome::IsPackagedMagicanUiUrl(url) && url.path() == "/vibe" &&
         net::GetValueForKeyInQuery(url, "project", &current) &&
         current == project;
}

std::optional<base::DictValue> ReadStudioEndpoint(
    const LinuxStudioAdmission& admission,
    const startup::Scope& scope,
    std::string_view path) {
  const auto route = StudioEngineRoute();
  if (!route || route->revision != admission.route_revision) {
    return std::nullopt;
  }
  auto bearer = ReadStudioBearer();
  if (!bearer) {
    return std::nullopt;
  }
  const auto url = net::AppendQueryParameter(route->url.Resolve(path),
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
    return std::nullopt;
  }
  const auto reply = transport->Send(request);
  std::ranges::fill(request.headers.front().second, '\0');
  if (!reply.has_value() || reply->status != 200 ||
      reply->body.size() > 128 * 1024 ||
      settings::EngineRouteRevision() != admission.route_revision ||
      ReadLinuxStudioAdmission() != admission) {
    return std::nullopt;
  }
  return base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
}

struct LinuxPreviewProof {
  GURL origin;
  base::Uuid generation;
  base::Uuid listener_instance;
  LinuxEngineListener engine;
  std::set<std::string> sockets;
  bool operator==(const LinuxPreviewProof&) const = default;
};

std::optional<LinuxPreviewProof> VerifyProjectPreview(
    std::string_view project,
    base::FunctionRef<std::optional<base::DictValue>()> read) {
  const auto engine_port = static_cast<uint16_t>(
      GURL(chrome::kMagicianEngineOrigin).EffectiveIntPort());
  const auto engine = ReadLinuxEngineListener(engine_port);
  if (!engine || !IsLinuxStudioSelector(project)) {
    return std::nullopt;
  }
  const auto response = read();
  if (!response || !response->FindBool("ready").value_or(false)) {
    return std::nullopt;
  }
  const auto* listener = response->FindDict("verified_listener");
  const auto* origin = listener ? listener->FindString("origin") : nullptr;
  const auto* listener_project =
      listener ? listener->FindString("project_id") : nullptr;
  const auto* generation_text =
      listener ? listener->FindString("generation") : nullptr;
  const auto* listener_instance_text =
      listener ? listener->FindString("listener_instance") : nullptr;
  const auto* inodes = listener ? listener->FindList("socket_inodes") : nullptr;
  const auto* local_url = response->FindString("local_url");
  const auto port = response->FindInt("port");
  if (!origin || !listener_project || *listener_project != project ||
      !generation_text || !listener_instance_text || !inodes ||
      inodes->empty() || inodes->size() > 16 ||
      !local_url || !port || *port <= 0 || *port > 65535 ||
      *port == engine_port) {
    return std::nullopt;
  }
  const GURL endpoint(*origin);
  const auto generation = base::Uuid::ParseLowercase(*generation_text);
  const auto listener_instance =
      base::Uuid::ParseLowercase(*listener_instance_text);
  if (!endpoint.SchemeIsHTTPOrHTTPS() || endpoint.host() != "localhost" ||
      endpoint.EffectiveIntPort() != *port || endpoint.path() != "/" ||
      endpoint.has_query() || endpoint.has_ref() || endpoint.has_username() ||
      endpoint.has_password() || GURL(*local_url) != endpoint ||
      !generation.is_valid() || !listener_instance.is_valid()) {
    return std::nullopt;
  }
  std::set<std::string> sockets;
  for (const auto& item : *inodes) {
    const auto* inode_text = item.GetIfString();
    uint64_t inode = 0;
    if (!inode_text || !base::StringToUint64(*inode_text, &inode) ||
        inode == 0 || !sockets.insert(*inode_text).second) {
      return std::nullopt;
    }
  }
  if (ReadLinuxEngineListener(engine_port) != engine ||
      ReadLinuxListenerSockets(static_cast<uint16_t>(*port)) != sockets) {
    return std::nullopt;
  }
  return LinuxPreviewProof{endpoint, generation, listener_instance, *engine,
                           std::move(sockets)};
}

std::optional<LinuxPreviewProof> ReadProjectPreview(
    const LinuxStudioAdmission& admission,
    const startup::Scope& scope,
    std::string_view project) {
  auto proof = VerifyProjectPreview(project, [&] {
    return ReadStudioEndpoint(
        admission, scope,
        base::StrCat({"/api/magician/v2/vibedev/projects/", project,
                      "/preview?verify_listener=true"}));
  });
  if (ReadLinuxStudioAdmission() != admission) {
    return std::nullopt;
  }
  return proof;
}

std::optional<LinuxPreviewProof> ReadWorkspaceProjectPreview(
    const startup::LinuxWorkspaceWindowSession::StudioPreviewReader& reader,
    std::string_view project) {
  return VerifyProjectPreview(project, [&]() -> std::optional<base::DictValue> {
    const auto response = reader.Run();
    if (!response || response->status != 200 ||
        response->body.size() > 128 * 1024) {
      return std::nullopt;
    }
    return base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
  });
}

class LinuxPreviewRequest
    : public content::DocumentUserData<LinuxPreviewRequest> {
 public:
  bool pending = false;

 private:
  friend class content::DocumentUserData<LinuxPreviewRequest>;
  explicit LinuxPreviewRequest(content::RenderFrameHost* frame)
      : DocumentUserData(frame) {}
  DOCUMENT_USER_DATA_KEY_DECL();
};

DOCUMENT_USER_DATA_KEY_IMPL(LinuxPreviewRequest);

content::WebContents* StudioTab(content::RenderFrameHost* frame,
                                std::string_view project) {
  if (!frame || !frame->IsActive() || !frame->IsInPrimaryMainFrame() ||
      frame->GetParentOrOuterDocument() || !frame->GetWebUI() ||
      !frame->GetLastCommittedOrigin().IsSameOriginWith(
          frame->GetLastCommittedURL()) ||
      !IsStudioProject(frame->GetLastCommittedURL(), project)) {
    return nullptr;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(frame);
  return contents && contents->GetPrimaryMainFrame() == frame &&
                 !contents->GetController().GetPendingEntry() &&
                 !NoAiTab(contents)
             ? contents
             : nullptr;
}

BrowserWindowInterface* ActiveStudioWindow(content::WebContents* contents) {
  auto* tab =
      contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  return window && window->IsActive() && !window->IsDeleteScheduled() &&
                 window->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
                 window->GetTabStripModel() &&
                 window->GetTabStripModel()->GetActiveWebContents() == contents
             ? window
             : nullptr;
}

const LinuxStudioPin* CurrentProject(content::RenderFrameHost* frame,
                                     std::string_view project) {
  auto* contents = StudioTab(frame, project);
  auto* window = ActiveStudioWindow(contents);
  auto* profile =
      contents ? Profile::FromBrowserContext(contents->GetBrowserContext())
               : nullptr;
  if (!profile || !window || !CanHostStudio(*window, profile)) {
    return nullptr;
  }
  const auto* pin = LinuxStudioPin::FromWebContents(contents);
  const auto key = reinterpret_cast<uintptr_t>(profile);
  auto& session = startup::GetStartupSession();
  const auto scope = session.VerifiedScope(key);
  if (!pin || !scope ||
      !pin->Matches(*scope, settings::EngineRouteRevision(), project) ||
      !session.MatchesSessionBearerTag(key, pin->admission().bearer_tag)) {
    return nullptr;
  }
  return pin;
}

struct BoundStudioPreview {
  base::WeakPtr<BrowserWindowInterface> window;
  base::UnguessableToken key;
};

std::optional<BoundStudioPreview> CurrentBoundProject(
    content::RenderFrameHost* frame,
    std::string_view project) {
  auto* contents = StudioTab(frame, project);
  auto* window = ActiveStudioWindow(contents);
  const auto* pin =
      contents ? LinuxStudioPin::FromWebContents(contents) : nullptr;
  if (!window || !pin ||
      window->GetProfile() !=
          Profile::FromBrowserContext(contents->GetBrowserContext())) {
    return std::nullopt;
  }
  const auto key = startup::LinuxWorkspaceWindowSession::CurrentKey(*window);
  return key && pin->MatchesWorkspace(*key, project)
             ? std::optional(BoundStudioPreview{window->GetWeakPtr(), *key})
             : std::nullopt;
}

base::DictValue PreviewUnavailable() {
  return base::DictValue()
      .Set("ok", false)
      .Set("error", "A local preview is unavailable here");
}

}  // namespace

bool IsLinuxStudioSelector(std::string_view value) {
  return !value.empty() && value.size() <= 128 &&
         std::ranges::all_of(value, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
         });
}

bool IsLinuxStudioDiffSelector(std::string_view value) {
  return !value.empty() && value.size() <= 256 &&
         std::ranges::all_of(value,
                             [](char c) { return c >= '!' && c <= '~'; });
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
                              std::string_view task,
                              bool show_preview) {
  if (!IsLinuxStudioSelector(project) ||
      (!task.empty() && !IsLinuxStudioSelector(task))) {
    return false;
  }
  const auto data = ReadStudioEndpoint(
      admission, scope,
      task.empty() ? base::StrCat({"/api/magician/v2/vibedev/projects/",
                                   project, "/info"})
                   : base::StrCat({"/api/magician/v2/vibedev/projects/",
                                   project, "/continuation/", task}));
  const auto* returned_project =
      data ? data->FindString("project_id") : nullptr;
  const auto* returned_task = data ? data->FindString("task_id") : nullptr;
  return returned_project && *returned_project == project &&
         (task.empty() || (returned_task && *returned_task == task)) &&
         (!show_preview ||
          ReadProjectPreview(admission, scope, project).has_value());
}

bool OpenLinuxStudioPin(BrowserWindowInterface& source,
                        const LinuxStudioAdmission& admission,
                        const startup::Scope& scope,
                        std::string_view project,
                        std::string_view task,
                        bool show_preview) {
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
  const GURL destination = StudioUrl(project, task, show_preview);
  base::WeakPtr<content::WebContents> target_ref;
  if (!target) {
    target = chrome::AddSelectedTabWithURL(owner, destination,
                                           ui::PAGE_TRANSITION_AUTO_BOOKMARK);
    if (!target || !owner_ref) {
      return false;
    }
    target_ref = target->GetWeakPtr();
    LinuxStudioPin::CreateForWebContents(target, scope, admission,
                                         std::string(project));
  } else {
    target_ref = target->GetWeakPtr();
    auto& controller = target->GetController();
    const auto* pending = controller.GetPendingEntry();
    if (pending && !IsStudioProject(pending->GetURL(), project)) {
      return false;
    }
    LinuxStudioPin::FromWebContents(target)->SetAdmission(admission);
    const GURL visible =
        pending ? pending->GetURL() : target->GetLastCommittedURL();
    if ((!IsStudioProject(visible, project) || show_preview) &&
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

bool OpenLinuxWorkspaceStudioPin(BrowserWindowInterface& source,
                                 const base::UnguessableToken& workspace_key,
                                 std::string_view project,
                                 std::string_view task,
                                 bool show_preview,
                                 std::string_view diff_request,
                                 std::string_view terminal_thread,
                                 std::string_view terminal_session) {
  const auto current = [&] {
    return startup::LinuxWorkspaceWindowSession::CurrentKey(source) ==
           workspace_key;
  };
  if (!current() || !source.IsActive() || source.IsDeleteScheduled() ||
      source.GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !source.GetTabStripModel() || !source.GetWindow() ||
      !IsLinuxStudioSelector(project) ||
      (!task.empty() && !IsLinuxStudioSelector(task)) ||
      (!diff_request.empty() &&
       (task.empty() || show_preview || !terminal_thread.empty() ||
        !IsLinuxStudioDiffSelector(diff_request))) ||
      (terminal_thread.empty() != terminal_session.empty()) ||
      (!terminal_session.empty() &&
       (task.empty() || show_preview || terminal_thread != "vibedev" ||
        !IsLinuxStudioSelector(terminal_session)))) {
    return false;
  }

  // Reuse only a pin in the invoking window under the same child binding.
  auto* tabs = source.GetTabStripModel();
  const GURL destination = StudioUrl(project, task, show_preview, diff_request,
                                     terminal_thread, terminal_session);
  base::WeakPtr<content::WebContents> target;
  for (int index = 0; index < tabs->count(); ++index) {
    auto* contents = tabs->GetWebContentsAt(index);
    const auto* pin = LinuxStudioPin::FromWebContents(contents);
    if (pin && pin->MatchesWorkspace(workspace_key, project)) {
      if (NoAiTab(contents)) {
        return false;
      }
      target = contents->GetWeakPtr();
      break;
    }
  }

  auto owner = source.GetWeakPtr();
  if (!target) {
    auto* created = chrome::AddSelectedTabWithURL(
        &source, destination, ui::PAGE_TRANSITION_AUTO_BOOKMARK);
    if (!owner || !created) {
      return false;
    }
    target = created->GetWeakPtr();
    LinuxStudioPin::CreateForWebContents(created, workspace_key,
                                         std::string(project));
  } else {
    auto& controller = target->GetController();
    const auto* pending = controller.GetPendingEntry();
    if (pending && !IsStudioProject(pending->GetURL(), project)) {
      return false;
    }
    const GURL visible =
        pending ? pending->GetURL() : target->GetLastCommittedURL();
    if ((!IsStudioProject(visible, project) || !task.empty() || show_preview) &&
        visible != destination) {
      content::NavigationController::LoadURLParams params(destination);
      params.transition_type = ui::PAGE_TRANSITION_AUTO_BOOKMARK;
      controller.LoadURLWithParams(params);
    }
  }
  if (!owner || !target || !current()) {
    return false;
  }
  const int index = tabs->GetIndexOfWebContents(target.get());
  if (index == TabStripModel::kNoTab) {
    return false;
  }
  startup::BindLinuxWorkspaceStudioTerminal(*target, workspace_key, project);
  tabs->ActivateTabAt(tabs->SetTabPinned(index, true));
  return true;
}

void ReadLinuxStudioPreview(content::RenderFrameHost& frame,
                            std::string project,
                            base::OnceCallback<void(base::DictValue)> reply) {
  using PreviewRead =
      base::RepeatingCallback<std::optional<LinuxPreviewProof>()>;
  PreviewRead read;
  base::RepeatingCallback<bool()> current;
  const auto document = frame.GetWeakDocumentPtr();
  const auto source = frame.GetLastCommittedURL();
  if (const auto* pin = CurrentProject(&frame, project)) {
    const auto admission = pin->admission();
    read = base::BindRepeating(&ReadProjectPreview, admission, pin->scope(),
                               project);
    current = base::BindRepeating(
        [](const content::WeakDocumentPtr& document,
           const LinuxStudioAdmission& admission, const std::string& project,
           const GURL& source) {
          auto* frame = document.AsRenderFrameHostIfValid();
          const auto* pin = CurrentProject(frame, project);
          return pin && pin->admission() == admission &&
                 frame->GetLastCommittedURL() == source;
        },
        document, admission, project, source);
  } else if (const auto bound = CurrentBoundProject(&frame, project)) {
    if (auto reader =
            startup::LinuxWorkspaceWindowSession::BindStudioPreviewReader(
                *bound->window, project)) {
      read = base::BindRepeating(&ReadWorkspaceProjectPreview,
                                 std::move(reader), project);
      current = base::BindRepeating(
          [](const content::WeakDocumentPtr& document,
             const BoundStudioPreview& expected, const std::string& project,
             const GURL& source) {
            auto* frame = document.AsRenderFrameHostIfValid();
            const auto bound = CurrentBoundProject(frame, project);
            return bound && bound->window.get() == expected.window.get() &&
                   bound->key == expected.key &&
                   frame->GetLastCommittedURL() == source;
          },
          document, *bound, project, source);
    }
  }
  if (!read) {
    std::move(reply).Run(PreviewUnavailable());
    return;
  }
  auto* request = LinuxPreviewRequest::GetOrCreateForCurrentDocument(&frame);
  if (request->pending) {
    std::move(reply).Run(PreviewUnavailable());
    return;
  }
  request->pending = true;
  auto [finished, unavailable] = base::SplitOnceCallback(std::move(reply));
  auto prove =
      base::BindOnce([](const PreviewRead& read) { return read.Run(); }, read);
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          std::move(prove),
          base::BindOnce(
              [](const content::WeakDocumentPtr& document,
                 const std::string& project, PreviewRead read,
                 base::RepeatingCallback<bool()> current,
                 base::OnceCallback<void(base::DictValue)> reply,
                 std::optional<LinuxPreviewProof> preview) {
                auto* frame = document.AsRenderFrameHostIfValid();
                if (auto* request =
                        frame
                            ? LinuxPreviewRequest::GetForCurrentDocument(frame)
                            : nullptr) {
                  request->pending = false;
                }
                if (!preview || !current.Run()) {
                  std::move(reply).Run(PreviewUnavailable());
                  return;
                }
                const std::vector<std::string> sockets(preview->sockets.begin(),
                                                       preview->sockets.end());
                const GURL target = browser_ui::IssueVibeDevPreviewFrame(
                    *frame, preview->origin,
                    base::StrCat(
                        {project, "/", preview->generation.AsLowercaseString(),
                         "/", preview->listener_instance.AsLowercaseString(),
                         "/", base::NumberToString(preview->engine.process_id),
                         "/", base::JoinString(sockets, ",")}),
                    std::move(current),
                    base::BindRepeating(
                        [](const PreviewRead& read,
                           const LinuxPreviewProof& expected) {
                          return read.Run() == expected;
                        },
                        std::move(read), *preview));
                if (!target.is_valid()) {
                  std::move(reply).Run(PreviewUnavailable());
                  return;
                }
                std::move(reply).Run(base::DictValue()
                                         .Set("ok", true)
                                         .Set("url", target.spec()));
              },
              document, std::move(project), std::move(read), std::move(current),
              std::move(finished)))) {
    request->pending = false;
    std::move(unavailable).Run(PreviewUnavailable());
  }
}

}  // namespace magican::composer
