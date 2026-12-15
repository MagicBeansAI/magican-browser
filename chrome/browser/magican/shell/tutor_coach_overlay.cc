// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/tutor_coach_overlay.h"

#include <cmath>
#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/startup/workspace_session.h"
#endif
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/host_zoom_map.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "third_party/blink/public/common/input/web_keyboard_event.h"
#include "third_party/blink/public/common/page/page_zoom.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/geometry/rect.h"
#include "url/gurl.h"

namespace magican::shell {
namespace {

auto& CoachMarks() {
  static base::NoDestructor<base::RepeatingCallbackList<void(
      content::WebContents*, const TutorCoachMark*)>>
      marks;
  return *marks;
}

struct TutorPageCoachPublisher {
  PresentTutorPageCoach present;
  ClearTutorPageCoach clear;
};

TutorPageCoachPublisher& PageCoachPublisher() {
  static base::NoDestructor<TutorPageCoachPublisher> publisher;
  return *publisher;
}

// Arguments are serialized JSON values, never selectors or scripts. The
// optional role enables the explicit scroll-only path, with an exact URL.
constexpr char kResolveTutorTarget[] = R"JS(
((target, revealRole, pageUrl) => {
  if (revealRole && (revealRole !== 'button' && revealRole !== 'link' ||
      location.href.split('#', 1)[0] !== pageUrl)) return false;
  const viewport = window.visualViewport;
  if (!viewport || viewport.scale !== 1 || viewport.offsetLeft ||
      viewport.offsetTop || !document.body) return null;
  const normalize = text => text.trim().replace(/\s+/g, ' ');
  const expected = normalize(target);
  if (!expected) return null;
  const named = revealRole ? ['', expected, revealRole] : expected.match(/^(?:the )?(.+) (button|link|heading|image|tab)$/i);
  const roles = {
    button: 'button,[role="button"]',
    link: 'a[href],[role="link"]',
    heading: 'h1,h2,h3,h4,h5,h6,[role="heading"]',
    image: 'img,[role="img"]',
    tab: '[role="tab"]'
  };
  const excluded = 'input, textarea, select, [contenteditable], [inert], [aria-hidden="true"]';
  let labelBudget = 6000;
  // Common controls wrap the visible label in spans. Read bounded, rendered
  // text for role-qualified targets, excluding hidden or editable subtrees.
  const visibleLabel = root => {
    let text = '';
    let nodes = 0;
    let node = root.firstChild;
    while (node) {
      if (++nodes > 64 || --labelBudget < 0) return null;
      if (node.nodeType === Node.TEXT_NODE) {
        if (node.length > 256 - text.length) return null;
        text += node.data;
      } else if (node.nodeType === Node.ELEMENT_NODE &&
                 !node.matches(excluded) &&
                 !node.matches('script, style, template, noscript, svg')) {
        const style = window.getComputedStyle(node);
        if (node.firstChild && style.display !== 'none' &&
            style.visibility === 'visible' && Number(style.opacity) !== 0 &&
            style.contentVisibility !== 'hidden') {
          node = node.firstChild;
          continue;
        }
      }
      while (node !== root && !node.nextSibling) node = node.parentNode;
      node = node === root ? null : node.nextSibling;
    }
    return text;
  };
  const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_ELEMENT);
  let match = null;
  let count = 0;
  for (let el; (el = walker.nextNode());) {
    if (++count > 6000) return null;
    if (el.closest(excluded)) continue;
    const matchesId = !revealRole && el.id && '#' + el.id === expected;
    let uncertainLabel = false;
    if (!matchesId) {
      const qualifies = named && el.matches(roles[named[2].toLowerCase()]);
      if ((!revealRole && expected.startsWith('#')) || (named && !qualifies)) continue;
      const explicit = el.getAttribute('aria-label') || el.getAttribute('alt');
      if (explicit && explicit.length > 256 && !qualifies) continue;
      let label = '';
      if (explicit && explicit.length > 256) {
        uncertainLabel = true;
      } else if (!explicit && qualifies) {
        label = visibleLabel(el);
        if (labelBudget < 0) return null;
        uncertainLabel = label === null;
      } else if (!explicit && el.childNodes.length <= 8) {
        for (const child of el.childNodes) {
          if (child.nodeType === Node.TEXT_NODE) label += child.textContent.slice(0, 257);
          if (label.length > 256) break;
        }
      }
      if (!uncertainLabel) {
        if (label.length > 256) continue;
        const name = normalize(explicit || label);
        if (named && !revealRole ? name.toLowerCase() !== named[1].toLowerCase() :
                                  name !== expected) continue;
      }
    }
    if (!el.checkVisibility({checkOpacity: true, checkVisibilityCSS: true})) {
      continue;
    }
    if (revealRole) {
      if (uncertainLabel || match) return false;
      if (!el.getClientRects().length) continue;
      match = el;
      continue;
    }
    const rect = el.getBoundingClientRect();
    const x = Math.max(0, rect.left);
    const y = Math.max(0, rect.top);
    const right = Math.min(viewport.width, rect.right);
    const bottom = Math.min(viewport.height, rect.bottom);
    if (right <= x || bottom <= y) continue;
    const hit = document.elementFromPoint((x + right) / 2, (y + bottom) / 2);
    if (!hit || !el.contains(hit)) continue;
    if (uncertainLabel || match) return null;
    match = {x, y, width: right - x, height: bottom - y};
  }
  if (!revealRole) return match;
  if (!match) return false;
  match.scrollIntoView({block: 'center', inline: 'nearest', behavior: 'instant'});
  return true;
})
)JS";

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

bool MovesCoachViewport(const blink::WebInputEvent& event) {
  switch (event.GetType()) {
    case blink::WebInputEvent::Type::kMouseWheel:
    case blink::WebInputEvent::Type::kGestureScrollBegin:
    case blink::WebInputEvent::Type::kGestureScrollUpdate:
    case blink::WebInputEvent::Type::kGesturePinchBegin:
    case blink::WebInputEvent::Type::kGesturePinchUpdate:
      return true;
    default:
      return IsScrollKey(event);
  }
}

// The observation starts before the renderer request, including for the
// first mark when no overlay is attached. It belongs to this sample only.
class TutorViewportSample final
    : public content::WebContentsObserver,
      public content::RenderWidgetHost::InputEventObserver,
      public content::RenderWidgetHostObserver {
 public:
  TutorViewportSample(content::WebContents& contents,
                      content::RenderWidgetHost& widget)
      : content::WebContentsObserver(&contents),
        bounds_(contents.GetViewBounds()) {
    input_.Observe(&widget);
    widget_.Observe(&widget);
  }

  bool IsCurrent() const {
    return !invalidated_ && web_contents() &&
           web_contents()->GetViewBounds() == bounds_;
  }

 private:
  void DidStartNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame()) {
      invalidated_ = true;
    }
  }
  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility != content::Visibility::VISIBLE) {
      invalidated_ = true;
    }
  }
  void PrimaryMainFrameWasResized(bool width_changed) override {
    invalidated_ = true;
  }
  void OnInputEvent(const content::RenderWidgetHost& host,
                    const blink::WebInputEvent& event,
                    InputEventSource source) override {
    if (MovesCoachViewport(event)) {
      invalidated_ = true;
    }
  }
  void RenderWidgetHostDestroyed(content::RenderWidgetHost* widget) override {
    invalidated_ = true;
    input_.Reset();
    widget_.Reset();
  }
  void WebContentsDestroyed() override { invalidated_ = true; }

  const gfx::Rect bounds_;
  bool invalidated_ = false;
  base::ScopedObservation<content::RenderWidgetHost,
                          content::RenderWidgetHost::InputEventObserver>
      input_{this};
  base::ScopedObservation<content::RenderWidgetHost,
                          content::RenderWidgetHostObserver>
      widget_{this};
};

}  // namespace

bool IsTutorCoachProducer(content::WebContents& contents) {
  auto* tab = tabs::TabInterface::MaybeGetFromContents(&contents);
  auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  const auto* owner = window ? BrowserInitState::From(window) : nullptr;
  auto* frame = contents.GetPrimaryMainFrame();
  if (!owner || !window) {
    return false;
  }
  if (owner->RequiresMagicanWorkspaceSession()) {
#if BUILDFLAG(IS_MAC)
    if (!startup::WorkspaceSessionForWindow(*window)) {
      return false;
    }
#else
    return false;
#endif
  }
  return tab && window->IsActive() &&
         tab->GetContents() == &contents && tab->IsActivated() &&
         tab->IsInNormalWindow() &&
         !contents.GetBrowserContext()->IsOffTheRecord() && frame &&
         frame->IsActive() && !frame->IsErrorDocument() &&
         !NoAiTab(&contents) &&
         frame->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() &&
         contents.GetVisibility() == content::Visibility::VISIBLE &&
         !contents.GetController().GetPendingEntry();
}

std::optional<TutorPageCoach> ReadTutorPageCoach(std::string_view json,
                                                 std::string_view revision) {
  if (json.size() > 8192) {
    return std::nullopt;
  }
  auto value = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!value) {
    return std::nullopt;
  }
  const auto field = [&](std::string_view key, size_t bound) {
    const auto* text = value->FindString(key);
    return text && !text->empty() && text->size() <= bound ? *text
                                                           : std::string();
  };
  TutorPageCoach cue;
  cue.page = GURL(field("page_url", 4096));
  cue.target = field("target", 256);
  cue.step.lesson_id = field("lesson_id", 256);
  cue.step.stage_id = field("stage_id", 256);
  cue.step.step_id = field("step_id", 256);
  cue.step.tab_revision = field("tab_revision", 64);
  cue.step.title = field("title", 512);
  cue.step.instruction = field("instruction", 1600);
  const auto read_pin = [&](std::string_view key) {
    constexpr double kMaxExactJsonInteger = 9007199254740991.0;
    const double pin = value->FindDouble(key).value_or(0);
    return pin > 0 && pin <= kMaxExactJsonInteger && std::trunc(pin) == pin
               ? pin
               : 0;
  };
  cue.presentation_generation = read_pin("presentation_generation");
  cue.lesson_revision = read_pin("lesson_revision");
  if (const auto* action = value->FindDict("authored_action")) {
    const auto* kind = action->FindString("kind");
    const auto* role = action->FindString("role");
    const auto* name = action->FindString("name");
    if (kind && *kind == "reveal_control" && role &&
        (*role == "button" || *role == "link") && name && !name->empty() &&
        name->size() <= 256) {
      cue.authored_action = TutorControlToReveal{*role, *name};
    }
  }
  if (const auto* supplied = value->Find("lesson_execution")) {
    const auto* execution = supplied->GetIfDict();
    const auto* id = execution ? execution->FindString("executionId") : nullptr;
    const auto* lane = execution ? execution->FindString("lane") : nullptr;
    if (!execution || execution->size() != 2 || !id || id->empty() ||
        id->size() > 256 || !lane || lane->empty() || lane->size() > 128 ||
        !cue.lesson_revision || !cue.presentation_generation) {
      return std::nullopt;
    }
    cue.execution.emplace(*id, *lane);
  }
  const int index = value->FindInt("step_index").value_or(0);
  const int count = value->FindInt("step_count").value_or(0);
  if (!cue.page.is_valid() || !cue.page.SchemeIsHTTPOrHTTPS() ||
      cue.page.has_username() || cue.page.has_password() ||
      cue.target.empty() || cue.step.lesson_id.empty() ||
      cue.step.stage_id.empty() || cue.step.step_id.empty() ||
      cue.step.tab_revision != revision || cue.step.instruction.empty() ||
      index < 1 || index > count) {
    return std::nullopt;
  }
  cue.step.step_index = static_cast<size_t>(index);
  cue.step.step_count = static_cast<size_t>(count);
  return cue;
}

bool TutorCoachMatchesPage(content::WebContents& contents,
                           const TutorPageCoach& cue) {
  return IsTutorCoachProducer(contents) && contents.GetPrimaryMainFrame()
                                               ->GetLastCommittedURL()
                                               .EqualsIgnoringRef(cue.page);
}

void ResolveTutorCoachTarget(
    content::RenderFrameHost& frame,
    std::string_view target,
    base::OnceCallback<void(std::optional<DrawRect>)> reply) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  if (!contents || contents->GetPrimaryMainFrame() != &frame ||
      !frame.IsRenderFrameLive() || !IsTutorCoachProducer(*contents)) {
    std::move(reply).Run(std::nullopt);
    return;
  }
  auto quoted = base::WriteJson(base::Value(target));
  if (!quoted) {
    std::move(reply).Run(std::nullopt);
    return;
  }
  auto* widget = frame.GetRenderWidgetHost();
  if (!widget) {
    std::move(reply).Run(std::nullopt);
    return;
  }
  const double zoom = content::HostZoomMap::GetZoomLevel(contents);
  auto sample = std::make_unique<TutorViewportSample>(*contents, *widget);
  frame.ExecuteJavaScriptInIsolatedWorld(
      base::UTF8ToUTF16(base::StrCat({kResolveTutorTarget, "(", *quoted, ")"})),
      base::BindOnce(
          [](content::WeakDocumentPtr document, double zoom,
             std::unique_ptr<TutorViewportSample> sample,
             base::OnceCallback<void(std::optional<DrawRect>)> reply,
             base::Value result) {
            auto* current = document.AsRenderFrameHostIfValid();
            auto* contents =
                current ? content::WebContents::FromRenderFrameHost(current)
                        : nullptr;
            const auto* rect = result.GetIfDict();
            if (!contents || !rect || !sample->IsCurrent() ||
                !IsTutorCoachProducer(*contents) ||
                contents->GetPrimaryMainFrame() != current ||
                content::HostZoomMap::GetZoomLevel(contents) != zoom) {
              std::move(reply).Run(std::nullopt);
              return;
            }
            const auto x = rect->FindDouble("x");
            const auto y = rect->FindDouble("y");
            const auto w = rect->FindDouble("width");
            const auto h = rect->FindDouble("height");
            if (!x || !y || !w || !h || !std::isfinite(*x) ||
                !std::isfinite(*y) || !std::isfinite(*w) ||
                !std::isfinite(*h) || *x < 0 || *y < 0 || *w <= 0 || *h <= 0) {
              std::move(reply).Run(std::nullopt);
              return;
            }
            const double scale = blink::ZoomLevelToZoomFactor(zoom);
            std::move(reply).Run(
                DrawRect{*x * scale, *y * scale, *w * scale, *h * scale});
          },
          frame.GetWeakDocumentPtr(), zoom, std::move(sample),
          std::move(reply)),
      ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

void RevealTutorCoachControl(content::RenderFrameHost& frame,
                             const TutorControlToReveal& action,
                             const GURL& page,
                             base::OnceCallback<void(bool)> reply) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  const auto args = base::WriteJson(
      base::ListValue()
          .Append(action.name)
          .Append(action.role)
          .Append(page.GetWithoutRef().spec()));
  if (!args || !contents || contents->GetPrimaryMainFrame() != &frame ||
      !frame.IsRenderFrameLive() || !IsTutorCoachProducer(*contents) ||
      !frame.GetLastCommittedURL().EqualsIgnoringRef(page)) {
    std::move(reply).Run(false);
    return;
  }
  frame.ExecuteJavaScriptInIsolatedWorld(
      base::UTF8ToUTF16(base::StrCat({kResolveTutorTarget, "(...", *args, ")"})),
      base::BindOnce(
          [](base::OnceCallback<void(bool)> reply, base::Value result) {
            std::move(reply).Run(result.GetIfBool().value_or(false));
          },
          std::move(reply)),
      ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

void SetTutorPageCoachPublisher(PresentTutorPageCoach present,
                                ClearTutorPageCoach clear) {
  auto& publisher = PageCoachPublisher();
  publisher.present = std::move(present);
  publisher.clear = std::move(clear);
}

bool HasTutorPageCoachPublisher() {
  return !PageCoachPublisher().present.is_null();
}

bool PublishTutorPageCoach(content::WebContents& source,
                           LessonStepTarget step) {
  auto& publisher = PageCoachPublisher();
  return publisher.present && publisher.present.Run(&source, std::move(step));
}

void RetireTutorPageCoach(const LessonStepTarget& step) {
  auto& publisher = PageCoachPublisher();
  if (publisher.clear) {
    publisher.clear.Run(step);
  }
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
