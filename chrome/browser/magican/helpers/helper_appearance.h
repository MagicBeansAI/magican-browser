// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_HELPER_APPEARANCE_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_HELPER_APPEARANCE_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/containers/flat_map.h"
#include "base/values.h"

namespace magican::helpers {

// The theme-sync names the admitted page computes. Same list as
// THEME_SYNC_TOKENS in ui/unified-ui/src/lib/shared/themePreference.ts.
inline constexpr std::string_view kHelperAppearanceTokens[] = {
    "--bg-base",
    "--bg-surface",
    "--bg-elevated",
    "--bg-card",
    "--bg-soft",
    "--text-primary",
    "--text-secondary",
    "--text-muted",
    "--accent-primary",
    "--accent-primary-hover",
    "--accent-primary-soft",
    "--accent-fill",
    "--accent-fill-hover",
    "--text-on-accent",
    "--border-soft",
    "--border-default",
    "--color-error",
    "--color-error-soft",
    "--color-success",
    "--color-warning",
    "--driver-you-fg",
    "--driver-you-bg",
    "--driver-agent-fg",
    "--driver-agent-bg",
    "--driver-needs-you-fg",
    "--driver-needs-you-bg",
    "--driver-done-fg",
    "--driver-done-bg",
    "--driver-peer-fg",
    "--driver-peer-bg",
    "--driver-rec-fg",
    "--driver-rec-bg",
    "--font-primary",
    "--font-display",
    "--font-brand",
    "--font-mono",
};

inline bool HelperAppearanceName(std::string_view name) {
  if (name.empty() || name.size() > 64 || name.front() == '-' ||
      name.back() == '-') {
    return false;
  }
  for (const char c : name) {
    const bool ok =
        (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
    if (!ok) {
      return false;
    }
  }
  return true;
}

inline bool HelperAppearanceMotion(std::string_view motion) {
  return motion == "full" || motion == "calm" || motion == "still";
}

inline bool HelperAppearanceTokenKey(std::string_view key) {
  for (const std::string_view allowed : kHelperAppearanceTokens) {
    if (key == allowed) {
      return true;
    }
  }
  return false;
}

// Bound matches set_app_theme. Control characters and declaration breaks
// stay out so a token cannot escape a custom property.
inline bool HelperAppearanceTokenValue(std::string_view value) {
  if (value.empty() || value.size() > 512) {
    return false;
  }
  for (const unsigned char c : value) {
    if (c < 0x20 || c == 0x7f || c == ';' || c == '{' || c == '}' || c == '<' ||
        c == '>') {
      return false;
    }
  }
  return true;
}

// Remembers the newest snapshot under a monotonic revision. The supervisor
// sends that revision on the helper channel. A later publish replaces the
// remembered value, and the helper ignores an older revision. False when
// the payload is rejected. This does not use the duty queue: a full queue
// or an expired request cannot drop or reorder the snapshot.
bool QueueHelperAppearance(std::string name,
                           base::flat_map<std::string, std::string> tokens,
                           std::string motion);

// The last accepted snapshot, including its "revision". Empty when the
// admitted page has not published one.
std::optional<base::DictValue> RememberedHelperAppearance();

// Zero until the first accepted snapshot. The supervisor compares this with
// the revision the live helper has already applied.
int RememberedHelperAppearanceRevision();

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_HELPER_APPEARANCE_H_
