// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TARGET_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TARGET_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/values.h"

namespace magican::helpers {

inline constexpr char kAssistProbeEvent[] = "desktop.assist.probe";
inline constexpr char kBrowserBundleId[] = "ai.magicbeans.magican";
inline constexpr char kHelperBundleId[] =
    "ai.magicbeans.magican.desktop-helper";
inline constexpr char kFinderBundleId[] = "com.apple.finder";

// What the helper's Accessibility read saw. Text is empty when the read
// did not look at the focused element.
struct FrontApp {
  std::string bundle_id;
  std::string app;
  std::string window_title;
  std::string role;
  std::string subrole;
  std::string text;
  bool editable = false;
  bool has_selection = false;
  std::vector<std::string> finder_paths;
};

enum class HotkeyDecision {
  kRefuse,
  kProbeBrowser,
  kOpen,
};

struct HotkeyOpen {
  HotkeyDecision decision = HotkeyDecision::kRefuse;
  base::DictValue body;
};

bool IsSecureTextRole(std::string_view role, std::string_view subrole);

// Finder stdout: absolute paths, capped. Anything else is dropped.
std::vector<std::string> ParseFinderSelection(std::string_view stdout);

// Secure fields and this helper's own bundle refuse. The browser bundle
// asks the browser to probe and does not carry element text. Other apps
// open from this read.
HotkeyOpen DecideHotkey(const FrontApp& front);

// nullopt does not open and does not capture. An ineligible probe that is
// not a secure field, a No-AI tab, or a missing regular window becomes
// empty-no-context.
std::optional<base::DictValue> BodyFromBrowserProbe(
    const base::DictValue& probe,
    std::string_view app,
    std::string_view window_title);

// Both titles must agree when both are present. A missing title checks
// the app only. An empty target app does not match.
bool InsertionTargetMatches(std::string_view front_app,
                            std::string_view front_window,
                            std::string_view target_app,
                            std::string_view target_window);

enum class PasteDecision {
  kAbort,
  kStage,
};

// kStage is the only decision that may touch the pasteboard.
PasteDecision DecidePaste(bool has_target,
                          std::string_view text,
                          bool focus_matches,
                          bool secure);

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TARGET_H_
