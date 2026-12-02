// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/setup_plan.h"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "url/gurl.h"
#include "url/origin.h"
#include "url/url_constants.h"

namespace magican::runtime {
namespace {

constexpr std::array<std::pair<SetupPlacement, std::string_view>, 4>
    kPlacementIds = {{
        {SetupPlacement::kManagedContainer, "managed_container"},
        {SetupPlacement::kNativeInstall, "native_install"},
        {SetupPlacement::kExistingLocal, "existing_local"},
        {SetupPlacement::kRemote, "remote"},
    }};

constexpr char kHomebrewId[] = "homebrew";
constexpr char kServerSettingsPath[] = "/api/magician/v2/server/settings";

// A string or null/absent; anything else fails.
bool ReadOptionalString(const base::DictValue& dict,
                        std::string_view key,
                        std::optional<std::string>* out) {
  const base::Value* value = dict.Find(key);
  if (!value || value->is_none()) {
    *out = std::nullopt;
    return true;
  }
  if (!value->is_string()) {
    return false;
  }
  *out = value->GetString();
  return true;
}

// Option<bool> (commands.rs:1572, setup.rs:244-245): absent or null is
// false.
bool ReadOptionalBool(const base::DictValue& dict,
                      std::string_view key,
                      bool* out) {
  const base::Value* value = dict.Find(key);
  if (!value || value->is_none()) {
    *out = false;
    return true;
  }
  if (!value->is_bool()) {
    return false;
  }
  *out = value->GetBool();
  return true;
}

bool OnlyKeys(const base::DictValue& dict,
              std::initializer_list<std::string_view> keys) {
  for (const auto [key, value] : dict) {
    if (!std::ranges::contains(keys, std::string_view(key))) {
      return false;
    }
  }
  return true;
}

std::optional<SetupSelection> ParseSelection(const base::Value* value) {
  if (!value || !value->is_dict()) {
    return std::nullopt;
  }
  const base::DictValue& dict = value->GetDict();
  if (!OnlyKeys(dict, {"placement", "engine_url", "data_root", "expose_lan"})) {
    return std::nullopt;
  }
  const std::string* id = dict.FindString("placement");
  if (!id) {
    return std::nullopt;
  }
  const std::optional<SetupPlacement> placement = SetupPlacementFromId(*id);
  if (!placement) {
    return std::nullopt;
  }
  SetupSelection selection;
  selection.placement = *placement;
  if (!ReadOptionalString(dict, "engine_url", &selection.engine_url) ||
      !ReadOptionalString(dict, "data_root", &selection.data_root) ||
      !ReadOptionalBool(dict, "expose_lan", &selection.expose_lan)) {
    return std::nullopt;
  }
  // Only the managed container publishes ports the browser binds. A native
  // service's own config decides where it listens, and a connection binds
  // nothing (C2 review M-3).
  if (selection.expose_lan &&
      selection.placement != SetupPlacement::kManagedContainer) {
    return std::nullopt;
  }
  return selection;
}

// `.as_deref().map(str::trim).filter(|v| !v.is_empty())`.
std::optional<std::string> TrimmedNonEmpty(
    const std::optional<std::string>& value) {
  if (!value) {
    return std::nullopt;
  }
  const std::string_view trimmed =
      base::TrimWhitespaceASCII(*value, base::TRIM_ALL);
  if (trimmed.empty()) {
    return std::nullopt;
  }
  return std::string(trimmed);
}

std::string_view SetupStepName(SetupStep step) {
  switch (step) {
    case SetupStep::kCheckingPrerequisites:
      return "CheckingPrerequisites";
    case SetupStep::kAwaitingConsent:
      return "AwaitingConsent";
    case SetupStep::kInstallingPrerequisites:
      return "InstallingPrerequisites";
    case SetupStep::kInstallingRuntime:
      return "InstallingRuntime";
    case SetupStep::kInstallingBackend:
      return "InstallingBackend";
    case SetupStep::kPullingImage:
      return "PullingImage";
    case SetupStep::kCreatingDataDirs:
      return "CreatingDataDirs";
    case SetupStep::kStartingContainer:
      return "StartingContainer";
    case SetupStep::kRegisteringService:
      return "RegisteringService";
    case SetupStep::kWaitingForHealth:
      return "WaitingForHealth";
    case SetupStep::kReady:
      return "Ready";
  }
  return "CheckingPrerequisites";
}

base::DictValue PlacementOption(SetupPlacement placement,
                                std::string_view label,
                                std::string_view description,
                                bool available,
                                const std::optional<std::string>& reason,
                                bool recommended) {
  base::DictValue option;
  option.Set("id", SetupPlacementId(placement));
  option.Set("label", label);
  option.Set("description", description);
  option.Set("available", available);
  option.Set("unavailable_reason",
             reason ? base::Value(*reason) : base::Value());
  option.Set("recommended", recommended);
  return option;
}

}  // namespace

std::string_view SetupPlacementId(SetupPlacement placement) {
  for (const auto& [known, id] : kPlacementIds) {
    if (known == placement) {
      return id;
    }
  }
  return "managed_container";
}

std::optional<SetupPlacement> SetupPlacementFromId(std::string_view id) {
  for (const auto& [placement, known] : kPlacementIds) {
    if (known == id) {
      return placement;
    }
  }
  return std::nullopt;
}

std::optional<SetupSelection> ParseApplySetupArgs(const base::Value* args) {
  if (!args || !args->is_dict() || !OnlyKeys(args->GetDict(), {"selection"})) {
    return std::nullopt;
  }
  return ParseSelection(args->GetDict().Find("selection"));
}

std::optional<ApproveSetupArgs> ParseApproveSetupArgs(const base::Value* args) {
  if (!args || !args->is_dict() ||
      !OnlyKeys(args->GetDict(), {"selection", "replaceExistingContainer"})) {
    return std::nullopt;
  }
  const base::DictValue& dict = args->GetDict();
  std::optional<SetupSelection> selection =
      ParseSelection(dict.Find("selection"));
  ApproveSetupArgs parsed;
  if (!selection || !ReadOptionalBool(dict, "replaceExistingContainer",
                                      &parsed.replace_existing_container)) {
    return std::nullopt;
  }
  parsed.selection = std::move(*selection);
  return parsed;
}

std::optional<FinishSetupArgs> ParseFinishSetupArgs(const base::Value* args) {
  FinishSetupArgs parsed;
  if (!args || args->is_none()) {
    return parsed;
  }
  if (!args->is_dict()) {
    return std::nullopt;
  }
  const base::DictValue& dict = args->GetDict();
  if (!OnlyKeys(dict, {"capabilitiesCompleted", "continueWithAssistant"}) ||
      !ReadOptionalBool(dict, "capabilitiesCompleted",
                        &parsed.capabilities_completed) ||
      !ReadOptionalBool(dict, "continueWithAssistant",
                        &parsed.continue_with_assistant)) {
    return std::nullopt;
  }
  return parsed;
}

SetupPlacement CurrentSetupPlacement(const RuntimeConfig& config,
                                     bool installed_by_desktop) {
  if (IsRemoteEngine(config)) {
    return SetupPlacement::kRemote;
  }
  if (installed_by_desktop) {
    return SetupPlacement::kNativeInstall;
  }
  return config.manage_runtime_stack ? SetupPlacement::kManagedContainer
                                     : SetupPlacement::kExistingLocal;
}

base::expected<RuntimeConfig, std::string> ConfiguredForSelection(
    const RuntimeConfig& current,
    const SetupSelection& selection) {
  RuntimeConfig config = current;
  if (std::optional<std::string> root = TrimmedNonEmpty(selection.data_root)) {
    config.runtime_root = std::move(*root);
  }
  // The LAN opt-in belongs to the managed container only; any other
  // placement turns it off, so a later managed container starts on
  // loopback.
  config.expose_lan =
      selection.placement == SetupPlacement::kManagedContainer &&
      selection.expose_lan;
  switch (selection.placement) {
    case SetupPlacement::kManagedContainer:
      config.manage_runtime_stack = true;
      config.engine_base_url.clear();
      break;
    case SetupPlacement::kNativeInstall:
      config.manage_runtime_stack = false;
      config.engine_base_url.clear();
      break;
    case SetupPlacement::kExistingLocal:
      config.manage_runtime_stack = false;
      config.engine_base_url =
          TrimmedNonEmpty(selection.engine_url).value_or(std::string());
      if (IsRemoteEngine(config)) {
        return base::unexpected(
            "An existing local backend must use a loopback URL");
      }
      break;
    case SetupPlacement::kRemote: {
      std::optional<std::string> url = TrimmedNonEmpty(selection.engine_url);
      if (!url) {
        return base::unexpected("Enter the remote backend HTTPS URL");
      }
      config.manage_runtime_stack = false;
      config.engine_base_url = std::move(*url);
      if (!IsRemoteEngine(config)) {
        return base::unexpected("A remote backend must use a non-loopback URL");
      }
      break;
    }
  }
  // normalize_config trims the data folder; validate_runtime_root wants it
  // absolute (config.rs:520-528,732-746).
  config.runtime_root = std::string(
      base::TrimWhitespaceASCII(config.runtime_root, base::TRIM_ALL));
  if (!config.runtime_root.empty() &&
      !base::FilePath(config.runtime_root).IsAbsolute()) {
    return base::unexpected("Magician data folder must be an absolute path");
  }
  if (std::optional<std::string> error = EngineBaseUrlError(config)) {
    return base::unexpected(std::move(*error));
  }
  return config;
}

bool ManagedContainerConfigurationChanged(const RuntimeConfig& current,
                                          bool installed_by_desktop,
                                          const RuntimeConfig& next) {
  return CurrentSetupPlacement(current, installed_by_desktop) !=
             SetupPlacement::kManagedContainer ||
         current.runtime_root != next.runtime_root ||
         current.expose_lan != next.expose_lan;
}

std::vector<settings::SettingsFieldEdit> SetupConfigEdits(
    const RuntimeConfig& next) {
  std::vector<settings::SettingsFieldEdit> edits;
  settings::SettingsFieldEdit root{"general", "runtime_root", false,
                                   std::string()};
  if (next.runtime_root.empty()) {
    root.remove = true;
  } else {
    root.toml_value = settings::TomlBasicString(next.runtime_root);
  }
  edits.push_back(std::move(root));
  edits.push_back(
      {"general", "manage_runtime_stack", false,
       next.manage_runtime_stack ? std::string("true") : std::string("false")});
  settings::SettingsFieldEdit url{"network", "engine_base_url", false,
                                  std::string()};
  if (next.engine_base_url.empty()) {
    url.remove = true;
  } else {
    url.toml_value = settings::TomlBasicString(next.engine_base_url);
  }
  edits.push_back(std::move(url));
  edits.push_back({"network", "expose_lan", !next.expose_lan,
                   next.expose_lan ? std::string("true") : std::string()});
  return edits;
}

std::string LanOwnerReadPayload(const RuntimeConfig& config) {
  const GURL engine(EngineBaseUrl(config));
  base::DictValue payload;
  payload.Set("op", "fetch");
  payload.Set("method", "GET");
  payload.Set("url",
              base::StrCat({EngineBaseUrl(config), kServerSettingsPath}));
  payload.Set("origin", url::Origin::Create(engine).Serialize());
  payload.Set("read_session", true);
  return base::WriteJson(payload).value_or(std::string());
}

bool LanOwnerReadSucceeded(const std::optional<std::string>& reply) {
  if (!reply) {
    return false;
  }
  const std::optional<base::DictValue> answer =
      base::JSONReader::ReadDict(*reply, base::JSON_PARSE_RFC);
  if (!answer || !answer->FindBool("ok").value_or(false)) {
    return false;
  }
  const std::optional<int> status = answer->FindInt("status");
  if (!status || *status < 200 || *status >= 300) {
    return false;
  }
  // The body as text; the broker base64-encodes only a body that is not
  // UTF-8, which a JSON settings body never is.
  const std::string* body = answer->FindString("body");
  if (!body || answer->Find("body_encoding")) {
    return false;
  }
  const std::optional<base::DictValue> settings =
      base::JSONReader::ReadDict(*body, base::JSON_PARSE_RFC);
  return settings && settings->FindDict("device_reach");
}

std::optional<std::string> LanOwnerRefusal(const RuntimeConfig& config,
                                           const CredentialBroker& broker,
                                           std::string_view refusal_text) {
  if (broker &&
      LanOwnerReadSucceeded(broker.Run(LanOwnerReadPayload(config)))) {
    return std::nullopt;
  }
  return std::string(refusal_text);
}

bool SameServerIdentity(const RuntimeConfig& current,
                        const RuntimeConfig& next,
                        DataFolderOf data_folder) {
  return data_folder(current).StripTrailingSeparators() ==
         data_folder(next).StripTrailingSeparators();
}

std::optional<std::string> LanIdentityRefusal(const RuntimeConfig& current,
                                              const RuntimeConfig& next,
                                              DataFolderOf data_folder) {
  if (!next.expose_lan || SameServerIdentity(current, next, data_folder)) {
    return std::nullopt;
  }
  return std::string(kLanNewDataFolderText);
}

GURL SetupHandoffUrl(const RuntimeConfig& config) {
  return GURL(base::StrCat({EngineBaseUrl(config), "/setup"}));
}

std::optional<std::string> LanConsentLine(const RuntimeConfig& current,
                                          const RuntimeConfig& next) {
  if (current.expose_lan == next.expose_lan) {
    return std::nullopt;
  }
  if (next.expose_lan) {
    return base::StrCat(
        {"Magician will be reachable from other devices on "
         "your network on port ",
         base::NumberToString(next.magician_port), "."});
  }
  return std::string("Magician will be reachable from this Mac only.");
}

base::FilePath RuntimeRootDir(
    base::FunctionRef<std::optional<std::string>(std::string_view)> get_env,
    const RuntimeConfig& config,
    const base::FilePath& home,
    const base::FilePath& support_dir) {
  for (std::string_view key : {"MAGICIAN_ROOT_DIR", "MAGICIAN_STORAGE_PATH"}) {
    if (std::optional<std::string> root = TrimmedNonEmpty(get_env(key))) {
      return base::FilePath(*root);
    }
  }
  if (!config.runtime_root.empty()) {
    return base::FilePath(config.runtime_root);
  }
  if (!home.empty()) {
    return home.Append("MagicianNotes");
  }
  return support_dir;
}

base::FilePath NativeRuntimeRoot(const RuntimeConfig& config,
                                 const base::FilePath& runtime_root_dir) {
  return config.runtime_root.empty() ? runtime_root_dir
                                     : base::FilePath(config.runtime_root);
}

base::DictValue SetupOptionsValue(const RuntimeConfig& config,
                                  bool installed_by_desktop,
                                  const base::FilePath& data_root,
                                  const NativeOption& native) {
  base::ListValue placements;
  placements.Append(PlacementOption(
      SetupPlacement::kNativeInstall, "Install native services here",
      "Install the Magician backend, Magicutor, and supervisor as services. A "
      "source checkout builds and verifies a local package; other "
      "installations use a bundled package.",
      native.available, native.reason, native.available));
  placements.Append(PlacementOption(
      SetupPlacement::kManagedContainer, "Install and manage a local container",
      "Run the Linux backend image and keep its data and credentials on this "
      "computer. macOS can set up its runtime; Linux and Windows require "
      "Docker to be running first.",
      // Available since P2-02 slice 4b; recommended when the native
      // install is not (setup.rs:101-108).
      true, std::nullopt, !native.available));
  placements.Append(PlacementOption(
      SetupPlacement::kExistingLocal, "Connect to a local container",
      "Connect to a Linux backend container already listening on this "
      "computer. Desktop supplies host tools but does not own the container "
      "lifecycle.",
      true, std::nullopt, false));
  placements.Append(PlacementOption(
      SetupPlacement::kRemote, "Connect to a remote container",
      "Keep data and backend services on a server while this desktop "
      "supplies local CUA, browser, and platform capabilities through "
      "Desktop Edge.",
      true, std::nullopt, false));

  base::DictValue options;
  options.Set("platform", "macos");
  options.Set("current_placement", SetupPlacementId(CurrentSetupPlacement(
                                       config, installed_by_desktop)));
  options.Set("current_engine_url", EngineBaseUrl(config));
  // The saved LAN opt-in, so Run Magician on this Mac sends it back
  // unchanged unless the user changes it (P4-setup-split).
  options.Set("expose_lan", config.expose_lan);
  options.Set("magician_port", static_cast<int>(config.magician_port));
  options.Set("data_root", data_root.value());
  options.Set("placements", std::move(placements));
  return options;
}

base::DictValue SetupProgressValue(SetupStep step,
                                   double progress,
                                   std::string_view message) {
  base::DictValue value;
  value.Set("step", SetupStepName(step));
  value.Set("progress", progress);
  value.Set("message", message);
  return value;
}

base::DictValue SetupFailedValue(std::string_view error) {
  return SetupFailedValue(error, error);
}

base::DictValue SetupFailedValue(std::string_view error,
                                 std::string_view message) {
  base::DictValue value;
  value.Set("step", base::DictValue().Set("Failed", error));
  value.Set("progress", 0.0);
  value.Set("message", message);
  return value;
}

base::DictValue InstallPlanValue(const InstallPlan& plan) {
  base::ListValue prerequisites;
  for (const HostPrerequisitePlanItem& item : plan.host_prerequisites) {
    prerequisites.Append(base::DictValue()
                             .Set("id", item.id)
                             .Set("label", item.label)
                             .Set("installed", item.installed));
  }
  base::ListValue summary;
  for (const std::string& line : plan.summary) {
    summary.Append(line);
  }
  base::DictValue value;
  value.Set("needs_homebrew", plan.needs_homebrew);
  value.Set("runtime_name", plan.runtime_name);
  value.Set("needs_runtime_install", plan.needs_runtime_install);
  value.Set("host_prerequisites", std::move(prerequisites));
  value.Set("replaces_existing_container", plan.replaces_existing_container);
  value.Set("summary", std::move(summary));
  return value;
}

std::vector<std::string> ContainerConsentSummary(
    const std::vector<HostPrerequisitePlanItem>& prerequisites,
    std::string_view runtime_name,
    bool needs_runtime_install,
    bool needs_image_pull,
    bool replace_existing_container) {
  std::vector<std::string> summary;
  const bool needs_homebrew =
      std::ranges::any_of(prerequisites, [](const auto& item) {
        return item.id == kHomebrewId && !item.installed;
      });
  if (needs_homebrew) {
    summary.emplace_back("Install Homebrew (macOS package manager)");
  }
  for (const HostPrerequisitePlanItem& item : prerequisites) {
    if (item.id != kHomebrewId && !item.installed) {
      summary.push_back(base::StrCat({"Install ", item.label, " on this Mac"}));
    }
  }
  if (needs_runtime_install) {
    summary.push_back(
        base::StrCat({"Set up the ", runtime_name, " container runtime"}));
  }
  if (needs_image_pull) {
    summary.emplace_back("Download the Magician backend container image");
  }
  if (replace_existing_container) {
    summary.emplace_back(
        "Recreate the existing backend container with the selected data "
        "folder and settings");
  }
  summary.emplace_back("Create local data directories");
  summary.emplace_back(
      "Create private, persistent container credential custody outside the "
      "data folder");
  summary.emplace_back("Start backend services");
  return summary;
}

std::vector<std::string> NativeConsentSummary(
    std::string_view version,
    std::string_view source_display,
    bool from_checkout,
    const std::vector<HostPrerequisitePlanItem>& prerequisites,
    bool replacing,
    const base::FilePath& runtime_root) {
  std::vector<std::string> summary;
  summary.push_back(base::StrCat(
      {"Install native Magician backend ", version, " from ", source_display}));
  if (from_checkout) {
    summary.emplace_back(
        "Install source prerequisites and shared skill/bot software, then "
        "build once in debug mode");
    summary.emplace_back(
        "Verify and install the locally built package; leave existing "
        "runtime data unchanged");
  }
  for (const HostPrerequisitePlanItem& item : prerequisites) {
    if (!item.installed) {
      summary.push_back(base::StrCat({"Install ", item.label, " on this Mac"}));
    }
  }
  if (replacing) {
    summary.emplace_back(
        "Replace the existing native backend only after the package "
        "verifies");
  }
  summary.push_back(base::StrCat(
      {"Keep notes, chats, tasks, and settings in ", runtime_root.value()}));
  summary.emplace_back(
      "Register the backend with this operating system so it starts without "
      "a terminal");
  summary.emplace_back(
      "Start the Magician backend and Magicutor, then verify their health");
  return summary;
}

base::DictValue SetupStartValue(std::string_view next_action,
                                const InstallPlan* plan,
                                bool replace_existing_container,
                                std::string_view message) {
  base::DictValue value;
  value.Set("next_action", next_action);
  value.Set("install_plan",
            plan ? base::Value(InstallPlanValue(*plan)) : base::Value());
  value.Set("replace_existing_container", replace_existing_container);
  value.Set("message", message);
  return value;
}

bool IsCloudflareAccessLocation(int status,
                                std::optional<std::string_view> location) {
  if (status < 300 || status >= 400 || !location) {
    return false;
  }
  const GURL url(*location);
  if (!url.is_valid() || !url.SchemeIs(url::kHttpsScheme)) {
    return false;
  }
  const std::string host = base::ToLowerASCII(url.host());
  return host == "cloudflareaccess.com" ||
         host.ends_with(".cloudflareaccess.com");
}

}  // namespace magican::runtime
