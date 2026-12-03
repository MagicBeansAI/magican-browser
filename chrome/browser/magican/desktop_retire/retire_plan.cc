// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/desktop_retire/retire_plan.h"

#include <algorithm>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/json/values_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"

namespace magican::desktop_retire {
namespace {

constexpr std::string_view kProgramArgumentsKey = "<key>ProgramArguments</key>";
constexpr std::string_view kArrayOpen = "<array>";
constexpr std::string_view kArrayClose = "</array>";
constexpr std::string_view kStringOpen = "<string>";
constexpr std::string_view kStringClose = "</string>";

constexpr int kRecordVersion = 1;

std::string XmlUnescape(std::string_view value) {
  std::string out(value);
  base::ReplaceSubstringsAfterOffset(&out, 0, "&lt;", "<");
  base::ReplaceSubstringsAfterOffset(&out, 0, "&gt;", ">");
  base::ReplaceSubstringsAfterOffset(&out, 0, "&quot;", "\"");
  base::ReplaceSubstringsAfterOffset(&out, 0, "&apos;", "'");
  // Last, so "&amp;lt;" reads as "&lt;", not "<".
  base::ReplaceSubstringsAfterOffset(&out, 0, "&amp;", "&");
  return out;
}

// The ProgramArguments array: its offsets in `plist` (from "<array>" to the
// end of "</array>") and its raw, still escaped, <string> items.
struct ArgumentsArray {
  size_t begin = 0;
  size_t end = 0;
  std::vector<std::string> raw;
};

std::optional<ArgumentsArray> FindArguments(std::string_view plist) {
  const size_t key = plist.find(kProgramArgumentsKey);
  if (key == std::string_view::npos) {
    return std::nullopt;
  }
  const size_t after_key = key + kProgramArgumentsKey.size();
  const size_t open = plist.find(kArrayOpen, after_key);
  if (open == std::string_view::npos ||
      !base::TrimWhitespaceASCII(plist.substr(after_key, open - after_key),
                                 base::TRIM_ALL)
           .empty()) {
    return std::nullopt;
  }
  const size_t close = plist.find(kArrayClose, open);
  if (close == std::string_view::npos) {
    return std::nullopt;
  }
  ArgumentsArray array;
  array.begin = open;
  array.end = close + kArrayClose.size();
  std::string_view rest =
      plist.substr(open + kArrayOpen.size(), close - open - kArrayOpen.size());
  while (true) {
    const size_t item = rest.find(kStringOpen);
    if (item == std::string_view::npos) {
      break;
    }
    rest.remove_prefix(item + kStringOpen.size());
    const size_t item_end = rest.find(kStringClose);
    if (item_end == std::string_view::npos) {
      return std::nullopt;
    }
    array.raw.emplace_back(rest.substr(0, item_end));
    rest.remove_prefix(item_end + kStringClose.size());
  }
  return array;
}

bool IsBooleanWord(std::string_view value) {
  const std::string lower = base::ToLowerASCII(value);
  return lower == "0" || lower == "1" || lower == "true" || lower == "false";
}

bool StartsWithFlag(std::string_view item, std::string_view flag) {
  return item.size() > flag.size() && item.starts_with(flag) &&
         item[flag.size()] == '=';
}

// The ProgramArguments item indexes (never the program, index 0) that name
// Desktop supervision, with their paired values.
std::vector<size_t> SupervisionItems(const std::vector<std::string>& args) {
  std::vector<size_t> drop;
  for (size_t i = 1; i < args.size(); ++i) {
    const std::string_view item = args[i];
    const bool has_next = i + 1 < args.size();
    if (item == kDesktopAppFlag || item == kDesktopLogFlag) {
      drop.push_back(i);
      // Paired as the supervisor and Desktop's split_flags pair it.
      if (has_next && !std::string_view(args[i + 1]).starts_with("--")) {
        drop.push_back(++i);
      }
    } else if (item == kManageDesktopFlag) {
      drop.push_back(i);
      // The supervisor takes the next token only when it is a boolean.
      if (has_next && IsBooleanWord(args[i + 1])) {
        drop.push_back(++i);
      }
    } else if (StartsWithFlag(item, kDesktopAppFlag) ||
               StartsWithFlag(item, kDesktopLogFlag) ||
               StartsWithFlag(item, kManageDesktopFlag)) {
      drop.push_back(i);
    }
  }
  return drop;
}

std::optional<std::string> FlagValue(const std::vector<std::string>& args,
                                     std::string_view flag) {
  for (size_t i = 1; i < args.size(); ++i) {
    const std::string_view item = args[i];
    if (item == flag) {
      if (i + 1 < args.size() &&
          !std::string_view(args[i + 1]).starts_with("--")) {
        return args[i + 1];
      }
      return std::nullopt;
    }
    if (StartsWithFlag(item, flag)) {
      return std::string(item.substr(flag.size() + 1));
    }
  }
  return std::nullopt;
}

bool NamesBrowser(const std::optional<std::string>& contents) {
  return contents.has_value() &&
         base::TrimWhitespaceASCII(*contents, base::TRIM_ALL) == "browser";
}

std::string_view StateName(RetireState state) {
  switch (state) {
    case RetireState::kPending:
      return "pending";
    case RetireState::kDeclined:
      return "declined";
    case RetireState::kDone:
      return "done";
    case RetireState::kRolledBack:
      return "rolled_back";
    case RetireState::kRollbackPartial:
      return "rollback_partial";
  }
  return "pending";
}

std::optional<RetireState> StateFromName(std::string_view name) {
  for (RetireState state :
       {RetireState::kPending, RetireState::kDeclined, RetireState::kDone,
        RetireState::kRolledBack, RetireState::kRollbackPartial}) {
    if (StateName(state) == name) {
      return state;
    }
  }
  return std::nullopt;
}

base::DictValue MovedPlistValue(const MovedPlist& moved) {
  return base::DictValue()
      .Set("original", base::FilePathToValue(moved.original))
      .Set("backup", base::FilePathToValue(moved.backup));
}

std::optional<MovedPlist> MovedPlistFrom(const base::Value* value) {
  if (!value) {
    return std::nullopt;
  }
  const base::DictValue* dict = value->GetIfDict();
  if (!dict) {
    return std::nullopt;
  }
  auto original = base::ValueToFilePath(dict->Find("original"));
  auto backup = base::ValueToFilePath(dict->Find("backup"));
  if (!original || !backup || !original->IsAbsolute() ||
      !backup->IsAbsolute()) {
    return std::nullopt;
  }
  return MovedPlist{std::move(*original), std::move(*backup)};
}

bool IsUnder(const base::FilePath& path, const base::FilePath& parent) {
  return !parent.empty() && parent.IsParent(path);
}

// Up to kMaxListedCopies DialogPath()s of `paths`; `*more` when there were
// more.
std::vector<std::string> ListedPaths(const std::vector<base::FilePath>& paths,
                                     bool* more) {
  std::vector<std::string> listed;
  for (const base::FilePath& path : paths) {
    if (listed.size() == kMaxListedCopies) {
      *more = true;
      break;
    }
    listed.push_back(DialogPath(path));
  }
  return listed;
}

void AddUnverifiedLines(const RetirePlan& plan, ConsentContent& content) {
  if (!plan.unverified_bundles.empty()) {
    content.lines.push_back(ConsentLine::kUnverifiedCopies);
    content.unverified =
        ListedPaths(plan.unverified_bundles, &content.more_unverified);
  }
  if (plan.unverified_running) {
    content.lines.push_back(ConsentLine::kUnverifiedRunning);
  }
}

bool AlreadyLeftInPlace(const Footprint& footprint,
                        const base::FilePath& bundle) {
  return footprint.record &&
         std::ranges::contains(footprint.record->left_in_place, bundle);
}

}  // namespace

std::vector<std::string> PlistProgramArguments(std::string_view plist) {
  std::vector<std::string> args;
  if (auto array = FindArguments(plist)) {
    for (const std::string& raw : array->raw) {
      args.push_back(XmlUnescape(raw));
    }
  }
  return args;
}

std::optional<std::string> PlistStringValue(std::string_view plist,
                                            std::string_view key) {
  const std::string tag = base::StrCat({"<key>", key, "</key>"});
  const size_t at = plist.find(tag);
  if (at == std::string_view::npos) {
    return std::nullopt;
  }
  std::string_view rest = base::TrimWhitespaceASCII(
      plist.substr(at + tag.size()), base::TRIM_LEADING);
  if (!rest.starts_with(kStringOpen)) {
    return std::nullopt;
  }
  rest.remove_prefix(kStringOpen.size());
  const size_t close = rest.find(kStringClose);
  if (close == std::string_view::npos) {
    return std::nullopt;
  }
  return XmlUnescape(
      base::TrimWhitespaceASCII(rest.substr(0, close), base::TRIM_ALL));
}

bool PlistDisabled(std::string_view plist) {
  std::string compact;
  compact.reserve(plist.size());
  for (char c : plist) {
    if (!base::IsAsciiWhitespace(c)) {
      compact.push_back(c);
    }
  }
  return compact.find("<key>Disabled</key><true/>") != std::string::npos;
}

bool IsDesktopExecutablePath(std::string_view path) {
  const size_t slash = path.rfind('/');
  const std::string_view name =
      slash == std::string_view::npos ? path : path.substr(slash + 1);
  return std::ranges::contains(kDesktopExecutableNames, name);
}

std::optional<base::FilePath> BundleOfExecutable(const base::FilePath& path) {
  const base::FilePath macos = path.DirName();
  const base::FilePath contents = macos.DirName();
  const base::FilePath bundle = contents.DirName();
  if (macos.BaseName().value() != "MacOS" ||
      contents.BaseName().value() != "Contents" ||
      bundle.Extension() != ".app") {
    return std::nullopt;
  }
  return bundle;
}

bool IsDesktopLoginItem(std::string_view plist) {
  const std::optional<std::string> label = PlistStringValue(plist, "Label");
  const std::vector<std::string> args = PlistProgramArguments(plist);
  return label == kLoginItemLabel && !args.empty() &&
         IsDesktopExecutablePath(args.front());
}

std::optional<base::FilePath> SupervisedDesktopBundle(
    std::string_view backend_plist) {
  const auto value =
      FlagValue(PlistProgramArguments(backend_plist), kDesktopAppFlag);
  if (!value || value->empty()) {
    return std::nullopt;
  }
  return base::FilePath(*value);
}

std::optional<base::FilePath> SupervisorQuitMarker(
    std::string_view backend_plist) {
  const auto value =
      FlagValue(PlistProgramArguments(backend_plist), kDesktopQuitMarkerFlag);
  if (!value || value->empty() || !base::FilePath(*value).IsAbsolute()) {
    return std::nullopt;
  }
  return base::FilePath(*value);
}

bool SupervisesDesktop(std::string_view backend_plist) {
  // The supervisor manages Desktop only with a bundle (decide_management),
  // so a plist without --desktop-app supervises nothing.
  return SupervisedDesktopBundle(backend_plist).has_value();
}

std::optional<std::string> WithoutDesktopSupervision(
    std::string_view backend_plist) {
  const std::optional<ArgumentsArray> array = FindArguments(backend_plist);
  if (!array || array->raw.empty() || !SupervisesDesktop(backend_plist)) {
    return std::nullopt;
  }
  std::vector<std::string> unescaped;
  for (const std::string& raw : array->raw) {
    unescaped.push_back(XmlUnescape(raw));
  }
  const std::vector<size_t> drop = SupervisionItems(unescaped);
  std::string rebuilt(kArrayOpen);
  for (size_t i = 0; i < array->raw.size(); ++i) {
    if (std::ranges::contains(drop, i)) {
      continue;
    }
    base::StrAppend(&rebuilt, {kStringOpen, array->raw[i], kStringClose});
  }
  // No XML special characters, so no escaping.
  base::StrAppend(&rebuilt,
                  {kStringOpen, kManageDesktopOff, kStringClose, kArrayClose});
  return base::StrCat({backend_plist.substr(0, array->begin), rebuilt,
                       backend_plist.substr(array->end)});
}

bool IsIgnoredLocation(const base::FilePath& bundle,
                       const base::FilePath& home) {
  const std::string& text = bundle.value();
  return text.find("/AppTranslocation/") != std::string::npos ||
         text.find("/.Trash/") != std::string::npos ||
         text.find("/.Trashes/") != std::string::npos ||
         (!home.empty() && IsUnder(bundle, home.Append(".Trash")));
}

bool IsRemovableLocation(const base::FilePath& bundle,
                         const base::FilePath& home) {
  if (!bundle.IsAbsolute() || bundle.ReferencesParent() ||
      bundle.Extension() != ".app" || IsIgnoredLocation(bundle, home)) {
    return false;
  }
  return IsUnder(bundle, base::FilePath("/Applications")) ||
         (!home.empty() && IsUnder(bundle, home.Append("Applications")));
}

std::string DialogPath(const base::FilePath& path) {
  std::u16string shown;
  for (char16_t c : base::UTF8ToUTF16(path.value())) {
    const bool hidden = c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0x061C ||
                        c == 0x200E || c == 0x200F ||
                        (c >= 0x2028 && c <= 0x202E) ||
                        (c >= 0x2066 && c <= 0x2069) || c == 0xFEFF;
    if (!hidden) {
      shown.push_back(c);
    }
  }
  if (shown.size() > kMaxDialogPathChars) {
    const size_t head = (kMaxDialogPathChars - 1) / 2;
    const size_t tail = kMaxDialogPathChars - 1 - head;
    shown =
        shown.substr(0, head) + u"\u2026" + shown.substr(shown.size() - tail);
  }
  return base::UTF16ToUTF8(shown);
}

bool FlowSuppressed(const std::optional<RetireRecord>& record) {
  return record && (record->state == RetireState::kRolledBack ||
                    record->state == RetireState::kRollbackPartial);
}

std::string_view OwnerMarkerName(OwnerMarker marker) {
  switch (marker) {
    case OwnerMarker::kRuntimeLifecycle:
      return "runtime-lifecycle";
    case OwnerMarker::kHostGateway:
      return "host-gateway";
    case OwnerMarker::kEdgeClient:
      return "edge-client";
    case OwnerMarker::kAppsOwner:
      return "apps-owner";
  }
  return "runtime-lifecycle";
}

std::optional<OwnerMarker> OwnerMarkerFromName(std::string_view name) {
  for (OwnerMarker marker : kAllOwnerMarkers) {
    if (OwnerMarkerName(marker) == name) {
      return marker;
    }
  }
  return std::nullopt;
}

MarkerPrior::MarkerPrior() = default;
MarkerPrior::MarkerPrior(OwnerMarker owner_marker,
                         base::FilePath marker_path,
                         std::optional<std::string> prior_contents)
    : marker(owner_marker),
      path(std::move(marker_path)),
      contents(std::move(prior_contents)) {}
MarkerPrior::MarkerPrior(const MarkerPrior&) = default;
MarkerPrior& MarkerPrior::operator=(const MarkerPrior&) = default;
MarkerPrior::MarkerPrior(MarkerPrior&&) = default;
MarkerPrior& MarkerPrior::operator=(MarkerPrior&&) = default;
MarkerPrior::~MarkerPrior() = default;

MarkerState::MarkerState() = default;
MarkerState::MarkerState(const MarkerState&) = default;
MarkerState& MarkerState::operator=(const MarkerState&) = default;
MarkerState::~MarkerState() = default;

ConsentContent::ConsentContent() = default;
ConsentContent::ConsentContent(const ConsentContent&) = default;
ConsentContent& ConsentContent::operator=(const ConsentContent&) = default;
ConsentContent::~ConsentContent() = default;

RetireRecord::RetireRecord() = default;
RetireRecord::RetireRecord(const RetireRecord&) = default;
RetireRecord& RetireRecord::operator=(const RetireRecord&) = default;
RetireRecord::RetireRecord(RetireRecord&&) = default;
RetireRecord& RetireRecord::operator=(RetireRecord&&) = default;
RetireRecord::~RetireRecord() = default;

std::string SerializeRecord(const RetireRecord& record) {
  base::DictValue dict;
  dict.Set("v", kRecordVersion);
  dict.Set("state", StateName(record.state));
  if (!record.asked_at.is_null()) {
    dict.Set("asked_at", base::TimeToValue(record.asked_at));
  }
  base::ListValue trashed;
  for (const TrashedBundle& bundle : record.trashed) {
    trashed.Append(base::DictValue()
                       .Set("from", base::FilePathToValue(bundle.from))
                       .Set("to", base::FilePathToValue(bundle.to)));
  }
  dict.Set("trashed", std::move(trashed));
  base::ListValue left;
  for (const base::FilePath& path : record.left_in_place) {
    left.Append(base::FilePathToValue(path));
  }
  dict.Set("left_in_place", std::move(left));
  if (record.login_item) {
    dict.Set("login_item", MovedPlistValue(*record.login_item));
  }
  if (record.legacy_agent) {
    dict.Set("legacy_agent", MovedPlistValue(*record.legacy_agent));
  }
  if (record.backend_plist) {
    dict.Set("backend_plist", MovedPlistValue(*record.backend_plist));
  }
  base::ListValue markers;
  for (const MarkerPrior& prior : record.markers) {
    base::DictValue entry;
    entry.Set("marker", OwnerMarkerName(prior.marker));
    entry.Set("path", base::FilePathToValue(prior.path));
    if (prior.contents) {
      entry.Set("contents", *prior.contents);
    }
    markers.Append(std::move(entry));
  }
  dict.Set("markers", std::move(markers));
  dict.Set("registered_login_item", record.registered_login_item);
  dict.Set("login_item_enabled", record.login_item_enabled);
  base::ListValue reported;
  for (const base::FilePath& path : record.unverified_reported) {
    reported.Append(base::FilePathToValue(path));
  }
  dict.Set("unverified_reported", std::move(reported));
  if (!record.unverified_noticed_at.is_null()) {
    dict.Set("unverified_noticed_at",
             base::TimeToValue(record.unverified_noticed_at));
  }
  return base::WriteJsonWithOptions(dict, base::OPTIONS_PRETTY_PRINT)
      .value_or("{}");
}

std::optional<RetireRecord> ParseRecord(std::string_view json) {
  std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!dict || dict->FindInt("v") != kRecordVersion) {
    return std::nullopt;
  }
  RetireRecord record;
  const std::string* state = dict->FindString("state");
  std::optional<RetireState> parsed_state =
      state ? StateFromName(*state) : std::nullopt;
  if (!parsed_state) {
    return std::nullopt;
  }
  record.state = *parsed_state;
  if (const base::Value* asked = dict->Find("asked_at")) {
    std::optional<base::Time> time = base::ValueToTime(asked);
    if (!time) {
      return std::nullopt;
    }
    record.asked_at = *time;
  }
  if (const base::ListValue* trashed = dict->FindList("trashed")) {
    for (const base::Value& entry : *trashed) {
      const base::DictValue* item = entry.GetIfDict();
      if (!item) {
        return std::nullopt;
      }
      auto from = base::ValueToFilePath(item->Find("from"));
      auto to = base::ValueToFilePath(item->Find("to"));
      // An empty `to` is a move written ahead but not yet done.
      if (!from || !to || !from->IsAbsolute() ||
          (!to->empty() && !to->IsAbsolute())) {
        return std::nullopt;
      }
      record.trashed.push_back({std::move(*from), std::move(*to)});
    }
  }
  if (const base::ListValue* left = dict->FindList("left_in_place")) {
    for (const base::Value& entry : *left) {
      auto path = base::ValueToFilePath(entry);
      if (!path || !path->IsAbsolute()) {
        return std::nullopt;
      }
      record.left_in_place.push_back(std::move(*path));
    }
  }
  for (auto [key, field] :
       {std::pair{"login_item", &record.login_item},
        std::pair{"legacy_agent", &record.legacy_agent},
        std::pair{"backend_plist", &record.backend_plist}}) {
    if (const base::Value* value = dict->Find(key)) {
      *field = MovedPlistFrom(value);
      if (!*field) {
        return std::nullopt;
      }
    }
  }
  if (const base::ListValue* markers = dict->FindList("markers")) {
    for (const base::Value& entry : *markers) {
      const base::DictValue* item = entry.GetIfDict();
      if (!item) {
        return std::nullopt;
      }
      const std::string* name = item->FindString("marker");
      std::optional<OwnerMarker> marker =
          name ? OwnerMarkerFromName(*name) : std::nullopt;
      auto path = base::ValueToFilePath(item->Find("path"));
      if (!marker || !path || !path->IsAbsolute()) {
        return std::nullopt;
      }
      MarkerPrior prior;
      prior.marker = *marker;
      prior.path = std::move(*path);
      if (const base::Value* contents = item->Find("contents")) {
        if (!contents->is_string()) {
          return std::nullopt;
        }
        prior.contents = contents->GetString();
      }
      record.markers.push_back(std::move(prior));
    }
  }
  record.registered_login_item =
      dict->FindBool("registered_login_item").value_or(false);
  record.login_item_enabled =
      dict->FindBool("login_item_enabled").value_or(false);
  if (const base::ListValue* reported = dict->FindList("unverified_reported")) {
    for (const base::Value& entry : *reported) {
      auto path = base::ValueToFilePath(entry);
      if (!path || !path->IsAbsolute()) {
        return std::nullopt;
      }
      record.unverified_reported.push_back(std::move(*path));
    }
  }
  if (const base::Value* noticed = dict->Find("unverified_noticed_at")) {
    std::optional<base::Time> time = base::ValueToTime(noticed);
    if (!time) {
      return std::nullopt;
    }
    record.unverified_noticed_at = *time;
  }
  return record;
}

Footprint::Footprint() = default;
Footprint::Footprint(const Footprint&) = default;
Footprint& Footprint::operator=(const Footprint&) = default;
Footprint::~Footprint() = default;

RetirePlan::RetirePlan() = default;
RetirePlan::RetirePlan(const RetirePlan&) = default;
RetirePlan& RetirePlan::operator=(const RetirePlan&) = default;
RetirePlan::~RetirePlan() = default;

bool RetirePlan::Has(Step step) const {
  return std::ranges::contains(steps, step);
}

bool DesktopPresent(const Footprint& footprint) {
  if (footprint.running || footprint.login_item_plist ||
      footprint.legacy_agent_present ||
      (footprint.backend_plist &&
       SupervisesDesktop(*footprint.backend_plist))) {
    return true;
  }
  return std::ranges::any_of(
      footprint.bundles, [&footprint](const DesktopBundle& bundle) {
        return !AlreadyLeftInPlace(footprint, bundle.path);
      });
}

bool RelaunchGuardNeeded(const Footprint& footprint) {
  return !FlowSuppressed(footprint.record) && footprint.backend_plist &&
         SupervisesDesktop(*footprint.backend_plist) &&
         !footprint.supervised_bundle_is_desktop;
}

RetirePlan PlanRetirement(const Footprint& footprint) {
  RetirePlan plan;
  // After a rollback nothing runs, not even a silent marker write; deleting
  // the record re-arms retirement (Fable r1 #3).
  if (FlowSuppressed(footprint.record)) {
    return plan;
  }
  for (const MarkerState& marker : footprint.markers) {
    if (marker.location_available && !NamesBrowser(marker.contents) &&
        !std::ranges::contains(plan.markers_to_write, marker.marker)) {
      plan.markers_to_write.push_back(marker.marker);
    }
  }
  // A consented run moved Desktop's enabled login item but did not get to
  // register the browser (a crash): finish it (Fable r1 #4).
  const bool resume_login_item =
      footprint.record && footprint.record->login_item &&
      footprint.record->login_item_enabled &&
      !footprint.record->registered_login_item &&
      footprint.record->state != RetireState::kDeclined;
  // Copies with Desktop's ID but not its signature are named, never
  // trusted or changed (Fable r2-2). While one runs, the markers wait: it
  // may own the duties they hand over.
  plan.unverified_bundles = footprint.unverified_bundles;
  plan.unverified_running = footprint.unverified_running;
  if (footprint.unverified_running) {
    plan.markers_to_write.clear();
  }
  if (!DesktopPresent(footprint)) {
    // With only unsigned copies left, the browser still takes the duties
    // over, after a notice that names them.
    if (!plan.markers_to_write.empty()) {
      plan.steps.push_back(Step::kWriteOwnerMarkers);
    }
    if (resume_login_item) {
      plan.steps.push_back(Step::kRegisterLoginItem);
    }
    const bool new_copy = std::ranges::any_of(
        footprint.unverified_bundles, [&footprint](const base::FilePath& path) {
          return !footprint.record ||
                 !std::ranges::contains(footprint.record->unverified_reported,
                                        path);
        });
    const base::Time noticed = footprint.record
                                   ? footprint.record->unverified_noticed_at
                                   : base::Time();
    const bool running_notice_due =
        footprint.unverified_running &&
        (noticed.is_null() || footprint.collected_at < noticed ||
         footprint.collected_at - noticed >= kAskAgainAfter);
    if (new_copy || running_notice_due) {
      plan.steps.push_back(Step::kReportUnverified);
    }
    return plan;
  }

  plan.needs_consent = true;
  plan.desktop_bundle_found =
      !footprint.bundles.empty() || !footprint.unverified_bundles.empty();
  const bool supervised =
      footprint.backend_plist && SupervisesDesktop(*footprint.backend_plist);
  if (footprint.running || supervised) {
    // Before Desktop goes, so a supervisor that still watches it reads the
    // exit as a quit, not a crash (desktop_app.rs marker_is_fresh).
    plan.steps.push_back(Step::kWriteQuitMarker);
  }
  if (footprint.running) {
    plan.steps.push_back(Step::kQuitDesktop);
  }
  if (footprint.login_item_plist) {
    plan.steps.push_back(Step::kUnloadLoginItem);
  }
  if (footprint.legacy_agent_present) {
    plan.steps.push_back(Step::kRemoveLegacyAgent);
  }
  if (supervised) {
    plan.steps.push_back(Step::kStopSupervisingDesktop);
  }
  for (const DesktopBundle& bundle : footprint.bundles) {
    // Reported once (or failed to move once): never asked about again.
    if (AlreadyLeftInPlace(footprint, bundle.path)) {
      continue;
    }
    if (bundle.removable) {
      plan.bundles_to_trash.push_back(bundle.path);
    } else {
      plan.bundles_left_in_place.push_back(bundle.path);
    }
  }
  if (!plan.bundles_to_trash.empty()) {
    plan.steps.push_back(Step::kTrashBundles);
  }
  if (!plan.markers_to_write.empty()) {
    plan.steps.push_back(Step::kWriteOwnerMarkers);
  }
  if ((footprint.login_item_plist &&
       !PlistDisabled(*footprint.login_item_plist)) ||
      resume_login_item) {
    plan.steps.push_back(Step::kRegisterLoginItem);
  }
  // The host gateway reads its marker once at start; Edge's configuration
  // may already have been taken without it.
  if (std::ranges::contains(plan.markers_to_write, OwnerMarker::kHostGateway) ||
      std::ranges::contains(plan.markers_to_write, OwnerMarker::kEdgeClient)) {
    plan.steps.push_back(Step::kRestartBrowser);
  }
  return plan;
}

PromptDecision ShouldAsk(const std::optional<RetireRecord>& record,
                         base::Time now) {
  if (!record) {
    return PromptDecision::kAsk;
  }
  switch (record->state) {
    case RetireState::kRolledBack:
    case RetireState::kRollbackPartial:
      return PromptDecision::kNever;
    case RetireState::kDeclined:
      // A clock set back counts as "just asked".
      if (!record->asked_at.is_null() &&
          (now < record->asked_at || now - record->asked_at < kAskAgainAfter)) {
        return PromptDecision::kWait;
      }
      return PromptDecision::kAsk;
    case RetireState::kPending:
    case RetireState::kDone:
      return PromptDecision::kAsk;
  }
  return PromptDecision::kAsk;
}

ConsentContent ConsentContentFor(const RetirePlan& plan, bool desktop_running) {
  ConsentContent content;
  if (!plan.bundles_to_trash.empty()) {
    content.lines.push_back(desktop_running ? ConsentLine::kQuitAndTrash
                                            : ConsentLine::kTrash);
  } else if (desktop_running) {
    content.lines.push_back(ConsentLine::kQuit);
  } else if (!plan.desktop_bundle_found) {
    // Only when no Desktop bundle exists anywhere (Fable r1 #5); a copy
    // that stays is listed under kLeftInPlace instead.
    content.lines.push_back(ConsentLine::kLeftovers);
  }
  if (plan.Has(Step::kUnloadLoginItem) || plan.Has(Step::kRemoveLegacyAgent)) {
    content.lines.push_back(plan.Has(Step::kRegisterLoginItem)
                                ? ConsentLine::kLoginItemReplaced
                                : ConsentLine::kLoginItemRemoved);
  }
  if (plan.Has(Step::kStopSupervisingDesktop)) {
    content.lines.push_back(ConsentLine::kServiceRestart);
  }
  if (plan.Has(Step::kRestartBrowser)) {
    content.lines.push_back(ConsentLine::kBrowserRestart);
  }
  content.lines.push_back(ConsentLine::kPermissions);
  if (!plan.bundles_left_in_place.empty()) {
    content.lines.push_back(ConsentLine::kLeftInPlace);
    content.left_in_place =
        ListedPaths(plan.bundles_left_in_place, &content.more_left_in_place);
  }
  AddUnverifiedLines(plan, content);
  return content;
}

ConsentContent UnverifiedNoticeFor(const RetirePlan& plan) {
  ConsentContent content;
  AddUnverifiedLines(plan, content);
  return content;
}

std::vector<RollbackStep> PlanRollback(const RetireRecord& record) {
  std::vector<RollbackStep> steps;
  if (record.state == RetireState::kRolledBack) {
    return steps;
  }
  if (!record.markers.empty()) {
    steps.push_back(RollbackStep::kRestoreMarkers);
  }
  if (!record.trashed.empty()) {
    steps.push_back(RollbackStep::kPutBackBundles);
  }
  if (record.login_item) {
    steps.push_back(RollbackStep::kRestoreLoginItem);
  }
  if (record.legacy_agent) {
    steps.push_back(RollbackStep::kRestoreLegacyAgent);
  }
  if (record.registered_login_item) {
    steps.push_back(RollbackStep::kUnregisterLoginItem);
  }
  if (record.backend_plist) {
    steps.push_back(RollbackStep::kRestoreBackendPlist);
  }
  if (!record.markers.empty()) {
    // The host gateway and Edge drop ownership only on a fresh start.
    steps.push_back(RollbackStep::kRestartBrowser);
  }
  return steps;
}

}  // namespace magican::desktop_retire
