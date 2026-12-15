// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_switch.h"

#include <optional>

#include "base/json/json_reader.h"

namespace magican::em {

SettingsRead ParseSettingsBody(int http_status, std::string_view body) {
  SettingsRead read;
  if (http_status != 200) {
    return read;
  }
  const std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  if (!dict) {
    read.malformed = true;
    return read;
  }
  const std::optional<bool> enabled = dict->FindBool("enabled");
  const std::string* set_by = dict->FindString("set_by");
  if (!enabled || !set_by) {
    read.malformed = true;
    return read;
  }
  read.http_ok = true;
  read.has_enabled = true;
  read.enabled = *enabled;
  read.notice_correspondence =
      *enabled && *set_by == "owner" &&
      dict->FindBool("notice_correspondence").value_or(false);
  read.set_by = *set_by;
  return read;
}

bool IsPositiveSettings(const SettingsRead& read) {
  return read.http_ok && read.has_enabled && read.enabled && !read.malformed &&
         (read.set_by == "default" || read.set_by == "owner");
}

bool CanKeepSettingsStream(const SettingsRead& read, bool binding_current) {
  return binding_current && IsPositiveSettings(read) && read.notice_correspondence;
}

}  // namespace magican::em
