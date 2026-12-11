// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_DROP_LITE_DROP_LITE_MEDIA_H_
#define CHROME_BROWSER_MAGICAN_DROP_LITE_DROP_LITE_MEDIA_H_

#include <deque>
#include <memory>
#include <string>

#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/magican/drop_lite/drop_lite_document.h"

namespace magican::drop_lite {

struct DropLiteDocument::NativeMedia {
  explicit NativeMedia(base::WeakPtr<DropLiteDocument> owner);
  ~NativeMedia();

  static bool IsWindowActive(content::WebContents& contents);
  bool Play(const std::string& text);
  bool IsSpeaking() const;
  void Stop();
#if BUILDFLAG(IS_MAC)
  void ResetCaptureGesture();
#endif

  std::deque<std::string> speech_queue;
  base::OneShotTimer listen_deadline;

 private:
  struct Platform;
  std::unique_ptr<Platform> platform_;
#if BUILDFLAG(IS_MAC)
  base::WeakPtr<DropLiteDocument> owner_;
#endif
};

}  // namespace magican::drop_lite

#endif  // CHROME_BROWSER_MAGICAN_DROP_LITE_DROP_LITE_MEDIA_H_
