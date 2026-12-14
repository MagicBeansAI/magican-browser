// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/tutor_coach_overlay.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/host_zoom_map.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "third_party/blink/public/common/input/web_keyboard_event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "url/gurl.h"

namespace magican::shell {
namespace {

auto& CoachMarks() {
  static base::NoDestructor<base::RepeatingCallbackList<void(
      content::WebContents*, const TutorCoachMark*)>>
      marks;
  return *marks;
}

bool IsScrollKey(const blink::WebInputEvent& event) {
  if (event.GetType() != blink::WebInputEvent::Type::kRawKeyDown &&
      event.GetType() != blink::WebInputEvent::Type::kKeyDown) {
    return false;
  }
  switch (static_cast<const blink::WebKeyboardEvent&>(event).windows_key_code) {
    case ui::VKEY_PRIOR:  // Page Up
    case ui::VKEY_NEXT:   // Page Down
    case ui::VKEY_UP:
    case ui::VKEY_DOWN:
    case ui::VKEY_LEFT:
    case ui::VKEY_RIGHT:
    case ui::VKEY_HOME:
    case ui::VKEY_END:
    case ui::VKEY_SPACE:
      return true;
    default:
      return false;
  }
}

}  // namespace

bool IsTutorCoachProducer(content::WebContents& contents) {
  auto* tab = tabs::TabInterface::MaybeGetFromContents(&contents);
  auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  const auto* owner = window ? BrowserInitState::From(window) : nullptr;
  auto* frame = contents.GetPrimaryMainFrame();
  return tab && tab->GetContents() == &contents && tab->IsActivated() &&
         tab->IsInNormalWindow() && owner &&
         !contents.GetBrowserContext()->IsOffTheRecord() &&
         !owner->RequiresMagicanWorkspaceSession() && frame &&
         frame->IsActive() && !frame->IsErrorDocument() &&
         !NoAiTab(&contents) &&
         frame->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() &&
         contents.GetVisibility() == content::Visibility::VISIBLE &&
         !contents.GetController().GetPendingEntry();
}

base::CallbackListSubscription ObserveTutorCoachMarks(
    base::RepeatingCallback<void(content::WebContents*, const TutorCoachMark*)>
        observer) {
  return CoachMarks().Add(std::move(observer));
}

TutorCoachOverlay::TutorCoachOverlay(ProducerDocument producer_document)
    : producer_document_(std::move(producer_document)),
      no_ai_observation_(ObserveNoAiTabChanges(base::BindRepeating(
          [](TutorCoachOverlay* overlay,
             base::WeakPtr<content::WebContents> tab) {
            if (tab && tab.get() == overlay->web_contents() &&
                NoAiTab(tab.get())) {
              overlay->Release();
            }
          },
          base::Unretained(this)))) {}

TutorCoachOverlay::~TutorCoachOverlay() {
  Release();
}

bool TutorCoachOverlay::Acquire(const DrawPresentation& presentation) {
  auto document = producer_document_.Run();
  auto* frame = document.AsRenderFrameHostIfValid();
  auto* contents =
      frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
  auto* tab =
      contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  const auto& step = presentation.lesson_step;
  if (!presentation.visible || !step || !tab ||
      frame != contents->GetPrimaryMainFrame() ||
      !IsTutorCoachProducer(*contents) ||
      tab->GetHandle().raw_value() != step->producer_tab) {
    Release();
    if (!step) {
      last_mark_.reset();
    }
    return false;
  }
  // A status repaint cannot bring back geometry that a navigation, tab move,
  // scroll or resize already invalidated.
  if (last_mark_ && last_mark_->document.AsRenderFrameHostIfValid() == frame &&
      last_mark_->step == *step) {
    return contents == web_contents();
  }
  if (contents != web_contents()) {
    Release();
    auto* widget = frame->GetRenderWidgetHost();
    if (!widget) {
      return false;
    }
    Observe(contents);
    wheel_observation_.Observe(widget);
    widget_observation_.Observe(widget);
    zoom_level_ = content::HostZoomMap::GetZoomLevel(contents);
    zoom_changed_ =
        content::HostZoomMap::GetForWebContents(contents)
            ->AddZoomLevelChangedCallback(base::BindRepeating(
                [](TutorCoachOverlay* overlay,
                   const content::HostZoomMap::ZoomLevelChange&) {
                  auto* contents = overlay->web_contents();
                  if (contents && content::HostZoomMap::GetZoomLevel(
                                      contents) != overlay->zoom_level_) {
                    overlay->Release();
                  }
                },
                base::Unretained(this)));
    tab_detaching_ = tab->RegisterWillDetach(base::BindRepeating(
        [](TutorCoachOverlay* overlay, tabs::TabInterface*,
           tabs::TabInterface::DetachReason) { overlay->Release(); },
        base::Unretained(this)));
    tab_deactivating_ = tab->RegisterWillDeactivate(
        base::BindRepeating([](TutorCoachOverlay* overlay,
                               tabs::TabInterface*) { overlay->Release(); },
                            base::Unretained(this)));
  }
  last_mark_ = TutorCoachMark{std::move(document), *step};
  CoachMarks().Notify(contents, &*last_mark_);
  return true;
}

void TutorCoachOverlay::Update(const DrawPresentation& presentation) {
  Acquire(presentation);
}

void TutorCoachOverlay::Release() {
  wheel_observation_.Reset();
  widget_observation_.Reset();
  zoom_changed_ = {};
  tab_detaching_ = {};
  tab_deactivating_ = {};
  if (auto* contents = web_contents()) {
    Observe(nullptr);
    CoachMarks().Notify(contents, nullptr);
  }
}

void TutorCoachOverlay::DidStartNavigation(
    content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame()) {
    Release();
  }
}

void TutorCoachOverlay::DidGetUserInteraction(
    const blink::WebInputEvent& event) {
  if (event.GetType() == blink::WebInputEvent::Type::kGestureScrollBegin ||
      IsScrollKey(event)) {
    Release();
  }
}

void TutorCoachOverlay::OnInputEvent(const content::RenderWidgetHost& host,
                                     const blink::WebInputEvent& event,
                                     InputEventSource source) {
  // WebContents' interaction hook filters wheel events. Observe the
  // producing widget so either a discrete wheel tick or a trackpad scroll
  // retires the viewport coordinates before another paint.
  if (event.GetType() == blink::WebInputEvent::Type::kMouseWheel ||
      event.GetType() == blink::WebInputEvent::Type::kGestureScrollUpdate) {
    Release();
  }
}

void TutorCoachOverlay::RenderWidgetHostDestroyed(
    content::RenderWidgetHost* host) {
  Release();
}

void TutorCoachOverlay::PrimaryMainFrameWasResized(bool width_changed) {
  Release();
}

void TutorCoachOverlay::PrimaryMainFrameRenderProcessGone(
    base::TerminationStatus status) {
  Release();
}

void TutorCoachOverlay::OnVisibilityChanged(content::Visibility visibility) {
  if (visibility != content::Visibility::VISIBLE) {
    Release();
  }
}

void TutorCoachOverlay::WebContentsDestroyed() {
  Release();
}

}  // namespace magican::shell
