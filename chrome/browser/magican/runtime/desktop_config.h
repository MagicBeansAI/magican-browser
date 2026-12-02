// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_DESKTOP_CONFIG_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_DESKTOP_CONFIG_H_

#include <stdint.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/values.h"

// The pure half of Tauri's restart_with_new_config (commands.rs:1142-1253),
// P2-02 slice 4: the page's MagicianDesktopConfig, checked field by field
// against its serde shape (config.rs:52-370), validated, and written as the
// magician.toml document G2's band-1 writer saves.
namespace magican::runtime {

// The serde type of one MagicianDesktopConfig field.
enum class ConfigFieldKind {
  kBool,
  kString,
  kOptionalString,
  kU16,
  kU32,
  kU64,
  kF64,
  kOptionalF64,
  kStringList,
};

struct ConfigFieldSpec {
  std::string_view section;
  std::string_view key;
  ConfigFieldKind kind;
};

// Every field the page may send, in struct order (config.rs:52-370).
// [api_keys] is not here: the page never has it, and the file's copy is
// kept (commands.rs:1161-1164). network.expose_lan is the browser's own
// (P4-setup-split): always kept from the file, so Settings' save neither
// drops nor changes the LAN opt-in, which only Run Magician on this Mac
// changes, with consent (C2 review C-1). Tauri's config.rs mirrors it with
// #[serde(default)].
inline constexpr std::array<ConfigFieldSpec, 63> kDesktopConfigFields = {{
    {"general", "launch_at_login", ConfigFieldKind::kBool},
    {"general", "notifications_enabled", ConfigFieldKind::kBool},
    {"general", "prevent_sleep", ConfigFieldKind::kBool},
    {"general", "container_image", ConfigFieldKind::kString},
    {"general", "container_name", ConfigFieldKind::kString},
    {"general", "manage_runtime_stack", ConfigFieldKind::kBool},
    {"general", "runtime_root", ConfigFieldKind::kOptionalString},
    {"general", "quick_overlay_shortcut", ConfigFieldKind::kString},
    {"general", "quick_overlay_gesture", ConfigFieldKind::kString},
    {"general", "screen_ask_shortcut", ConfigFieldKind::kString},
    {"general", "screen_clip_shortcut", ConfigFieldKind::kString},
    {"general", "screen_region_shortcut", ConfigFieldKind::kString},
    {"general", "screen_watch_shortcut", ConfigFieldKind::kString},
    {"general", "hud_prewarm", ConfigFieldKind::kBool},
    {"contextual_assist", "enabled", ConfigFieldKind::kBool},
    {"contextual_assist", "show_on_selected_text", ConfigFieldKind::kBool},
    {"contextual_assist", "show_in_writable_fields", ConfigFieldKind::kBool},
    {"contextual_assist", "explicit_hotkey_only", ConfigFieldKind::kBool},
    {"contextual_assist", "default_personality", ConfigFieldKind::kString},
    {"contextual_assist", "excluded_apps", ConfigFieldKind::kStringList},
    {"container", "cpu_cores", ConfigFieldKind::kF64},
    {"container", "memory_gb", ConfigFieldKind::kU32},
    {"network", "magician_port", ConfigFieldKind::kU16},
    {"network", "magicutor_port", ConfigFieldKind::kU16},
    {"network", "engine_base_url", ConfigFieldKind::kOptionalString},
    {"network", "expose_lan", ConfigFieldKind::kBool},
    {"host_gateway", "enabled", ConfigFieldKind::kBool},
    {"host_gateway", "bind_host", ConfigFieldKind::kString},
    {"host_gateway", "port", ConfigFieldKind::kU16},
    {"host_gateway", "runtime_url", ConfigFieldKind::kString},
    {"host_gateway", "local_url", ConfigFieldKind::kString},
    {"host_gateway", "ui_url", ConfigFieldKind::kString},
    {"host_gateway", "macos_presence_host_enabled", ConfigFieldKind::kBool},
    {"host_gateway", "mascot_follows_draw", ConfigFieldKind::kBool},
    {"host_gateway", "macos_presence_host_user_disabled",
     ConfigFieldKind::kBool},
    {"host_gateway", "macos_presence_host_bin", ConfigFieldKind::kString},
    {"host_gateway", "macos_speech_helper_bin", ConfigFieldKind::kString},
    {"voice", "voice_note_shortcut", ConfigFieldKind::kString},
    {"voice", "voice_note_gesture", ConfigFieldKind::kString},
    {"voice", "live_ptt_shortcut", ConfigFieldKind::kString},
    {"voice", "default_thread_id", ConfigFieldKind::kString},
    {"voice", "default_thread_migrated", ConfigFieldKind::kBool},
    {"voice", "live_ptt_realtime_profile", ConfigFieldKind::kString},
    {"voice", "retain_voice_note_audio", ConfigFieldKind::kBool},
    {"voice", "output_muted", ConfigFieldKind::kBool},
    {"voice", "voice_mode", ConfigFieldKind::kString},
    {"orb", "enabled", ConfigFieldKind::kBool},
    {"orb", "wake_enabled", ConfigFieldKind::kBool},
    {"orb", "voice_mode", ConfigFieldKind::kString},
    {"orb", "voice_mode_seeded", ConfigFieldKind::kBool},
    {"orb", "hotkey", ConfigFieldKind::kString},
    {"orb", "leash_minutes", ConfigFieldKind::kU64},
    {"orb", "follow_up_seconds", ConfigFieldKind::kU64},
    {"orb", "wake_phrases", ConfigFieldKind::kStringList},
    {"orb", "armed_on_battery", ConfigFieldKind::kBool},
    {"orb", "auto_expand_on_wake", ConfigFieldKind::kBool},
    {"orb", "resting_x", ConfigFieldKind::kOptionalF64},
    {"orb", "resting_y", ConfigFieldKind::kOptionalF64},
    {"orb", "expanded_x", ConfigFieldKind::kOptionalF64},
    {"orb", "expanded_y", ConfigFieldKind::kOptionalF64},
    {"orb", "dock_y", ConfigFieldKind::kOptionalF64},
    {"updates", "auto_check", ConfigFieldKind::kBool},
    {"updates", "auto_update_container", ConfigFieldKind::kBool},
}};

// The page's config, as TOML values.
struct DesktopConfig {
  DesktopConfig();
  DesktopConfig(const DesktopConfig&);
  DesktopConfig(DesktopConfig&&);
  DesktopConfig& operator=(const DesktopConfig&);
  DesktopConfig& operator=(DesktopConfig&&);
  ~DesktopConfig();

  // By kDesktopConfigFields index: the field's TOML text, or unset when the
  // page left it out (serde's default) or sent null for an Option.
  std::vector<std::optional<std::string>> toml;
  // Decoded for validation. runtime_root is trimmed and unset when empty,
  // as normalize_config does (config.rs:521-528).
  std::optional<std::string> runtime_root;
  std::optional<std::string> engine_base_url;
  std::optional<uint16_t> magician_port;
};

// restart_with_new_config's arguments: exactly {"config": {...}}, as
// Settings sends them (Settings.svelte:659). Each known field must have its
// serde type, or the whole call is refused, as serde refuses it; unknown
// sections and fields are dropped, as serde drops them; a section that is
// not an object is refused. `api_keys` is dropped.
std::optional<DesktopConfig> ParseRestartWithNewConfigArgs(
    const base::Value* args);

// validate_runtime_root and validate_engine_base_url (config.rs:732-746,
// 821-850), in Tauri's order: nullopt, or Tauri's error text. The shortcut,
// gesture and orb validators are band 5 and not ported.
std::optional<std::string> DesktopConfigError(const DesktopConfig& config);

// The magician.toml document to save. preserve_runtime_orb_placement and
// preserve_shared_voice_mode_mirror (commands.rs:942-966): orb.resting_x,
// resting_y, expanded_x, expanded_y, dock_y and voice.voice_mode come from
// `current_on_disk`, and are left out when it has none. So does
// network.expose_lan, whatever the page sent. Only sections with a field
// are written.
std::string DesktopConfigDocument(const DesktopConfig& config,
                                  std::string_view current_on_disk);

// Whether engine_base_url() differs between the two documents, as
// restart_with_new_config's engine_changed (commands.rs:1181).
bool EngineChangedBetween(std::string_view before, std::string_view after);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_DESKTOP_CONFIG_H_
