// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/wire.h"

#include <algorithm>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_util.h"

namespace magican::helpers {

namespace {

bool ValidName(std::string_view name) {
  return !name.empty() && name.size() <= 64 &&
         std::ranges::all_of(name, [](char c) {
           return base::IsAsciiAlpha(c) || base::IsAsciiDigit(c) || c == '.' ||
                  c == '_';
         });
}

}  // namespace

std::optional<Message> Decode(std::string_view frame) {
  if (frame.empty() || frame.size() > kMaxFrameBytes) {
    return std::nullopt;
  }
  auto dict = base::JSONReader::ReadDict(frame, base::JSON_PARSE_RFC);
  if (!dict || dict->FindInt("v") != kProtocolVersion) {
    return std::nullopt;
  }
  auto id = dict->FindInt("id");
  auto* params = dict->FindDict("params");
  if (auto* method = dict->FindString("method"); method && ValidName(*method) &&
                                                 params && id && *id > 0 &&
                                                 dict->size() == 4) {
    return Message{Message::Kind::kRequest, *id, *method, std::move(*params)};
  }
  if (auto* event = dict->FindString("event");
      event && ValidName(*event) && params && dict->size() == 3) {
    return Message{Message::Kind::kEvent, 0, *event, std::move(*params)};
  }
  if (!id || *id <= 0 || dict->size() != 3) {
    return std::nullopt;
  }
  if (auto* result = dict->FindDict("result")) {
    return Message{Message::Kind::kResult, *id, {}, std::move(*result)};
  }
  if (auto* error = dict->FindDict("error")) {
    return Message{Message::Kind::kError, *id, {}, std::move(*error)};
  }
  return std::nullopt;
}

std::optional<std::string> Encode(const Message& message) {
  base::DictValue dict;
  dict.Set("v", kProtocolVersion);
  if (message.kind == Message::Kind::kEvent) {
    if (message.id != 0 || !ValidName(message.name)) {
      return std::nullopt;
    }
    dict.Set("event", message.name);
    dict.Set("params", message.payload.Clone());
  } else {
    if (message.id <= 0 ||
        (message.kind != Message::Kind::kRequest && !message.name.empty())) {
      return std::nullopt;
    }
    dict.Set("id", message.id);
    switch (message.kind) {
      case Message::Kind::kRequest:
        if (!ValidName(message.name)) {
          return std::nullopt;
        }
        dict.Set("method", message.name);
        dict.Set("params", message.payload.Clone());
        break;
      case Message::Kind::kResult:
        dict.Set("result", message.payload.Clone());
        break;
      case Message::Kind::kError:
        dict.Set("error", message.payload.Clone());
        break;
      case Message::Kind::kEvent:
        break;
    }
  }
  auto frame = base::WriteJson(dict);
  if (!frame || frame->size() > kMaxFrameBytes) {
    return std::nullopt;
  }
  frame->push_back('\0');
  return frame;
}

}  // namespace magican::helpers
