// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TARGET_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TARGET_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/time/time.h"
#include "base/values.h"

namespace magican::helpers {

inline constexpr char kAssistProbeEvent[] = "desktop.assist.probe";
inline constexpr char kAssistCatalogEvent[] = "desktop.assist.catalog";
inline constexpr char kAssistConfigEvent[] = "desktop.assist.config";
inline constexpr char kAssistCatalogResultEvent[] =
    "desktop.assist.catalog.result";
inline constexpr char kAssistConfigResultEvent[] =
    "desktop.assist.config.result";
inline constexpr char kAssistWatchEvent[] = "desktop.assist_watch";
inline constexpr base::TimeDelta kChipStableDelay = base::Milliseconds(450);
inline constexpr base::TimeDelta kCatalogSuccessTtl = base::Minutes(10);
inline constexpr base::TimeDelta kCatalogFailureTtl = base::Seconds(30);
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

// Local action catalog. The engine copy is served only when its state ids
// cover every id here. Chromium does not link the Tauri crate.
base::ListValue LocalAssistCatalog();

struct CatalogCache {
  base::TimeTicks fetched_at;
  bool failure = false;
  base::ListValue states;

  CatalogCache Clone() const;
};

struct CatalogChoice {
  base::ListValue states;
  CatalogCache cache;
};

// `fetched` null is a failed fetch. A fresh cache is returned unchanged.
// A miss, or a catalog that drops a local state, serves the local copy and
// is remembered as a failure.
CatalogChoice ChooseAssistCatalog(base::TimeTicks now,
                                  const CatalogCache* cached,
                                  const base::ListValue* fetched);

// Passive chip. The browser bundle and this helper are not chip targets.
// Finder's script and the screen fallback stay on the hotkey.
struct ChipPolicy {
  bool enabled = true;
  bool show_on_selected_text = true;
  bool show_in_writable_fields = true;
  bool explicit_hotkey_only = false;
  std::vector<std::string> excluded_apps;
};

struct ChipSample {
  bool show = false;
  std::string key;
  base::DictValue body;
};

ChipSample SampleChipTarget(const FrontApp& front, const ChipPolicy& policy);

enum class ChipMotion {
  kHold,
  kShow,
  kHide,
};

struct ChipTrack {
  bool have = false;
  bool show = false;
  std::string key;
  base::TimeTicks since;
  bool visible = false;
  std::string visible_key;
};

// The same sample must last kChipStableDelay before it shows or hides.
ChipMotion TrackChip(ChipTrack& track,
                     bool show,
                     std::string_view key,
                     base::TimeTicks now);

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TARGET_H_
