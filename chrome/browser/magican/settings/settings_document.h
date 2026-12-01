// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_DOCUMENT_H_

#include <stddef.h>

#include <optional>
#include <string>
#include <string_view>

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
// register shortcuts, gestures, or keep-awake itself.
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
