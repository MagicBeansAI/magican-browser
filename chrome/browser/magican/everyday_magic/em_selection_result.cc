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

std::optional<MeasurementSource> ReadMeasurementSource(
    const base::DictValue& source) {
  const auto* id = source.FindString("source_id");
  const auto* label = source.FindString("label");
  const auto* value = source.FindString("value");
  const auto displayable = [](const std::string* text, size_t cap) {
    return text && text->size() <= cap &&
           !base::TrimWhitespaceASCII(*text, base::TRIM_ALL).empty() &&
           std::ranges::none_of(
               *text, [](unsigned char ch) { return ch < 0x20 || ch == 0x7f; });
  };
  if (source.size() != 3 || !id || id->empty() || id->size() > 80 ||
      !std::ranges::all_of(*id,
                           [](char ch) { return ch >= '!' && ch <= '~'; }) ||
      !displayable(label, 160) || !displayable(value, 96)) {
    return std::nullopt;
  }
  return MeasurementSource{*label, *value};
}

std::optional<SelectionMeasurements> ReadMeasurements(
    const base::DictValue& proof) {
  const auto* hash = proof.FindString("selection_sha256");
  const auto generation = proof.FindInt("tab_generation");
  const auto* selected = proof.FindDict("selected");
  const auto* saved = proof.FindDict("saved");
  if (proof.size() != 4 || !hash || hash->size() != 64 ||
      !base::ContainsOnlyChars(*hash, "0123456789abcdef") ||
      !generation || *generation < 0 || !selected || !saved) {
    return std::nullopt;
  }
  auto selected_source = ReadMeasurementSource(*selected);
  auto saved_source = ReadMeasurementSource(*saved);
  if (!selected_source || !saved_source ||
      *selected->FindString("source_id") == *saved->FindString("source_id")) {
    return std::nullopt;
  }
  return SelectionMeasurements{*hash, *generation, std::move(*selected_source),
                               std::move(*saved_source)};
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
  const auto* render = value.FindString("render");
  const bool card = render && *render == "card";
  const auto* proof = value.FindDict("source_measurements");
  return SelectionOffer{
      .id = *id,
      .family = *family,
      .line = *line,
      .thread_id = ValidId(thread_id) ? *thread_id : std::string(),
      .saved_context = std::move(saved_context),
      .score = 0.3 * surprise + 0.3 * relevance + 0.15 * score("variety") +
               0.1 * score("doability") + 0.15 * confidence,
      .rare = surprise >= 0.9,
      .connection_extra = connection_extra,
      .private_offer = private_offer,
      .card = card,
      .placement = *placement == "chip" ? SelectionPlacement::kChip
                                        : SelectionPlacement::kEar,
      .measurements = !private_offer && card && *placement == "chip" && proof
                          ? ReadMeasurements(*proof)
                          : std::nullopt,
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
