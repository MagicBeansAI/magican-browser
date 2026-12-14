// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_THREAD_BINDING_BINDING_CAPTURE_H_
#define CHROME_BROWSER_MAGICAN_THREAD_BINDING_BINDING_CAPTURE_H_

#include <cstdint>
#include <memory>
#include <optional>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "chrome/common/magican_thread_binding.mojom.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents_observer.h"
#include "url/gurl.h"

class BrowserWindowInterface;

namespace content {
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace magican {

class ThreadBindingCapture;
using ThreadBindingCallback =
    base::OnceCallback<void(std::unique_ptr<ThreadBindingCapture>)>;

// The source identity stays in the browser. Only the snapshot may be
// published. Native callers recheck the captured document, and require
// IsActive() for actions bound to the foreground tab.
class ThreadBindingCapture : public content::WebContentsObserver {
 public:
  ThreadBindingCapture(const ThreadBindingCapture&) = delete;
  ThreadBindingCapture& operator=(const ThreadBindingCapture&) = delete;
  ~ThreadBindingCapture() override;

  const chrome::mojom::ThreadBindingSnapshot* snapshot() const {
    return snapshot_.get();
  }

  // Null once the tab, window or captured document changed.
  content::WebContents* SourceIfCurrent() const;
  bool IsActive() const;
  int64_t source_navigation_id() const { return navigation_id_; }
  void SetInvalidatedCallback(base::RepeatingClosure callback);

 private:
  friend void CaptureThreadBinding(content::WebContents& source,
                                   content::RenderFrameHost* selection_frame,
                                   bool require_selection,
                                   bool keep_on_tab_switch,
                                   ThreadBindingCallback callback);

  ThreadBindingCapture(content::RenderFrameHost& main_frame,
                       BrowserWindowInterface& window,
                       chrome::mojom::ThreadBindingSnapshotPtr snapshot);
  static void FinishSelection(std::unique_ptr<ThreadBindingCapture> capture,
                              content::WeakDocumentPtr frame,
                              int64_t frame_navigation_id,
                              GURL frame_url,
                              bool require_selection,
                              bool keep_on_tab_switch,
                              ThreadBindingCallback callback,
                              std::optional<base::DictValue> result);

  void DidFinishNavigation(content::NavigationHandle* navigation) override;
  void RenderFrameDeleted(content::RenderFrameHost* frame) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;
  void WebContentsDestroyed() override;
  void Invalidate();

  const content::WeakDocumentPtr document_;
  const int64_t navigation_id_;
  const base::WeakPtr<BrowserWindowInterface> window_;
  chrome::mojom::ThreadBindingSnapshotPtr snapshot_;
  content::WeakDocumentPtr selection_document_;
  int64_t selection_navigation_id_ = 0;
  GURL selection_url_;
  // Ordinary probes end on deactivation. All probes end on detach.
  base::CallbackListSubscription pending_deactivation_;
  base::CallbackListSubscription pending_detach_;
  base::CallbackListSubscription no_ai_tab_subscription_;
  base::RepeatingClosure invalidated_callback_;
};

// Reads the one feature shared by all Phase 3 surfaces.
bool IsThreadBindingEnabled();

// A committed magican:// page, or the packaged UI origin, with no userinfo.
// A loopback engine URL is not trusted. Capture uses the primary frame's
// committed URL, returns that snapshot, and does not run an assist script.
inline bool IsTrustedMagicanTopLevel(const GURL& url) {
  if (!url.is_valid() || url.has_username() || url.has_password()) {
    return false;
  }
  return url.SchemeIs("magican") || chrome::IsPackagedMagicanUiUrl(url);
}

bool CanCaptureThreadBinding(content::WebContents& source);

// Native Thread and omnibox actions. Call from the action handler, using its
// own active source tab. The optional selection comes from its focused frame.
void CaptureBindingForAction(content::WebContents& source,
                             ThreadBindingCallback callback);

// Keep this page attached carries the page across turns. A selection is
// admitted separately for one turn.
void CaptureBindingForKeptPage(content::WebContents& source,
                               ThreadBindingCallback callback);

// The Ask action optionally names the clicked frame. A null frame and a
// false require_selection mean an explicit page-context capture. Only an
// explicit Ask can finish probing its original document after a tab switch.
void CaptureThreadBinding(content::WebContents& source,
                          content::RenderFrameHost* selection_frame,
                          bool require_selection,
                          bool keep_on_tab_switch,
                          ThreadBindingCallback callback);

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_THREAD_BINDING_BINDING_CAPTURE_H_
