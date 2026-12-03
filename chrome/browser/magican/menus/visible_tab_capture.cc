// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/visible_tab_capture.h"

#include <optional>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/viz/common/frame_sinks/copy_output_result.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"

namespace magican::menus {

namespace {

void Fail(VisibleTabCaptureCallback callback, std::string reason) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(std::move(callback),
                     base::expected<std::string, std::string>(
                         base::unexpected(std::move(reason)))));
}

std::optional<std::string> EncodePngBase64(
    scoped_refptr<VisibleTabCaptureCancellation> cancellation,
    scoped_refptr<NoAiCancellation> privacy,
    const SkBitmap& bitmap) {
  if (cancellation->data.IsSet() || privacy->data.IsSet()) {
    return std::nullopt;
  }
  // captureVisibleTab does not allow transparency (tabs_api.cc:2584-2586).
  std::optional<std::vector<uint8_t>> png =
      gfx::PNGCodec::EncodeBGRASkBitmap(bitmap,
                                        /*discard_transparency=*/true);
  if (!png || cancellation->data.IsSet() || privacy->data.IsSet()) {
    return std::nullopt;
  }
  return base::Base64Encode(*png);
}

void OnEncoded(base::RepeatingCallback<bool()> still_valid,
               VisibleTabCaptureCallback callback,
               std::optional<std::string> png_base64) {
  if (!still_valid.Run() || !png_base64) {
    std::move(callback).Run(
        base::unexpected(std::string("captureVisibleTab returned no PNG data")));
    return;
  }
  std::move(callback).Run(base::ok(std::move(*png_base64)));
}

void OnBitmap(base::RepeatingCallback<bool()> still_valid,
              scoped_refptr<VisibleTabCaptureCancellation> cancellation,
              scoped_refptr<NoAiCancellation> privacy,
              VisibleTabCaptureCallback callback,
              const SkBitmap& bitmap) {
  if (!still_valid.Run() || bitmap.drawsNothing()) {
    std::move(callback).Run(
        base::unexpected(std::string("Failed to capture tab")));
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::TaskPriority::USER_VISIBLE,
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&EncodePngBase64, std::move(cancellation),
                     std::move(privacy), bitmap),
      base::BindOnce(&OnEncoded, std::move(still_valid), std::move(callback)));
}

}  // namespace

void CaptureVisibleTabPng(
    content::WebContents* contents,
    base::RepeatingCallback<bool()> still_valid,
    scoped_refptr<VisibleTabCaptureCancellation> cancellation,
    VisibleTabCaptureCallback callback) {
  if (!contents || NoAiTab(contents) || !still_valid.Run()) {
    Fail(std::move(callback), "Capture target is no longer current");
    return;
  }
  auto privacy = GetNoAiCancellation(contents);
  still_valid = base::BindRepeating(
      [](const scoped_refptr<NoAiCancellation>& privacy,
         const base::RepeatingCallback<bool()>& current) {
        return !privacy->data.IsSet() && current.Run();
      },
      privacy, std::move(still_valid));
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  // ChromeExtensionsBrowserClient::IsScreenshotRestricted
  // (chrome_extensions_browser_client.cc:849-864) on desktop.
  if (profile->GetPrefs()->GetBoolean(prefs::kDisableScreenshots)) {
    Fail(std::move(callback), "Taking screenshots has been disabled");
    return;
  }
  content::RenderWidgetHostView* view = contents->GetRenderWidgetHostView();
  if (!view) {
    Fail(std::move(callback), "Failed to capture tab: view is invisible");
    return;
  }
  // The copy may answer on another sequence (render_widget_host_view.h:
  // 248-249), so the bitmap comes back to this one first.
  base::OnceCallback<void(const SkBitmap&)> on_bitmap =
      base::BindPostTaskToCurrentDefault(
          base::BindOnce(&OnBitmap, std::move(still_valid), cancellation,
                         privacy, std::move(callback)));
  view->CopyFromSurface(
      gfx::Rect(),        // The whole visible surface.
      gfx::Size(),        // At device scale.
      base::TimeDelta(),  // No timeout, as captureVisibleTab.
      base::BindOnce(
          [](scoped_refptr<VisibleTabCaptureCancellation> cancellation,
             scoped_refptr<NoAiCancellation> privacy,
             const content::CopyFromSurfaceResult& result) {
            if (cancellation->data.IsSet() || privacy->data.IsSet()) {
              return SkBitmap();
            }
            return result.value_or(viz::CopyOutputBitmapWithMetadata()).bitmap;
          },
          std::move(cancellation), std::move(privacy))
          .Then(std::move(on_bitmap)));
}

}  // namespace magican::menus
