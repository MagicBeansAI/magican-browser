// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/capture_upload.h"

#include <utility>

#include "base/base64.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/task/thread_pool.h"
#include "base/uuid.h"

namespace magican::helpers {
namespace {

void Complete(scoped_refptr<DesktopDutyQueue> queue,
              std::string id,
              std::string lease,
              ScreenCaptureStager stage,
              base::DictValue metadata,
              std::string encoded,
              bool present) {
  if (!queue->connected()) {
    return;
  }
  std::string bytes;
  std::optional<base::DictValue> staged;
  if (base::Base64Decode(encoded, &bytes) && !bytes.empty() &&
      bytes.size() <= kCaptureMaxBytes) {
    staged = stage.Run(std::move(metadata), std::move(bytes));
  }
  if (present) {
    if (staged) {
      queue->Push({"desktop.screen_capture_present",
                   base::DictValue()
                       .Set("lease", std::move(lease))
                       .Set("capture_enabled", true)
                       .Set("capture", std::move(*staged)),
                   base::TimeTicks::Now() + base::Seconds(3), {}});
    }
    return;
  }
  base::DictValue payload;
  payload.Set("capture_id", std::move(id));
  payload.Set("lease", std::move(lease));
  if (staged) {
    payload.Set("capture", std::move(*staged));
  }
  queue->Push({"hud.capture.complete",
               std::move(payload),
               base::TimeTicks::Now() + base::Seconds(3),
               {}});
}

}  // namespace

CaptureUpload::CaptureUpload(scoped_refptr<DesktopDutyQueue> queue,
                             ScreenCaptureStager stage,
                             std::string lease)
    : queue_(std::move(queue)),
      stage_(std::move(stage)),
      lease_(std::move(lease)) {}

CaptureUpload::~CaptureUpload() = default;

void CaptureUpload::ArmScreenCapture(std::string id) {
  screen_id_ = std::move(id);
  screen_deadline_ = base::TimeTicks::Now() + base::Minutes(2);
  if (presenting_) {
    id_.clear();
    base64_.clear();
    metadata_.clear();
  }
}

void CaptureUpload::OnChunk(const base::DictValue& payload, bool present) {
  if (!queue_ || !stage_) {
    return;
  }
  const auto* lease = payload.FindString("lease");
  if (!lease || lease_.empty() || *lease != lease_) {
    return;
  }
  const auto* id = payload.FindString("capture_id");
  const auto* chunk = payload.FindString("base64");
  const auto offset = payload.FindInt("offset");
  const auto done = payload.FindBool("done");
  if (!id || id->size() != 36 || !base::Uuid::ParseLowercase(*id).is_valid() ||
      !chunk || chunk->empty() || chunk->size() > kCaptureChunkBytes ||
      !offset || *offset < 0 || !done) {
    return;
  }

  const auto now = base::TimeTicks::Now();
  if (present && (*id != screen_id_ || now >= screen_deadline_)) {
    return;
  }
  if (!id_.empty() && now >= expires_) {
    id_.clear();
    base64_.clear();
    metadata_.clear();
  }
  if (*offset == 0) {
    if (!id_.empty() || *id == completed_id_) {
      return;
    }
    const auto* metadata = payload.FindDict("metadata");
    if (!metadata) {
      return;
    }
    id_ = *id;
    presenting_ = present;
    expires_ = now + base::Seconds(5);
    base64_.clear();
    metadata_ = metadata->Clone();
  }
  constexpr size_t kMaxEncoded = ((kCaptureMaxBytes + 2) / 3) * 4;
  if (*id != id_ || present != presenting_ ||
      static_cast<size_t>(*offset) != base64_.size() ||
      chunk->size() > kMaxEncoded - base64_.size()) {
    return;
  }
  base64_.append(*chunk);
  if (!*done) {
    return;
  }

  completed_id_ = id_;
  if (present) {
    screen_id_.clear();
  }
  // The engine round trip must not hold up helper heartbeats and voice.
  base::ThreadPool::PostTask(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&Complete, queue_, std::exchange(id_, {}), lease_, stage_,
                     std::exchange(metadata_, {}), std::exchange(base64_, {}),
                     present));
}

}  // namespace magican::helpers
