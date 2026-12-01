// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/settings_ui_service.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/magican/credential/credential_edge.h"
#include "chrome/browser/magican/credential/credential_engine_snapshot.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/magican/edge/edge_host.h"
#include "chrome/browser/magican/edge/edge_native_platform.h"
#include "chrome/browser/magican/edge/edge_protocol.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/settings/settings_server.h"
#include "chrome/browser/magican/settings/settings_service.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/profiles/profile.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/url_constants.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "url/gurl.h"
#include "url/origin.h"
#include "url/url_constants.h"

namespace magican::settings_ui {
namespace {

constexpr char kUnavailable[] = "Magican Settings is unavailable";
constexpr char kBadArguments[] = "Invalid Magican Settings arguments";
constexpr char kEngineUnavailable[] = "No valid Magician server is selected";
constexpr size_t kMaxPendingOperations = 8;

enum class Command {
  kSettingsGet,
  kSettingsSet,
  kCredentialStatus,
  kCredentialAuthorize,
  kCredentialFetch,
  kGetSelectedEngineState,
  kOpenSharedSettings,
  kOpenThisMacSettings,
  kGetEdgeClientStatus,
  kEnrollEdgeClient,
  kRevokeEdgeClient,
  kRetryEdgeClient,
};

std::optional<Command> ParseCommand(std::string_view command) {
  constexpr std::pair<std::string_view, Command> kCommands[] = {
      {"settingsGet", Command::kSettingsGet},
      {"settingsSet", Command::kSettingsSet},
      {"credentialStatus", Command::kCredentialStatus},
      {"credentialAuthorize", Command::kCredentialAuthorize},
      {"credentialFetch", Command::kCredentialFetch},
      {"getSelectedEngineState", Command::kGetSelectedEngineState},
      {"openSharedSettings", Command::kOpenSharedSettings},
      {"openThisMacSettings", Command::kOpenThisMacSettings},
      {"getEdgeClientStatus", Command::kGetEdgeClientStatus},
      {"enrollEdgeClient", Command::kEnrollEdgeClient},
      {"revokeEdgeClient", Command::kRevokeEdgeClient},
      {"retryEdgeClient", Command::kRetryEdgeClient},
  };
  for (const auto& [name, value] : kCommands) {
    if (name == command) {
      return value;
    }
  }
  return std::nullopt;
}

bool IsLoopback(const GURL& url) {
  return url.host() == "127.0.0.1" || url.host() == "localhost" ||
         url.host() == "[::1]";
}

base::DictValue DecodeServiceReply(std::string_view json) {
  auto reply = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  return reply ? std::move(*reply) : SettingsUiError(kUnavailable);
}

bool ValidArgs(Command command, const base::DictValue& args) {
  if (command == Command::kSettingsSet) {
    const auto* document = args.FindString("document");
    return args.size() == 1 && document &&
           document->size() <= settings::kMaxSettingsDocumentBytes;
  }
  if (command == Command::kCredentialAuthorize) {
    const auto* item = args.FindString("item");
    return args.size() == 1 && item &&
           (*item == "engine_session" || *item == "setup_admin");
  }
  if (command == Command::kCredentialFetch) {
    constexpr std::string_view kFields[] = {
        "method", "url",   "origin",       "headers",
        "body",   "admin", "read_session", "read_setup",
    };
    for (const auto [name, value] : args) {
      (void)value;
      if (!std::ranges::contains(kFields, name)) {
        return false;
      }
    }
    return args.FindString("url") && args.FindString("method");
  }
  if (command == Command::kOpenSharedSettings ||
      command == Command::kOpenThisMacSettings) {
    const auto* section = args.FindString("section");
    return args.empty() ||
           (args.size() == 1 && section && section->size() <= 128 &&
            std::ranges::all_of(*section, [](char ch) {
              return base::IsAsciiAlphaNumeric(ch) || ch == '-' || ch == '_';
            }));
  }
  return args.empty();
}

constexpr char kRemoteUnavailable[] =
    "The browser Edge session is unavailable for the selected server";

std::optional<credential::EngineSessionTag> ReadBrowserEngineSession(
    const GURL& origin) {
  if (!edge::IsRemoteEdgeOrigin(origin) ||
      edge::ReadSelectedSettingsEngine() != origin ||
      !edge::BrowserEdgeSelected(host::ResolveGatewayRuntimeRoot())) {
    return std::nullopt;
  }
  return credential::ReadEngineSessionTag(origin);
}

void WipeOuterAccess(credential::EdgeOuterAccess& access) {
  std::ranges::fill(base::span(access.client_id), '\0');
  std::ranges::fill(base::span(access.client_secret), '\0');
}

// This wrapper sits below the credential broker's existing method, URL,
// header and body checks. The underlying transport refuses redirects.
class RemoteSettingsTransport final : public credential::FetchTransport {
 public:
  explicit RemoteSettingsTransport(const GURL& origin)
      : origin_(origin), session_(ReadBrowserEngineSession(origin)) {}

  bool Ready() {
    if (!session_) {
      return false;
    }
    auto access = credential::ReadEdgeOuterAccess(origin_);
    if (access) {
      WipeOuterAccess(*access);
    }
    return access.has_value();
  }

  base::expected<credential::InboundHttp, std::string> Send(
      const credential::OutboundHttp& request) override {
    const GURL target(request.url);
    const bool health = request.method == "GET" && target.path() == "/health";
    const bool has_engine_bearer =
        std::ranges::any_of(request.headers, [](const auto& header) {
          return header.first == "authorization" &&
                 header.second.starts_with("Bearer ") &&
                 header.second.size() > 7;
        });
    if (!session_ || target.has_username() || target.has_password() ||
        !url::Origin::Create(origin_).IsSameOriginWith(target) ||
        (!health && !has_engine_bearer)) {
      return base::unexpected(std::string(kRemoteUnavailable));
    }
    auto access = credential::ReadEdgeOuterAccess(origin_);
    if (!access) {
      return base::unexpected(std::string(kRemoteUnavailable));
    }
    if (ReadBrowserEngineSession(origin_) != session_) {
      WipeOuterAccess(*access);
      return base::unexpected(std::string(kRemoteUnavailable));
    }
    credential::OutboundHttp outbound = request;
    if (!access->client_id.empty()) {
      outbound.headers.emplace_back("cf-access-client-id",
                                    std::move(access->client_id));
      outbound.headers.emplace_back("cf-access-client-secret",
                                    std::move(access->client_secret));
    }
    auto response = transport_->Send(outbound);
    for (auto& header : outbound.headers) {
      std::ranges::fill(base::span(header.second), '\0');
    }
    std::ranges::fill(base::span(outbound.body), '\0');
    return response;
  }

 private:
  const GURL origin_;
  const std::optional<credential::EngineSessionTag> session_;
  std::unique_ptr<credential::FetchTransport> transport_ =
      credential::CreateUrlSessionTransport();
};

bool EngineConnected(const GURL& origin,
                     credential::FetchTransport& transport) {
  credential::OutboundHttp health;
  health.method = "GET";
  health.url = origin.Resolve("/health").spec();
  const auto response = transport.Send(health);
  return response && response->status >= 200 && response->status < 300;
}

// Web Settings gets the P2-01 command set. In particular, the setup check
// returns a boolean. The setup-token creation/rotation family and arbitrary
// broker paths remain available only to their existing native callers.
bool CanFetchFromSettings(const GURL& url,
                          std::string_view method,
                          const base::DictValue& args) {
  if (!url.SchemeIsHTTPOrHTTPS() || url.has_username() || url.has_password() ||
      url.has_query() || url.has_ref()) {
    return false;
  }
  const auto admin = args.FindBool("admin").value_or(false);
  const auto path = url.path();
  if (path == "/api/magician/v2/components/admin-access") {
    return method == "GET" && admin;
  }
  return !admin &&
         ((method == "GET" && (path == "/api/magician/v2/media/providers" ||
                               path == "/api/magician/v2/media/preferences")) ||
          (method == "PUT" && path == "/api/magician/v2/media/audio-settings"));
}

base::DictValue ReadEngineState(const std::optional<GURL>& origin,
                                const GURL& browser_edge_origin) {
  base::DictValue state;
  state.Set("deviceLabel", "Mac");
  state.Set("origin", base::Value());
  state.Set("connected", false);
  state.Set("signedIn", false);
  state.Set("isRemote", false);
  state.Set("remoteFetchReady", false);
  if (!origin) {
    return state;
  }
  const bool remote = !IsLoopback(*origin);
  state.Set("origin", url::Origin::Create(*origin).Serialize());
  state.Set("isRemote", remote);
  auto transport = credential::CreateUrlSessionTransport();
  if (remote && *origin == browser_edge_origin) {
    auto outer = std::make_unique<RemoteSettingsTransport>(*origin);
    if (outer->Ready()) {
      state.Set("remoteFetchReady", true);
      transport = std::move(outer);
    }
  }
  state.Set("connected", EngineConnected(*origin, *transport));
  state.Set("signedIn", credential::ReadEngineSessionTag(*origin).has_value());
  return state;
}

base::DictValue RunBlocking(Command command,
                            base::DictValue args,
                            GURL browser_edge_origin) {
  if (command == Command::kSettingsGet || command == Command::kSettingsSet) {
    args.Set("op", command == Command::kSettingsGet ? "get" : "set");
    const auto json = base::WriteJson(args);
    return json ? DecodeServiceReply(settings::HandleSettingsServiceRequest(
                      settings::SettingsConfigPath(), *json))
                : SettingsUiError(kBadArguments);
  }
  auto transport = credential::CreateUrlSessionTransport();
  if (command == Command::kCredentialStatus) {
    args.Set("op", "status");
  } else {
    const auto selected = edge::ReadSelectedSettingsEngine();
    if (command == Command::kGetSelectedEngineState) {
      return ReadEngineState(selected, browser_edge_origin);
    }
    if (command == Command::kOpenSharedSettings) {
      if (selected && *selected == browser_edge_origin) {
        transport = std::make_unique<RemoteSettingsTransport>(*selected);
      }
      if (!selected || !EngineConnected(*selected, *transport)) {
        return SettingsUiError(kEngineUnavailable);
      }
      return base::DictValue()
          .Set("ok", true)
          .Set("origin",
               (IsLoopback(*selected) ? GetMagicanUiOrigin() : *selected)
                   .spec());
    }
    if (!selected) {
      return SettingsUiError(kEngineUnavailable);
    }
    const auto pin = url::Origin::Create(*selected);
    if (const auto* hint = args.Find("origin")) {
      if (!hint->is_string() ||
          !pin.IsSameOriginWith(GURL(hint->GetString()))) {
        return SettingsUiError(kBadArguments);
      }
    }
    if (command == Command::kCredentialFetch) {
      const GURL target(*args.FindString("url"));
      if (!target.is_valid() || !pin.IsSameOriginWith(target) ||
          !CanFetchFromSettings(target, *args.FindString("method"), args)) {
        return SettingsUiError(
            "This request is unavailable in Magican Settings");
      }
      if (!IsLoopback(*selected)) {
        if (args.contains("read_session") && !args.FindBool("read_session")) {
          return SettingsUiError(kBadArguments);
        }
        if (*selected != browser_edge_origin) {
          return SettingsUiError(kRemoteUnavailable);
        }
        transport = std::make_unique<RemoteSettingsTransport>(*selected);
        // A saved engine session is required on the remote path. Callers may
        // still choose their existing setup-admin header on the fixed probe.
        args.Set("read_session", true);
      }
      args.Set("url", target.spec());
      args.Set("op", "fetch");
    } else {
      args.Set("op", "authorize");
    }
    args.Set("origin", pin.Serialize());
  }
  const auto json = base::WriteJson(args);
  if (!json || json->size() > credential::kMaxRequestFrameBytes) {
    return SettingsUiError(kBadArguments);
  }
  auto sessions = credential::CreateLoginKeychain();
  auto tcc = credential::CreateMacTccStatus();
  return DecodeServiceReply(
      credential::HandleCredentialPayload(*json, *sessions, *transport, *tcc));
}

struct PendingOperations {
  size_t normal = 0;
  bool authorization = false;
};

PendingOperations& Pending() {
  static base::NoDestructor<PendingOperations> operations;
  return *operations;
}

void Finish(bool authorization, SettingsReply reply, base::DictValue result) {
  if (authorization) {
    Pending().authorization = false;
  } else {
    --Pending().normal;
  }
  std::move(reply).Run(std::move(result));
}

base::DictValue OpenSettings(
    content::RenderFrameHost& frame,
    GURL url,
    std::string_view section,
    WindowOpenDisposition disposition = WindowOpenDisposition::CURRENT_TAB) {
  if (!section.empty()) {
    GURL::Replacements replace;
    replace.SetRefStr(section);
    url = url.ReplaceComponents(replace);
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  content::OpenURLParams params(url, content::Referrer(), disposition,
                                ui::PAGE_TRANSITION_LINK,
                                /*is_renderer_initiated=*/false);
  if (!contents->OpenURL(params, /*navigation_handle_callback=*/{})) {
    return SettingsUiError(kUnavailable);
  }
  return base::DictValue().Set("ok", true);
}

void OpenSharedSettingsIfCurrent(content::WeakDocumentPtr document,
                                 std::string section,
                                 SettingsReply reply,
                                 base::DictValue result) {
  auto* frame = document.AsRenderFrameHostIfValid();
  if (!frame || !IsActiveRegularPrimaryFrame(*frame) ||
      (!IsLocalSettingsUrl(frame->GetLastCommittedURL()) &&
       !IsServerSettingsUrl(frame->GetLastCommittedURL()))) {
    std::move(reply).Run(SettingsUiError(kUnavailable));
    return;
  }
  const auto* origin = result.FindString("origin");
  if (!origin) {
    std::move(reply).Run(std::move(result));
    return;
  }
  std::move(reply).Run(OpenSettings(
      *frame,
      GURL(*origin).Resolve("/settings?embed=1&host=browser&device=Mac"),
      section));
}

bool IsEdgeAction(Command command) {
  return command == Command::kEnrollEdgeClient ||
         command == Command::kRevokeEdgeClient ||
         command == Command::kRetryEdgeClient;
}

base::DictValue RunEdgeAction(content::RenderFrameHost& frame,
                              Command command,
                              const GURL& origin) {
  auto& profile = *Profile::FromBrowserContext(frame.GetBrowserContext());
  auto* service = edge::GetEdgeSettingsService(profile);
  const auto status =
      service ? service->GetStatus() : edge::EdgeService::Status{};
  if (!status.owner || status.origin != origin || status.working ||
      status.confirmation_pending) {
    return SettingsUiError("Edge is unavailable or busy in Magican Browser");
  }
  if (command == Command::kEnrollEdgeClient) {
    const auto devices = service->GetEnrollmentSettingsUrl();
    if (status.enrolled || !devices.is_valid()) {
      return SettingsUiError("Edge enrollment is unavailable");
    }
    return OpenSettings(frame, devices, {},
                        WindowOpenDisposition::NEW_FOREGROUND_TAB);
  }
  if (command == Command::kRevokeEdgeClient) {
    if (!status.enrolled) {
      return SettingsUiError("This browser is not enrolled");
    }
    service->RevokeEnrollment();
  } else {
    service->RetryCredentials();
  }
  return base::DictValue().Set("ok", true);
}

void FinishEdgeAction(content::WeakDocumentPtr document,
                      Command command,
                      GURL origin,
                      SettingsReply reply,
                      bool engine_current) {
  auto* frame = document.AsRenderFrameHostIfValid();
  if (!engine_current || !frame || !IsActiveRegularPrimaryFrame(*frame) ||
      (!IsLocalSettingsUrl(frame->GetLastCommittedURL()) &&
       !IsServerSettingsUrl(frame->GetLastCommittedURL()))) {
    Finish(false, std::move(reply), SettingsUiError(kRemoteUnavailable));
    return;
  }
  Finish(false, std::move(reply), RunEdgeAction(*frame, command, origin));
}

}  // namespace

GURL GetMagicanUiOrigin() {
  const GURL origin(base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(
      "magican-ui-origin"));
  if (origin.is_valid() && origin.SchemeIsHTTPOrHTTPS() &&
      (origin.host() == "127.0.0.1" || origin.host() == "localhost") &&
      !origin.has_username() && !origin.has_password() &&
      origin.path() == "/" && !origin.has_query() && !origin.has_ref()) {
    return origin;
  }
  return GURL("http://127.0.0.1:3002");
}

bool IsServerSettingsUrl(const GURL& url) {
  return url.is_valid() && !url.has_username() && !url.has_password() &&
         (url.path() == "/settings" || url.path() == "/settings/") &&
         url::Origin::Create(GetMagicanUiOrigin()).IsSameOriginWith(url);
}

bool IsLocalSettingsUrl(const GURL& url) {
  return url.SchemeIs(content::kChromeUIScheme) &&
         url.host() == kSettingsHost && url.path() == "/" && !url.has_query();
}

bool IsActiveRegularPrimaryFrame(content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord() &&
         contents && contents->GetPrimaryMainFrame() == &frame &&
         frame.IsActive();
}

base::DictValue SettingsUiError(std::string_view error) {
  return base::DictValue().Set("ok", false).Set("error", error);
}

void RunSettingsUiCommand(content::RenderFrameHost& frame,
                          std::string_view name,
                          base::DictValue args,
                          SettingsReply reply) {
  if (!IsActiveRegularPrimaryFrame(frame)) {
    std::move(reply).Run(SettingsUiError(kUnavailable));
    return;
  }
  const auto command = ParseCommand(name);
  if (!command || !ValidArgs(*command, args)) {
    std::move(reply).Run(SettingsUiError(kBadArguments));
    return;
  }
  auto& profile = *Profile::FromBrowserContext(frame.GetBrowserContext());
  if (*command == Command::kGetEdgeClientStatus) {
    std::move(reply).Run(edge::GetPublicEdgeStatus(profile));
    return;
  }
  auto* service = edge::GetEdgeSettingsService(profile);
  const auto edge_state =
      service ? service->GetStatus() : edge::EdgeService::Status{};
  const bool edge_action = IsEdgeAction(*command);
  if (edge_action && (!edge_state.owner || edge_state.working ||
                      !frame.ConsumeTransientUserActivation())) {
    std::move(reply).Run(SettingsUiError(
        "Select an Edge action in Settings while the browser owns Edge"));
    return;
  }
  const auto* section = args.FindString("section");
  if (*command == Command::kOpenThisMacSettings) {
    std::move(reply).Run(OpenSettings(frame, GURL(kSettingsUrl),
                                      section ? *section : std::string_view()));
    return;
  }
  if (*command == Command::kOpenSharedSettings) {
    reply =
        base::BindOnce(&OpenSharedSettingsIfCurrent, frame.GetWeakDocumentPtr(),
                       section ? *section : std::string(), std::move(reply));
  }
  const bool authorization = *command == Command::kCredentialAuthorize;
  if (authorization) {
    if (Pending().authorization || !frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(SettingsUiError(
          "Select Authorize in Settings to approve a saved credential"));
      return;
    }
    Pending().authorization = true;
  } else {
    if (Pending().normal >= kMaxPendingOperations) {
      std::move(reply).Run(SettingsUiError("Magican Settings is busy"));
      return;
    }
    ++Pending().normal;
  }

  if (edge_action) {
    auto replies = base::SplitOnceCallback(std::move(reply));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
            base::BindOnce(
                [](GURL origin) {
                  return ReadBrowserEngineSession(origin).has_value();
                },
                edge_state.origin),
            base::BindOnce(&FinishEdgeAction, frame.GetWeakDocumentPtr(),
                           *command, edge_state.origin,
                           std::move(replies.first)))) {
      Finish(false, std::move(replies.second), SettingsUiError(kUnavailable));
    }
    return;
  }

  auto replies = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          base::BindOnce(
              &RunBlocking, *command, std::move(args),
              edge_state.owner && edge_state.enrolled && !edge_state.working
                  ? edge_state.origin
                  : GURL()),
          base::BindOnce(&Finish, authorization, std::move(replies.first)))) {
    Finish(authorization, std::move(replies.second),
           SettingsUiError(kUnavailable));
  }
}

}  // namespace magican::settings_ui
