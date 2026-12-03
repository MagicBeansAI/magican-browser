// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_replay.h"

#include <algorithm>
#include <set>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"

namespace magican::apps_owner {
namespace {

constexpr size_t kJournalBytes = 2 * 1024 * 1024;
constexpr size_t kMaxNonces = 4096;
// magician-app-contract/src/macos_host.rs permits 30 s plus 5 s issuance skew.
constexpr int64_t kMaxFutureMs = 35'000;

bool ValidNonce(std::string_view nonce) {
  return !nonce.empty() && nonce.size() <= 192 &&
         std::ranges::all_of(nonce, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) ||
                  std::string_view("_-.:/@#").find(ch) !=
                      std::string_view::npos;
         });
}

std::optional<int64_t> ReadTime(const base::DictValue& record,
                                std::string_view key) {
  const auto* text = record.FindString(key);
  int64_t time = 0;
  if (!text || !base::StringToInt64(*text, &time) || time <= 0 ||
      base::NumberToString(time) != *text) {
    return std::nullopt;
  }
  return time;
}

std::optional<VerifiedMacosNonce> ReadEntry(const base::DictValue& entry) {
  if (entry.size() != 3) {
    return std::nullopt;
  }
  const auto* epoch_text = entry.FindString("epoch");
  const auto* nonce = entry.FindString("nonce");
  const auto expires_at = ReadTime(entry, "expires_at_ms");
  uint64_t epoch = 0;
  if (!epoch_text || !base::StringToUint64(*epoch_text, &epoch) ||
      base::NumberToString(epoch) != *epoch_text || !nonce ||
      !ValidNonce(*nonce) || !expires_at) {
    return std::nullopt;
  }
  return VerifiedMacosNonce{epoch, *nonce, *expires_at};
}

base::expected<base::ListValue, ReplayError> RetainLiveNonces(
    std::string_view contents,
    VerifiedMacosNonce candidate,
    int64_t now_ms) {
  const auto journal =
      base::JSONReader::ReadDict(contents, base::JSON_PARSE_RFC);
  if (!journal || journal->size() != 3 || journal->FindInt("version") != 1 ||
      base::WriteJson(*journal) != contents) {
    return base::unexpected(ReplayError::kInvalidJournal);
  }
  const auto clock = ReadTime(*journal, "clock_ms");
  const auto* entries = journal->FindList("nonces");
  if (!clock || now_ms < *clock || !entries || entries->size() > kMaxNonces) {
    return base::unexpected(ReplayError::kInvalidJournal);
  }
  base::ListValue live;
  std::set<std::pair<uint64_t, std::string_view>> seen;
  for (const auto& value : *entries) {
    const auto* entry = value.GetIfDict();
    const auto parsed = entry ? ReadEntry(*entry) : std::nullopt;
    if (!parsed || parsed->expires_at_ms <= *clock ||
        parsed->expires_at_ms - *clock > kMaxFutureMs ||
        !seen.emplace(parsed->epoch, parsed->nonce).second) {
      return base::unexpected(ReplayError::kInvalidJournal);
    }
    if (parsed->expires_at_ms > now_ms) {
      if (parsed->epoch == candidate.epoch &&
          parsed->nonce == candidate.nonce) {
        return base::unexpected(ReplayError::kReplayOrCapacity);
      }
      live.Append(entry->Clone());
    }
  }
  return live;
}

}  // namespace

base::expected<std::string, ReplayError> AppendMacosNonce(
    std::optional<std::string_view> journal,
    VerifiedMacosNonce permit,
    int64_t now_ms) {
  if (now_ms <= 0 || !ValidNonce(permit.nonce) ||
      permit.expires_at_ms <= now_ms ||
      permit.expires_at_ms - now_ms > kMaxFutureMs) {
    return base::unexpected(ReplayError::kInvalidPermit);
  }
  base::ListValue nonces;
  if (journal) {
    if (journal->size() > kJournalBytes) {
      return base::unexpected(ReplayError::kInvalidJournal);
    }
    auto live = RetainLiveNonces(*journal, permit, now_ms);
    if (!live) {
      return base::unexpected(live.error());
    }
    nonces = std::move(*live);
  }
  if (nonces.size() >= kMaxNonces) {
    return base::unexpected(ReplayError::kReplayOrCapacity);
  }

  base::DictValue entry;
  entry.Set("epoch", base::NumberToString(permit.epoch));
  entry.Set("expires_at_ms", base::NumberToString(permit.expires_at_ms));
  entry.Set("nonce", permit.nonce);
  nonces.Append(std::move(entry));

  base::DictValue next;
  next.Set("version", 1);
  next.Set("clock_ms", base::NumberToString(now_ms));
  next.Set("nonces", std::move(nonces));
  auto encoded = base::WriteJson(next);
  if (!encoded || encoded->size() > kJournalBytes) {
    return base::unexpected(ReplayError::kStorage);
  }
  return std::move(*encoded);
}

base::expected<void, ReplayError> ConsumeMacosNonce(const OwnerStore& owner,
                                                    VerifiedMacosNonce permit,
                                                    int64_t now_ms) {
  const auto& directory = owner.coordination();
  const auto stored = directory.Read(kMacosReplayJournal, kJournalBytes);
  if (!stored.has_value()) {
    return base::unexpected(ReplayError::kStorage);
  }
  const auto journal =
      *stored ? std::optional<std::string_view>(**stored) : std::nullopt;
  const auto next = AppendMacosNonce(journal, permit, now_ms);
  if (!next) {
    return base::unexpected(next.error());
  }
  if (!directory.Replace(kMacosReplayJournal, *next, kJournalBytes)) {
    return base::unexpected(ReplayError::kStorage);
  }
  return base::ok();
}

}  // namespace magican::apps_owner
