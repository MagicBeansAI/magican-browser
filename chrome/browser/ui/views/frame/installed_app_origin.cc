// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/installed_app_origin.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/values.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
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
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/webui/untrusted_web_ui_controller.h"
#include "url/gurl.h"

namespace magican {
namespace {

using startup::WorkspaceWindowSession;
constexpr std::string_view kHostPrefix = "magican-install-";
constexpr std::string_view kAppPath = "/api/magician/v2/apps/installations/";
constexpr size_t kMaxRegisteredOrigins = 128;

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

std::optional<InstallationLaunch> ReadLaunch(
    const WorkspaceWindowSession& session,
    const std::string& installation_id,
    const std::string& app_route) {
  auto reply = session.Request(
      "GET", base::StrCat({kAppPath, installation_id, "/native-launch"}), {});
  auto data = reply && reply->status == 200 && reply->body.size() <= 4096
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
      host->size() != kHostPrefix.size() + 40 ||
      !host->starts_with(kHostPrefix) ||
      !std::ranges::all_of(std::string_view(*host).substr(kHostPrefix.size()),
                          [](char c) {
                            return base::IsAsciiDigit(c) ||
                                   (c >= 'a' && c <= 'f');
                          }) ||
      !generation || generation->empty() || !package || package->empty() ||
      !surface || surface->empty() || !grant || grant->empty()) {
    return std::nullopt;
  }
  return InstallationLaunch{
      GURL(base::StrCat({"chrome-untrusted://", *host, app_route})),
      *id, app_route, *generation, *package, *surface, *grant};
}

std::string EscapeValue(const base::Value& value) {
  if (value.is_string()) {
    return base::EscapeForHTML(base::TruncateUTF8ToByteSize(value.GetString(), 512));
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

std::optional<std::string> ReadResultView(
    const WorkspaceWindowSession& session,
    const InstallationLaunch& launch) {
  if (ReadLaunch(session, launch.installation_id, launch.app_route) != launch) {
    return std::nullopt;
  }
  auto reply = session.Request(
      "GET", base::StrCat({kAppPath, launch.installation_id, "/surfaces",
                           launch.app_route}), {});
  auto data = reply && reply->status == 200 && reply->body.size() <= 512 * 1024
                  ? base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC)
                  : std::nullopt;
  if (!data) {
    return std::nullopt;
  }
  const auto* binding = data->FindDict("binding");
  const auto* envelope = data->FindDictByDottedPath("page.envelope");
  const auto* id = binding ? binding->FindString("installation_id") : nullptr;
  const auto* route = binding ? binding->FindString("app_local_route") : nullptr;
  const auto* package = envelope ? envelope->FindString("package_revision_ref")
                                 : nullptr;
  const auto grant = envelope ? envelope->FindInt("grant_revision")
                              : std::nullopt;
  const auto surface = binding ? binding->FindInt("surface_revision")
                               : std::nullopt;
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
  std::string html = base::StrCat(
      {"<!doctype html><meta charset=utf-8><meta name=viewport "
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

class AppTab final : public content::WebContentsObserver,
                     public content::WebContentsUserData<AppTab> {
 public:
  bool Current(const GURL& url) const {
    auto* pending = web_contents()->GetController().GetPendingEntry();
    return !retired_ && url == launch_.url &&
           (pending ? pending->GetURL() == url
                    : web_contents()->GetLastCommittedURL() == url) &&
           owner_ && session_->current() &&
           !owner_->IsDeleteScheduled() &&
           startup::WorkspaceSessionForWindow(*owner_) == session_ &&
           owner_->GetTabStripModel()->GetIndexOfWebContents(web_contents()) !=
               TabStripModel::kNoTab &&
           !NoAiTab(web_contents());
  }

  const InstallationLaunch& launch() const { return launch_; }
  scoped_refptr<WorkspaceWindowSession> session() const { return session_; }

  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame() && navigation->HasCommitted() &&
        (navigation->GetURL() != launch_.url || navigation->IsErrorPage())) {
      retired_ = true;
    }
  }

 private:
  friend class content::WebContentsUserData<AppTab>;
  AppTab(content::WebContents* contents,
         base::WeakPtr<BrowserWindowInterface> owner,
         scoped_refptr<WorkspaceWindowSession> session,
         InstallationLaunch launch)
      : content::WebContentsObserver(contents),
        content::WebContentsUserData<AppTab>(*contents),
        owner_(std::move(owner)),
        session_(std::move(session)),
        launch_(std::move(launch)) {}

  const base::WeakPtr<BrowserWindowInterface> owner_;
  const scoped_refptr<WorkspaceWindowSession> session_;
  const InstallationLaunch launch_;
  bool retired_ = false;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(AppTab);

class AppOriginSource final : public content::URLDataSource {
 public:
  explicit AppOriginSource(const GURL& url) : root_(url) {}
  std::string GetSource() override { return root_.spec(); }
  std::string GetMimeType(const GURL&) override { return "text/html"; }
  bool AllowCaching() override { return false; }
  bool ShouldReplaceExistingSource() override { return false; }
  bool ShouldServeMimeTypeAsContentTypeHeader() override { return true; }

  std::string GetContentSecurityPolicy(
      network::mojom::CSPDirectiveName directive) override {
    using CSP = network::mojom::CSPDirectiveName;
    switch (directive) {
      case CSP::DefaultSrc:
        return "default-src 'none';";
      case CSP::ScriptSrc:
        return "script-src 'none';";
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
    auto callbacks = base::SplitOnceCallback(std::move(reply));
    const bool queued = base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(
            [](scoped_refptr<WorkspaceWindowSession> session,
               InstallationLaunch launch) {
              return ReadResultView(*session, launch);
            },
            tab->session(), tab->launch()),
        base::BindOnce(
            [](content::WebContents::Getter getter, GURL url,
               GotDataCallback reply, std::optional<std::string> html) {
              auto* contents = getter.Run();
              auto* current = contents ? AppTab::FromWebContents(contents) : nullptr;
              if (!current || !current->Current(url) || !html) {
                std::move(reply).Run(nullptr);
                return;
              }
              std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
                  std::move(*html)));
            },
            getter, url, std::move(callbacks.first)));
    if (!queued) {
      std::move(callbacks.second).Run(nullptr);
    }
  }

 private:
  const GURL root_;
};

class AppOriginUi final : public ui::UntrustedWebUIController {
 public:
  AppOriginUi(content::WebUI* web_ui, const GURL& url)
      : ui::UntrustedWebUIController(web_ui) {
    content::URLDataSource::Add(
        web_ui->GetWebContents()->GetBrowserContext(),
        std::make_unique<AppOriginSource>(url.GetWithEmptyPath()));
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

void OpenIsolatedInstalledApp(BrowserWindowInterface& owner,
                              content::WeakDocumentPtr source,
                              std::string installation_id,
                              std::string app_route) {
  auto session = startup::WorkspaceSessionForWindow(owner);
  auto* frame = source.AsRenderFrameHostIfValid();
  auto* contents = frame ? content::WebContents::FromRenderFrameHost(frame)
                         : nullptr;
  if (!session || !ValidInstallationId(installation_id) ||
      !ValidAppRoute(app_route) ||
      !owner.GetProfile()->IsRegularProfile() || !owner.IsActive() ||
      !frame || !frame->IsActive() || !contents || NoAiTab(contents) ||
      !frame->ConsumeTransientUserActivation()) {
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](scoped_refptr<WorkspaceWindowSession> session, std::string id,
             std::string route) { return ReadLaunch(*session, id, route); },
          session, std::move(installation_id), std::move(app_route)),
      base::BindOnce(
          [](base::WeakPtr<BrowserWindowInterface> owner,
             content::WeakDocumentPtr source,
             scoped_refptr<WorkspaceWindowSession> session,
             std::optional<InstallationLaunch> launch) {
            auto* frame = source.AsRenderFrameHostIfValid();
            if (!owner || !owner->IsActive() || owner->IsDeleteScheduled() ||
                !frame || !frame->IsActive() || !launch ||
                NoAiTab(content::WebContents::FromRenderFrameHost(frame)) ||
                startup::WorkspaceSessionForWindow(*owner) != session ||
                !EnsureOrigin(launch->url)) {
              return;
            }
            auto* tabs = owner->GetTabStripModel();
            for (int index = 0; index < tabs->count(); ++index) {
              if (auto* app = AppTab::FromWebContents(tabs->GetWebContentsAt(index));
                  app && app->Current(launch->url) && app->launch() == *launch) {
                tabs->ActivateTabAt(index);
                return;
              }
            }
            auto contents =
                content::WebContents::Create(content::WebContents::CreateParams(
                    owner->GetProfile()));
            auto weak_contents = contents->GetWeakPtr();
            const GURL url = launch->url;
            AppTab::CreateForWebContents(contents.get(), owner, std::move(session),
                                         std::move(*launch));
            tabs->AppendWebContents(std::move(contents), /*foreground=*/true);
            if (weak_contents) {
              weak_contents->GetController().LoadURL(
                  url, content::Referrer(), ui::PAGE_TRANSITION_AUTO_BOOKMARK,
                  std::string());
            }
          },
          owner.GetWeakPtr(), std::move(source), session));
}

}  // namespace magican
