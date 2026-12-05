// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_types.h"

#include <cmath>
#include <set>
#include <string>
#include <utility>

#include "base/json/json_reader.h"
#include "base/strings/string_number_conversions.h"
#include "base/values.h"
#include "chrome/common/magican_feed_first_url.h"
#include "crypto/hash.h"
#include "url/gurl.h"

namespace magican::startup {
namespace {

bool IsLabel(std::string_view value) {
  return !value.empty() && value.size() <= kMaxLabelChars &&
         value.find_first_not_of(" \t\r\n") != std::string_view::npos;
}

GURL DocumentUrl(const StartupDocument& document) {
  std::string spec = document.origin;
  if (!document.path.empty()) {
    spec.append(document.path);
  }
  if (!document.query.empty()) {
    spec.push_back('?');
    spec.append(document.query);
  }
  return GURL(spec);
}

bool ParseCard(const base::Value& value, Card* card, std::set<std::string>* ids) {
  if (!value.is_dict()) {
    return false;
  }
  const base::DictValue& row = value.GetDict();
  const std::string* id = row.FindString("id");
  const std::string* title = row.FindString("title");
  const std::string* status = row.FindString("status");
  if (!id || !title || !status || !IsLabel(*id) || !IsLabel(*title) ||
      status->size() > kMaxStatusChars || !ids->insert(*id).second) {
    return false;
  }
  card->id = *id;
  card->title = *title;
  card->status = *status;
  return true;
}

bool ParseCards(const base::ListValue* list,
                size_t limit,
                std::vector<Card>* out) {
  if (!list || list->size() > limit) {
    return false;
  }
  std::set<std::string> ids;
  out->reserve(list->size());
  for (const base::Value& item : *list) {
    Card card;
    if (!ParseCard(item, &card, &ids)) {
      return false;
    }
    out->push_back(std::move(card));
  }
  return true;
}

}  // namespace

bool KeyQualifies(KeyKind kind) {
  return kind == KeyKind::kKeychain || kind == KeyKind::kSecretService ||
         kind == KeyKind::kKWallet;
}

std::optional<RecoveryState> ParseRecoveryState(std::string_view value) {
  if (value == "starting") {
    return RecoveryState::kStarting;
  }
  if (value == "alive") {
    return RecoveryState::kAlive;
  }
  if (value == "recovering") {
    return RecoveryState::kRecovering;
  }
  if (value == "exhausted") {
    return RecoveryState::kExhausted;
  }
  if (value == "stopped") {
    return RecoveryState::kStopped;
  }
  if (value == "unknown") {
    return RecoveryState::kUnknown;
  }
  return std::nullopt;
}

std::string_view RecoveryStateWire(RecoveryState state) {
  switch (state) {
    case RecoveryState::kStarting:
      return "starting";
    case RecoveryState::kAlive:
      return "alive";
    case RecoveryState::kRecovering:
      return "recovering";
    case RecoveryState::kExhausted:
      return "exhausted";
    case RecoveryState::kStopped:
      return "stopped";
    case RecoveryState::kUnknown:
      return "unknown";
  }
}

std::string_view DisplayModeWire(DisplayMode mode) {
  return mode == DisplayMode::kLite ? "lite" : "work";
}

bool IsValidScope(const Scope& scope) {
  return IsLabel(scope.principal) && IsLabel(scope.workspace);
}

std::string DigestHex(std::string_view bytes) {
  return base::HexEncodeLower(crypto::hash::Sha256(bytes));
}

std::optional<Projection> ParseProjection(std::string_view json) {
  if (json.size() > kMaxProjectionBytes) {
    return std::nullopt;
  }
  std::optional<base::DictValue> root =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!root) {
    return std::nullopt;
  }
  const std::optional<int> schema = root->FindInt("schema");
  const std::string* revision = root->FindString("revision");
  if (!schema || *schema != kProjectionSchema || !revision ||
      !IsLabel(*revision)) {
    return std::nullopt;
  }
  Projection projection;
  projection.revision = *revision;
  if (!ParseCards(root->FindList("feed"), kMaxFeedCards, &projection.feed) ||
      !ParseCards(root->FindList("drops"), kMaxDropCards, &projection.drops)) {
    return std::nullopt;
  }
  const base::ListValue* conversations = root->FindList("conversations");
  const base::ListValue* crew = root->FindList("crew");
  if (!conversations || conversations->size() > kMaxConversations || !crew ||
      crew->size() > kMaxCrew) {
    return std::nullopt;
  }
  std::set<std::string> conversation_ids;
  for (const base::Value& item : *conversations) {
    if (!item.is_dict()) {
      return std::nullopt;
    }
    const base::DictValue& row = item.GetDict();
    const std::string* id = row.FindString("id");
    const std::string* title = row.FindString("title");
    if (!id || !title || !IsLabel(*id) || !IsLabel(*title) ||
        !conversation_ids.insert(*id).second) {
      return std::nullopt;
    }
    projection.conversations.push_back(Conversation{*id, *title});
  }
  std::set<std::string> crew_ids;
  for (const base::Value& item : *crew) {
    if (!item.is_dict()) {
      return std::nullopt;
    }
    const base::DictValue& row = item.GetDict();
    const std::string* id = row.FindString("id");
    const std::string* name = row.FindString("name");
    const base::Value* last_seen = row.Find("lastSeen");
    if (!id || !name || !IsLabel(*id) || !IsLabel(*name) || !last_seen ||
        !crew_ids.insert(*id).second) {
      return std::nullopt;
    }
    CrewMember member;
    member.id = *id;
    member.name = *name;
    if (last_seen->is_none()) {
      member.last_seen = std::nullopt;
    } else if (std::optional<double> seen = last_seen->GetIfDouble()) {
      if (!std::isfinite(*seen) || *seen < 0 || *seen > 8.64e15) {
        return std::nullopt;
      }
      member.last_seen = *seen;
    } else {
      return std::nullopt;
    }
    if (const base::Value* online = row.Find("online")) {
      if (!online->is_none() && !online->is_bool()) {
        return std::nullopt;
      }
      member.online = online->is_bool() && online->GetBool();
    }
    projection.crew.push_back(std::move(member));
  }
  return projection;
}

bool IsStartupSurface(const StartupDocument& document, bool allow_dev) {
  if (document.profile_key == 0 || document.off_the_record ||
      !document.primary_main_frame) {
    return false;
  }
  return chrome::IsMagicanStartupUrl(DocumentUrl(document), allow_dev);
}

bool IsFeedFirstDocument(const StartupDocument& document, bool allow_dev) {
  if (document.profile_key == 0 || document.off_the_record ||
      !document.primary_main_frame) {
    return false;
  }
  return chrome::IsMagicanFeedFirstUrl(DocumentUrl(document), allow_dev);
}

}  // namespace magican::startup
