// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_MOMENT_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_MOMENT_H_

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace magican::em {

// The body of POST /api/magician/v2/magic/browser/moments. `source` is not
// a field: the engine sets source to "browser" and ignores a body value.
// No offer id or consent. Ambient moments carry the URL and title, plus
// the applicable dwell duration or terminal video position.
enum class MomentKind {
  kSelect,
  kEmailSelected,
  kChatSelected,
  kEmailOpened,
  kChatOpened,
  kDwell,
  kArticleDone,
  kVideoEnded,
};

bool IsSelectionMoment(MomentKind kind);
bool IsCorrespondenceOpenMoment(MomentKind kind);
inline constexpr size_t kMaxVisibleExcerptBytes = 4000;
bool IsValidVisibleExcerpt(std::string_view text);

inline constexpr int kMaxVideoPositionMs = 24 * 60 * 60 * 1000;

enum class Loudness { kQuiet, kGraded, kBold };
std::string_view LoudnessName(Loudness loudness);
std::optional<Loudness> ParseLoudness(std::string_view name);

struct MomentDraft {
  MomentKind kind = MomentKind::kSelect;
  std::string moment_id;
  std::string tab_id;
  int generation = 0;
  std::string url;
  std::string title;
  std::string selection;
  std::string excerpt;
  int dwell_ms = 0;
  int video_position_ms = 0;
  Loudness loudness = Loudness::kGraded;
};

// nullopt when a field breaks the contract. The caller wipes `draft`'s
// text either way. Over-cap text is refused here, not clipped again.
std::optional<std::string> BuildMomentJson(const MomentDraft& draft);


enum class IngressDisposition {
  kAccept,
  kDrop,
  kRetry,
};

// 202 accepts. 429, 503 and a transport failure may be retried once.
// 400, 401, 403 and 409 are dropped and never retried. `net_error` is a
// net::Error. net::OK is 0.
IngressDisposition ClassifyIngress(int net_error, int http_status);

// Closed set for POST /api/magician/v2/magic/browser/revoke.
bool IsRevokeReason(std::string_view reason);

// `all` revokes every moment this broker sent for the scope.
std::optional<std::string> BuildRevokeJson(std::string_view tab_id,
                                           int generation,
                                           std::string_view reason,
                                           bool all);

// The `error` string of an ingress JSON body, or empty when there is none.
std::string IngressErrorCode(std::string_view body);

// In-memory send queue. Cap 8. A full queue drops the new body. Dropped
// and popped bodies are wiped. Nothing here is written to disk.
struct QueuedMoment {
  std::string tab_id;
  int generation = 0;
  // Browser-owned primary document. Not part of the JSON body.
  std::string document_key;
  std::string moment_id;
  std::string body;
  bool retried = false;
  // For ambient moments, the profile quiet period starts when this
  // body's upload starts. Select leaves it false.
  bool ambient = false;
  // Nonzero only for a notice authorised by this opt-in epoch.
  uint64_t correspondence_epoch = 0;
  // The reservation this body took. Dispatch and discard use this id.
  // Select leaves it 0. A later body on the same tab has its own id.
  uint64_t flight = 0;
  // Digest of the admitted selection, kept native for result provenance.
  std::string selection_sha256;
};

class MomentQueue {
 public:
  static constexpr size_t kCap = 8;

  MomentQueue();
  MomentQueue(const MomentQueue&);
  MomentQueue& operator=(const MomentQueue&);
  MomentQueue(MomentQueue&&);
  MomentQueue& operator=(MomentQueue&&);
  ~MomentQueue();

  bool Push(QueuedMoment item);
  std::vector<std::string> MomentIdsForTab(std::string_view tab_id) const;
  void DropTab(std::string_view tab_id);
  void DropAll();
  QueuedMoment* Front();
  void PopFront();
  size_t size() const { return items_.size(); }
  bool empty() const { return items_.empty(); }

 private:
  std::deque<QueuedMoment> items_;
};

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_MOMENT_H_
