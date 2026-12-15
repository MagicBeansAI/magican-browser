// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_moment.h"

#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/notreached.h"
#include "base/values.h"
#include "chrome/browser/magican/everyday_magic/em_detectors.h"
#include "chrome/browser/magican/everyday_magic/em_text.h"
#include "chrome/browser/magican/everyday_magic/em_url.h"
#include "net/base/net_errors.h"
#include "url/gurl.h"

namespace magican::em {
namespace {

constexpr int kMaxDwellMs = 24 * 60 * 60 * 1000;

bool TextOk(std::string_view text, size_t max_scalars, bool allow_empty) {
  const std::optional<size_t> count = ScalarCount(text);
  if (!count || HasControlScalar(text)) {
    return false;
  }
  if (*count > max_scalars) {
    return false;
  }
  return allow_empty || *count > 0;
}

}  // namespace

bool IsSelectionMoment(MomentKind kind) {
  return kind == MomentKind::kSelect || kind == MomentKind::kEmailSelected ||
         kind == MomentKind::kChatSelected;
}

bool IsCorrespondenceOpenMoment(MomentKind kind) {
  return kind == MomentKind::kEmailOpened || kind == MomentKind::kChatOpened;
}

std::string_view LoudnessName(Loudness loudness) {
  switch (loudness) {
    case Loudness::kQuiet:
      return "quiet";
    case Loudness::kGraded:
      return "graded";
    case Loudness::kBold:
      return "bold";
  }
  NOTREACHED();
}

std::optional<Loudness> ParseLoudness(std::string_view name) {
  if (name == "quiet") {
    return Loudness::kQuiet;
  }
  if (name == "graded") {
    return Loudness::kGraded;
  }
  if (name == "bold") {
    return Loudness::kBold;
  }
  return std::nullopt;
}

bool IsValidVisibleExcerpt(std::string_view text) {
  return text.size() <= kMaxVisibleExcerptBytes &&
         TextOk(text, kMaxVisibleExcerptBytes, /*allow_empty=*/false);
}

std::optional<std::string> BuildMomentJson(const MomentDraft& draft) {
  if (!IsOpaqueId(draft.moment_id) || !IsOpaqueId(draft.tab_id) ||
      draft.generation < 0 ||
      (draft.kind != MomentKind::kVideoEnded && draft.video_position_ms != 0)) {
    return std::nullopt;
  }
  const GURL url(draft.url);
  if (!SanitizePageUrl(url) || url.spec() != draft.url) {
    return std::nullopt;
  }
  if (!TextOk(draft.title, kMaxTitleScalars, /*allow_empty=*/true)) {
    return std::nullopt;
  }
  const bool allows_excerpt = draft.kind == MomentKind::kDwell ||
                              draft.kind == MomentKind::kArticleDone ||
                              draft.kind == MomentKind::kVideoEnded;
  if (!draft.excerpt.empty() &&
      (!allows_excerpt || !url.SchemeIs("https") || url.has_query() ||
       url.has_username() || url.has_password() ||
       !IsValidVisibleExcerpt(draft.excerpt))) {
    return std::nullopt;
  }
  base::DictValue body;
  if (!draft.excerpt.empty()) {
    body.Set("excerpt", draft.excerpt);
  }
  body.Set("moment_id", draft.moment_id);
  body.Set("tab_id", draft.tab_id);
  body.Set("generation", draft.generation);
  body.Set("url", draft.url);
  body.Set("title", draft.title);
  switch (draft.kind) {
    case MomentKind::kSelect:
    case MomentKind::kEmailSelected:
    case MomentKind::kChatSelected: {
      if (draft.dwell_ms != 0 ||
          !TextOk(draft.selection, kMaxSelectionScalars, false)) {
        return std::nullopt;
      }
      if (ScalarCount(draft.selection).value_or(0) < kMinSelectionScalars) {
        return std::nullopt;
      }
      const bool mail = draft.kind == MomentKind::kEmailSelected;
      const bool chat = draft.kind == MomentKind::kChatSelected;
      if ((mail && draft.url != "https://mail.google.com/") ||
          (chat && draft.url != "https://web.whatsapp.com/") ||
          ((mail || chat) && !draft.title.empty())) {
        return std::nullopt;
      }
      body.Set("kind", mail ? "email_selected" : chat ? "chat_selected" : "select");
      body.Set("selection", draft.selection);
      if (draft.loudness != Loudness::kGraded) {
        body.Set("loudness", LoudnessName(draft.loudness));
      }
      break;
    }
    case MomentKind::kEmailOpened:
    case MomentKind::kChatOpened: {
      const bool mail = draft.kind == MomentKind::kEmailOpened;
      const std::string_view origin =
          mail ? "https://mail.google.com/" : "https://web.whatsapp.com/";
      if (draft.url != origin || !draft.title.empty() ||
          !draft.selection.empty() || draft.dwell_ms != 0 ||
          draft.loudness != Loudness::kGraded) {
        return std::nullopt;
      }
      body.Set("kind", mail ? "email_opened" : "chat_opened");
      break;
    }
    case MomentKind::kDwell:
      if (!draft.selection.empty() || draft.dwell_ms < 40000 ||
          draft.dwell_ms > kMaxDwellMs) {
        return std::nullopt;
      }
      body.Set("kind", "dwell");
      body.Set("dwell_ms", draft.dwell_ms);
      break;
    case MomentKind::kArticleDone:
      if (!draft.selection.empty() || draft.dwell_ms != 0) {
        return std::nullopt;
      }
      body.Set("kind", "article_done");
      break;
    case MomentKind::kVideoEnded:
      if (!draft.selection.empty() || draft.dwell_ms != 0 ||
          draft.video_position_ms <= 0 ||
          draft.video_position_ms > kMaxVideoPositionMs) {
        return std::nullopt;
      }
      body.Set("kind", "video_ended");
      body.Set("video_position_ms", draft.video_position_ms);
      break;
  }
  return base::WriteJson(body);
}

IngressDisposition ClassifyIngress(int net_error, int http_status) {
  if (net_error != net::OK) {
    return IngressDisposition::kRetry;
  }
  if (http_status == 202) {
    return IngressDisposition::kAccept;
  }
  if (http_status == 429 || http_status == 503) {
    return IngressDisposition::kRetry;
  }
  return IngressDisposition::kDrop;
}

bool IsRevokeReason(std::string_view reason) {
  return reason == "navigated" || reason == "tab_closed" ||
         reason == "discarded" || reason == "excluded" || reason == "em_off" ||
         reason == "scope_change";
}

std::optional<std::string> BuildRevokeJson(std::string_view tab_id,
                                           int generation,
                                           std::string_view reason,
                                           bool all) {
  if (!IsRevokeReason(reason)) {
    return std::nullopt;
  }
  base::DictValue body;
  body.Set("reason", std::string(reason));
  if (all) {
    body.Set("all", true);
  } else {
    if (!IsOpaqueId(tab_id) || generation < 0) {
      return std::nullopt;
    }
    body.Set("tab_id", std::string(tab_id));
    body.Set("generation", generation);
  }
  return base::WriteJson(body);
}

std::string IngressErrorCode(std::string_view body) {
  const std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  if (!dict) {
    return std::string();
  }
  const std::string* error = dict->FindString("error");
  return error ? *error : std::string();
}

MomentQueue::MomentQueue() = default;
MomentQueue::MomentQueue(const MomentQueue&) = default;
MomentQueue& MomentQueue::operator=(const MomentQueue&) = default;
MomentQueue::MomentQueue(MomentQueue&&) = default;
MomentQueue& MomentQueue::operator=(MomentQueue&&) = default;
MomentQueue::~MomentQueue() = default;

std::vector<std::string> MomentQueue::MomentIdsForTab(
    std::string_view tab_id) const {
  std::vector<std::string> ids;
  for (const QueuedMoment& item : items_) {
    if (item.tab_id == tab_id) {
      ids.push_back(item.moment_id);
    }
  }
  return ids;
}

bool MomentQueue::Push(QueuedMoment item) {
  if (item.body.empty() || item.moment_id.empty() || items_.size() >= kCap) {
    Wipe(&item.body);
    return false;
  }
  items_.push_back(std::move(item));
  return true;
}

void MomentQueue::DropTab(std::string_view tab_id) {
  std::deque<QueuedMoment> kept;
  for (QueuedMoment& item : items_) {
    if (item.tab_id == tab_id) {
      Wipe(&item.body);
      continue;
    }
    kept.push_back(std::move(item));
  }
  items_ = std::move(kept);
}

void MomentQueue::DropAll() {
  for (QueuedMoment& item : items_) {
    Wipe(&item.body);
  }
  items_.clear();
}

QueuedMoment* MomentQueue::Front() {
  return items_.empty() ? nullptr : &items_.front();
}

void MomentQueue::PopFront() {
  if (items_.empty()) {
    return;
  }
  Wipe(&items_.front().body);
  items_.pop_front();
}

}  // namespace magican::em
