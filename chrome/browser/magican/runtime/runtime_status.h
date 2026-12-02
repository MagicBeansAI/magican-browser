// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_STATUS_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_STATUS_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/values.h"
#include "url/gurl.h"

namespace magican::runtime {

// The magician.toml fields the lifecycle reads, with Tauri's defaults
// (config.rs:206-295,377-468).
struct RuntimeConfig {
  RuntimeConfig();
  RuntimeConfig(const RuntimeConfig&);
  RuntimeConfig(RuntimeConfig&&);
  RuntimeConfig& operator=(const RuntimeConfig&);
  RuntimeConfig& operator=(RuntimeConfig&&);
  ~RuntimeConfig();

  std::string container_image = "ghcr.io/magicbeanbs100x/magician:latest";
  std::string container_name = "magician";
  bool manage_runtime_stack = true;
  uint16_t magician_port = 3002;
  uint16_t magicutor_port = 3003;
  // network.engine_base_url, trimmed. Empty derives the loopback origin.
  std::string engine_base_url;
  // network.expose_lan (P4-setup-split): the managed container publishes
  // Magician's port on every interface, so other devices on the network
  // reach it. Off by default (C1, 2 Dec 16:40: loopback by default, LAN an
  // explicit opt-in). Magicutor's port stays on loopback whatever it says
  // (ContainerPublishes). Only "Run Magician on this Mac" sets it, with
  // consent; Settings' save keeps the value on disk (desktop_config.h).
  bool expose_lan = false;
  // host_gateway.enabled: the container host relay runs only when true.
  bool host_gateway_enabled = true;
  // general.runtime_root, trimmed as normalize_config does (config.rs:520-
  // 528). Empty is None.
  std::string runtime_root;
  // container.cpu_cores and container.memory_gb (config.rs:266-274,457-462),
  // the managed container's --cpus and --memory (container/mod.rs:136-137).
  double cpu_cores = 2.0;
  uint32_t memory_gb = 4;
};

// Tauri falls back to every default when the file does not load
// (main.rs:290 `load_config().unwrap_or_default()`), including an engine
// origin that fails validate_engine_base_url (config.rs:821-850). So does
// this, for a field of the wrong type or out of range too.
RuntimeConfig ParseRuntimeConfig(std::string_view toml);

// ParseRuntimeConfig without the fallback (self c1-2050 r1 m5): nullopt
// when the document does not load (malformed, over the cap, a duplicate
// field, an [api_keys] shape the settings store refuses) or when a field
// would make ParseRuntimeConfig fall back to every default. An empty
// document, which a missing file reads as, is every default.
// ParseRuntimeConfig(toml) is ParseRuntimeConfigStrictly(toml) or the
// defaults.
std::optional<RuntimeConfig> ParseRuntimeConfigStrictly(std::string_view toml);

// engine_base_url() (config.rs:762-770): the trimmed override without
// trailing slashes, else http://127.0.0.1:<magician_port>.
std::string EngineBaseUrl(const RuntimeConfig& config);

// is_remote_engine() (config.rs:804-809): the host is not 127.0.0.1,
// localhost or ::1.
bool IsRemoteEngine(const RuntimeConfig& config);

// validate_engine_base_url (config.rs:821-850): nullopt when the override is
// empty or an HTTP(S) origin, HTTPS unless it is loopback; else Tauri's
// error text.
std::optional<std::string> EngineBaseUrlError(const RuntimeConfig& config);

// MAGICIAN_DESKTOP_MANAGE_RUNTIME (commands.rs:1700-1708): unset is
// nullopt; 0, false, no and off (trimmed, any case) are false; anything else
// is true.
std::optional<bool> ManageRuntimeFromEnv(
    const std::optional<std::string>& value);

// runtime_stack_managed() (commands.rs:1694-1698, config.rs:814-816).
bool RuntimeStackManaged(const RuntimeConfig& config,
                         std::optional<bool> env_manage);

// read_manifest() deserializes as InstallManifest (manifest.rs:5-47,148-165)
// and installed_by_desktop() needs runtime == "Native services"
// (native_runtime.rs:229-230).
bool ManifestNamesNativeRuntime(std::string_view json);

// Where get_status (commands.rs:192-252) and the start, stop and restart
// commands (:1712-1869) send the request.
enum class Placement { kNative, kExternal, kContainer };
Placement ChoosePlacement(bool installed_by_desktop,
                          const RuntimeConfig& config,
                          std::optional<bool> env_manage);

// engine_url("/health") and the magicutor loopback health URL
// (health.rs:183-184).
GURL MagicianHealthUrl(const RuntimeConfig& config);
GURL MagicutorHealthUrl(const RuntimeConfig& config);

// check_service_health (health.rs:199-227) reduced to "Healthy". `http_status`
// is zero when no response head arrived. A 2xx whose body is missing or not
// JSON is healthy; a JSON `status` must be "ok", "healthy" or empty.
bool IsHealthyResponse(int http_status, const std::optional<std::string>& body);

// StatusResponse (commands.rs:25-36) for the native (:280-290) and external
// (:254-278) placements. Only "Healthy" matters to those mappings. Like
// the container placement's (ContainerStatusFor) it also carries
// "exposed_on_network" and "lan_shared", always false here, and
// "status_text", always null: the browser binds no native or external
// service, whose own config decides where it listens.
base::DictValue StatusFor(Placement placement,
                          const RuntimeConfig& config,
                          bool magician_healthy,
                          bool magicutor_healthy);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_STATUS_H_
