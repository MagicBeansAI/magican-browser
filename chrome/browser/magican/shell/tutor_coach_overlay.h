// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_TUTOR_COACH_OVERLAY_H_
#define CHROME_BROWSER_MAGICAN_SHELL_TUTOR_COACH_OVERLAY_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/scoped_observation.h"
#include "chrome/browser/magican/shell/draw_tutor_session.h"
#include "content/public/browser/render_widget_host.h"
#include "content/public/browser/render_widget_host_observer.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents_observer.h"
#include "url/gurl.h"

namespace magican::shell {

// Restrict a lesson to the exact visible Personal browser document.
bool IsTutorCoachProducer(content::WebContents& contents);

struct TutorControlToReveal {
  std::string role;
  std::string name;

  bool operator==(const TutorControlToReveal&) const = default;
};

struct TutorLessonExecution {
  std::string execution_id;
  std::string lane;

  bool operator==(const TutorLessonExecution&) const = default;
};

struct TutorPageCoach {
  LessonStepTarget step;
  GURL page;
  std::string target;
  std::optional<TutorControlToReveal> authored_action;
  double presentation_generation = 0;
  double lesson_revision = 0;
  std::optional<TutorLessonExecution> execution = std::nullopt;

  bool operator==(const TutorPageCoach&) const = default;
};

std::optional<TutorPageCoach> ReadTutorPageCoach(std::string_view json,
                                                 std::string_view revision);
bool TutorCoachMatchesPage(content::WebContents& contents,
                           const TutorPageCoach& cue);
void ResolveTutorCoachTarget(
    content::RenderFrameHost& frame,
    std::string_view target,
    base::OnceCallback<void(std::optional<DrawRect>)> reply);

void RevealTutorCoachControl(content::RenderFrameHost& frame,
                             const TutorControlToReveal& action,
                             const GURL& page,
                             base::OnceCallback<void(bool)> reply);

using PresentTutorPageCoach =
    base::RepeatingCallback<bool(content::WebContents*, LessonStepTarget)>;
using ClearTutorPageCoach =
    base::RepeatingCallback<void(const LessonStepTarget&)>;
void SetTutorPageCoachPublisher(PresentTutorPageCoach present,
                                ClearTutorPageCoach clear);
bool HasTutorPageCoachPublisher();
bool PublishTutorPageCoach(content::WebContents& source, LessonStepTarget step);
void RetireTutorPageCoach(const LessonStepTarget& step);

struct TutorCoachMark {
  content::WeakDocumentPtr document;
  LessonStepTarget step;
};

// Browser Views consume these marks for the named contents only. A null mark
// clears the coach without disturbing the automation cursor.
base::CallbackListSubscription ObserveTutorCoachMarks(
    base::RepeatingCallback<void(content::WebContents*, const TutorCoachMark*)>
        observer);

class TutorCoachOverlay final
    : public DrawOverlayAcquisition,
      public content::WebContentsObserver,
      public content::RenderWidgetHost::InputEventObserver,
      public content::RenderWidgetHostObserver {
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
  void OnInputEvent(const content::RenderWidgetHost& host,
                    const blink::WebInputEvent& event,
                    InputEventSource source) override;
  void RenderWidgetHostDestroyed(content::RenderWidgetHost* host) override;

  const ProducerDocument producer_document_;
  base::ScopedObservation<content::RenderWidgetHost,
                          content::RenderWidgetHost::InputEventObserver>
      wheel_observation_{this};
  base::ScopedObservation<content::RenderWidgetHost,
                          content::RenderWidgetHostObserver>
      widget_observation_{this};
  std::optional<TutorCoachMark> last_mark_;
  double zoom_level_ = 0;
  base::CallbackListSubscription zoom_changed_;
  base::CallbackListSubscription tab_detaching_;
  base::CallbackListSubscription tab_deactivating_;
  base::CallbackListSubscription no_ai_observation_;
};

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_TUTOR_COACH_OVERLAY_H_
