// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_selection_result.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "base/json/json_reader.h"
#include "base/strings/string_util.h"
#include "base/values.h"

namespace magican::em {
namespace {

bool ValidId(const std::string* id) {
  return id && !id->empty() && id->size() <= 80 &&
         std::ranges::all_of(*id, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '_' || c == '-';
         });
}

std::optional<SelectionOffer> ReadOffer(const base::DictValue& value) {
  const auto* id = value.FindString("id");
  const auto* family = value.FindString("family");
  const auto* line = value.FindString("line");
  const auto* placement = value.FindString("placement");
  const auto* scores = value.FindDict("scores");
  if (!ValidId(id) || !line || line->empty() || line->size() > 1024 ||
      !placement || (*placement != "chip" && *placement != "ear") || !scores ||
      !family || (*family != "deeper" && *family != "what_if" &&
                  *family != "make" && *family != "do" && *family != "connect")) {
    return std::nullopt;
  }
  const auto score = [scores](std::string_view key) {
    const double value = scores->FindDouble(key).value_or(0);
    return std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : 0.0;
  };
  const double surprise = score("surprise");
  const auto* thread_id = value.FindString("thread_id");
  const bool private_offer =
      value.FindBool("sensitive").value_or(value.contains("sensitive")) ||
      value.FindBool("private_comms").value_or(value.contains("private_comms"));
  std::string saved_context;
  const auto* memory = value.FindList("memory_used");
  if (!private_offer && *placement == "chip" && ValidId(thread_id) && memory) {
    for (const auto& entry : *memory) {
      const auto* text = entry.GetIfString();
      if (text && !text->empty() && text->size() <= 256 &&
          !base::TrimWhitespaceASCII(*text, base::TRIM_ALL).empty()) {
        saved_context = *text;
        break;
      }
    }
  }
  const double relevance = score("relevance");
  const double confidence = score("confidence");
  const bool connection_extra = *family == "connect" && !saved_context.empty() &&
                                surprise >= 0.9 && relevance >= 0.75 &&
                                confidence >= 0.75;
  return SelectionOffer{
      .id = *id,
      .family = *family,
      .line = *line,
      .thread_id = ValidId(thread_id) ? *thread_id : std::string(),
      .saved_context = std::move(saved_context),
      .score = 0.3 * surprise + 0.3 * relevance +
               0.15 * score("variety") + 0.1 * score("doability") +
               0.15 * confidence,
      .rare = surprise >= 0.9,
      .connection_extra = connection_extra,
      .private_offer = private_offer,
      .card = value.FindString("render") && *value.FindString("render") == "card",
      .placement = *placement == "chip" ? SelectionPlacement::kChip
                                        : SelectionPlacement::kEar,
  };
}

int Count(const base::ListValue* values, size_t maximum) {
  return values ? static_cast<int>(std::min(values->size(), maximum)) : 0;
}

}  // namespace

bool IsSelectionResultEvent(std::string_view event) {
  return event == "gate" || event == "candidates" || event == "judged" ||
         event == "budget" ||
         event == "consent_needed" || event == "consent" || event == "offer" ||
         event == "error";
}

std::optional<SelectionResult> ParseSelectionResult(std::string_view event,
                                                   std::string_view json) {
  if (!IsSelectionResultEvent(event)) {
    return std::nullopt;
  }
  const auto frame = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!frame) {
    return std::nullopt;
  }
  const auto* value = event == "offer" ? frame->FindDict("offer") : &*frame;
  const auto* id = value ? value->FindString("moment_id") : nullptr;
  if (!ValidId(id)) {
    return std::nullopt;
  }
  SelectionResult result;
  result.moment_id = *id;
  if (event == "offer") {
    result.offer = ReadOffer(*value);
    if (!result.offer) {
      return std::nullopt;
    }
    result.stage = SelectionStage::kOffer;
  } else if (event == "candidates") {
    result.stage = SelectionStage::kJudging;
    result.candidate_count = Count(value->FindList("candidates"), 12);
  } else if (event == "judged") {
    result.stage = SelectionStage::kRanked;
    result.candidate_count = Count(value->FindList("scores"), 12);
    result.picked_count = Count(value->FindList("picked"), 3);
  } else if (event == "consent_needed") {
    result.stage = SelectionStage::kWaitingForConsent;
  } else if (event == "gate") {
    const auto* verdict = value->FindDict("verdict");
    if (!verdict || verdict->FindBool("worth") != false ||
        verdict->FindBool("sensitive") == true) {
      return std::nullopt;
    }
  } else if (event == "budget") {
    const auto* placement = value->Find("placement");
    if (!placement || !placement->is_none()) {
      return std::nullopt;
    }
  } else if (event == "consent" && value->FindBool("allowed") == true) {
    return std::nullopt;
  }
  return result;
}

}  // namespace magican::em
