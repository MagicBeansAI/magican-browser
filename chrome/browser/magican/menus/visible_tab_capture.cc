// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/visible_tab_capture.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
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
#include "skia/ext/image_operations.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/gfx/codec/jpeg_codec.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"

namespace magican::menus {

namespace {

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

using BitmapHandler =
    base::OnceCallback<void(base::RepeatingCallback<bool()>,
                            scoped_refptr<VisibleTabCaptureCancellation>,
                            scoped_refptr<NoAiCancellation>,
                            const SkBitmap&)>;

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

void OnBitmap(VisibleTabCaptureCallback callback,
              base::RepeatingCallback<bool()> still_valid,
              scoped_refptr<VisibleTabCaptureCancellation> cancellation,
              scoped_refptr<NoAiCancellation> privacy,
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

// Long edge at most kVisibleTabJpegMaxEdge, then the highest quality whose
// JPEG fits kVisibleTabJpegMaxBytes. Runs on the thread pool.
std::optional<VisibleTabJpeg> EncodeJpegBase64(
    scoped_refptr<VisibleTabCaptureCancellation> cancellation,
    scoped_refptr<NoAiCancellation> privacy,
    const SkBitmap& bitmap) {
  if (cancellation->data.IsSet() || privacy->data.IsSet()) {
    return std::nullopt;
  }
  SkBitmap scaled = bitmap;
  const int long_edge = std::max(bitmap.width(), bitmap.height());
  if (long_edge > kVisibleTabJpegMaxEdge) {
    const double factor = static_cast<double>(kVisibleTabJpegMaxEdge) / long_edge;
    scaled = skia::ImageOperations::Resize(
        bitmap, skia::ImageOperations::RESIZE_BEST,
        std::max(1, static_cast<int>(std::lround(bitmap.width() * factor))),
        std::max(1, static_cast<int>(std::lround(bitmap.height() * factor))));
  }
  for (int quality : {80, 65, 50, 35, 20}) {
    if (cancellation->data.IsSet() || privacy->data.IsSet()) {
      return std::nullopt;
    }
    std::optional<std::vector<uint8_t>> jpeg =
        gfx::JPEGCodec::Encode(scaled, quality);
    if (jpeg && jpeg->size() <= kVisibleTabJpegMaxBytes) {
      if (cancellation->data.IsSet() || privacy->data.IsSet()) {
        return std::nullopt;
      }
      return VisibleTabJpeg{base::Base64Encode(*jpeg), scaled.width(),
                            scaled.height()};
    }
  }
  return std::nullopt;
}

void OnJpegEncoded(base::RepeatingCallback<bool()> still_valid,
                   VisibleTabJpegCallback callback,
                   std::optional<VisibleTabJpeg> jpeg) {
  if (!still_valid.Run() || !jpeg) {
    std::move(callback).Run(
        base::unexpected(std::string("The capture could not be encoded")));
    return;
  }
  std::move(callback).Run(base::ok(std::move(*jpeg)));
}

void OnJpegBitmap(VisibleTabJpegCallback callback,
                  base::RepeatingCallback<bool()> still_valid,
                  scoped_refptr<VisibleTabCaptureCancellation> cancellation,
                  scoped_refptr<NoAiCancellation> privacy,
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
      base::BindOnce(&EncodeJpegBase64, std::move(cancellation),
                     std::move(privacy), bitmap),
      base::BindOnce(&OnJpegEncoded, std::move(still_valid),
                     std::move(callback)));
}

// The refusals and the surface copy shared by the PNG and JPEG captures.
// `fail` is told why nothing was captured, on a later task.
void CaptureBitmap(content::WebContents* contents,
                   base::RepeatingCallback<bool()> still_valid,
                   scoped_refptr<VisibleTabCaptureCancellation> cancellation,
                   base::OnceCallback<void(std::string)> fail,
                   BitmapHandler handler) {
  if (!contents || NoAiTab(contents) || !still_valid.Run()) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(std::move(fail),
                                  std::string("Capture target is no longer current")));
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
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(std::move(fail),
                                  std::string("Taking screenshots has been disabled")));
    return;
  }
  content::RenderWidgetHostView* view = contents->GetRenderWidgetHostView();
  if (!view) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(std::move(fail),
                                  std::string("Failed to capture tab: view is invisible")));
    return;
  }
  // The copy may answer on another sequence (render_widget_host_view.h:
  // 248-249), so the bitmap comes back to this one first.
  base::OnceCallback<void(const SkBitmap&)> on_bitmap =
      base::BindPostTaskToCurrentDefault(base::BindOnce(
          std::move(handler), still_valid, cancellation, privacy));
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

}  // namespace

void CaptureVisibleTabPng(
    content::WebContents* contents,
    base::RepeatingCallback<bool()> still_valid,
    scoped_refptr<VisibleTabCaptureCancellation> cancellation,
    VisibleTabCaptureCallback callback) {
  auto [on_fail, on_done] = base::SplitOnceCallback(std::move(callback));
  CaptureBitmap(contents, std::move(still_valid), std::move(cancellation),
                base::BindOnce(
                    [](VisibleTabCaptureCallback callback, std::string reason) {
                      std::move(callback).Run(base::unexpected(std::move(reason)));
                    },
                    std::move(on_fail)),
                base::BindOnce(&OnBitmap, std::move(on_done)));
}

void CaptureVisibleTabJpeg(
    content::WebContents* contents,
    base::RepeatingCallback<bool()> still_valid,
    scoped_refptr<VisibleTabCaptureCancellation> cancellation,
    VisibleTabJpegCallback callback) {
  auto [on_fail, on_done] = base::SplitOnceCallback(std::move(callback));
  CaptureBitmap(contents, std::move(still_valid), std::move(cancellation),
                base::BindOnce(
                    [](VisibleTabJpegCallback callback, std::string reason) {
                      std::move(callback).Run(base::unexpected(std::move(reason)));
                    },
                    std::move(on_fail)),
                base::BindOnce(&OnJpegBitmap, std::move(on_done)));
}

}  // namespace magican::menus
