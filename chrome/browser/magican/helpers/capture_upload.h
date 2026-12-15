// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_CAPTURE_UPLOAD_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_CAPTURE_UPLOAD_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/synchronization/atomic_flag.h"
#include "base/task/task_runner.h"
#include "chrome/browser/magican/helpers/desktop_duties.h"

namespace magican::helpers {

// Worker-owned receiver for HUD attachments and native screen chords.
class CaptureUpload {
 public:
  CaptureUpload(scoped_refptr<DesktopDutyQueue> queue,
                ScreenCaptureStager stage,
                std::string lease,
                scoped_refptr<base::TaskRunner> staging_runner);
  ~CaptureUpload();

  void ArmScreenCapture(std::string id,
                        DesktopRouteCallback region_preview = {},
                        base::RepeatingCallback<bool()> authorize_region = {},
                        std::optional<ScreenCaptureScope> scope = std::nullopt,
                        bool needs_region_selection = true);
  struct RegionDecision {
    std::string id;
    bool allow;
  };
  std::optional<RegionDecision> NextRegionDecision();
  void OnRegionSelected(const base::DictValue& payload);
  bool TakeScreenCaptureResult(std::string_view id);
  void OnScreenCaptureFailure(const base::DictValue& payload);
  void OnChunk(const base::DictValue& payload, bool present = false);

 private:
  void RefuseRegionPreview();
  scoped_refptr<DesktopDutyQueue> queue_;
  ScreenCaptureStager stage_;
  const std::string lease_;
  const scoped_refptr<base::TaskRunner> staging_runner_;
  std::string screen_id_;
  base::TimeTicks screen_deadline_;
  bool screen_settled_ = false;
  DesktopRouteCallback region_preview_;
  base::RepeatingCallback<bool()> authorize_region_;
  std::optional<ScreenCaptureScope> region_scope_;
  scoped_refptr<base::RefCountedData<base::AtomicFlag>> region_cancelled_;
  bool needs_region_selection_ = true;
  bool region_selected_ = false;
  bool region_admitted_ = false;
  bool presenting_ = false;
  base::TimeTicks expires_;
  std::string id_;
  std::string completed_id_;
  std::string base64_;
  base::DictValue metadata_;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_CAPTURE_UPLOAD_H_
