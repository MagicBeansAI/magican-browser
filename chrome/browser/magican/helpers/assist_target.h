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
inline constexpr char kAssistDataEvent[] = "desktop.assist.data";
inline constexpr char kAssistDataResultEvent[] = "desktop.assist.data.result";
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

// What the helper's Accessibility read saw. Text stays empty until a
// verified security read allows it. An attribute error is unverified,
// not an empty role.
struct FrontApp {
  std::string bundle_id;
  std::string app;
  std::string window_title;
  std::string role;
  std::string subrole;
  std::string text;
  std::string window_key;
  std::string element_key;
  // Nonzero only when this process still holds that focused element.
  // Paste refuses a target whose token is zero.
  int element_token = 0;
  int pid = 0;
  bool editable = false;
  bool writable = false;
  bool has_selection = false;
  bool security_verified = false;
  std::vector<std::string> finder_paths;
};

// Native identity required before any paste. A browser document is not an
// AX element, so it is never stored here.
struct InsertionTarget {
  std::string app;
  std::string window_title;
  std::string bundle_id;
  std::string window_key;
  std::string element_key;
  // The retained element from the capture that published this target.
  // Zero means the paste cannot be bound to one element.
  int element_token = 0;
  std::string document_id;
  std::string document_origin;
  std::string url;
  int pid = 0;
  int tab_id = -1;
  int window_id = -1;
  int64_t admit_until_ms = 0;
  bool writable = false;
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

// Secure fields, an unverified security read, and this helper's own bundle
// refuse. The browser bundle asks the browser to probe and does not carry
// element text. Finder paths are formatted only when a caller already
// collected them. The hotkey does not launch Finder Automation.
HotkeyOpen DecideHotkey(const FrontApp& front);

// nullopt does not open and does not capture. Screen fallback is only the
// verified no_eligible_dom_context result, and only with the document
// identity still attached. content_script_unavailable is not that verdict.
std::optional<base::DictValue> BodyFromBrowserProbe(
    const base::DictValue& probe,
    std::string_view app,
    std::string_view window_title);

// App, window, process, and element must all match. An empty title does
// not match. The browser bundle is not an insertion target: its document
// is not an AX element, and a key event would hit whatever field is focused.
bool InsertionTargetMatches(const FrontApp& front,
                            const InsertionTarget& target);

// nullopt is not a paste target. The browser bundle is never one. The menu
// can still open without a target.
std::optional<InsertionTarget> InsertionTargetFromBody(
    const base::DictValue& body);

// Copies a verified writable element onto `body`. A partial read adds
// nothing, so the body cannot be pasted later.
void AttachInsertionFields(base::DictValue& body, const FrontApp& front);

// Always false. The helper queue stores a copy of the admission. A tab or
// document change in the same window cannot revoke that copy, so the
// deferred open stays unavailable.
bool BrowserAdmissionHolds(const base::DictValue& body,
                           const FrontApp& front);

// The hotkey follow-up carries a browser bundle, a window key, or an
// admission deadline. A context-menu body can carry tabId without those.
bool ClaimsBrowserAdmission(const base::DictValue& body);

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

// False when the chip is off, hotkey-only, or `app` is excluded. The poll
// checks this before it copies selected text or the field value.
bool ChipReadsFocusedText(const ChipPolicy& policy, std::string_view app);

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
