// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/capture_upload.h"

#include <optional>
#include <utility>

#include "base/base64.h"
#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/numerics/byte_conversions.h"
#include "base/uuid.h"
#include "chrome/browser/magican/menus/visible_tab_capture.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/gfx/codec/jpeg_codec.h"
#include "ui/gfx/codec/png_codec.h"

namespace magican::helpers {
namespace {

void PostScreenCaptureResult(DesktopDutyQueue &queue, std::string id,
                             std::string lease,
                             std::optional<base::DictValue> staged,
                             std::string_view error,
                             base::RepeatingCallback<bool()> authorize = {}) {
  auto body = base::DictValue()
                  .Set("lease", std::move(lease))
                  .Set("request_id", std::move(id))
                  .Set("capture_enabled", true);
  if (staged) {
    body.Set("capture", std::move(*staged));
  } else {
    body.Set("error", error);
  }
  queue.Push({.method = "desktop.screen_capture_present",
              .body = std::move(body),
              .expires = base::TimeTicks::Now() + base::Seconds(3),
              .reply = {},
              .authorize_screen_capture = std::move(authorize)});
}

DesktopRouteReply RegionPreviewUnavailable() {
  return {503, base::DictValue().Set("error", "screen_preview_unavailable")};
}

void CompleteRegionPreview(scoped_refptr<DesktopDutyQueue> queue,
                           std::string encoded,
                           base::RepeatingCallback<bool()> authorize,
                           base::TimeTicks deadline,
                           DesktopRouteCallback reply) {
  const auto is_current = [&] {
    return queue->connected() && base::TimeTicks::Now() < deadline &&
           authorize && authorize.Run() && base::TimeTicks::Now() < deadline;
  };
  std::string bytes;
  if (!is_current() || !base::Base64Decode(encoded, &bytes) ||
      bytes.size() < 24 || bytes.size() > kCaptureMaxBytes ||
      bytes.compare(0, 8, "\x89PNG\r\n\x1a\n", 8) != 0 ||
      bytes.compare(12, 4, "IHDR") != 0) {
    std::move(reply).Run(RegionPreviewUnavailable());
    return;
  }
  // The signed helper bounds its capture to a 900 px long edge. Check the
  // declared PNG size before allocating a bitmap, even on the trusted pipe.
  const auto png = base::as_byte_span(bytes);
  const uint32_t width = base::U32FromBigEndian(png.subspan<16, 4>());
  const uint32_t height = base::U32FromBigEndian(png.subspan<20, 4>());
  if (!width || !height || width > 900 || height > 900) {
    std::move(reply).Run(RegionPreviewUnavailable());
    return;
  }
  const SkBitmap bitmap = gfx::PNGCodec::Decode(png);
  if (bitmap.drawsNothing()) {
    std::move(reply).Run(RegionPreviewUnavailable());
    return;
  }
  const auto jpeg = gfx::JPEGCodec::Encode(bitmap, 75);
  if (!jpeg || jpeg->empty() || jpeg->size() > menus::kVisibleTabJpegMaxBytes ||
      !is_current()) {
    std::move(reply).Run(RegionPreviewUnavailable());
    return;
  }
  std::move(reply).Run({200, base::DictValue()
                                 .Set("data", base::Base64Encode(*jpeg))
                                 .Set("width", bitmap.width())
                                 .Set("height", bitmap.height())});
}

void Complete(scoped_refptr<DesktopDutyQueue> queue, std::string id,
              std::string lease, ScreenCaptureStager stage,
              base::DictValue metadata, std::string encoded, bool present,
              base::RepeatingCallback<bool()> authorize,
              std::optional<ScreenCaptureScope> scope,
              base::TimeTicks deadline) {
  const auto capture_current = [&] {
    return queue->connected() &&
           (!scope || (authorize && base::TimeTicks::Now() < deadline &&
                       authorize.Run() && base::TimeTicks::Now() < deadline));
  };
  if (!capture_current()) {
    return;
  }
  std::string bytes;
  std::optional<base::DictValue> staged;
  if (base::Base64Decode(encoded, &bytes) && !bytes.empty() &&
      bytes.size() <= kCaptureMaxBytes) {
    if (!capture_current()) {
      return;
    }
    staged = stage.Run(std::move(metadata), std::move(bytes), scope, authorize);
  }
  if (!capture_current() || (scope && !staged)) {
    return;
  }
  if (present) {
    PostScreenCaptureResult(*queue, std::move(id), std::move(lease),
                            std::move(staged), "screen_staging_failed",
                            std::move(authorize));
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
                             std::string lease,
                             scoped_refptr<base::TaskRunner> staging_runner)
    : queue_(std::move(queue)),
      stage_(std::move(stage)),
      lease_(std::move(lease)),
      staging_runner_(std::move(staging_runner)) {}

CaptureUpload::~CaptureUpload() {
  RefuseRegionPreview();
}

void CaptureUpload::RefuseRegionPreview() {
  authorize_region_.Reset();
  region_scope_.reset();
  if (region_cancelled_) {
    region_cancelled_->data.Set();
    region_cancelled_.reset();
  }
  region_selected_ = false;
  region_admitted_ = false;
  if (region_preview_) {
    std::move(region_preview_).Run(RegionPreviewUnavailable());
  }
}

void CaptureUpload::ArmScreenCapture(
    std::string id, DesktopRouteCallback region_preview,
    base::RepeatingCallback<bool()> authorize_region,
    std::optional<ScreenCaptureScope> scope,
    bool needs_region_selection) {
  RefuseRegionPreview();
  needs_region_selection_ = needs_region_selection;
  region_preview_ = std::move(region_preview);
  authorize_region_ = std::move(authorize_region);
  region_scope_ = std::move(scope);
  screen_id_ = std::move(id);
  screen_deadline_ = base::TimeTicks::Now() + base::Minutes(2);
  if (region_scope_) {
    region_cancelled_ =
        base::MakeRefCounted<base::RefCountedData<base::AtomicFlag>>();
    authorize_region_ = base::BindRepeating(
        [](scoped_refptr<base::RefCountedData<base::AtomicFlag>> cancelled,
           base::TimeTicks deadline, base::RepeatingCallback<bool()> check) {
          return !cancelled->data.IsSet() &&
                 base::TimeTicks::Now() < deadline && check && check.Run() &&
                 !cancelled->data.IsSet() && base::TimeTicks::Now() < deadline;
        },
        region_cancelled_, screen_deadline_, std::move(authorize_region_));
  }
  screen_settled_ = false;
  if (presenting_) {
    id_.clear();
    base64_.clear();
    metadata_.clear();
  }
}

std::optional<CaptureUpload::RegionDecision>
CaptureUpload::NextRegionDecision() {
  if ((!region_preview_ && !region_scope_) || screen_settled_) {
    return std::nullopt;
  }
  if (!authorize_region_ || base::TimeTicks::Now() >= screen_deadline_ ||
      !authorize_region_.Run() || base::TimeTicks::Now() >= screen_deadline_) {
    const bool notify_picker = needs_region_selection_;
    RegionDecision decision{std::exchange(screen_id_, {}), false};
    if (presenting_) {
      id_.clear();
      base64_.clear();
      metadata_.clear();
    }
    RefuseRegionPreview();
    if (notify_picker) {
      return decision;
    }
    return std::nullopt;
  }
  if (needs_region_selection_ && region_selected_ && !region_admitted_) {
    region_admitted_ = true;
    return RegionDecision{screen_id_, true};
  }
  return std::nullopt;
}

void CaptureUpload::OnRegionSelected(const base::DictValue& payload) {
  const auto* id = payload.FindString("capture_id");
  const auto* lease = payload.FindString("lease");
  if ((region_preview_ || region_scope_) && id && *id == screen_id_ && lease &&
      *lease == lease_) {
    region_selected_ = true;
  }
}

bool CaptureUpload::TakeScreenCaptureResult(std::string_view id) {
  if (id.empty() || id != screen_id_ ||
      base::TimeTicks::Now() >= screen_deadline_) {
    return false;
  }
  screen_id_.clear();
  RefuseRegionPreview();
  return true;
}

void CaptureUpload::OnScreenCaptureFailure(const base::DictValue& payload) {
  const auto* id = payload.FindString("capture_id");
  const auto* lease = payload.FindString("lease");
  const auto* error = payload.FindString("error");
  if (!queue_ || !id || id->empty() || *id != screen_id_ || !lease ||
      *lease != lease_ || !error || screen_settled_ ||
      base::TimeTicks::Now() >= screen_deadline_) {
    return;
  }
  screen_settled_ = true;
  if (region_preview_ || region_scope_) {
    screen_id_.clear();
    if (presenting_) {
      id_.clear();
      base64_.clear();
      metadata_.clear();
    }
    RefuseRegionPreview();
    return;
  }
  PostScreenCaptureResult(*queue_, *id, lease_, std::nullopt, *error);
}

void CaptureUpload::OnChunk(const base::DictValue& payload, bool present) {
  if (!queue_ || (!stage_ && !(present && region_preview_))) {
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
  if (present &&
      (*id != screen_id_ || screen_settled_ || now >= screen_deadline_ ||
       ((region_preview_ || region_scope_) &&
        ((needs_region_selection_ && !region_admitted_) ||
         !authorize_region_ || !authorize_region_.Run() ||
         base::TimeTicks::Now() >= screen_deadline_)))) {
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
    screen_settled_ = true;
  }
  if (present && region_preview_) {
    screen_id_.clear();
    id_.clear();
    metadata_.clear();
    auto [render, refuse] = base::SplitOnceCallback(std::move(region_preview_));
    auto authorize = std::move(authorize_region_);
    RefuseRegionPreview();
    if (!staging_runner_->PostTask(
            FROM_HERE,
            base::BindOnce(&CompleteRegionPreview, queue_,
                           std::exchange(base64_, {}), std::move(authorize),
                           screen_deadline_, std::move(render)))) {
      std::move(refuse).Run(RegionPreviewUnavailable());
    }
    return;
  }
  // Keep the scoped authority alive on the staging worker. A different
  // capture request must not inherit this image or its admission.
  auto scope = present ? std::exchange(region_scope_, {}) : std::nullopt;
  auto authorize = scope ? std::exchange(authorize_region_, {})
                         : base::RepeatingCallback<bool()>();
  // The engine round trip must not hold up helper heartbeats and voice.
  staging_runner_->PostTask(
      FROM_HERE,
      base::BindOnce(&Complete, queue_, std::exchange(id_, {}), lease_, stage_,
                     std::exchange(metadata_, {}), std::exchange(base64_, {}),
                     present, std::move(authorize), std::move(scope),
                     screen_deadline_));
}

}  // namespace magican::helpers
