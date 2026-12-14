// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_TUTOR_COACH_OVERLAY_H_
#define CHROME_BROWSER_MAGICAN_SHELL_TUTOR_COACH_OVERLAY_H_

#include <optional>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "chrome/browser/magican/shell/draw_tutor_session.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents_observer.h"

namespace magican::shell {

// Restrict a lesson to the exact visible Personal browser document.
bool IsTutorCoachProducer(content::WebContents& contents);

struct TutorCoachMark {
  content::WeakDocumentPtr document;
  LessonStepTarget step;
};

// Browser Views consume these marks for the named contents only. A null mark
// clears the coach without disturbing the automation cursor.
base::CallbackListSubscription ObserveTutorCoachMarks(
    base::RepeatingCallback<void(content::WebContents*, const TutorCoachMark*)>
        observer);

class TutorCoachOverlay final : public DrawOverlayAcquisition,
                                public content::WebContentsObserver {
 public:
  using ProducerDocument = base::RepeatingCallback<content::WeakDocumentPtr()>;

  explicit TutorCoachOverlay(ProducerDocument producer_document);
  ~TutorCoachOverlay() override;

  bool Acquire(const DrawPresentation& presentation) override;
  void Update(const DrawPresentation& presentation) override;
  void Release() override;

 private:
  void DidStartNavigation(content::NavigationHandle* navigation) override;
  void DidGetUserInteraction(const blink::WebInputEvent& event) override;
  void PrimaryMainFrameWasResized(bool width_changed) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;
  void OnVisibilityChanged(content::Visibility visibility) override;
  void WebContentsDestroyed() override;

  const ProducerDocument producer_document_;
  std::optional<TutorCoachMark> last_mark_;
  double zoom_level_ = 0;
  base::CallbackListSubscription zoom_changed_;
  base::CallbackListSubscription tab_detaching_;
  base::CallbackListSubscription tab_deactivating_;
  base::CallbackListSubscription no_ai_observation_;
};

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_TUTOR_COACH_OVERLAY_H_
