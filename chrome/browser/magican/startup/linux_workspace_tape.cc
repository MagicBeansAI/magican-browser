// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/linux_workspace_tape.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

#include "base/base64.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/uuid.h"
#include "chrome/browser/magican/startup/tape_branch_target.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::startup {
namespace {

constexpr std::string_view kV3 = "/api/magician/v3/";
constexpr size_t kMaxRememberedFrames = 4096;
constexpr size_t kMaxPageRows = 128;
constexpr size_t kMaxPageBytes = 128 * 1024;
constexpr size_t kMaxPngBytes = 4 * 1024 * 1024;
constexpr size_t kMaxKeepRequestBytes = 8192;
// The engine's receipt carries the optional app_source metadata after the
// durable save; admit replies up to the transport's bounded response budget
// so a committed Exact Keep never reads back as uncertain.
constexpr size_t kMaxKeepReplyBytes = credential::kMaxResponseBodyBytes;

using Key = std::pair<std::string, std::string>;

std::optional<Key> ObservationKey(const base::DictValue& row) {
  const auto* execution = row.FindString("execution_id");
  const auto* observation = row.FindString("observation_id");
  if (!execution || !observation || !IsTapeBranchId(*execution) ||
      !IsTapeBranchId(*observation)) {
    return std::nullopt;
  }
  return Key(*execution, *observation);
}

std::optional<double> CaptureTime(const base::DictValue& row) {
  const auto at = row.FindDouble("captured_at");
  if (!at || !std::isfinite(*at) || *at < 0 || *at > 8.64e15) {
    return std::nullopt;
  }
  return at;
}

bool WithholdFrame(const base::DictValue& row) {
  const auto* driver = row.FindString("driver");
  return row.FindBool("redacted").value_or(row.contains("redacted")) ||
         row.FindBool("tape_human_handoff")
             .value_or(row.contains("tape_human_handoff")) ||
         (driver && *driver == "you");
}

void CopyDisplayString(const base::DictValue& source,
                       base::DictValue& dest,
                       std::string_view key,
                       size_t cap) {
  const auto* value = source.FindString(key);
  if (value && !value->empty() && value->size() <= cap &&
      value->find('\0') == std::string::npos) {
    dest.Set(key, *value);
  }
}

bool IsOneOf(const std::string* value,
             std::initializer_list<std::string_view> choices) {
  return value &&
         std::ranges::find(choices, std::string_view(*value)) != choices.end();
}

base::DictValue ProjectKeep(const base::DictValue& keep) {
  auto display =
      base::DictValue()
          .Set("exact_available",
               keep.FindBool("exact_available").value_or(false))
          .Set("exact_may_need_sign_in",
               keep.FindBool("exact_may_need_sign_in").value_or(false));
  CopyDisplayString(keep, display, "unavailable_reason", 64);
  if (const auto* fields = keep.FindList("exact_parameters");
      fields && fields->size() <= 64) {
    base::ListValue parameters;
    for (const auto& item : *fields) {
      const auto* field = item.GetIfDict();
      const auto* name = field ? field->FindString("name") : nullptr;
      const auto* schema = field ? field->FindString("schema") : nullptr;
      if (name && !name->empty() && name->size() <= 256 &&
          base::ContainsOnlyChars(*name,
                                  "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQR"
                                  "STUVWXYZ0123456789-_") &&
          IsOneOf(schema, {"string", "number", "boolean"})) {
        parameters.Append(
            base::DictValue().Set("name", *name).Set("schema", *schema));
      }
    }
    display.Set("exact_parameters", std::move(parameters));
  }
  if (const auto* items = keep.FindList("exact_sites");
      items && items->size() <= 64) {
    base::ListValue sites;
    for (const auto& item : *items) {
      const auto* site = item.GetIfString();
      if (site && site->size() <= 512) {
        const GURL url(*site);
        if (url.SchemeIsHTTPOrHTTPS() &&
            url::Origin::Create(url).Serialize() == *site) {
          sites.Append(*site);
        }
      }
    }
    display.Set("exact_sites", std::move(sites));
  }
  return display;
}

}  // namespace

LinuxWorkspaceTape::LinuxWorkspaceTape(std::string task, std::string execution)
    : task_(std::move(task)), execution_(std::move(execution)) {}

LinuxWorkspaceTape::~LinuxWorkspaceTape() = default;

base::ListValue LinuxWorkspaceTape::ProjectObservations(
    const base::ListValue& observations) {
  // Record every denial in this batch before producing any preview. A
  // duplicate row with withheld evidence takes precedence over every copy.
  for (const auto& item : observations) {
    const auto* row = item.GetIfDict();
    const auto key = row ? ObservationKey(*row) : std::nullopt;
    if (!key) {
      continue;
    }
    if (auto it = previews_.find(*key); it != previews_.end()) {
      if (WithholdFrame(*row)) {
        it->second = false;
      }
    } else if (previews_.size() < kMaxRememberedFrames) {
      if (WithholdFrame(*row)) {
        previews_.emplace(*key, false);
      } else if (CaptureTime(*row) &&
                 row->FindBool("has_tape_preview").value_or(false)) {
        previews_.emplace(*key, true);
      }
    }
  }

  base::ListValue result;
  for (const auto& item : observations) {
    const auto* row = item.GetIfDict();
    const auto key = row ? ObservationKey(*row) : std::nullopt;
    const auto at = row ? CaptureTime(*row) : std::nullopt;
    if (!key || !at) {
      continue;
    }
    const auto preview = previews_.find(*key);
    const bool redacted =
        WithholdFrame(*row) || (preview != previews_.end() && !preview->second);
    const bool available = !redacted && preview != previews_.end() &&
                           row->FindBool("has_tape_preview").value_or(false);
    auto output = base::DictValue()
                      .Set("execution_id", key->first)
                      .Set("observation_id", key->second)
                      .Set("captured_at", *at)
                      .Set("redacted", redacted)
                      .Set("has_tape_preview", available)
                      .Set("tape_human_handoff",
                           row->FindBool("tape_human_handoff").value_or(false));
    CopyDisplayString(*row, output, "driver", 16);
    const auto* driver = output.FindString("driver");
    if (redacted && driver && *driver == "you" &&
        row->FindBool("tape_human_handoff").value_or(false) &&
        row->FindBool("tape_teach_click").value_or(false)) {
      output.Set("tape_teach_click", true);
    }
    if (!redacted) {
      CopyDisplayString(*row, output, "step_id", 256);
      CopyDisplayString(*row, output, "next_time_tier", 32);
      CopyDisplayString(*row, output, "tape_work_action", 32);
      const auto* replay_step = row->FindString("tape_replay_step");
      if (IsOneOf(replay_step, {"api", "browser"})) {
        output.Set("tape_replay_step", *replay_step);
      }
      if (const auto* hint = row->FindDict("tape_control")) {
        base::DictValue control;
        CopyDisplayString(*hint, control, "role", 32);
        const auto* role = control.FindString("role");
        if (role && *role != "textbox" && *role != "combobox") {
          CopyDisplayString(*hint, control, "label", 160);
        }
        output.Set("tape_control", std::move(control));
      }
    }
    result.Append(std::move(output));
  }
  return result;
}

std::string LinuxWorkspaceTape::Snapshot(const base::DictValue& panel,
                                         const base::ListValue& observations) {
  finished_ = false;
  exact_available_ = false;
  if (observations.size() > kMaxPageRows) {
    return "null";
  }
  const auto* selected = panel.FindDictByDottedPath("debug.selected_execution");
  const auto* run = selected ? selected->FindString("execution_id") : nullptr;
  const auto* status = selected ? selected->FindString("status") : nullptr;
  auto debug =
      base::DictValue().Set("observations", ProjectObservations(observations));
  if (run && *run == execution_) {
    finished_ = IsOneOf(status, {"completed", "failed", "cancelled"});
    auto summary = base::DictValue().Set("execution_id", execution_);
    CopyDisplayString(*selected, summary, "status", 32);
    if (const auto* steps = selected->FindList("step_statuses");
        steps && steps->size() <= 256) {
      base::ListValue names;
      for (const auto& step : *steps) {
        if (const auto* row = step.GetIfDict()) {
          base::DictValue name;
          CopyDisplayString(*row, name, "step_id", 256);
          CopyDisplayString(*row, name, "name", 160);
          if (name.size() == 2) {
            names.Append(std::move(name));
          }
        }
      }
      summary.Set("step_statuses", std::move(names));
    }
    debug.Set("selected_execution", std::move(summary));
  }
  auto result = base::DictValue()
                    .Set("overview", base::DictValue()
                                         .Set("task_id", task_)
                                         .Set("execution_id", execution_))
                    .Set("debug", std::move(debug));
  if (const auto* keep = panel.FindDict("tape_keep"); keep && finished_) {
    auto projected = ProjectKeep(*keep);
    exact_available_ = projected.FindBool("exact_available").value_or(false);
    result.Set("tape_keep", std::move(projected));
    if (const auto* steps = panel.FindList("tape_recipe_steps");
        exact_available_ && steps && steps->size() <= 256) {
      base::ListValue recipe_steps;
      for (const auto& step : *steps) {
        const auto* row = step.GetIfDict();
        const auto* run = row ? row->FindString("execution_id") : nullptr;
        const auto version =
            row ? row->FindDouble("recipe_version") : std::nullopt;
        if (!run || *run != execution_ || !version || *version < 0 ||
            *version > 4294967295.0 || std::trunc(*version) != *version) {
          continue;
        }
        auto entry = base::DictValue()
                         .Set("execution_id", execution_)
                         .Set("recipe_version", *version);
        CopyDisplayString(*row, entry, "recipe_id", 256);
        CopyDisplayString(*row, entry, "step_id", 256);
        CopyDisplayString(*row, entry, "next_time_tier", 32);
        if (entry.size() == 5) {
          recipe_steps.Append(std::move(entry));
        }
      }
      result.Set("tape_recipe_steps", std::move(recipe_steps));
    }
  }
  return base::WriteJson(result).value_or("null");
}

std::string LinuxWorkspaceTape::PagePath(std::string_view before_json) const {
  const auto path =
      base::StrCat({kV3, "tasks/", task_, "/executions/", execution_, "/tape"});
  if (before_json.empty()) {
    return path;
  }
  if (!next_before_ || before_json.size() > 1024) {
    return {};
  }
  const auto cursor =
      base::JSONReader::ReadDict(before_json, base::JSON_PARSE_RFC);
  const auto* run = cursor ? cursor->FindString("run_id") : nullptr;
  if (!run || *run != execution_ || cursor->size() != 3 ||
      ObservationKey(*cursor) != next_before_) {
    return {};
  }
  return base::StrCat(
      {path, "?before=", base::EscapeQueryParamValue(before_json, false)});
}

std::string LinuxWorkspaceTape::Page(const credential::InboundHttp& response) {
  if (response.status != 200 || response.body.size() > kMaxPageBytes) {
    return {};
  }
  const auto page =
      base::JSONReader::ReadDict(response.body, base::JSON_PARSE_RFC);
  const auto* run = page ? page->FindString("execution_id") : nullptr;
  const auto* rows = page ? page->FindList("observations") : nullptr;
  if (!run || *run != execution_ || !rows || rows->size() > kMaxPageRows) {
    return {};
  }
  auto observations = ProjectObservations(*rows);
  const auto* cursor = page->FindDict("next_before");
  next_before_.reset();
  base::Value next;
  if (cursor) {
    const auto* cursor_run = cursor->FindString("run_id");
    const auto key = ObservationKey(*cursor);
    if (cursor_run && *cursor_run == execution_ && key &&
        std::ranges::any_of(observations, [&](const base::Value& row) {
          return ObservationKey(row.GetDict()) == key;
        })) {
      next_before_ = key;
      next = base::Value(base::DictValue()
                             .Set("run_id", execution_)
                             .Set("execution_id", key->first)
                             .Set("observation_id", key->second));
    }
  }
  return base::WriteJson(base::DictValue()
                             .Set("execution_id", execution_)
                             .Set("observations", std::move(observations))
                             .Set("next_before", std::move(next)))
      .value_or(std::string());
}

std::string LinuxWorkspaceTape::FramePath(
    std::string_view observation,
    std::string_view frame_execution) const {
  const std::string_view source =
      frame_execution.empty() ? execution_ : frame_execution;
  if (!IsTapeBranchId(observation) || !IsTapeBranchId(source)) {
    return {};
  }
  const auto permitted = previews_.find(Key(source, observation));
  if (permitted == previews_.end() || !permitted->second) {
    return {};
  }
  return base::StrCat({kV3, "executions/", source, "/tape/", observation});
}

std::string LinuxWorkspaceTape::Frame(const credential::InboundHttp& response) {
  constexpr std::string_view kPngSignature = "\x89PNG\r\n\x1a\n";
  if (response.status != 200 || response.body.size() > kMaxPngBytes ||
      !response.body.starts_with(kPngSignature)) {
    return {};
  }
  const std::string* type = nullptr;
  for (const auto& [key, value] : response.headers) {
    if (base::EqualsCaseInsensitiveASCII(key, "content-type")) {
      if (type) {
        return {};
      }
      type = &value;
    }
  }
  if (!type || *type != "image/png") {
    return {};
  }
  return base::WriteJson(base::DictValue()
                             .Set("content_type", "image/png")
                             .Set("base64", base::Base64Encode(response.body)))
      .value_or(std::string());
}

std::optional<LinuxWorkspaceTape::KeepRequest> LinuxWorkspaceTape::PrepareKeep(
    std::string_view json) const {
  if (!finished_ || json.size() > kMaxKeepRequestBytes) {
    return std::nullopt;
  }
  auto body = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  const auto* task = body ? body->FindString("task_id") : nullptr;
  const auto* title = body ? body->FindString("title") : nullptr;
  const auto* kind = body ? body->FindString("kind") : nullptr;
  const auto* request = body ? body->FindString("request_id") : nullptr;
  const auto id =
      request ? base::Uuid::ParseCaseInsensitive(*request) : base::Uuid();
  constexpr std::string_view kNil = "00000000-0000-0000-0000-000000000000";
  if (!task || *task != task_ || body->size() != 4 || !title ||
      title->size() > 160 || title->find('\0') != std::string::npos ||
      base::TrimWhitespaceASCII(*title, base::TRIM_ALL).empty() ||
      !IsOneOf(kind, {"exact", "way"}) ||
      (*kind == "exact" && !exact_available_) || !id.is_valid() ||
      id.AsLowercaseString() == kNil) {
    return std::nullopt;
  }
  const bool exact = *kind == "exact";
  const std::string trimmed(base::TrimWhitespaceASCII(*title, base::TRIM_ALL));
  body->Set("request_id", id.AsLowercaseString());
  body->Set("title", trimmed);
  auto canonical = base::WriteJson(*body);
  if (!canonical) {
    return std::nullopt;
  }
  return KeepRequest{
      base::StrCat({kV3, "executions/", execution_, "/tape/keep-as-routine"}),
      std::move(*canonical), exact};
}

std::string LinuxWorkspaceTape::KeepReply(
    const credential::InboundHttp& response,
    std::string_view execution,
    bool exact) {
  if (response.body.size() > kMaxKeepReplyBytes) {
    return {};
  }
  auto payload =
      base::JSONReader::ReadDict(response.body, base::JSON_PARSE_RFC);
  base::DictValue body;
  if (response.status == 200 || response.status == 201) {
    const auto* source =
        payload ? payload->FindString("source_execution_id") : nullptr;
    const auto* kind = payload ? payload->FindString("kind") : nullptr;
    const auto* id = payload ? payload->FindString("id") : nullptr;
    const auto revision =
        payload ? payload->FindDouble("revision") : std::nullopt;
    if (!source || *source != execution || !kind ||
        *kind != (exact ? "recipe" : "procedure") || !id ||
        !IsTapeBranchId(*id) || !revision || *revision < 0 ||
        *revision > 9007199254740991.0 || std::trunc(*revision) != *revision) {
      return {};
    }
    body.Set("source_execution_id", *source);
    body.Set("kind", *kind);
    body.Set("id", *id);
    body.Set("revision", *revision);
  } else if (response.status >= 400 && response.status < 500) {
    const auto* error = payload ? payload->FindString("error") : nullptr;
    if (error && IsTapeBranchId(*error)) {
      body.Set("error", *error);
    }
  } else {
    return {};
  }
  return base::WriteJson(base::DictValue()
                             .Set("status", response.status)
                             .Set("body", std::move(body)))
      .value_or(std::string());
}

}  // namespace magican::startup
