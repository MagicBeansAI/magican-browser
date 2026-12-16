// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/installed_app_origin.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include "base/barrier_callback.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/self_deleting.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/startup/startup_custody.h"

#if BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/startup/linux_workspace_window_session.h"
#elif BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/startup/workspace_session.h"
#endif
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican/composer.mojom.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/document_service.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/url_data_source.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/webui_config.h"
#include "content/public/browser/webui_config_map.h"
#include "content/public/common/referrer.h"
#include "content/public/common/url_constants.h"
#include "net/base/url_util.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/webui/untrusted_web_ui_controller.h"
#include "url/gurl.h"
#include "url/origin.h"
#include "url/url_constants.h"

namespace magican {
namespace {

#if BUILDFLAG(IS_MAC)
using AppWindowAuthority = startup::WindowScopeAuthority;
using startup::WorkspaceWindowSession;
#else
using AppWindowAuthority = base::UnguessableToken;
#endif

std::optional<AppWindowAuthority> AppWindowScope(
    const BrowserWindowInterface& window) {
#if BUILDFLAG(IS_MAC)
  return startup::LiveWindowScope(window);
#else
  return startup::LinuxWorkspaceWindowSession::CurrentKey(window);
#endif
}

constexpr std::string_view kAppPath = "/api/magician/v2/apps/installations/";
constexpr size_t kMaxRegisteredOrigins = 128;
constexpr char kScriptedQuery[] = "surface=scripted";
constexpr std::string_view kUnavailableScriptedHtml =
    "<!doctype html><meta charset=utf-8><title>Installed app</title>"
#if BUILDFLAG(IS_LINUX)
    "<main><p id=status>This app is available on Mac.</p></main>";
#else
    "<main><p id=status>This installed app is unavailable.</p></main>";
#endif

struct InstallationLaunch {
  GURL url;
  std::string installation_id;
  std::string app_route;
  std::string generation;
  std::string package_revision;
  std::string surface_revision;
  std::string grant_revision;

  bool operator==(const InstallationLaunch&) const = default;
};

bool ValidInstallationId(std::string_view id) {
  return !id.empty() && id.size() <= 128 &&
         base::IsAsciiAlphaNumeric(id.front()) &&
         std::ranges::all_of(id, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '.' || c == '_' ||
                  c == '-';
         });
}

bool ValidAppRoute(std::string_view path) {
  if (path == "/") {
    return true;
  }
  if (!path.starts_with('/') || path.size() > 512) {
    return false;
  }
  return std::ranges::all_of(
      base::SplitStringPiece(path.substr(1), "/", base::KEEP_WHITESPACE,
                             base::SPLIT_WANT_ALL),
      ValidInstallationId);
}

std::optional<InstallationLaunch> ParseLaunchReply(
    const std::string& installation_id,
    const std::string& app_route,
    bool scripted,
    const std::optional<credential::InboundHttp>& reply) {
  auto data =
      reply && reply->status == 200 && reply->body.size() <= 4096
          ? base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC)
          : std::nullopt;
  if (!data) {
    return std::nullopt;
  }
  const auto* id = data->FindString("installationId");
  const auto* host = data->FindString("originHost");
  const auto* generation = data->FindString("installationGeneration");
  const auto* package = data->FindString("packageRevision");
  const auto* surface = data->FindString("surfaceRevision");
  const auto* grant = data->FindString("grantRevision");
  if (!id || *id != installation_id || !host ||
      !chrome::IsMagicanInstalledAppHost(*host) || !generation ||
      generation->empty() || !package || package->empty() || !surface ||
      surface->empty() || !grant || grant->empty()) {
    return std::nullopt;
  }
  return InstallationLaunch{
      GURL(base::StrCat({"chrome-untrusted://", *host, app_route,
                         scripted ? "?surface=scripted" : ""})),
      *id,
      app_route,
      *generation,
      *package,
      *surface,
      *grant};
}

// Browser-owned backing for one installed-app document. Linux carries only
// the two read routes bound to the admitting window's live child.
class AppSession : public base::RefCountedThreadSafe<AppSession> {
 public:
#if BUILDFLAG(IS_MAC)
  explicit AppSession(scoped_refptr<WorkspaceWindowSession> session)
      : session_(std::move(session)) {}
#else
  AppSession(startup::LinuxWorkspaceWindowSession::InstalledAppReader reader,
             std::string_view installation,
             std::string_view route,
             scoped_refptr<startup::CustodyLiveness> document)
      : reader_(std::move(reader)),
        launch_path_(base::StrCat({kAppPath, installation, "/native-launch"})),
        view_path_(base::StrCat({kAppPath, installation, "/surfaces", route})),
        document_(std::move(document)) {}
#endif

  bool current() const {
#if BUILDFLAG(IS_MAC)
    return session_->current();
#else
    return document_->data.load();
#endif
  }

  void Retire() {
#if BUILDFLAG(IS_LINUX)
    document_->data.store(false);
#endif
  }

  GURL engine() const {
#if BUILDFLAG(IS_MAC)
    return session_->roster().engine;
#else
    return GURL(chrome::kMagicianEngineOrigin);
#endif
  }

  std::optional<credential::InboundHttp> Request(std::string_view method,
                                                 std::string_view path,
                                                 std::string body) const {
#if BUILDFLAG(IS_MAC)
    return session_->Request(method, path, std::move(body));
#else
    if (method != "GET" || !body.empty()) {
      return std::nullopt;
    }
    if (path == launch_path_) {
      return reader_.Run(/*read_view=*/false);
    }
    if (path == view_path_) {
      return reader_.Run(/*read_view=*/true);
    }
    return std::nullopt;
#endif
  }

 private:
  friend class base::RefCountedThreadSafe<AppSession>;
  ~AppSession() = default;
#if BUILDFLAG(IS_MAC)
  const scoped_refptr<WorkspaceWindowSession> session_;
#else
  const startup::LinuxWorkspaceWindowSession::InstalledAppReader reader_;
  const std::string launch_path_;
  const std::string view_path_;
  const scoped_refptr<startup::CustodyLiveness> document_;
#endif
};

std::optional<InstallationLaunch> ReadLaunch(const AppSession& session,
                                             const std::string& installation_id,
                                             const std::string& app_route,
                                             bool scripted = false) {
  return ParseLaunchReply(
      installation_id, app_route, scripted,
      session.Request("GET",
                      base::StrCat({kAppPath, installation_id, "/native-launch"}),
                      {}));
}

std::string EscapeValue(const base::Value& value) {
  if (value.is_string()) {
    return base::EscapeForHTML(
        base::TruncateUTF8ToByteSize(value.GetString(), 512));
  }
  if (value.is_int()) {
    return base::NumberToString(value.GetInt());
  }
  if (value.is_double()) {
    return base::NumberToString(value.GetDouble());
  }
  if (value.is_bool()) {
    return value.GetBool() ? "Yes" : "No";
  }
  return {};
}

std::optional<std::string> ReadResultView(const AppSession& session,
                                          const InstallationLaunch& launch) {
  if (ReadLaunch(session, launch.installation_id, launch.app_route) != launch) {
    return std::nullopt;
  }
  auto reply = session.Request("GET",
                               base::StrCat({kAppPath, launch.installation_id,
                                             "/surfaces", launch.app_route}),
                               {});
  auto data =
      reply && reply->status == 200 && reply->body.size() <= 512 * 1024
          ? base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC)
          : std::nullopt;
  if (!data) {
    return std::nullopt;
  }
  const auto* binding = data->FindDict("binding");
  const auto* envelope = data->FindDictByDottedPath("page.envelope");
  const auto* id = binding ? binding->FindString("installation_id") : nullptr;
  const auto* route =
      binding ? binding->FindString("app_local_route") : nullptr;
  const auto* package =
      envelope ? envelope->FindString("package_revision_ref") : nullptr;
  const auto grant =
      envelope ? envelope->FindInt("grant_revision") : std::nullopt;
  const auto surface =
      binding ? binding->FindInt("surface_revision") : std::nullopt;
  const auto* records = envelope ? envelope->FindList("value") : nullptr;
  if (!id || *id != launch.installation_id || !route ||
      *route != launch.app_route || !package ||
      *package != launch.package_revision || !grant ||
      base::NumberToString(*grant) != launch.grant_revision || !surface ||
      base::NumberToString(*surface) != launch.surface_revision || !records ||
      ReadLaunch(session, launch.installation_id, launch.app_route) != launch) {
    return std::nullopt;
  }
  const auto* view = binding->FindString("view_id");
  const auto title = base::EscapeForHTML(view ? *view : launch.installation_id);
  std::string html =
      base::StrCat({"<!doctype html><meta charset=utf-8><meta name=viewport "
                    "content=\"width=device-width,initial-scale=1\"><title>",
                    title, "</title><main><h1>", title, "</h1>"});
  if (records->empty()) {
    html.append("<p>No records in this view.</p>");
  }
  for (size_t row = 0; row < std::min(records->size(), size_t{50}); ++row) {
    const auto* record = (*records)[row].GetIfDict();
    const auto* fields = record ? record->FindDict("fields") : nullptr;
    if (!fields) {
      continue;
    }
    html.append("<dl>");
    size_t count = 0;
    for (const auto [name, value] : *fields) {
      if (++count > 24) {
        break;
      }
      const auto text = EscapeValue(value);
      if (!text.empty()) {
        base::StrAppend(&html, {"<dt>", base::EscapeForHTML(name), "</dt><dd>",
                                text, "</dd>"});
      }
    }
    html.append("</dl>");
  }
  html.append("</main>");
  return html;
}

#if BUILDFLAG(IS_MAC)
struct PersonalAppLogin {
  startup::CustodyOwner owner;
  startup::CustodyTicket ticket;
  startup::Scope scope;
};
#endif

struct PreparedAppLaunch {
  scoped_refptr<AppSession> session;
  InstallationLaunch launch;
};

#if BUILDFLAG(IS_MAC)
scoped_refptr<AppSession> PrepareAppSession(
    scoped_refptr<WorkspaceWindowSession> session,
    std::optional<PersonalAppLogin> personal) {
  if (personal) {
    auto roster = startup::ReadWorkspaceRoster(std::move(personal->owner),
                                               std::move(personal->ticket));
    if (!roster || roster->login_scope != personal->scope) {
      return nullptr;
    }
    session =
        startup::MintWorkspaceWindowSession(std::move(*roster), "default");
  }
  return session ? base::MakeRefCounted<AppSession>(std::move(session))
                 : nullptr;
}
#endif

std::optional<PreparedAppLaunch> PrepareAppLaunch(
    scoped_refptr<AppSession> session,
    std::string installation_id,
    std::string route,
    bool scripted) {
  if (!session) {
    return std::nullopt;
  }
  auto launch = ReadLaunch(*session, installation_id, route, scripted);
  if (!launch) {
    return std::nullopt;
  }
  return PreparedAppLaunch{std::move(session), std::move(*launch)};
}

class AppTab final : public content::WebContentsObserver,
                     public content::WebContentsUserData<AppTab> {
 public:
  bool Current(const GURL& url) const {
    auto* pending = web_contents()->GetController().GetPendingEntry();
    return !retired_ && url == launch_.url &&
           (pending ? pending->GetURL() == url
                    : web_contents()->GetLastCommittedURL() == url) &&
           owner_ && session_->current() && !owner_->IsDeleteScheduled() &&
           AppWindowScope(*owner_) == authority_ &&
           owner_->GetTabStripModel()->GetIndexOfWebContents(web_contents()) !=
               TabStripModel::kNoTab &&
           !NoAiTab(web_contents());
  }

  const InstallationLaunch& launch() const { return launch_; }
  scoped_refptr<AppSession> session() const { return session_; }

  BrowserWindowInterface* ActiveOwner() const {
    return Current(launch_.url) && owner_->IsActive() &&
                   owner_->GetTabStripModel()->GetActiveWebContents() ==
                       web_contents()
               ? owner_.get()
               : nullptr;
  }

  // The live launch no longer matches this tab (the grant revision rolled or
  // the installation was quarantined): retire the tab so nothing further is
  // served to it, and close it.
  void Revoke() {
    Retire();
    if (auto* owner = owner_.get()) {
      auto* strip = owner->GetTabStripModel();
      const int index = strip->GetIndexOfWebContents(web_contents());
      if (index != TabStripModel::kNoTab) {
        strip->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
      }
    }
  }

  bool ClaimScriptedDocument(content::RenderFrameHost& frame) {
    if (scripted_document_.AsRenderFrameHostIfValid() == &frame) {
      return false;
    }
    scripted_document_ = frame.GetWeakDocumentPtr();
    scripted_entry_ = GURL();
    consumed_scripted_entry_ = GURL();
    return true;
  }

  void ArmScriptedEntry(content::RenderFrameHost& frame, GURL entry) {
    if (scripted_document_.AsRenderFrameHostIfValid() == &frame) {
      scripted_entry_ = std::move(entry);
    }
  }

  bool ConsumeScriptedEntry(content::RenderFrameHost* parent, const GURL& url) {
    if (!parent || scripted_document_.AsRenderFrameHostIfValid() != parent ||
        !Current(parent->GetLastCommittedURL()) ||
        !scripted_entry_.is_valid() || scripted_entry_ != url) {
      return false;
    }
    consumed_scripted_entry_ = std::exchange(scripted_entry_, GURL());
    return true;
  }

  bool IsConsumedScriptedEntry(const GURL& url) const {
    return consumed_scripted_entry_.is_valid() &&
           consumed_scripted_entry_ == url;
  }

  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame() && navigation->HasCommitted() &&
        (navigation->GetURL() != launch_.url || navigation->IsErrorPage())) {
      Retire();
    }
  }

 private:
  friend class content::WebContentsUserData<AppTab>;
  AppTab(content::WebContents* contents,
         base::WeakPtr<BrowserWindowInterface> owner,
         scoped_refptr<AppSession> session,
         InstallationLaunch launch,
         AppWindowAuthority authority)
      : content::WebContentsObserver(contents),
        content::WebContentsUserData<AppTab>(*contents),
        owner_(std::move(owner)),
        session_(std::move(session)),
        launch_(std::move(launch)),
        authority_(std::move(authority)) {}

  ~AppTab() override { Retire(); }

  void Retire() {
    retired_ = true;
    session_->Retire();
  }

  const base::WeakPtr<BrowserWindowInterface> owner_;
  const scoped_refptr<AppSession> session_;
  const InstallationLaunch launch_;
  const AppWindowAuthority authority_;
  bool retired_ = false;
  content::WeakDocumentPtr scripted_document_;
  GURL scripted_entry_;
  GURL consumed_scripted_entry_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(AppTab);

// The live launch state behind a failed serve or relay. kDrifted is a
// positive re-read that no longer matches (rolled grant revision, changed
// package/surface); kInactive is the engine's typed authoritative-inactive
// reply — app_native_launch_disabled (a disabled, quarantined or purged
// installation) or app_native_launch_revoked (a binding-intact grant the
// owner revoked). Both retire the tab. kUnknown is a transport failure,
// the engine's typed app_native_launch_store_error (scoped-storage read
// failure, launch state indeterminate), the legacy
// app_native_launch_unavailable — engines predating the typed codes used
// that same code for scoped read errors, so it is never authority to
// close — or any code-less or unrecognized 404 body: it deliberately
// never closes the tab, which is left to the error-page retirement in
// DidFinishNavigation.
enum class LaunchDrift { kNone, kDrifted, kInactive, kUnknown };

LaunchDrift ProbeLaunchDrift(const AppSession& session,
                             const InstallationLaunch& launch) {
  const auto reply = session.Request(
      "GET", base::StrCat({kAppPath, launch.installation_id, "/native-launch"}),
      {});
  if (!reply) {
    return LaunchDrift::kUnknown;
  }
  if (reply->status == 404) {
    const auto body =
        reply->body.size() <= 4096
            ? base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC)
            : std::nullopt;
    const auto* error = body ? body->FindString("error") : nullptr;
    // Only the engine's typed authoritative-inactive codes may close the
    // tab. app_native_launch_store_error (scoped-storage read failure) and
    // app_native_launch_unavailable are ambiguous — engines predating the
    // typed codes used the latter for scoped read errors too — and a
    // code-less or unrecognized 404 is a transport-level unknown. All of
    // those keep the tab open.
    if (!error) {
      return LaunchDrift::kUnknown;
    }
    return *error == "app_native_launch_disabled" ||
                   *error == "app_native_launch_revoked"
               ? LaunchDrift::kInactive
               : LaunchDrift::kUnknown;
  }
  const auto fresh = ParseLaunchReply(
      launch.installation_id, launch.app_route,
      /*scripted=*/launch.url.query() == kScriptedQuery, reply);
  if (!fresh) {
    return LaunchDrift::kUnknown;
  }
  return *fresh == launch ? LaunchDrift::kNone : LaunchDrift::kDrifted;
}

// A failed serve or relay can be a transport error, a typed grant
// revocation/quarantine, or a genuine launch drift; only the latter two may
// close the tab. The browser reply is fenced to the originating app document
// (captured when the check was armed): if the owner navigated away or the tab
// reloaded before the worker reply lands, the pending check is retired
// instead of closing whatever the tab now shows.
void ConfirmRevokeOnDrift(content::WeakDocumentPtr document,
                          scoped_refptr<AppSession> session,
                          const InstallationLaunch& launch) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(&ProbeLaunchDrift, std::move(session), launch),
      base::BindOnce(
          [](content::WeakDocumentPtr document, InstallationLaunch launch,
             LaunchDrift drift) {
            if (drift == LaunchDrift::kNone || drift == LaunchDrift::kUnknown) {
              return;
            }
            auto* frame = document.AsRenderFrameHostIfValid();
            auto* contents =
                frame ? content::WebContents::FromRenderFrameHost(frame)
                      : nullptr;
            auto* tab = contents ? AppTab::FromWebContents(contents) : nullptr;
            if (tab && contents->GetPrimaryMainFrame() == frame &&
                tab->launch() == launch && tab->Current(launch.url)) {
              tab->Revoke();
            }
          },
          std::move(document), launch));
}

constexpr std::string_view kScriptedPath = "/custom-surface-v1";
constexpr size_t kMaxBridgeBody = 256 * 1024;
constexpr size_t kMaxLinkLength = 8192;
constexpr size_t kMaxAssistantDraftChars = 4000;

struct ScriptedPlan {
  GURL entry;
  std::string session_ref;
  std::string nonce;
  int surface_revision;
  int grant_revision;
  bool open_any_public_host;
  std::set<std::string, std::less<>> open_link_hosts;
  base::ScopedClosureRunner end_session;
};

std::string ScriptedEndpoint(const InstallationLaunch& launch,
                             std::string_view suffix) {
  return base::StrCat(
      {kAppPath, launch.installation_id, kScriptedPath, suffix});
}

void EndScriptedSession(scoped_refptr<AppSession> session, std::string path) {
  base::ThreadPool::PostTask(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce(
          [](scoped_refptr<AppSession> session, std::string path) {
            session->Request("POST", path, {});
          },
          std::move(session), std::move(path)));
}

bool ValidReference(std::string_view value) {
  return !value.empty() && value.size() <= 256 &&
         std::ranges::all_of(value, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == ':' || c == '.' ||
                  c == '_' || c == '-';
         });
}

bool IsLocalEngine(const GURL& engine) {
  return engine.SchemeIsHTTPOrHTTPS() && net::IsLocalhost(engine) &&
         !engine.has_username() && !engine.has_password();
}

std::optional<ScriptedPlan> ReadScriptedPlan(scoped_refptr<AppSession> session,
                                             const InstallationLaunch& launch) {
  const GURL engine = session->engine();
  if (!IsLocalEngine(engine) ||
      ReadLaunch(*session, launch.installation_id, launch.app_route,
                 /*scripted=*/true) != launch) {
    return std::nullopt;
  }
  auto response = session->Request(
      "GET",
      ScriptedEndpoint(
          launch, base::StrCat({"/host?native_browser=true&route=",
                                base::EscapeQueryParamValue(
                                    launch.app_route, /*use_plus=*/false)})),
      {});
  auto plan =
      response && response->status == 200 && response->body.size() <= 64 * 1024
          ? base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC)
          : std::nullopt;
  if (!plan) {
    return std::nullopt;
  }
  const auto* id = plan->FindString("installation_id");
  const auto* route = plan->FindString("entry_route");
  const auto* package = plan->FindString("package_revision_ref");
  const auto* sandbox = plan->FindString("sandbox");
  const auto* csp = plan->FindString("csp");
  const auto* session_ref = plan->FindString("session_ref");
  const auto* nonce = plan->FindString("nonce");
  const auto* entry = plan->FindString("entry_url");
  const auto surface = plan->FindInt("surface_revision");
  const auto grant = plan->FindInt("grant_revision");
  if (!id || *id != launch.installation_id || !session_ref ||
      !ValidReference(*session_ref)) {
    return std::nullopt;
  }
  // Also ends a minted session if validation fails or the owner navigates
  // away before the worker reply is delivered on the browser sequence.
  base::ScopedClosureRunner end_session(base::BindOnce(
      &EndScriptedSession, session,
      ScriptedEndpoint(launch,
                       base::StrCat({"/sessions/", *session_ref, "/end"}))));
  if (!route || *route != launch.app_route || !package ||
      *package != launch.package_revision || !sandbox ||
      *sandbox != "allow-scripts" || !csp ||
      !csp->ends_with(
          base::StrCat({"; frame-ancestors ",
                        url::Origin::Create(launch.url).Serialize()})) ||
      !nonce || !ValidReference(*nonce) || !entry || !surface || !grant ||
      base::NumberToString(*surface) != launch.surface_revision ||
      base::NumberToString(*grant) != launch.grant_revision) {
    return std::nullopt;
  }
  const GURL asset = engine.Resolve(*entry);
  const std::string prefix =
      ScriptedEndpoint(launch, base::StrCat({"/assets/", *session_ref, "/"}));
  if (!url::Origin::Create(engine).IsSameOriginWith(asset) ||
      !std::string_view(*entry).starts_with(prefix) || asset.path() != *entry ||
      asset.has_query() || asset.has_ref() ||
      ReadLaunch(*session, launch.installation_id, launch.app_route,
                 /*scripted=*/true) != launch) {
    return std::nullopt;
  }
  bool open_any_public_host = false;
  std::set<std::string, std::less<>> open_link_hosts;
  if (const auto* open_links = plan->FindDict("open_links")) {
    open_any_public_host =
        open_links->FindBool("any_public_host").value_or(false);
    if (const auto* hosts = open_links->FindList("hosts")) {
      for (const auto& host : *hosts) {
        if (host.is_string()) {
          open_link_hosts.insert(host.GetString());
        }
      }
    }
  }
  return ScriptedPlan{asset,
                      *session_ref,
                      *nonce,
                      *surface,
                      *grant,
                      open_any_public_host,
                      std::move(open_link_hosts),
                      std::move(end_session)};
}

bool AllowedBridgeMethod(std::string_view method) {
  constexpr std::string_view kMethods[] = {
      "query_data",          "mutate_data",           "launch_action",
      "get_action_run",      "compose_action_run",    "cancel_action_run",
      "read_entity_changes", "contract_capabilities", "list_notes",
      "read_note",           "search_notes",          "read_note_media"};
  return std::ranges::contains(kMethods, method);
}

class ScriptedHost final
    : public content::DocumentService<mojom::InstalledAppScriptedHost> {
 public:
  ScriptedHost(content::RenderFrameHost& frame,
               mojo::PendingReceiver<mojom::InstalledAppScriptedHost> receiver,
               const AppTab& tab,
               base::SelfDeletingPassKey key)
      : DocumentService(frame, std::move(receiver), key),
        launch_(tab.launch()),
        session_(tab.session()) {}

  void Open(OpenCallback reply) override {
    if (opened_ || !Current()) {
      std::move(reply).Run(std::nullopt);
      return;
    }
    opened_ = true;
    auto callbacks = base::SplitOnceCallback(std::move(reply));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, Traits(),
            base::BindOnce(&ReadScriptedPlan, session_, launch_),
            base::BindOnce(&ScriptedHost::OnOpen, weak_.GetWeakPtr(),
                           std::move(callbacks.first)))) {
      std::move(callbacks.second).Run(std::nullopt);
    }
  }

  void Relay(const std::string& method,
             uint32_t sequence,
             const std::string& request_id,
             const std::optional<std::string>& target,
             const std::string& payload_json,
             RelayCallback reply) override {
    if (!plan_ || !Current() || in_flight_ || sequence != sequence_ + 1 ||
        sequence > 32 || !AllowedBridgeMethod(method) ||
        !ValidReference(request_id) || (target && !ValidReference(*target)) ||
        payload_json.size() > kMaxBridgeBody) {
      std::move(reply).Run(409, "");
      return;
    }
    auto payload =
        base::JSONReader::ReadDict(payload_json, base::JSON_PARSE_RFC);
    if (!payload) {
      std::move(reply).Run(400, "");
      return;
    }
    auto envelope = base::DictValue()
                        .Set("schema_version", 1)
                        .Set("request_id", request_id)
                        .Set("sequence", static_cast<int>(sequence))
                        .Set("method", method)
                        .Set("origin", "null")
                        .Set("session_ref", plan_->session_ref)
                        .Set("nonce", plan_->nonce)
                        .Set("installation_id", launch_.installation_id)
                        .Set("package_revision_ref", launch_.package_revision)
                        .Set("surface_revision", plan_->surface_revision)
                        .Set("grant_revision", plan_->grant_revision)
                        .Set("payload", std::move(*payload));
    if (target) {
      envelope.Set("view_or_action", *target);
    }
    auto body = base::WriteJson(envelope);
    if (!body || body->size() > kMaxBridgeBody) {
      std::move(reply).Run(400, "");
      return;
    }
    sequence_ = sequence;
    in_flight_ = true;
    auto callbacks = base::SplitOnceCallback(std::move(reply));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, Traits(),
            base::BindOnce(
                [](scoped_refptr<AppSession> session, InstallationLaunch launch,
                   std::shared_ptr<const std::atomic_bool> closed,
                   std::string body) -> std::optional<credential::InboundHttp> {
                  if (closed->load() ||
                      ReadLaunch(*session, launch.installation_id,
                                 launch.app_route,
                                 /*scripted=*/true) != launch ||
                      closed->load()) {
                    return std::nullopt;
                  }
                  return session->Request("POST",
                                          ScriptedEndpoint(launch, "/bridge"),
                                          std::move(body));
                },
                session_, launch_, closed_, std::move(*body)),
            base::BindOnce(&ScriptedHost::OnRelay, weak_.GetWeakPtr(),
                           std::move(callbacks.first)))) {
      in_flight_ = false;
      std::move(callbacks.second).Run(503, "");
    }
  }

  void Link(const std::string& address,
            bool confirm,
            LinkCallback reply) override {
    auto& frame = render_frame_host();
    auto* contents = content::WebContents::FromRenderFrameHost(&frame);
    auto* tab = contents ? AppTab::FromWebContents(contents) : nullptr;
    const GURL url(address.size() <= kMaxLinkLength ? address : std::string());
    const std::string_view host = url.host_piece();
    if (!plan_ || !Current() || !tab || !tab->ActiveOwner() ||
        !url.SchemeIs(url::kHttpsScheme) || !url.is_valid() ||
        url.has_username() || url.has_password() || url.has_port() ||
        url.HostIsIPAddress() || host.size() > 253 ||
        host.find('.') == std::string_view::npos || host.ends_with('.') ||
        net::IsHostnameNonUnique(host) ||
        (!plan_->open_any_public_host &&
         !plan_->open_link_hosts.contains(host))) {
      std::move(reply).Run(std::nullopt);
      return;
    }
    if (!confirm) {
      std::move(reply).Run(url.spec());
      return;
    }
    if (!frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(std::nullopt);
      return;
    }

    OpenAfterGrantCheck(url, url.spec(), std::move(reply));
  }

  void AssistantDraft(const std::string& text,
                      bool confirm,
                      AssistantDraftCallback reply) override {
    auto& frame = render_frame_host();
    auto* contents = content::WebContents::FromRenderFrameHost(&frame);
    auto* tab = contents ? AppTab::FromWebContents(contents) : nullptr;
    if (!plan_ || !Current() || !tab || !tab->ActiveOwner() ||
        text.size() > 4 * kMaxAssistantDraftChars ||
        text.find('\0') != std::string::npos || !base::IsStringUTF8(text)) {
      std::move(reply).Run(std::nullopt);
      return;
    }
    const auto decoded = base::UTF8ToUTF16(text);
    const auto trimmed = base::TrimWhitespace(decoded, base::TRIM_ALL);
    if (trimmed.empty() || trimmed.size() > kMaxAssistantDraftChars) {
      std::move(reply).Run(std::nullopt);
      return;
    }
    std::string draft = base::UTF16ToUTF8(trimmed);
    if (!confirm) {
      std::move(reply).Run(std::move(draft));
      return;
    }
    if (!frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(std::nullopt);
      return;
    }

    // The packaged chat route knows this is an editable draft. In
    // particular, it receives no auto-send query parameter.
    const GURL chat = GURL(chrome::kPackagedMagicanUiOrigin).Resolve("/chat");
    const GURL destination = net::AppendQueryParameter(
        net::AppendQueryParameter(chat, "new", "1"), "draft", draft);
    OpenAfterGrantCheck(destination, "opened", std::move(reply));
  }

  void NoteReload(NoteReloadCallback reply) override {
    if (!plan_ || !Current()) {
      std::move(reply).Run(false);
      return;
    }
    auto callbacks = base::SplitOnceCallback(std::move(reply));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, Traits(),
            base::BindOnce(&PostSessionEvent, session_,
                           SessionPath("/reload-note")),
            base::BindOnce(
                [](base::WeakPtr<ScriptedHost> host, NoteReloadCallback reply,
                   bool ok) {
                  std::move(reply).Run(host && host->Current() && ok);
                },
                weak_.GetWeakPtr(), std::move(callbacks.first)))) {
      std::move(callbacks.second).Run(false);
    }
  }

  void Close() override {
    closed_->store(true);
    auto& frame = render_frame_host();
    auto* contents = content::WebContents::FromRenderFrameHost(&frame);
    if (auto* tab = contents ? AppTab::FromWebContents(contents) : nullptr) {
      tab->ArmScriptedEntry(frame, GURL());
    }
    plan_.reset();
  }

 private:
  ~ScriptedHost() override { Close(); }

  void OpenAfterGrantCheck(const GURL& url,
                           std::string accepted_value,
                           LinkCallback reply) {
    // Both prompts retain the exact live package, surface and grant.
    auto callbacks = base::SplitOnceCallback(std::move(reply));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, Traits(),
            base::BindOnce(
                [](scoped_refptr<AppSession> session,
                   InstallationLaunch launch) {
                  return ReadLaunch(*session, launch.installation_id,
                                    launch.app_route, /*scripted=*/true);
                },
                session_, launch_),
            base::BindOnce(&ScriptedHost::OnOpenDestination, weak_.GetWeakPtr(),
                           url, std::move(accepted_value),
                           std::move(callbacks.first)))) {
      std::move(callbacks.second).Run(std::nullopt);
    }
  }

  static base::TaskTraits Traits() {
    return {base::MayBlock(), base::WithBaseSyncPrimitives(),
            base::TaskPriority::USER_VISIBLE};
  }

  bool Current() {
    auto& frame = render_frame_host();
    auto* contents = content::WebContents::FromRenderFrameHost(&frame);
    auto* tab = contents ? AppTab::FromWebContents(contents) : nullptr;
    return !closed_->load() && frame.IsActive() && tab &&
           contents->GetPrimaryMainFrame() == &frame &&
           frame.GetLastCommittedURL() == launch_.url &&
           tab->Current(launch_.url) && tab->launch() == launch_;
  }

  static bool PostSessionEvent(scoped_refptr<AppSession> session,
                               const std::string& path) {
    auto response = session->Request("POST", path, {});
    return response && response->status >= 200 && response->status < 300;
  }

  std::string SessionPath(std::string_view operation) const {
    return ScriptedEndpoint(
        launch_, base::StrCat({"/sessions/", plan_->session_ref, operation}));
  }

  void OnOpen(OpenCallback reply, std::optional<ScriptedPlan> plan) {
    const bool current = Current();
    plan_ = std::move(plan);
    if (!current) {
      Close();
    }
    if (plan_) {
      auto& frame = render_frame_host();
      AppTab::FromWebContents(content::WebContents::FromRenderFrameHost(&frame))
          ->ArmScriptedEntry(frame, plan_->entry);
    } else if (current) {
      // The plan fetch failed with the tab still current: confirm whether the
      // launch drifted or the installation was disabled/quarantined/purged or
      // its grant revoked (the engine's typed authoritative-inactive replies)
      // before the tab is closed. A transport error or an ambiguous reply
      // must not close it.
      ConfirmRevokeOnDrift(render_frame_host().GetWeakDocumentPtr(), session_,
                           launch_);
    }
    std::move(reply).Run(plan_ ? std::make_optional(plan_->entry.spec())
                               : std::nullopt);
  }

  void OnOpenDestination(const GURL& url,
                         std::string accepted_value,
                         LinkCallback reply,
                         std::optional<InstallationLaunch> launch) {
    auto* contents =
        content::WebContents::FromRenderFrameHost(&render_frame_host());
    auto* tab = contents ? AppTab::FromWebContents(contents) : nullptr;
    auto* owner = tab ? tab->ActiveOwner() : nullptr;
    if (!owner || !Current() || !plan_ || launch != launch_) {
      std::move(reply).Run(std::nullopt);
      return;
    }
    auto destination = content::WebContents::Create(
        content::WebContents::CreateParams(owner->GetProfile()));
    auto weak_destination = destination->GetWeakPtr();
    owner->GetTabStripModel()->AppendWebContents(std::move(destination),
                                                 /*foreground=*/true);
    if (!weak_destination) {
      std::move(reply).Run(std::nullopt);
      return;
    }
    weak_destination->GetController().LoadURL(
        url, content::Referrer(), ui::PAGE_TRANSITION_LINK, std::string());
    std::move(reply).Run(std::move(accepted_value));
  }

  void OnRelay(RelayCallback reply,
               std::optional<credential::InboundHttp> response) {
    in_flight_ = false;
    if (!response || !Current() || response->body.size() > kMaxBridgeBody) {
      // No response with the tab still current means the worker's launch
      // re-read no longer matches: possibly revocation, possibly the engine
      // being down. Confirm the drift kind before closing anything; the
      // check is fenced to this document so a late reply cannot close a
      // tab whose owner already navigated away.
      const bool maybe_revoked = !response && Current();
      std::move(reply).Run(409, "");
      if (maybe_revoked) {
        ConfirmRevokeOnDrift(render_frame_host().GetWeakDocumentPtr(), session_,
                             launch_);
      }
      return;
    }
    std::move(reply).Run(response->status, std::move(response->body));
  }

  const InstallationLaunch launch_;
  const scoped_refptr<AppSession> session_;
  std::shared_ptr<std::atomic_bool> closed_ =
      std::make_shared<std::atomic_bool>(false);
  std::optional<ScriptedPlan> plan_;
  uint32_t sequence_ = 0;
  bool opened_ = false;
  bool in_flight_ = false;
  base::WeakPtrFactory<ScriptedHost> weak_{this};
};

// The external frame may commit only the single, admitted document. Its
// WebContents remains separate from every other installation and workspace.
class ScriptedFrameNavigationThrottle final
    : public content::NavigationThrottle {
 public:
  explicit ScriptedFrameNavigationThrottle(
      content::NavigationThrottleRegistry& registry)
      : NavigationThrottle(registry) {}

  ThrottleCheckResult WillStartRequest() override {
    auto* handle = navigation_handle();
    auto* tab = AppTab::FromWebContents(handle->GetWebContents());
    return tab && tab->ConsumeScriptedEntry(handle->GetParentFrame(),
                                            handle->GetURL())
               ? PROCEED
               : CANCEL;
  }

  ThrottleCheckResult WillRedirectRequest() override { return CANCEL; }
  ThrottleCheckResult WillCommitWithoutUrlLoader() override { return CANCEL; }
  const char* GetNameForLogging() override {
    return "InstalledAppScriptedFrameNavigationThrottle";
  }
};

class AppOriginSource final : public content::URLDataSource {
 public:
  AppOriginSource(const GURL& url, const GURL& engine, std::string asset_path)
      : root_(url), engine_(engine), asset_path_(std::move(asset_path)) {}
  std::string GetSource() override { return root_.spec(); }
  std::string GetMimeType(const GURL&) override { return "text/html"; }
  bool AllowCaching() override { return false; }
  bool ShouldReplaceExistingSource() override { return true; }
  bool ShouldServeMimeTypeAsContentTypeHeader() override { return true; }

  std::string GetContentSecurityPolicy(
      network::mojom::CSPDirectiveName directive) override {
    using CSP = network::mojom::CSPDirectiveName;
    switch (directive) {
      case CSP::DefaultSrc:
        return "default-src 'none';";
      case CSP::ScriptSrc:
        return "script-src 'none';";
      case CSP::FrameSrc:
        return IsLocalEngine(engine_)
                   ? base::StrCat({"frame-src ",
                                   url::Origin::Create(engine_).Serialize(),
                                   asset_path_, ";"})
                   : "frame-src 'none';";
      case CSP::BaseURI:
        return "base-uri 'none';";
      case CSP::FormAction:
        return "form-action 'none';";
      default:
        return URLDataSource::GetContentSecurityPolicy(directive);
    }
  }

  void StartDataRequest(const GURL& url,
                        const content::WebContents::Getter& getter,
                        GotDataCallback reply) override {
    auto* contents = getter.Run();
    auto* tab = contents ? AppTab::FromWebContents(contents) : nullptr;
    if (url.GetWithEmptyPath() != root_ || !tab || !tab->Current(url)) {
      std::move(reply).Run(nullptr);
      return;
    }
    if (url.query() == kScriptedQuery) {
      std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
          std::string(kUnavailableScriptedHtml)));
      return;
    }
    auto callbacks = base::SplitOnceCallback(std::move(reply));
    // The pending retire check below is armed for this document; capture it
    // now so a late worker reply cannot close the tab after a reload or a
    // navigation away committed a different document.
    const auto document = contents->GetPrimaryMainFrame()->GetWeakDocumentPtr();
    const bool queued = base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(
            [](scoped_refptr<AppSession> session, InstallationLaunch launch) {
              return ReadResultView(*session, launch);
            },
            tab->session(), tab->launch()),
        base::BindOnce(
            [](content::WebContents::Getter getter, GURL url,
               content::WeakDocumentPtr document, GotDataCallback reply,
               std::optional<std::string> html) {
              auto* contents = getter.Run();
              auto* current =
                  contents ? AppTab::FromWebContents(contents) : nullptr;
              if (!current || !current->Current(url) || !html) {
                // A refused serve on a still-current tab may be the grant
                // going away; ConfirmRevokeOnDrift distinguishes the typed
                // disabled/revoked replies from a transport error or an
                // ambiguous legacy code before anything is closed, and only
                // closes while the armed document is still the tab's primary
                // app document.
                if (current && current->Current(url) && !html) {
                  ConfirmRevokeOnDrift(document, current->session(),
                                       current->launch());
                }
                std::move(reply).Run(nullptr);
                return;
              }
              std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
                  std::move(*html)));
            },
            getter, url, std::move(document), std::move(callbacks.first)));
    if (!queued) {
      std::move(callbacks.second).Run(nullptr);
    }
  }

 private:
  const GURL root_;
  const GURL engine_;
  const std::string asset_path_;
};

class AppOriginUi final : public ui::UntrustedWebUIController {
 public:
  AppOriginUi(content::WebUI* web_ui, const GURL& url)
      : ui::UntrustedWebUIController(web_ui) {
    auto* tab = AppTab::FromWebContents(web_ui->GetWebContents());
    if (tab && tab->launch().url == url) {
      content::URLDataSource::Add(
          web_ui->GetWebContents()->GetBrowserContext(),
          std::make_unique<AppOriginSource>(
              url.GetWithEmptyPath(), tab->session()->engine(),
              ScriptedEndpoint(tab->launch(), "/assets/")));
    }
  }
};

bool EnsureOrigin(const GURL& url) {
  static base::NoDestructor<std::set<std::string, std::less<>>> registered;
  if (registered->contains(url.host())) {
    return true;
  }
  if (registered->size() >= kMaxRegisteredOrigins) {
    return false;
  }
  content::WebUIConfigMap::GetInstance().AddUntrustedWebUIConfig(
      std::make_unique<content::DefaultWebUIConfig<AppOriginUi>>(
          content::kChromeUIUntrustedScheme, url.host()));
  registered->emplace(url.host());
  return true;
}

}  // namespace

std::u16string InstalledAppAddressForDisplay(content::WebContents& contents) {
  const auto* tab = AppTab::FromWebContents(&contents);
  if (!tab || !tab->Current(contents.GetLastCommittedURL())) {
    return {};
  }
  const auto& launch = tab->launch();
  const std::string_view route = launch.app_route;
  const std::string_view path = route == "/" ? std::string_view() : route;
  return base::ASCIIToUTF16(
      base::StrCat({"magican://apps/", launch.installation_id, path}));
}

void OpenIsolatedInstalledApp(BrowserWindowInterface& owner,
                              content::WeakDocumentPtr source,
                              std::string installation_id,
                              std::string app_route,
                              bool scripted) {
  auto* frame = source.AsRenderFrameHostIfValid();
  auto* contents =
      frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
  if (!ValidInstallationId(installation_id) || !ValidAppRoute(app_route) ||
      !owner.GetProfile()->IsRegularProfile() || !owner.IsActive() || !frame ||
      !frame->IsActive() || frame->GetBrowserContext() != owner.GetProfile() ||
      !contents || NoAiTab(contents)) {
    return;
  }
  auto authority = AppWindowScope(owner);
  if (!authority) {
    return;
  }
#if BUILDFLAG(IS_MAC)
  if (!authority->workspace_session &&
      authority->scope.workspace != "default") {
    return;
  }
#else
  if (scripted) {
    return;
  }
#endif
  if (!frame->ConsumeTransientUserActivation()) {
    return;
  }
#if BUILDFLAG(IS_MAC)
  // Personal on Mac obtains a default-workspace app child from its live login.
  std::optional<PersonalAppLogin> personal;
  if (!authority->workspace_session) {
    auto login_owner = startup::MakeCustodyOwner(owner.GetProfile()->GetPath());
    auto ticket = startup::ObserveCustody(login_owner);
    personal = PersonalAppLogin{std::move(login_owner), std::move(ticket),
                                authority->scope};
  }
  auto prepare = base::BindOnce(
      [](scoped_refptr<WorkspaceWindowSession> session,
         std::optional<PersonalAppLogin> personal, std::string installation,
         std::string route, bool scripted) {
        return PrepareAppLaunch(
            PrepareAppSession(std::move(session), std::move(personal)),
            std::move(installation), std::move(route), scripted);
      },
      authority->workspace_session, std::move(personal),
      std::move(installation_id), std::move(app_route), scripted);
#else
  auto live =
      base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
  auto reader = startup::LinuxWorkspaceWindowSession::BindInstalledAppReader(
      owner, installation_id, app_route, live);
  if (!reader) {
    return;
  }
  auto session = base::MakeRefCounted<AppSession>(
      std::move(reader), installation_id, app_route, std::move(live));
  auto prepare =
      base::BindOnce(&PrepareAppLaunch, std::move(session),
                     std::move(installation_id), std::move(app_route),
                     /*scripted=*/false);
#endif
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      std::move(prepare),
      base::BindOnce(
          [](base::WeakPtr<BrowserWindowInterface> owner,
             content::WeakDocumentPtr source, AppWindowAuthority authority,
             std::optional<PreparedAppLaunch> prepared) {
            auto* frame = source.AsRenderFrameHostIfValid();
            if (!owner || !owner->IsActive() || owner->IsDeleteScheduled() ||
                !frame || !frame->IsActive() || !prepared ||
                NoAiTab(content::WebContents::FromRenderFrameHost(frame)) ||
                !prepared->session->current() ||
                AppWindowScope(*owner) != authority ||
                !EnsureOrigin(prepared->launch.url)) {
              return;
            }
            auto* tabs = owner->GetTabStripModel();
            for (int index = 0; index < tabs->count(); ++index) {
              if (auto* app =
                      AppTab::FromWebContents(tabs->GetWebContentsAt(index));
                  app && app->Current(prepared->launch.url) &&
                  app->launch() == prepared->launch) {
                tabs->ActivateTabAt(index);
                return;
              }
            }
            auto contents = content::WebContents::Create(
                content::WebContents::CreateParams(owner->GetProfile()));
            auto weak_contents = contents->GetWeakPtr();
            const GURL url = prepared->launch.url;
            AppTab::CreateForWebContents(
                contents.get(), owner, std::move(prepared->session),
                std::move(prepared->launch), std::move(authority));
            tabs->AppendWebContents(std::move(contents), /*foreground=*/true);
            if (weak_contents) {
              weak_contents->GetController().LoadURL(
                  url, content::Referrer(), ui::PAGE_TRANSITION_AUTO_BOOKMARK,
                  std::string());
            }
          },
          owner.GetWeakPtr(), std::move(source), std::move(*authority)));
}

#if BUILDFLAG(IS_MAC)
namespace {

class RelaunchedAppObserver final
    : public content::WebContentsObserver,
      public content::WebContentsUserData<RelaunchedAppObserver> {
 public:
  ~RelaunchedAppObserver() override { Settle(false); }

 private:
  friend class content::WebContentsUserData<RelaunchedAppObserver>;

  RelaunchedAppObserver(content::WebContents* contents,
                        GURL expected,
                        base::RepeatingCallback<void(bool)> reply)
      : WebContentsObserver(contents),
        WebContentsUserData(*contents),
        expected_(std::move(expected)),
        reply_(std::move(reply)) {
    timeout_.Start(FROM_HERE, base::Seconds(20),
                   base::BindOnce(&RelaunchedAppObserver::Settle,
                                  base::Unretained(this), false));
  }

  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsSameDocument()) {
      return;
    }
    const auto* tab = AppTab::FromWebContents(web_contents());
    const bool committed =
        navigation->HasCommitted() && !navigation->IsErrorPage();
    if (navigation->IsInPrimaryMainFrame()) {
      if (!committed || navigation->GetURL() != expected_ || !tab ||
          !tab->Current(expected_)) {
        Settle(false);
      } else if (expected_.query() != kScriptedQuery) {
        Settle(true);
      }
    } else if (expected_.query() == kScriptedQuery && tab &&
               navigation->GetParentFrame() ==
                   web_contents()->GetPrimaryMainFrame() &&
               tab->IsConsumedScriptedEntry(navigation->GetURL())) {
      Settle(committed && tab->Current(expected_));
    }
  }

  void WebContentsDestroyed() override { Settle(false); }

  void Settle(bool success) {
    timeout_.Stop();
    if (reply_) {
      auto reply = std::exchange(reply_, {});
      reply.Run(success);
    }
  }

  WEB_CONTENTS_USER_DATA_KEY_DECL();
  const GURL expected_;
  base::RepeatingCallback<void(bool)> reply_;
  base::OneShotTimer timeout_;
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(RelaunchedAppObserver);

std::set<base::UnguessableToken>& WorkspaceRelaunches() {
  static base::NoDestructor<std::set<base::UnguessableToken>> active;
  return *active;
}

struct WindowRelaunchTab {
  content::WeakDocumentPtr document;
  GURL url;
  std::optional<InstallationLaunch> app;
  bool pinned;
};

bool SourceTabsStillMatch(BrowserWindowInterface& source,
                          const std::vector<WindowRelaunchTab>& plan,
                          int selected) {
  auto* strip = source.GetTabStripModel();
  if (source.IsDeleteScheduled() ||
      strip->count() != static_cast<int>(plan.size()) ||
      strip->active_index() != selected) {
    return false;
  }
  for (int index = 0; index < strip->count(); ++index) {
    auto* tab = strip->GetWebContentsAt(index);
    const auto& saved = plan[index];
    if (tab->GetPrimaryMainFrame() !=
            saved.document.AsRenderFrameHostIfValid() ||
        tab->GetController().GetPendingEntry() || NoAiTab(tab) ||
        tab->GetLastCommittedURL() != saved.url ||
        strip->IsTabPinned(index) != saved.pinned) {
      return false;
    }
  }
  return true;
}

using RelaunchedTabs = std::vector<base::WeakPtr<content::WebContents>>;
using RelaunchedApps = std::vector<std::optional<PreparedAppLaunch>>;

void FinishWindowRelaunch(base::WeakPtr<BrowserWindowInterface> source,
                          base::WeakPtr<BrowserWindowInterface> destination,
                          AppWindowAuthority authority,
                          base::RepeatingCallback<bool()> source_current,
                          std::vector<WindowRelaunchTab> plan,
                          int selected,
                          std::shared_ptr<RelaunchedTabs> tabs,
                          base::OnceCallback<void(bool)> done,
                          std::vector<bool> results) {
  bool success = source && source_current.Run() && destination &&
                 !destination->IsDeleteScheduled() &&
                 AppWindowScope(*destination) == authority &&
                 SourceTabsStillMatch(*source, plan, selected) &&
                 tabs->size() == plan.size() &&
                 std::ranges::all_of(results, [](bool ok) { return ok; });
  auto* strip = destination ? destination->GetTabStripModel() : nullptr;
  if (success) {
    for (size_t index = 0; index < plan.size(); ++index) {
      const auto& tab = (*tabs)[index];
      const auto* app = tab ? AppTab::FromWebContents(tab.get()) : nullptr;
      if (!tab ||
          strip->GetIndexOfWebContents(tab.get()) == TabStripModel::kNoTab ||
          (plan[index].app &&
           (!app || !app->Current(tab->GetLastCommittedURL())))) {
        success = false;
        break;
      }
    }
  }
  if (!success) {
    if (strip && !destination->IsDeleteScheduled()) {
      for (const auto& tab : *tabs) {
        const int index = tab ? strip->GetIndexOfWebContents(tab.get())
                              : TabStripModel::kNoTab;
        if (index != TabStripModel::kNoTab) {
          strip->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
        }
      }
    }
    std::move(done).Run(false);
    return;
  }
  for (size_t index = 0; index < plan.size(); ++index) {
    const auto& tab = (*tabs)[index];
    if (!plan[index].app && tab) {
      tab->GetController().LoadURL(plan[index].url, content::Referrer(),
                                   ui::PAGE_TRANSITION_LINK, std::string());
    }
  }
  if (selected >= 0 && (*tabs)[selected]) {
    const int index = strip->GetIndexOfWebContents((*tabs)[selected].get());
    if (index != TabStripModel::kNoTab) {
      strip->ActivateTabAt(index);
    }
  }
  std::move(done).Run(true);
}

void RelaunchCapturedWorkspaceWindow(
    base::WeakPtr<BrowserWindowInterface> source,
    base::RepeatingCallback<bool()> source_current,
    std::vector<WindowRelaunchTab> plan,
    int selected,
    base::ScopedClosureRunner reservation,
    BrowserWindowInterface& destination,
    base::OnceCallback<void(bool)> done) {
  auto authority = AppWindowScope(destination);
  if (!source || !source_current.Run() || source.get() == &destination ||
      !authority || !authority->workspace_session ||
      destination.IsDeleteScheduled() ||
      !SourceTabsStillMatch(*source, plan, selected)) {
    std::move(done).Run(false);
    return;
  }
  std::vector<std::optional<InstallationLaunch>> launches;
  for (const auto& tab : plan) {
    launches.push_back(tab.app);
  }
  done = base::BindOnce([](base::ScopedClosureRunner reservation,
                           base::OnceCallback<void(bool)> done,
                           bool success) { std::move(done).Run(success); },
                        std::move(reservation), std::move(done));
  auto callbacks = base::SplitOnceCallback(std::move(done));
  const bool queued = base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](scoped_refptr<WorkspaceWindowSession> destination,
             std::vector<std::optional<InstallationLaunch>> launches)
              -> std::optional<RelaunchedApps> {
            RelaunchedApps prepared;
            for (const auto& app : launches) {
              if (!app) {
                prepared.push_back(std::nullopt);
                continue;
              }
              auto result =
                  PrepareAppLaunch(PrepareAppSession(destination, std::nullopt),
                                   app->installation_id, app->app_route,
                                   app->url.query() == kScriptedQuery);
              if (!result) {
                return std::nullopt;
              }
              prepared.push_back(std::move(result));
            }
            return prepared;
          },
          authority->workspace_session, std::move(launches)),
      base::BindOnce(
          [](base::WeakPtr<BrowserWindowInterface> source,
             base::WeakPtr<BrowserWindowInterface> destination,
             AppWindowAuthority authority,
             base::RepeatingCallback<bool()> source_current,
             std::vector<WindowRelaunchTab> plan, int selected,
             base::OnceCallback<void(bool)> done,
             std::optional<RelaunchedApps> prepared) {
            if (!source || !source_current.Run() || !destination || !prepared ||
                destination->IsDeleteScheduled() ||
                AppWindowScope(*destination) != authority ||
                !SourceTabsStillMatch(*source, plan, selected)) {
              std::move(done).Run(false);
              return;
            }
            size_t app_count = 0;
            for (const auto& app : *prepared) {
              if (app) {
                if (!app->session->current() ||
                    !EnsureOrigin(app->launch.url)) {
                  std::move(done).Run(false);
                  return;
                }
                ++app_count;
              }
            }
            auto tabs = std::make_shared<RelaunchedTabs>();
            auto settle = base::BarrierCallback<bool>(
                app_count,
                base::BindPostTaskToCurrentDefault(base::BindOnce(
                    &FinishWindowRelaunch, source, destination, authority,
                    source_current, plan, selected, tabs, std::move(done))));
            for (size_t index = 0; index < plan.size(); ++index) {
              auto& app = (*prepared)[index];
              if (!source_current.Run() || !destination ||
                  destination->IsDeleteScheduled()) {
                if (app) {
                  settle.Run(false);
                }
                continue;
              }
              auto contents = content::WebContents::Create(
                  content::WebContents::CreateParams(
                      destination->GetProfile()));
              auto weak = contents->GetWeakPtr();
              const GURL url = app ? app->launch.url : GURL();
              if (app) {
                AppTab::CreateForWebContents(contents.get(), destination,
                                             std::move(app->session),
                                             std::move(app->launch), authority);
                RelaunchedAppObserver::CreateForWebContents(contents.get(), url,
                                                            settle);
              }
              auto* strip = destination->GetTabStripModel();
              strip->AppendWebContents(std::move(contents), false);
              tabs->push_back(weak);
              if (weak && destination && !destination->IsDeleteScheduled()) {
                const int slot = strip->GetIndexOfWebContents(weak.get());
                if (slot != TabStripModel::kNoTab && plan[index].pinned) {
                  strip->SetTabPinned(slot, true);
                }
                if (weak && url.is_valid()) {
                  weak->GetController().LoadURL(
                      url, content::Referrer(),
                      ui::PAGE_TRANSITION_AUTO_BOOKMARK, std::string());
                }
              }
            }
          },
          source, destination.GetWeakPtr(), *authority,
          std::move(source_current), std::move(plan), selected,
          std::move(callbacks.first)));
  if (!queued) {
    std::move(callbacks.second).Run(false);
  }
}

}  // namespace

CapturedWorkspaceRelaunch CaptureWorkspaceWindowRelaunch(
    BrowserWindowInterface& source,
    base::RepeatingCallback<bool()> source_current) {
  const auto* init = BrowserInitState::From(&source);
  const auto key =
      init ? init->magican_workspace_session_key() : base::UnguessableToken();
  if (key.is_empty() || !source_current.Run() || source.IsDeleteScheduled()) {
    return {};
  }
  auto* strip = source.GetTabStripModel();
  std::vector<WindowRelaunchTab> plan;
  for (int index = 0; index < strip->count(); ++index) {
    auto* tab = strip->GetWebContentsAt(index);
    const auto* app = AppTab::FromWebContents(tab);
    const auto& url = tab->GetLastCommittedURL();
    auto* frame = tab->GetPrimaryMainFrame();
    if (!frame || tab->GetController().GetPendingEntry() || NoAiTab(tab) ||
        (app ? url != app->launch().url
             : (!url.SchemeIsHTTPOrHTTPS() && url != GURL("about:blank") &&
                !chrome::IsPackagedMagicanUiUrl(url))) ||
        url.has_username() || url.has_password()) {
      return {};
    }
    plan.push_back({frame->GetWeakDocumentPtr(), url,
                    app ? std::make_optional(app->launch()) : std::nullopt,
                    strip->IsTabPinned(index)});
  }
  if (!WorkspaceRelaunches().insert(key).second) {
    return {};
  }
  base::ScopedClosureRunner reservation(base::BindOnce(
      [](base::UnguessableToken key) { WorkspaceRelaunches().erase(key); },
      key));
  return base::BindOnce(&RelaunchCapturedWorkspaceWindow, source.GetWeakPtr(),
                        std::move(source_current), std::move(plan),
                        strip->active_index(), std::move(reservation));
}

#endif

void BindInstalledAppScriptedHost(
    content::RenderFrameHost* frame,
    mojo::PendingReceiver<mojom::InstalledAppScriptedHost> receiver) {
  auto* contents =
      frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
  auto* tab = contents ? AppTab::FromWebContents(contents) : nullptr;
  if (!tab || contents->GetPrimaryMainFrame() != frame || !frame->IsActive() ||
      frame->GetLastCommittedURL().query() != kScriptedQuery ||
      !tab->Current(frame->GetLastCommittedURL()) ||
      !tab->ClaimScriptedDocument(*frame)) {
    return;
  }
  base::MakeSelfDeleting<ScriptedHost>(*frame, std::move(receiver), *tab);
}

void MaybeAddInstalledAppNavigationThrottle(
    content::NavigationThrottleRegistry& registry) {
  auto& navigation = registry.GetNavigationHandle();
  auto* contents = navigation.GetWebContents();
  auto* tab = AppTab::FromWebContents(contents);
  if (tab && !navigation.IsInMainFrame() &&
      tab->launch().url.query() == kScriptedQuery &&
      contents->GetLastCommittedURL() == tab->launch().url) {
    registry.AddThrottle(
        std::make_unique<ScriptedFrameNavigationThrottle>(registry));
  }
}

}  // namespace magican
