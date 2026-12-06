// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/assist_target.h"

#include <string_view>

#include "base/strings/string_split.h"
#include "base/strings/string_util.h"

namespace magican::helpers {
namespace {

constexpr size_t kMaxContextBytes = 4096;
constexpr size_t kMaxProbeTextBytes = 200000;
constexpr size_t kMaxUrlBytes = 16384;
constexpr size_t kMaxFinderPaths = 50;
constexpr size_t kMaxFinderPathBytes = 2048;

void SetCapped(base::DictValue& body,
               std::string_view key,
               std::string_view value,
               size_t limit) {
  const std::string trimmed(
      base::TrimWhitespaceASCII(value, base::TRIM_ALL));
  if (trimmed.empty()) {
    return;
  }
  std::string capped;
  base::TruncateUTF8ToByteSize(trimmed, limit, &capped);
  if (!capped.empty()) {
    body.Set(key, std::move(capped));
  }
}

void SetText(base::DictValue& body,
             std::string_view key,
             std::string_view value) {
  SetCapped(body, key, value, kMaxContextBytes);
}

bool KnownProbeState(std::string_view state) {
  return state == "selection" || state == "selection-field" ||
         state == "draft" || state == "empty-context" ||
         state == "page-context";
}

base::DictValue ScreenFallback(std::string_view app,
                               std::string_view window_title) {
  base::DictValue body;
  body.Set("state", "empty-no-context");
  SetText(body, "app", app);
  SetText(body, "windowTitle", window_title);
  return body;
}

}  // namespace

bool IsSecureTextRole(std::string_view role, std::string_view subrole) {
  return role == "AXSecureTextField" || subrole == "AXSecureTextField";
}

std::vector<std::string> ParseFinderSelection(std::string_view stdout) {
  std::vector<std::string> paths;
  for (std::string_view line : base::SplitStringPiece(
           stdout, "\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    const std::string_view trimmed(
        base::TrimWhitespaceASCII(line, base::TRIM_ALL));
    if (trimmed.empty() || trimmed.front() != '/') {
      continue;
    }
    std::string path;
    base::TruncateUTF8ToByteSize(trimmed, kMaxFinderPathBytes, &path);
    if (!path.empty()) {
      paths.push_back(std::move(path));
    }
    if (paths.size() == kMaxFinderPaths) {
      break;
    }
  }
  return paths;
}

HotkeyOpen DecideHotkey(const FrontApp& front) {
  HotkeyOpen open;
  if (IsSecureTextRole(front.role, front.subrole) ||
      front.bundle_id == kHelperBundleId) {
    return open;
  }
  if (front.bundle_id == kBrowserBundleId) {
    open.decision = HotkeyDecision::kProbeBrowser;
    return open;
  }
  open.decision = HotkeyDecision::kOpen;
  SetText(open.body, "app", front.app);
  SetText(open.body, "windowTitle", front.window_title);
  // Finder is the bounded path list, not an Accessibility text read.
  // An empty list is the screen fallback.
  if (front.bundle_id == kFinderBundleId) {
    if (front.finder_paths.empty()) {
      open.body.Set("state", "empty-no-context");
      return open;
    }
    open.body.Set("state", "files");
    std::string listed;
    for (const std::string& path : front.finder_paths) {
      if (!listed.empty()) {
        listed.push_back('\n');
      }
      listed.append("- ");
      listed.append(path);
    }
    if (!listed.empty()) {
      open.body.Set("contextText", listed);
    }
    return open;
  }
  if (front.has_selection && !front.text.empty()) {
    open.body.Set("state", front.editable ? "selection-field" : "selection");
    open.body.Set("hasSelection", true);
    open.body.Set("editable", front.editable);
    SetText(open.body, "contextText", front.text);
    return open;
  }
  if (front.editable) {
    if (front.text.empty()) {
      open.body.Set("state", "empty-context");
    } else {
      open.body.Set("state", "draft");
      SetText(open.body, "contextText", front.text);
    }
    open.body.Set("editable", true);
    open.body.Set("hasSelection", false);
    return open;
  }
  open.body.Set("state", "empty-no-context");
  return open;
}

std::optional<base::DictValue> BodyFromBrowserProbe(
    const base::DictValue& probe,
    std::string_view app,
    std::string_view window_title) {
  if (probe.FindBool("secure").value_or(false)) {
    return std::nullopt;
  }
  const std::string* reason = probe.FindString("reason");
  if (reason && (*reason == "secure_field" || *reason == "no_active_tab" ||
                 *reason == "capture_target_changed")) {
    return std::nullopt;
  }
  if (!probe.FindBool("eligible").value_or(false)) {
    return ScreenFallback(app, window_title);
  }
  const std::string* state = probe.FindString("state");
  if (!state || !KnownProbeState(*state)) {
    return std::nullopt;
  }
  base::DictValue body;
  body.Set("state", *state);
  SetText(body, "app", app);
  SetText(body, "windowTitle", window_title);
  if (const std::string* url = probe.FindString("url")) {
    SetCapped(body, "url", *url, kMaxUrlBytes);
  }
  if (const std::string* frame = probe.FindString("frameUrl")) {
    SetCapped(body, "frameUrl", *frame, kMaxUrlBytes);
  }
  if (const std::string* text = probe.FindString("contextText")) {
    SetCapped(body, "contextText", *text, kMaxProbeTextBytes);
  }
  if (const std::optional<int> tab = probe.FindInt("tabId")) {
    body.Set("tabId", *tab);
  }
  if (const std::optional<int> window = probe.FindInt("windowId")) {
    body.Set("windowId", *window);
  }
  body.Set("hasSelection", probe.FindBool("hasSelection").value_or(false));
  body.Set("editable", probe.FindBool("isWritable").value_or(false));
  return body;
}

bool InsertionTargetMatches(std::string_view front_app,
                            std::string_view front_window,
                            std::string_view target_app,
                            std::string_view target_window) {
  const std::string_view app(
      base::TrimWhitespaceASCII(target_app, base::TRIM_ALL));
  const std::string_view front(
      base::TrimWhitespaceASCII(front_app, base::TRIM_ALL));
  if (app.empty() ||
      !base::EqualsCaseInsensitiveASCII(front, app)) {
    return false;
  }
  const std::string_view wanted(
      base::TrimWhitespaceASCII(target_window, base::TRIM_ALL));
  const std::string_view seen(
      base::TrimWhitespaceASCII(front_window, base::TRIM_ALL));
  if (wanted.empty() || seen.empty()) {
    return true;
  }
  return base::EqualsCaseInsensitiveASCII(wanted, seen);
}

PasteDecision DecidePaste(bool has_target,
                          std::string_view text,
                          bool focus_matches,
                          bool secure) {
  const std::string_view trimmed(
      base::TrimWhitespaceASCII(text, base::TRIM_ALL));
  if (!has_target || trimmed.empty() || !focus_matches || secure) {
    return PasteDecision::kAbort;
  }
  return PasteDecision::kStage;
}

}  // namespace magican::helpers
