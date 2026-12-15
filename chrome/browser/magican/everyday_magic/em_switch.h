// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_SWITCH_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_SWITCH_H_

#include <string>
#include <string_view>

namespace magican::em {

// GET /api/magician/v2/magic/settings, parsed. A positive read is HTTP 200
// with a boolean enabled:true and set_by of "default" or "owner".
// set_by "unreadable", a missing field, a non-200, or a malformed body is
// off. The server's file-absent default is on only after this read succeeds
// for the scope that was asked.
struct SettingsRead {
  bool http_ok = false;
  bool has_enabled = false;
  bool enabled = false;
  bool notice_correspondence = false;
  // "default", "owner", "unreadable", or anything else (including absent).
  std::string set_by;
  bool malformed = false;
};

SettingsRead ParseSettingsBody(int http_status, std::string_view body);

bool IsPositiveSettings(const SettingsRead& read);
// An Off GET retires the older stream, which may still deliver a queued On.
bool CanKeepSettingsStream(const SettingsRead& read, bool binding_current);

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_SWITCH_H_
