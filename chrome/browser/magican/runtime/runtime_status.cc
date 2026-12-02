// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/runtime_status.h"

#include <array>
#include <cmath>
#include <limits>
#include <string_view>

#include "base/check.h"
#include "base/json/json_reader.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "url/url_constants.h"

namespace magican::runtime {
namespace {

using settings::ReadSettingsValue;
using settings::SettingsValue;

bool ReadString(std::string_view toml,
                std::string_view section,
                std::string_view key,
                std::string* out) {
  const std::optional<SettingsValue> value =
      ReadSettingsValue(toml, section, key);
  if (!value) {
    return true;
  }
  if (!value->is_string) {
    return false;
  }
  *out = value->text;
  return true;
}

bool ReadBool(std::string_view toml,
              std::string_view section,
              std::string_view key,
              bool* out) {
  const std::optional<SettingsValue> value =
      ReadSettingsValue(toml, section, key);
  if (!value) {
    return true;
  }
  if (value->is_string || (value->text != "true" && value->text != "false")) {
    return false;
  }
  *out = value->text == "true";
  return true;
}

bool ReadPort(std::string_view toml,
              std::string_view section,
              std::string_view key,
              uint16_t* out) {
  const std::optional<SettingsValue> value =
      ReadSettingsValue(toml, section, key);
  if (!value) {
    return true;
  }
  unsigned port = 0;
  if (value->is_string || !base::StringToUint(value->text, &port) ||
      port > std::numeric_limits<uint16_t>::max()) {
    return false;
  }
  *out = static_cast<uint16_t>(port);
  return true;
}

bool ReadU32(std::string_view toml,
             std::string_view section,
             std::string_view key,
             uint32_t* out) {
  const std::optional<SettingsValue> value =
      ReadSettingsValue(toml, section, key);
  if (!value) {
    return true;
  }
  unsigned number = 0;
  if (value->is_string || !base::StringToUint(value->text, &number)) {
    return false;
  }
  *out = number;
  return true;
}

// serde reads an f64 from a TOML integer or float. A non-finite or negative
// value, or TOML's inf, nan and underscores, gives every default here.
bool ReadCpu(std::string_view toml,
             std::string_view section,
             std::string_view key,
             double* out) {
  const std::optional<SettingsValue> value =
      ReadSettingsValue(toml, section, key);
  if (!value) {
    return true;
  }
  double number = 0;
  if (value->is_string || value->text.empty() ||
      !(base::IsAsciiDigit(value->text.front()) ||
        value->text.front() == '+') ||
      !base::StringToDouble(value->text, &number) || !std::isfinite(number) ||
      number < 0) {
    return false;
  }
  *out = number;
  return true;
}

}  // namespace

std::optional<std::string> EngineBaseUrlError(const RuntimeConfig& config) {
  if (config.engine_base_url.empty()) {
    return std::nullopt;
  }
  const GURL origin(config.engine_base_url);
  if (!origin.is_valid()) {
    return "Magician engine URL must be a valid HTTP(S) origin";
  }
  if (!origin.SchemeIsHTTPOrHTTPS() || !origin.has_host() ||
      origin.has_username() || origin.has_password() ||
      (!origin.path().empty() && origin.path() != "/") || origin.has_query() ||
      origin.has_ref()) {
    return "Magician engine URL must contain only an HTTP(S) scheme, host, "
           "and optional port";
  }
  if (IsRemoteEngine(config) && !origin.SchemeIs(url::kHttpsScheme)) {
    return "Remote Magician engines require HTTPS";
  }
  return std::nullopt;
}

RuntimeConfig::RuntimeConfig() = default;
RuntimeConfig::RuntimeConfig(const RuntimeConfig&) = default;
RuntimeConfig::RuntimeConfig(RuntimeConfig&&) = default;
RuntimeConfig& RuntimeConfig::operator=(const RuntimeConfig&) = default;
RuntimeConfig& RuntimeConfig::operator=(RuntimeConfig&&) = default;
RuntimeConfig::~RuntimeConfig() = default;

RuntimeConfig ParseRuntimeConfig(std::string_view toml) {
  return ParseRuntimeConfigStrictly(toml).value_or(RuntimeConfig());
}

std::optional<RuntimeConfig> ParseRuntimeConfigStrictly(std::string_view toml) {
  // ReadSettingsValue answers "absent" for every field of a document the
  // settings store does not load; SettingsForCaller refuses it, on the
  // same checks.
  if (!settings::SettingsForCaller(toml).has_value()) {
    return std::nullopt;
  }
  RuntimeConfig parsed;
  std::string engine_base_url;
  std::string runtime_root;
  if (!ReadString(toml, "general", "container_image",
                  &parsed.container_image) ||
      !ReadBool(toml, "general", "manage_runtime_stack",
                &parsed.manage_runtime_stack) ||
      !ReadPort(toml, "network", "magician_port", &parsed.magician_port) ||
      !ReadPort(toml, "network", "magicutor_port", &parsed.magicutor_port) ||
      !ReadString(toml, "network", "engine_base_url", &engine_base_url) ||
      !ReadBool(toml, "network", "expose_lan", &parsed.expose_lan) ||
      !ReadString(toml, "general", "runtime_root", &runtime_root) ||
      !ReadString(toml, "general", "container_name", &parsed.container_name) ||
      !ReadBool(toml, "host_gateway", "enabled",
                &parsed.host_gateway_enabled) ||
      !ReadCpu(toml, "container", "cpu_cores", &parsed.cpu_cores) ||
      !ReadU32(toml, "container", "memory_gb", &parsed.memory_gb)) {
    return std::nullopt;
  }
  // Tauri refuses a relative data folder and falls back to every default
  // (config.rs:732-746, :1051).
  const std::string_view root =
      base::TrimWhitespaceASCII(runtime_root, base::TRIM_ALL);
  if (!root.empty() && !root.starts_with('/')) {
    return std::nullopt;
  }
  parsed.runtime_root = std::string(root);
  parsed.engine_base_url =
      std::string(base::TrimWhitespaceASCII(engine_base_url, base::TRIM_ALL));
  if (EngineBaseUrlError(parsed)) {
    return std::nullopt;
  }
  return parsed;
}

std::string EngineBaseUrl(const RuntimeConfig& config) {
  if (config.engine_base_url.empty()) {
    return base::StrCat(
        {"http://127.0.0.1:", base::NumberToString(config.magician_port)});
  }
  std::string_view origin = config.engine_base_url;
  while (origin.ends_with('/')) {
    origin.remove_suffix(1);
  }
  return std::string(origin);
}

bool IsRemoteEngine(const RuntimeConfig& config) {
  const GURL origin(EngineBaseUrl(config));
  if (!origin.is_valid()) {
    return true;
  }
  // GURL keeps the brackets on an IPv6 host, as the url crate's host_str()
  // does, so `[::1]` is remote in both. Ported as is.
  const std::string_view host = origin.host();
  return host != "127.0.0.1" && host != "localhost" && host != "::1";
}

std::optional<bool> ManageRuntimeFromEnv(
    const std::optional<std::string>& value) {
  if (!value) {
    return std::nullopt;
  }
  const std::string word =
      base::ToLowerASCII(base::TrimWhitespaceASCII(*value, base::TRIM_ALL));
  return word != "0" && word != "false" && word != "no" && word != "off";
}

bool RuntimeStackManaged(const RuntimeConfig& config,
                         std::optional<bool> env_manage) {
  return env_manage.value_or(config.manage_runtime_stack) &&
         !IsRemoteEngine(config);
}

bool ManifestNamesNativeRuntime(std::string_view json) {
  const std::optional<base::DictValue> manifest =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!manifest) {
    return false;
  }
  // Every field serde requires, with its type, and the defaulted fields'
  // types when present. A mismatch fails read_manifest() as a whole.
  const std::string* runtime = manifest->FindString("runtime");
  const base::DictValue* installed = manifest->FindDict("installed_by_us");
  const base::DictValue* pre_existing = manifest->FindDict("pre_existing");
  const base::ListValue* data_dirs = manifest->FindList("data_dirs");
  if (!manifest->FindString("installed_at") ||
      !manifest->FindString("platform") || !runtime || !installed ||
      !pre_existing || !data_dirs) {
    return false;
  }
  for (const base::Value& dir : *data_dirs) {
    if (!dir.is_string()) {
      return false;
    }
  }
  constexpr std::array<std::string_view, 2> kInstalledBools = {"homebrew",
                                                               "launch_agent"};
  constexpr std::array<std::string_view, 6> kInstalledStrings = {
      "container_runtime", "container_image", "container_name",
      "native_prefix",     "native_service",  "native_package_version"};
  constexpr std::array<std::string_view, 4> kPreExistingBools = {
      "homebrew", "container_runtime", "native_backend", "native_service"};
  for (std::string_view key : kInstalledBools) {
    const base::Value* value = installed->Find(key);
    if (value && !value->is_bool()) {
      return false;
    }
  }
  for (std::string_view key : kInstalledStrings) {
    const base::Value* value = installed->Find(key);
    if (value && !value->is_string()) {
      return false;
    }
  }
  for (std::string_view key : kPreExistingBools) {
    const base::Value* value = pre_existing->Find(key);
    if (value && !value->is_bool()) {
      return false;
    }
  }
  return *runtime == kNativeRuntimeName;
}

Placement ChoosePlacement(bool installed_by_desktop,
                          const RuntimeConfig& config,
                          std::optional<bool> env_manage) {
  if (installed_by_desktop && !IsRemoteEngine(config)) {
    return Placement::kNative;
  }
  if (!RuntimeStackManaged(config, env_manage)) {
    return Placement::kExternal;
  }
  return Placement::kContainer;
}

GURL MagicianHealthUrl(const RuntimeConfig& config) {
  return GURL(base::StrCat({EngineBaseUrl(config), "/health"}));
}

GURL MagicutorHealthUrl(const RuntimeConfig& config) {
  return GURL(base::StrCat(
      {"http://127.0.0.1:", base::NumberToString(config.magicutor_port),
       "/health"}));
}

bool IsHealthyResponse(int http_status,
                       const std::optional<std::string>& body) {
  if (http_status < 200 || http_status > 299) {
    return false;
  }
  // A 2xx whose body could not be read is healthy, as Tauri's
  // check_service_health (health.rs:213). One over our size cap never
  // reaches here: the caller treats it as unhealthy (self r2 m1).
  if (!body) {
    return true;
  }
  const std::optional<base::Value> json =
      base::JSONReader::Read(*body, base::JSON_PARSE_RFC);
  if (!json || !json->is_dict()) {
    return true;
  }
  const base::Value* status = json->GetDict().Find("status");
  if (!status) {
    return true;
  }
  if (!status->is_string()) {
    return true;
  }
  const std::string& word = status->GetString();
  return word == "ok" || word == "healthy" || word.empty();
}

base::DictValue StatusFor(Placement placement,
                          const RuntimeConfig& config,
                          bool magician_healthy,
                          bool magicutor_healthy) {
  CHECK(placement != Placement::kContainer);
  const bool native = placement == Placement::kNative;
  const bool running = magician_healthy;
  const char* health = "unreachable";
  if (magician_healthy && magicutor_healthy) {
    health = "healthy";
  } else if (magician_healthy || magicutor_healthy) {
    health = "partial";
  }
  const char* container_status =
      native ? (running ? "NativeRunning" : "NativeStopped")
             : (running ? "ExternallyManaged" : "ServicesUnreachable");
  return base::DictValue()
      .Set("container_running", running)
      .Set("container_status", container_status)
      .Set("runtime_name", native ? kNativeRuntimeName : "local services")
      .Set("image", config.container_image)
      .Set("health", health)
      .Set("needs_setup", false)
      .Set("runtime_managed", native)
      // The container placement's two fields, so every shape carries them
      // (self c1-2050 r1 nit): no managed container here is exposed.
      .Set("exposed_on_network", false)
      .Set("lan_shared", false)
      .Set("status_text", base::Value());
}

}  // namespace magican::runtime
