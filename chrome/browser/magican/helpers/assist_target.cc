// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/assist_target.h"

#include <string_view>

#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"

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

namespace {

base::DictValue Action(const char* id,
                       const char* label,
                       const char* description,
                       const char* kind,
                       const char* intent,
                       bool context,
                       bool observation,
                       bool writable,
                       bool mutates,
                       bool task,
                       bool hud) {
  const bool screenshot = !hud && std::string_view(id) != "shorten" &&
                          (context || observation || mutates || task);
  return base::DictValue()
      .Set("id", id)
      .Set("label", label)
      .Set("description", description)
      .Set("kind", kind)
      .Set("intent", intent)
      .Set("requiresContext", context)
      .Set("requiresObservation", observation)
      .Set("requiresScreenshot", screenshot)
      .Set("requiresWritableTarget", writable)
      .Set("mutatesText", mutates)
      .Set("createsTask", task)
      .Set("opensHud", hud);
}

base::DictValue Task(const char* description, bool observation) {
  return Action("create_task", "Task", description, "secondary", "create_task",
                !observation, observation, false, false, true, false);
}

base::DictValue FollowUp(const char* description, bool observation) {
  return Action("schedule_followup", "Follow-up", description, "secondary",
                "schedule_followup", !observation, observation, false, false,
                true, false);
}

base::DictValue Hud(const char* description) {
  return Action("open_hud", "HUD", description, "secondary", "open_hud", false,
                false, false, false, false, true);
}

base::DictValue State(const char* id,
                      const char* label,
                      base::ListValue actions) {
  return base::DictValue()
      .Set("id", id)
      .Set("label", label)
      .Set("actions", std::move(actions));
}

bool CoversLocalStates(const base::ListValue& fetched) {
  const base::ListValue local = LocalAssistCatalog();
  if (fetched.empty()) {
    return false;
  }
  for (const auto& item : local) {
    const auto* dict = item.GetIfDict();
    const auto* id = dict ? dict->FindString("id") : nullptr;
    if (!id) {
      return false;
    }
    bool found = false;
    for (const auto& candidate : fetched) {
      const auto* other = candidate.GetIfDict();
      const auto* other_id = other ? other->FindString("id") : nullptr;
      if (other_id && *other_id == *id) {
        found = true;
        break;
      }
    }
    if (!found) {
      return false;
    }
  }
  return true;
}

bool CacheFresh(const CatalogCache& cache, base::TimeTicks now) {
  const base::TimeDelta ttl =
      cache.failure ? kCatalogFailureTtl : kCatalogSuccessTtl;
  return now >= cache.fetched_at && now - cache.fetched_at < ttl;
}

}  // namespace

base::ListValue LocalAssistCatalog() {
  base::ListValue selection;
  selection.Append(Action("rewrite", "Rewrite", "Rewrite the selected text.",
                          "primary", "rewrite_selection", true, false, false,
                          true, false, false));
  selection.Append(Action("summarize", "Summarize",
                          "Summarize the selected text.", "primary",
                          "summarize_selection", true, false, false, false,
                          false, false));
  selection.Append(Action(
      "save_to_notes", "Save to Notes",
      "Save the selected text to Notes with where it came from.", "secondary",
      "save_selection_to_notes", true, false, false, false, false, false));
  selection.Append(Action("draft_reply", "Reply",
                          "Draft a reply using selected and visible context.",
                          "primary", "draft_reply_to_selection", true, false,
                          false, true, false, false));
  selection.Append(
      Task("Create an unscheduled task proposal from this text.", false));
  selection.Append(FollowUp("Create a dated follow-up from this text.", false));
  selection.Append(Hud("Open the full HUD with this context."));

  base::ListValue selection_field;
  selection_field.Append(Action("rewrite", "Rewrite",
                                "Replace only the selected text.", "primary",
                                "rewrite_field_selection", true, false, true,
                                true, false, false));
  selection_field.Append(Action("shorten", "Shorten",
                                "Make the selected text tighter.", "primary",
                                "shorten_field_selection", true, false, true,
                                true, false, false));
  selection_field.Append(Action("clarify", "Clarify",
                                "Clarify the selected text.", "primary",
                                "clarify_field_selection", true, false, true,
                                true, false, false));
  selection_field.Append(Action("continue_draft", "Continue",
                                "Continue after the selected text.", "primary",
                                "continue_after_selection", true, false, true,
                                true, false, false));
  selection_field.Append(
      Task("Turn the selection into a task proposal.", false));
  selection_field.Append(Hud("Open the full HUD with this selection."));

  base::ListValue empty_context;
  empty_context.Append(Action(
      "draft_reply", "Draft reply", "Use current context to draft a reply.",
      "primary", "draft_reply_from_context", true, false, true, true, false,
      false));
  empty_context.Append(
      Action("write_from_context", "Write",
             "Start writing from the current context.", "primary",
             "write_from_context", true, false, true, true, false, false));
  empty_context.Append(
      Task("Create a task proposal from the current context.", false));
  empty_context.Append(FollowUp(
      "Create a scheduled follow-up from the current context.", false));
  empty_context.Append(Hud("Open the full HUD with this context."));

  base::ListValue empty_none;
  empty_none.Append(Action("observe_then_draft", "Observe + draft",
                           "Read the current screen, then draft.", "primary",
                           "observe_then_draft", false, true, true, true, false,
                           false));
  empty_none.Append(Action(
      "write_from_context", "Start writing",
      "Start a blank draft with the selected personality.", "primary",
      "start_blank_draft", false, false, true, true, false, false));
  empty_none.Append(Task("Read the screen and create a task proposal.", true));
  empty_none.Append(
      FollowUp("Read the screen and create a scheduled follow-up.", true));
  empty_none.Append(Hud("Use the larger HUD for a broad request."));

  base::ListValue page;
  page.Append(Action(
      "summarize_page", "Summarize page",
      "Summarize the current page from its URL and visible content.", "primary",
      "summarize_page", true, false, false, false, false, false));
  page.Append(Task("Create a task proposal from this page.", false));
  page.Append(Hud("Ask about this page in the full HUD."));

  base::ListValue files;
  files.Append(Action(
      "summarize", "Summarize",
      "Summarize the selected files from their names, paths, and the "
      "visible window.",
      "primary", "summarize_file_selection", false, true, false, false, false,
      false));
  files.Append(Task("Create a task proposal from the selected files.", true));
  files.Append(Hud("Ask about these files in the full HUD."));

  base::ListValue draft;
  draft.Append(Action("continue_draft", "Continue",
                      "Continue the existing draft.", "primary",
                      "continue_draft", true, false, true, true, false, false));
  draft.Append(Action("improve_draft", "Improve",
                      "Improve the draft without changing intent.", "primary",
                      "improve_draft", true, false, true, true, false, false));
  draft.Append(Action("shorten", "Shorten", "Make the draft more concise.",
                      "primary", "shorten_draft", true, false, true, true,
                      false, false));
  draft.Append(Action("clarify", "Clarify", "Clarify the draft.", "primary",
                      "clarify_draft", true, false, true, true, false, false));
  draft.Append(Task("Create a task proposal from the draft.", false));
  draft.Append(FollowUp("Create a dated follow-up from the draft.", false));
  draft.Append(Hud("Open the full HUD with this draft."));

  base::ListValue catalog;
  catalog.Append(State("selection", "Selected text", std::move(selection)));
  catalog.Append(State("selection-field", "Selection in field",
                       std::move(selection_field)));
  catalog.Append(State("empty-context", "Empty field + context",
                       std::move(empty_context)));
  catalog.Append(State("empty-no-context", "Empty field",
                       std::move(empty_none)));
  catalog.Append(State("page-context", "Web page", std::move(page)));
  catalog.Append(State("files", "Finder selection", std::move(files)));
  catalog.Append(State("draft", "Non-empty field", std::move(draft)));
  catalog.Append(State("secure", "Secure field", base::ListValue()));
  catalog.Append(State("excluded", "Excluded app",
                       base::ListValue().Append(Hud(
                           "Open the HUD without contextual text."))));
  catalog.Append(State("unsupported", "Unsupported target",
                       base::ListValue().Append(Hud(
                           "Use the full HUD and copy text manually."))));
  return catalog;
}

CatalogCache CatalogCache::Clone() const {
  CatalogCache copy;
  copy.fetched_at = fetched_at;
  copy.failure = failure;
  copy.states = states.Clone();
  return copy;
}

CatalogChoice ChooseAssistCatalog(base::TimeTicks now,
                                  const CatalogCache* cached,
                                  const base::ListValue* fetched) {
  if (cached && CacheFresh(*cached, now)) {
    CatalogChoice choice;
    choice.cache = cached->Clone();
    choice.states = cached->failure ? LocalAssistCatalog()
                                    : cached->states.Clone();
    return choice;
  }
  CatalogChoice choice;
  choice.cache.fetched_at = now;
  if (fetched && CoversLocalStates(*fetched)) {
    choice.cache.failure = false;
    choice.cache.states = fetched->Clone();
    choice.states = fetched->Clone();
    return choice;
  }
  choice.cache.failure = true;
  choice.states = LocalAssistCatalog();
  return choice;
}

ChipSample SampleChipTarget(const FrontApp& front, const ChipPolicy& policy) {
  ChipSample sample;
  if (!policy.enabled || policy.explicit_hotkey_only ||
      front.bundle_id == kBrowserBundleId ||
      front.bundle_id == kHelperBundleId ||
      IsSecureTextRole(front.role, front.subrole)) {
    return sample;
  }
  for (const std::string& excluded : policy.excluded_apps) {
    if (base::EqualsCaseInsensitiveASCII(excluded, front.app)) {
      return sample;
    }
  }
  std::string state;
  if (policy.show_on_selected_text && front.has_selection &&
      !front.text.empty()) {
    state = front.editable ? "selection-field" : "selection";
  } else if (policy.show_in_writable_fields && front.editable) {
    state = front.text.empty() ? "empty-context" : "draft";
  } else {
    return sample;
  }
  sample.show = true;
  sample.body.Set("state", state);
  sample.body.Set("source", "accessibility");
  if (!front.app.empty()) {
    sample.body.Set("app", front.app);
  }
  if (!front.window_title.empty()) {
    sample.body.Set("windowTitle", front.window_title);
  }
  if (!front.text.empty()) {
    sample.body.Set("contextText", front.text);
  }
  sample.key = base::StringPrintf("%s\n%s\n%s\n%s", state.c_str(),
                                  front.app.c_str(), front.window_title.c_str(),
                                  front.text.c_str());
  return sample;
}

ChipMotion TrackChip(ChipTrack& track,
                     bool show,
                     std::string_view key,
                     base::TimeTicks now) {
  const bool changed = !track.have || track.show != show || track.key != key;
  if (changed) {
    track.have = true;
    track.show = show;
    track.key = std::string(key);
    track.since = now;
    return ChipMotion::kHold;
  }
  if (now < track.since || now - track.since < kChipStableDelay) {
    return ChipMotion::kHold;
  }
  if (show) {
    if (!track.visible || track.visible_key != key) {
      track.visible = true;
      track.visible_key = std::string(key);
      return ChipMotion::kShow;
    }
    return ChipMotion::kHold;
  }
  if (track.visible) {
    track.visible = false;
    track.visible_key.clear();
    return ChipMotion::kHide;
  }
  return ChipMotion::kHold;
}

}  // namespace magican::helpers
