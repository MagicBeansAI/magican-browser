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
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/settings/settings_server.h"
#include "chrome/browser/magican/settings/settings_service.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/magican_ui_origin.h"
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
  };
  for (const auto& [name, value] : kCommands) {
    if (name == command) {
      return value;
    }
  }
  return std::nullopt;
}

std::optional<GURL> UiOriginOverride() {
  GURL origin(base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(
      "magican-ui-origin"));
  return chrome::IsValidMagicanUiOrigin(origin) ? std::make_optional(origin)
                                                : std::nullopt;
}

bool IsLoopback(const GURL& url) {
  return url.host() == "127.0.0.1" || url.host() == "localhost" ||
         url.host() == "[::1]";
}

std::optional<GURL> ReadSelectedEngine(const base::FilePath& config_path) {
  if (!config_path.IsAbsolute()) {
    return std::nullopt;
  }
  const auto document = settings::ReadConfigFile(config_path);
  if (!document) {
    return std::nullopt;
  }
  const auto configured = settings::ReadSettingsEngineUrl(*document);
  if (!configured) {
    return std::nullopt;
  }
  const GURL url(*configured);
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.has_username() ||
      url.has_password() || url.has_query() || url.has_ref() ||
      url.path() != "/" ||
      (!IsLoopback(url) && !url.SchemeIs(url::kHttpsScheme)) ||
      !credential::ParseApiOrigin(url.spec())) {
    return std::nullopt;
  }
  return url;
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

bool EngineConnected(const GURL& origin) {
  credential::OutboundHttp health;
  health.method = "GET";
  health.url = origin.Resolve("/health").spec();
  const auto response = credential::CreateUrlSessionTransport()->Send(health);
  return response && response->status >= 200 && response->status < 300;
}

bool IsUiOriginOverride(const GURL& caller_origin) {
  const auto override = UiOriginOverride();
  return override &&
         url::Origin::Create(*override).IsSameOriginWith(caller_origin);
}

bool IsConnectedSettingsOrigin(const GURL& caller_origin,
                               const std::optional<GURL>& selected) {
  return selected &&
         url::Origin::Create(*selected).IsSameOriginWith(caller_origin) &&
         EngineConnected(*selected) &&
         ReadSelectedEngine(settings::SettingsConfigPath()) == selected;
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
                                bool already_connected) {
  base::DictValue state;
  state.Set("deviceLabel", "Mac");
  state.Set("origin", base::Value());
  state.Set("connected", false);
  state.Set("signedIn", false);
  state.Set("isRemote", false);
  if (!origin) {
    return state;
  }
  const auto engine = credential::ParseApiOrigin(origin->spec());
  if (!engine) {
    return state;
  }
  state.Set("origin", url::Origin::Create(*origin).Serialize());
  state.Set("isRemote", !IsLoopback(*origin));
  const bool connected = already_connected || EngineConnected(*origin);
  state.Set("connected", connected);
  if (!connected) {
    return state;
  }
  auto item = credential::CreateLoginKeychain()->Read(
      credential::kEngineSessionService,
      credential::EngineKeychainAccount(*engine));
  if (item && *item) {
    auto decoded = credential::DecodeEngineSession(*engine, **item);
    std::ranges::fill(base::span(**item), '\0');
    if (decoded && *decoded) {
      std::ranges::fill(base::span(**decoded), '\0');
      state.Set("signedIn", true);
    }
  }
  return state;
}

base::DictValue RunBlocking(Command command,
                            base::DictValue args,
                            GURL caller_origin) {
  const auto config_path = settings::SettingsConfigPath();
  const auto selected = ReadSelectedEngine(config_path);
  const bool connected_caller =
      !caller_origin.is_empty() && !IsUiOriginOverride(caller_origin);
  if (connected_caller && !IsConnectedSettingsOrigin(caller_origin, selected)) {
    return SettingsUiError(kUnavailable);
  }
  if (command == Command::kOpenThisMacSettings) {
    return base::DictValue().Set("ok", true).Set("origin", kSettingsUrl);
  }
  if (command == Command::kSettingsGet || command == Command::kSettingsSet) {
    args.Set("op", command == Command::kSettingsGet ? "get" : "set");
    const auto json = base::WriteJson(args);
    return json ? DecodeServiceReply(settings::HandleSettingsServiceRequest(
                      config_path, *json))
                : SettingsUiError(kBadArguments);
  }
  if (command == Command::kCredentialStatus) {
    args.Set("op", "status");
  } else {
    if (command == Command::kGetSelectedEngineState) {
      return ReadEngineState(selected, connected_caller);
    }
    if (command == Command::kOpenSharedSettings) {
      if (!selected || (!connected_caller && !EngineConnected(*selected))) {
        return SettingsUiError(kEngineUnavailable);
      }
      const auto override =
          IsLoopback(*selected) ? UiOriginOverride() : std::nullopt;
      return base::DictValue()
          .Set("ok", true)
          .Set("origin", override.value_or(*selected).spec());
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
      if (!IsLoopback(*selected)) {
        return SettingsUiError("Remote Magician authentication is unavailable");
      }
      const GURL target(*args.FindString("url"));
      if (!target.is_valid() || !pin.IsSameOriginWith(target) ||
          !CanFetchFromSettings(target, *args.FindString("method"), args)) {
        return SettingsUiError(
            "This request is unavailable in Magican Settings");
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
  auto transport = credential::CreateUrlSessionTransport();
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

base::DictValue OpenSettings(content::RenderFrameHost& frame,
                             GURL url,
                             std::string_view section) {
  if (!section.empty()) {
    GURL::Replacements replace;
    replace.SetRefStr(section);
    url = url.ReplaceComponents(replace);
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  content::OpenURLParams params(url, content::Referrer(),
                                WindowOpenDisposition::CURRENT_TAB,
                                ui::PAGE_TRANSITION_LINK,
                                /*is_renderer_initiated=*/false);
  if (!contents->OpenURL(params, /*navigation_handle_callback=*/{})) {
    return SettingsUiError(kUnavailable);
  }
  return base::DictValue().Set("ok", true);
}

void OpenSettingsIfCurrent(content::WeakDocumentPtr document,
                           bool shared,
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
      shared
          ? GURL(*origin).Resolve("/settings?embed=1&host=browser&device=Mac")
          : GURL(*origin),
      section));
}

}  // namespace

bool IsServerSettingsUrl(const GURL& url) {
  return url.is_valid() && url.SchemeIsHTTPOrHTTPS() && !url.has_username() &&
         !url.has_password() &&
         (url.path() == "/settings" || url.path() == "/settings/");
}

void CheckServerSettingsOrigin(content::RenderFrameHost& frame,
                               base::OnceCallback<void(bool)> reply) {
  const GURL origin = frame.GetLastCommittedOrigin().GetURL();
  if (IsUiOriginOverride(origin)) {
    std::move(reply).Run(true);
    return;
  }
  if (Pending().normal >= kMaxPendingOperations) {
    std::move(reply).Run(false);
    return;
  }
  ++Pending().normal;
  auto replies = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          base::BindOnce(
              [](GURL origin) {
                return IsConnectedSettingsOrigin(
                    origin, ReadSelectedEngine(settings::SettingsConfigPath()));
              },
              origin),
          base::BindOnce(
              [](base::OnceCallback<void(bool)> reply, bool allowed) {
                --Pending().normal;
                std::move(reply).Run(allowed);
              },
              std::move(replies.first)))) {
    --Pending().normal;
    std::move(replies.second).Run(false);
  }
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
  const GURL caller_origin = IsLocalSettingsUrl(frame.GetLastCommittedURL())
                                 ? GURL()
                                 : frame.GetLastCommittedOrigin().GetURL();
  if (*command == Command::kOpenThisMacSettings ||
      *command == Command::kOpenSharedSettings) {
    const auto* section = args.FindString("section");
    reply =
        base::BindOnce(&OpenSettingsIfCurrent, frame.GetWeakDocumentPtr(),
                       *command == Command::kOpenSharedSettings,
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

  auto replies = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&RunBlocking, *command, std::move(args),
                         caller_origin),
          base::BindOnce(&Finish, authorization, std::move(replies.first)))) {
    Finish(authorization, std::move(replies.second),
           SettingsUiError(kUnavailable));
  }
}

}  // namespace magican::settings_ui
