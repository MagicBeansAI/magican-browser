// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_DOCUMENT_H_

#include <stddef.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/types/expected.h"

namespace magican::settings {

// The on-disk toml and the JSON frame that carries it. A frame is one
// uint32 little-endian length plus that many payload bytes, and nothing
// after those bytes.
inline constexpr size_t kMaxSettingsDocumentBytes = 1024 * 1024;
inline constexpr size_t kMaxSettingsFrameBytes = 1024 * 1024;

enum class DocumentError {
  kMalformed,
  kTooLarge,
  kApiKeys,
  kPresenceHelper,
  kSpeechHelper,
  kIo,
};

const char* DocumentErrorText(DocumentError error);

// Side effects Tauri still applies. The browser reports them and does not
// register shortcuts or gestures itself. Its own keep-awake follows the file
// (power/power_holds.h), whoever writes it.
struct DocumentResult {
  std::string document;
  bool gesture = false;
  bool mic = false;
  bool shortcut = false;
  bool keep_awake = false;
};

// `current` is the file today (empty when there is no file). `proposed` is
// the caller's full document. Orb placement and `voice.voice_mode` are stored
// as proposed: the Settings command copies the live AppState values on before
// it dials, and orb drag and the media mirror send their own new values
// through this same store. Freezing the on-disk bytes would drop those.
// `[api_keys]` is kept from `current` when the caller omits it or repeats the
// same values, and rejected when the values change. A dotted `api_keys.*`
// key, an `[[api_keys]]` table, and a section whose name starts with
// `api_keys.` are rejected. A preamble inline table named general, voice,
// orb, or host_gateway is malformed: serde would load it as that table.
// A non-empty `macos_presence_host_bin` is rejected. A non-empty
// `macos_speech_helper_bin` must equal `installed_speech_helper` exactly;
// an empty installed path rejects every non-empty speech path.
base::expected<DocumentResult, DocumentError> ApplySetSettings(
    std::string_view current,
    std::string_view proposed,
    const base::FilePath& installed_speech_helper);

// `proposed` with `network.expose_lan` as it is in `current`: added,
// replaced or removed to match, everything else byte for byte. The LAN
// opt-in belongs to the browser's "Run Magician on this Mac", which changes
// it only with the user's consent and its gate (P4-setup-split; C2 swap r1
// I-3), so a settings "set" from the socket or a Settings page never
// switches it, whatever the document says. One exception, toward off: a
// set that changes general.runtime_root (the data folder, which holds the
// server's identities) while sharing is on turns sharing off, as the next
// server is a new, ownerless one (C1, 3 Dec, C2 re-check N-1). kMalformed
// when either document does not parse or the field cannot be edited in
// place.
base::expected<std::string, DocumentError> KeepRunSetupOwnedFields(
    std::string_view current,
    std::string_view proposed);

// The document a caller may see. The whole `[api_keys]` section is removed.
base::expected<std::string, DocumentError> SettingsForCaller(
    std::string_view on_disk);

// One field of the on-disk document, read for the runtime lifecycle. A
// string is decoded. Any other value is its raw TOML text. nullopt when the
// field is absent, the document is malformed or over the cap, or `section` is
// `api_keys`: no key value leaves this store.
struct SettingsValue {
  bool is_string = false;
  std::string text;
};

std::optional<SettingsValue> ReadSettingsValue(std::string_view on_disk,
                                               std::string_view section,
                                               std::string_view key);

// `value` as a quoted TOML basic string, with `"`, `\` and control
// characters escaped.
std::string TomlBasicString(std::string_view value);

// One field the runtime lifecycle's setup sets or removes (P2-02 slice 3).
// `toml_value` is TOML text, such as TomlBasicString(...) or `true`, and is
// ignored when `remove` is set.
struct SettingsFieldEdit {
  std::string_view section;
  std::string_view key;
  bool remove = false;
  std::string toml_value;
};

// `document` with each edit applied in order, everything else byte for byte.
// A present field has its value replaced, or its line removed. An absent
// field is added at the end of its `[section]`, or in a new section at the
// end. `section` must not be `api_keys` and `key` must be one bare key.
// kMalformed when the document does not parse, when a field shares its
// line or spans lines, or when the preamble has a value named like the
// section (an inline table that cannot be edited in place).
base::expected<std::string, DocumentError> EditSettingsFields(
    std::string_view document,
    base::span<const SettingsFieldEdit> edits);

// The decoded general.runtime_root string, or empty for an absent value or
// malformed settings. Callers validate the resulting filesystem path.
std::string ReadRuntimeRoot(std::string_view on_disk);

// Reads only the configured engine URL. Callers validate its scheme and origin.
std::string ReadEngineBaseUrl(std::string_view on_disk);

// Read the effective engine URL for trusted Settings. Missing configuration
// uses the local daemon default. A malformed configured value is refused.
std::optional<std::string> ReadSettingsEngineUrl(std::string_view on_disk);

// Effective fields the host routes read. An empty document or missing field
// uses the Desktop defaults. A document that cannot be loaded uses the full
// defaults. An empty engine origin uses http://127.0.0.1:{magician_port}.
// This omits api_keys.
struct RouteSettings {
  bool gateway_enabled = true;
  std::string bind_host = "127.0.0.1";
  int gateway_port = 3017;
  std::string runtime_url = "http://127.0.0.1:3017";
  // Blank and default-valued settings follow the local listener.
  bool runtime_url_uses_local_address = true;
  std::string local_url = "http://127.0.0.1:3017";
  // Retained for compatibility with older settings files. The browser's
  // effective UI origin is resolved from its build and preview flag.
  std::string ui_url;
  int magician_port = 3002;
  int magicutor_port = 3003;
  std::string engine_base_url;
};

RouteSettings ReadRouteSettings(std::string_view on_disk);

struct VoiceSettings {
  std::string engine_origin;
  std::string thread = "desktop-general";
  std::string realtime_profile = "voice_realtime_openai_backend";
  std::string ptt_mode = "recording";
  std::string orb_mode = "hands_free";
  bool retain_audio = false;
  bool output_muted = false;
  bool orb_enabled = true;
  bool armed_on_battery = true;
  int orb_leash_minutes = 120;
  int orb_follow_up_seconds = 8;

  bool operator==(const VoiceSettings&) const = default;
};

std::optional<VoiceSettings> ReadVoiceSettings(std::string_view on_disk);

// What an ordinary helper launch arms from a saved magician.toml. An empty
// duty keeps the speech-only worker. Desktop's defaults apply only when the
// document has a section or a field: hold Left Option, recording mode
// (`note`), and wake off. A missing or empty document stays speech-only.
// Wake uses the helper's wake duty, which also accepts the Option hold.
// The helper accepts one duty, so a saved wake does not also record a note.
// Inline general, voice, and orb tables and dotted keys are the same fields
// as section tables. `armed_on_battery` follows the file without changing
// the duty. Desktop's default is on.
struct VoiceArming {
  std::string duty;
  std::string wake_phrase;
  bool right_option = false;
  bool gesture = false;
  bool armed_on_battery = true;
  std::string orb_shortcut = "Alt+O";
  std::optional<std::string> composer_shortcut = "Alt+Space";
  /// The Voice note and live hold-to-talk chords (a decision of 14 Dec:
  /// the browser's own global accelerator listener registers them).
  /// Absent — the default — registers nothing.
  std::optional<std::string> voice_note_shortcut;
  std::optional<std::string> live_ptt_shortcut;

  bool operator==(const VoiceArming&) const = default;
};

// nullopt when the document is too large, malformed, or has a duplicated
// field, or when general, voice, or orb is an array table or a non-table
// preamble value. A readable document always returns an arming.
std::optional<VoiceArming> ReadVoiceArming(std::string_view on_disk);

std::optional<double> ReadOrbDockY(std::string_view on_disk);

struct OrbSettingsPatch {
  std::optional<bool> enabled;
  std::optional<bool> output_muted;
  std::optional<double> dock_y;
  bool reset_placement = false;
};

std::optional<std::string> ApplyOrbSettingsPatch(std::string_view on_disk,
                                                 const OrbSettingsPatch& patch);

struct AssistPolicy {
  bool enabled = true;
  std::vector<std::string> excluded_apps;
};

std::optional<AssistPolicy> ReadAssistPolicy(std::string_view on_disk);

// Chip flags and the engine port, from the same document as ReadAssistPolicy.
// A document that policy refuses is refused here too. A malformed chip flag
// refuses this read only, so a hotkey can still use the smaller policy.
struct AssistSurfaceConfig {
  bool enabled = true;
  bool show_on_selected_text = true;
  bool show_in_writable_fields = true;
  bool explicit_hotkey_only = false;
  std::string default_personality = "active";
  std::vector<std::string> excluded_apps;
  int magician_port = 3002;
};

std::optional<AssistSurfaceConfig> ReadAssistSurfaceConfig(
    std::string_view on_disk);

// Matches Desktop's default when the setting is absent.
std::optional<bool> ReadHostGatewayEnabled(std::string_view on_disk);

// An explicit choice only. An absent or invalid field must not change login
// registration adopted by the retirement flow.
std::optional<bool> ReadLaunchAtLogin(std::string_view on_disk);
struct UpdatePreferences {
  bool auto_check = true;
  bool auto_update_container = false;
};

std::optional<UpdatePreferences> ReadUpdatePreferences(
    std::string_view on_disk);

bool ShouldReconcileLaunchAtLogin(std::optional<bool> requested,
                                  std::optional<bool> applied,
                                  bool retirement_changed_login_item);

// general.prevent_sleep. Absent is true, Desktop's default (config.rs:715).
// nullopt for a document that cannot be loaded or a value that is not a
// TOML boolean.
std::optional<bool> ReadPreventSleep(std::string_view on_disk);

// The default is enabled. An invalid general table leaves the preference
// unresolved so a live notification presenter can stay hidden.
std::optional<bool> ReadNotificationsEnabled(std::string_view on_disk);

// Screen Ask, Region, Clip and Watch, in that order. An empty preference
// explicitly disables that chord.
using ScreenShortcuts = std::array<std::string, 4>;
std::optional<ScreenShortcuts> ReadScreenShortcuts(std::string_view on_disk);

enum class FrameStatus {
  kOk,
  kMalformed,
  kTooLarge,
  kTrailing,
};

struct SettingsFrame {
  FrameStatus status = FrameStatus::kMalformed;
  std::string_view payload;
};

// `bytes` is one connection's input, already read through EOF.
SettingsFrame ParseSettingsFrame(std::string_view bytes);

// Stable text for a frame that is not `kOk`. Empty for `kOk`.
const char* FrameStatusText(FrameStatus status);

// JSON in, JSON out. `write` is set only when `document` should replace the
// file. The JSON `document` field is the caller view (no `[api_keys]`), even
// when `document` itself still has that section for the file.
struct SettingsResponse {
  std::string json;
  bool write = false;
  std::string document;
};

SettingsResponse RespondToSettingsRequest(
    std::string_view current_on_disk,
    std::string_view request_json,
    const base::FilePath& installed_speech_helper);

}  // namespace magican::settings

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_DOCUMENT_H_
