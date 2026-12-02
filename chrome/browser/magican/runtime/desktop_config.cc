// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/desktop_config.h"

#include <cmath>
#include <limits>
#include <utility>

#include "base/files/file_path.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/settings/settings_document.h"

namespace magican::runtime {
namespace {

// Integers past this lose precision in a double, which is how the page's
// larger numbers arrive.
constexpr uint64_t kMaxExactInteger = uint64_t{1} << 53;

constexpr size_t FieldIndex(std::string_view section, std::string_view key) {
  for (size_t i = 0; i < kDesktopConfigFields.size(); ++i) {
    if (kDesktopConfigFields[i].section == section &&
        kDesktopConfigFields[i].key == key) {
      return i;
    }
  }
  return kDesktopConfigFields.size();
}

constexpr size_t kRuntimeRootIndex = FieldIndex("general", "runtime_root");
static_assert(kRuntimeRootIndex < kDesktopConfigFields.size());

// A non-negative whole number no larger than `max`, whether V8 sent it as
// an int or a double.
std::optional<uint64_t> WholeNumber(const base::Value& value, uint64_t max) {
  if (value.is_int()) {
    const int number = value.GetInt();
    if (number < 0 || static_cast<uint64_t>(number) > max) {
      return std::nullopt;
    }
    return static_cast<uint64_t>(number);
  }
  if (value.is_double()) {
    const double number = value.GetDouble();
    if (!(number >= 0) || std::trunc(number) != number ||
        number > static_cast<double>(max)) {
      return std::nullopt;
    }
    return static_cast<uint64_t>(number);
  }
  return std::nullopt;
}

// A TOML float: NumberToString writes 2.0 as "2", which TOML reads as an
// integer.
std::string FloatToml(double number) {
  std::string text = base::NumberToString(number);
  if (text.find_first_of(".eE") == std::string::npos) {
    text += ".0";
  }
  return text;
}

std::optional<std::string> IntegerToml(const base::Value& value, uint64_t max) {
  const std::optional<uint64_t> number = WholeNumber(value, max);
  if (!number) {
    return std::nullopt;
  }
  return base::NumberToString(*number);
}

// One field as serde reads it: false for the wrong type. `toml` stays unset
// for an Option's null.
bool ParseField(ConfigFieldKind kind,
                const base::Value& value,
                std::optional<std::string>& toml) {
  switch (kind) {
    case ConfigFieldKind::kBool:
      if (!value.is_bool()) {
        return false;
      }
      toml = value.GetBool() ? "true" : "false";
      return true;
    case ConfigFieldKind::kOptionalString:
      if (value.is_none()) {
        return true;
      }
      [[fallthrough]];
    case ConfigFieldKind::kString:
      if (!value.is_string()) {
        return false;
      }
      toml = settings::TomlBasicString(value.GetString());
      return true;
    case ConfigFieldKind::kU16:
      toml = IntegerToml(value, std::numeric_limits<uint16_t>::max());
      return toml.has_value();
    case ConfigFieldKind::kU32:
      toml = IntegerToml(value, std::numeric_limits<uint32_t>::max());
      return toml.has_value();
    case ConfigFieldKind::kU64:
      toml = IntegerToml(value, kMaxExactInteger);
      return toml.has_value();
    case ConfigFieldKind::kOptionalF64:
      if (value.is_none()) {
        return true;
      }
      [[fallthrough]];
    case ConfigFieldKind::kF64: {
      const std::optional<double> number = value.GetIfDouble();
      if (!number) {
        return false;
      }
      toml = FloatToml(*number);
      return true;
    }
    case ConfigFieldKind::kStringList: {
      if (!value.is_list()) {
        return false;
      }
      std::string list = "[";
      for (const base::Value& item : value.GetList()) {
        if (!item.is_string()) {
          return false;
        }
        if (list.size() > 1) {
          list += ", ";
        }
        list += settings::TomlBasicString(item.GetString());
      }
      list += "]";
      toml = std::move(list);
      return true;
    }
  }
  return false;
}

const base::Value* PageField(const base::DictValue& page,
                             std::string_view section,
                             std::string_view key) {
  const base::DictValue* fields = page.FindDict(section);
  return fields ? fields->Find(key) : nullptr;
}

// The fields the page must not move (commands.rs:942-966): the orb's window
// placement and the shared voice mode mirror. Also the LAN opt-in, which
// only setup changes, with consent (P4-setup-split).
bool IsPreserved(const ConfigFieldSpec& spec) {
  if (spec.section == "voice") {
    return spec.key == "voice_mode";
  }
  if (spec.section == "network") {
    return spec.key == "expose_lan";
  }
  return spec.section == "orb" &&
         (spec.key == "resting_x" || spec.key == "resting_y" ||
          spec.key == "expanded_x" || spec.key == "expanded_y" ||
          spec.key == "dock_y");
}

std::optional<std::string> PreservedToml(std::string_view current_on_disk,
                                         const ConfigFieldSpec& spec) {
  const std::optional<settings::SettingsValue> value =
      settings::ReadSettingsValue(current_on_disk, spec.section, spec.key);
  if (!value) {
    return std::nullopt;
  }
  return value->is_string ? settings::TomlBasicString(value->text)
                          : value->text;
}

}  // namespace

DesktopConfig::DesktopConfig() = default;
DesktopConfig::DesktopConfig(const DesktopConfig&) = default;
DesktopConfig::DesktopConfig(DesktopConfig&&) = default;
DesktopConfig& DesktopConfig::operator=(const DesktopConfig&) = default;
DesktopConfig& DesktopConfig::operator=(DesktopConfig&&) = default;
DesktopConfig::~DesktopConfig() = default;

std::optional<DesktopConfig> ParseRestartWithNewConfigArgs(
    const base::Value* args) {
  if (!args || !args->is_dict() || args->GetDict().size() != 1) {
    return std::nullopt;
  }
  const base::DictValue* page = args->GetDict().FindDict("config");
  if (!page) {
    return std::nullopt;
  }
  DesktopConfig config;
  config.toml.resize(kDesktopConfigFields.size());
  for (size_t i = 0; const ConfigFieldSpec& spec : kDesktopConfigFields) {
    std::optional<std::string>& toml = config.toml[i++];
    const base::Value* section = page->Find(spec.section);
    if (!section) {
      continue;
    }
    // serde fails a section of the wrong type, null included.
    if (!section->is_dict()) {
      return std::nullopt;
    }
    const base::Value* value = section->GetDict().Find(spec.key);
    if (value && !ParseField(spec.kind, *value, toml)) {
      return std::nullopt;
    }
  }

  // normalize_config's runtime_root (config.rs:521-528).
  if (const base::Value* root = PageField(*page, "general", "runtime_root");
      root && root->is_string()) {
    const std::string_view trimmed =
        base::TrimWhitespaceASCII(root->GetString(), base::TRIM_ALL);
    if (trimmed.empty()) {
      config.toml[kRuntimeRootIndex].reset();
    } else {
      config.runtime_root = std::string(trimmed);
      config.toml[kRuntimeRootIndex] = settings::TomlBasicString(trimmed);
    }
  }
  if (const base::Value* url = PageField(*page, "network", "engine_base_url");
      url && url->is_string()) {
    config.engine_base_url = url->GetString();
  }
  if (const base::Value* port = PageField(*page, "network", "magician_port")) {
    if (const std::optional<uint64_t> number =
            WholeNumber(*port, std::numeric_limits<uint16_t>::max())) {
      config.magician_port = static_cast<uint16_t>(*number);
    }
  }
  return config;
}

std::optional<std::string> DesktopConfigError(const DesktopConfig& config) {
  // validate_engine_base_url runs first (commands.rs:1148); save_config
  // checks the data folder later (config.rs:1094).
  RuntimeConfig engine;
  if (config.engine_base_url) {
    engine.engine_base_url = std::string(
        base::TrimWhitespaceASCII(*config.engine_base_url, base::TRIM_ALL));
  }
  if (config.magician_port) {
    engine.magician_port = *config.magician_port;
  }
  if (std::optional<std::string> error = EngineBaseUrlError(engine)) {
    return error;
  }
  if (config.runtime_root &&
      !base::FilePath(*config.runtime_root).IsAbsolute()) {
    return "Magician data folder must be an absolute path";
  }
  return std::nullopt;
}

std::string DesktopConfigDocument(const DesktopConfig& config,
                                  std::string_view current_on_disk) {
  std::string document;
  std::string_view open_section;
  for (size_t i = 0; const ConfigFieldSpec& spec : kDesktopConfigFields) {
    std::optional<std::string> value;
    if (IsPreserved(spec)) {
      value = PreservedToml(current_on_disk, spec);
    } else if (i < config.toml.size()) {
      value = config.toml[i];
    }
    ++i;
    if (!value) {
      continue;
    }
    if (spec.section != open_section) {
      if (!document.empty()) {
        document += "\n";
      }
      base::StrAppend(&document, {"[", spec.section, "]\n"});
      open_section = spec.section;
    }
    base::StrAppend(&document, {spec.key, " = ", *value, "\n"});
  }
  return document;
}

bool EngineChangedBetween(std::string_view before, std::string_view after) {
  return EngineBaseUrl(ParseRuntimeConfig(before)) !=
         EngineBaseUrl(ParseRuntimeConfig(after));
}

}  // namespace magican::runtime
