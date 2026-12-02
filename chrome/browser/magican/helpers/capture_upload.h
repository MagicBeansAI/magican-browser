// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_CAPTURE_UPLOAD_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_CAPTURE_UPLOAD_H_

#include <string>

#include "chrome/browser/magican/helpers/desktop_duties.h"

namespace magican::helpers {

// Worker-owned receiver for one HUD capture on the signed connection.
class CaptureUpload {
 public:
  CaptureUpload(scoped_refptr<DesktopDutyQueue> queue,
                ScreenCaptureStager stage,
                std::string lease);
  ~CaptureUpload();

  void OnChunk(const base::DictValue& payload);

 private:
  scoped_refptr<DesktopDutyQueue> queue_;
  ScreenCaptureStager stage_;
  const std::string lease_;
  base::TimeTicks expires_;
  std::string id_;
  std::string completed_id_;
  std::string base64_;
  base::DictValue metadata_;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_CAPTURE_UPLOAD_H_
