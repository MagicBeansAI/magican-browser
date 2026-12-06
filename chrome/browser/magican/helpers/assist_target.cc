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

constexpr base::TimeDelta kBrowserAdmitFor = base::Seconds(15);

bool CopyDocument(const base::DictValue& probe, base::DictValue& body) {
  const std::optional<int> tab = probe.FindInt("tabId");
  const std::optional<int> window = probe.FindInt("windowId");
  const std::string* url = probe.FindString("url");
  const std::string* document = probe.FindString("documentId");
  const std::string* origin = probe.FindString("documentOrigin");
  if (!tab || !window || !url || url->empty() || !document ||
      document->empty() || !origin || origin->empty() || *origin == "null") {
    return false;
  }
  body.Set("tabId", *tab);
  body.Set("windowId", *window);
  SetCapped(body, "url", *url, kMaxUrlBytes);
  body.Set("documentId", *document);
  body.Set("documentOrigin", *origin);
  const int64_t deadline =
      (base::Time::Now() + kBrowserAdmitFor).InMillisecondsSinceUnixEpoch();
  body.Set("admitUntilMs", static_cast<double>(deadline));
  return true;
}

bool SameText(std::string_view left, std::string_view right) {
  return base::EqualsCaseInsensitiveASCII(
      base::TrimWhitespaceASCII(left, base::TRIM_ALL),
      base::TrimWhitespaceASCII(right, base::TRIM_ALL));
}

bool DocumentFieldsPresent(const base::DictValue& body) {
  const std::optional<int> tab = body.FindInt("tabId");
  const std::optional<int> window = body.FindInt("windowId");
  const std::string* document = body.FindString("documentId");
  const std::string* origin = body.FindString("documentOrigin");
  const std::string* url = body.FindString("url");
  return tab && window && document && !document->empty() && origin &&
         !origin->empty() && *origin != "null" && url && !url->empty();
}

bool AdmissionFresh(const base::DictValue& body) {
  const std::optional<double> admit = body.FindDouble("admitUntilMs");
  if (!admit || *admit <= 0) {
    return false;
  }
  const int64_t now = base::Time::Now().InMillisecondsSinceUnixEpoch();
  return now < static_cast<int64_t>(*admit);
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
  if (front.bundle_id != kBrowserBundleId &&
      front.bundle_id != kFinderBundleId && !front.security_verified) {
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
                 *reason == "capture_target_changed" ||
                 *reason == "content_script_unavailable")) {
    return std::nullopt;
  }
  if (!probe.FindBool("eligible").value_or(false)) {
    if (!reason || *reason != "no_eligible_dom_context") {
      return std::nullopt;
    }
    base::DictValue fallback = ScreenFallback(app, window_title);
    if (!CopyDocument(probe, fallback)) {
      return std::nullopt;
    }
    return fallback;
  }
  const std::string* state = probe.FindString("state");
  if (!state || !KnownProbeState(*state)) {
    return std::nullopt;
  }
  base::DictValue body;
  body.Set("state", *state);
  SetText(body, "app", app);
  SetText(body, "windowTitle", window_title);
  if (!CopyDocument(probe, body)) {
    return std::nullopt;
  }
  if (const std::string* frame = probe.FindString("frameUrl")) {
    SetCapped(body, "frameUrl", *frame, kMaxUrlBytes);
  }
  if (const std::string* text = probe.FindString("contextText")) {
    SetCapped(body, "contextText", *text, kMaxProbeTextBytes);
  }
  body.Set("hasSelection", probe.FindBool("hasSelection").value_or(false));
  body.Set("editable", probe.FindBool("isWritable").value_or(false));
  return body;
}

bool InsertionTargetMatches(const FrontApp& front,
                            const InsertionTarget& target) {
  if (!front.security_verified || !front.writable || !target.writable ||
      front.pid <= 0 || front.pid != target.pid ||
      IsSecureTextRole(front.role, front.subrole)) {
    return false;
  }
  if (front.bundle_id.empty() || front.bundle_id != target.bundle_id ||
      front.app.empty() || target.app.empty() ||
      !SameText(front.app, target.app) || front.window_title.empty() ||
      target.window_title.empty() ||
      !SameText(front.window_title, target.window_title)) {
    return false;
  }
  if (front.window_key.empty() || front.window_key != target.window_key ||
      front.element_key.empty() || front.element_key != target.element_key) {
    return false;
  }
  if (front.bundle_id != kBrowserBundleId) {
    return target.document_id.empty() && target.url.empty() &&
           target.admit_until_ms == 0;
  }
  if (target.tab_id < 0 || target.window_id < 0 ||
      target.document_id.empty() || target.document_origin.empty() ||
      target.document_origin == "null" || target.url.empty()) {
    return false;
  }
  const int64_t now = base::Time::Now().InMillisecondsSinceUnixEpoch();
  return target.admit_until_ms > now;
}

std::optional<InsertionTarget> InsertionTargetFromBody(
    const base::DictValue& body) {
  const std::string* app = body.FindString("app");
  const std::string* window = body.FindString("windowTitle");
  const std::string* bundle = body.FindString("bundleId");
  const std::string* window_key = body.FindString("windowKey");
  const std::string* element_key = body.FindString("elementKey");
  const std::optional<int> pid = body.FindInt("pid");
  if (!app || !window || !bundle || !window_key || !element_key || !pid ||
      !body.FindBool("writable").value_or(false)) {
    return std::nullopt;
  }
  InsertionTarget target;
  target.app = std::string(base::TrimWhitespaceASCII(*app, base::TRIM_ALL));
  target.window_title =
      std::string(base::TrimWhitespaceASCII(*window, base::TRIM_ALL));
  target.bundle_id = *bundle;
  target.window_key = *window_key;
  target.element_key = *element_key;
  target.pid = *pid;
  target.writable = true;
  if (target.app.empty() || target.window_title.empty() ||
      target.bundle_id.empty() || target.window_key.empty() ||
      target.element_key.empty() || target.pid <= 0) {
    return std::nullopt;
  }
  if (target.bundle_id != kBrowserBundleId) {
    return target;
  }
  if (!DocumentFieldsPresent(body) || !AdmissionFresh(body)) {
    return std::nullopt;
  }
  target.tab_id = *body.FindInt("tabId");
  target.window_id = *body.FindInt("windowId");
  target.document_id = *body.FindString("documentId");
  target.document_origin = *body.FindString("documentOrigin");
  target.url = *body.FindString("url");
  const double admit_ms = *body.FindDouble("admitUntilMs");
  target.admit_until_ms = static_cast<int64_t>(admit_ms);
  return target;
}

void AttachInsertionFields(base::DictValue& body, const FrontApp& front) {
  if (front.pid <= 0 || !front.security_verified || !front.writable ||
      front.app.empty() || front.window_title.empty() ||
      front.bundle_id.empty() || front.window_key.empty() ||
      front.element_key.empty() ||
      IsSecureTextRole(front.role, front.subrole)) {
    return;
  }
  body.Set("app", front.app);
  body.Set("windowTitle", front.window_title);
  body.Set("bundleId", front.bundle_id);
  body.Set("pid", front.pid);
  body.Set("windowKey", front.window_key);
  body.Set("elementKey", front.element_key);
  body.Set("writable", true);
}

bool ClaimsBrowserAdmission(const base::DictValue& body) {
  const std::string* bundle = body.FindString("bundleId");
  if (bundle && *bundle == kBrowserBundleId) {
    return true;
  }
  if (body.FindString("windowKey")) {
    return true;
  }
  return body.FindDouble("admitUntilMs").has_value();
}

bool BrowserAdmissionHolds(const base::DictValue& body,
                           const FrontApp& front) {
  if (front.bundle_id != kBrowserBundleId || front.pid <= 0 ||
      !front.security_verified || front.window_title.empty() ||
      front.window_key.empty() ||
      IsSecureTextRole(front.role, front.subrole)) {
    return false;
  }
  const std::optional<int> pid = body.FindInt("pid");
  const std::string* window_key = body.FindString("windowKey");
  const std::string* window = body.FindString("windowTitle");
  const std::string* bundle = body.FindString("bundleId");
  if (!pid || *pid != front.pid || !window_key ||
      *window_key != front.window_key || !window ||
      !SameText(*window, front.window_title) || !bundle ||
      *bundle != kBrowserBundleId) {
    return false;
  }
  return DocumentFieldsPresent(body) && AdmissionFresh(body);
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

bool ChipReadsFocusedText(const ChipPolicy& policy, std::string_view app) {
  if (!policy.enabled || policy.explicit_hotkey_only) {
    return false;
  }
  for (const std::string& excluded : policy.excluded_apps) {
    if (base::EqualsCaseInsensitiveASCII(excluded, app)) {
      return false;
    }
  }
  return true;
}

ChipSample SampleChipTarget(const FrontApp& front, const ChipPolicy& policy) {
  ChipSample sample;
  if (!ChipReadsFocusedText(policy, front.app) || !front.security_verified ||
      front.bundle_id == kBrowserBundleId ||
      front.bundle_id == kHelperBundleId ||
      IsSecureTextRole(front.role, front.subrole)) {
    return sample;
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
  AttachInsertionFields(sample.body, front);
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
