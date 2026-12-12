// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican_native_control_agent.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "chrome/common/magican/native_control.mojom.h"
#include "content/public/renderer/render_frame.h"
#include "content/public/renderer/render_frame_observer.h"
#include "mojo/public/cpp/bindings/associated_receiver_set.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_registry.h"
#include "third_party/blink/public/mojom/forms/form_control_type.mojom-shared.h"
#include "third_party/blink/public/platform/web_string.h"
#include "third_party/blink/public/web/web_document.h"
#include "third_party/blink/public/web/web_element.h"
#include "third_party/blink/public/web/web_form_control_element.h"
#include "third_party/blink/public/web/web_form_element.h"
#include "third_party/blink/public/web/web_frame_widget.h"
#include "third_party/blink/public/web/web_hit_test_result.h"
#include "third_party/blink/public/web/web_local_frame.h"
#include "third_party/blink/public/web/web_node.h"
#include "third_party/re2/src/re2/re2.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"

namespace magican {
namespace {

using blink::mojom::FormControlType;
using mojom::NativeControlAction;
using mojom::NativeControlDispatch;
using mojom::NativeControlTarget;

// Mirror the credential descriptors used by contextual assist. A page
// can mark additional fields private without admitting native input.
bool HasSensitiveDescriptor(const blink::WebElement& element) {
  static const base::NoDestructor<RE2> sensitive(
      R"((?i)\b(password|passcode|passphrase|secret|token|api[-_\s]*key|apikey|access[-_\s]*key|private[-_\s]*key|ssh[-_\s]*key|client[-_\s]*secret|credential|bearer|oauth|refresh[-_\s]*token|recovery[-_\s]*code|mnemonic|one[-_\s]*time[-_\s]*code)\b)");
  for (const char* attribute :
       {"id", "name", "aria-label", "placeholder", "autocomplete"}) {
    const auto value =
        element.GetAttribute(blink::WebString::FromAscii(attribute));
    if (value.length() > 256 || RE2::PartialMatch(value.Utf8(), *sensitive)) {
      return true;
    }
  }
  return false;
}

// Keep this path to visible HTML controls. Secure fill and arbitrary DOM
// interactions have separate entry points.
bool IsAllowedControl(blink::WebLocalFrame& frame,
                      const blink::WebElement& element,
                      NativeControlAction action) {
  if (element.IsNull() || !element.IsConnected() ||
      !element.GetDocument().Equals(frame.GetDocument()) ||
      element.IsContentEditable() || HasSensitiveDescriptor(element) ||
      element.InteractionDisallowedReason(/*check_aria=*/true)) {
    return false;
  }

  // Both an author-marked control and its subtree can be private. Bound
  // ancestry traversal and fail closed on an unusually deep tree.
  int depth = 0;
  for (blink::WebNode node = element; !node.IsNull();
       node = node.ParentOrShadowHostNode()) {
    if (++depth > 128) {
      return false;
    }
    auto ancestor = node.DynamicTo<blink::WebElement>();
    if (!ancestor.IsNull() &&
        (ancestor.HasAttribute("data-private") ||
         ancestor.HasAttribute("data-sensitive") ||
         ancestor.HasAttribute("data-secret") ||
         ancestor.HasAttribute("data-contextual-assist-private") ||
         ancestor.HasAttribute("data-contextual-assist-exclude") ||
         ancestor.HasAttribute("hidden") || ancestor.HasAttribute("inert") ||
         ancestor.GetComputedValue("opacity") == "0" ||
         base::EqualsCaseInsensitiveASCII(
             ancestor.GetAttribute("aria-hidden").Utf8(), "true") ||
         base::EqualsCaseInsensitiveASCII(
             ancestor.GetAttribute("aria-disabled").Utf8(), "true"))) {
      return false;
    }
  }

  const auto field = element.DynamicTo<blink::WebFormControlElement>();
  if (field.IsNull()) {
    return false;
  }
  // A form containing a password control is a credential surface even if
  // the target itself has no autocomplete hint.
  const auto form = field.Form();
  if (!form.IsNull() &&
      std::ranges::any_of(form.GetFormControlElements(),
                          [](const blink::WebFormControlElement& control) {
                            return control.FormControlTypeForAutofill() ==
                                   FormControlType::kInputPassword;
                          })) {
    return false;
  }

  const bool button = field.FormControlType() == FormControlType::kButtonButton;
  if (action == NativeControlAction::kActivate) {
    if (!button) {
      return false;
    }
  } else if (action == NativeControlAction::kEdit || !button) {
    if (field.IsReadOnly() ||
        base::EqualsCaseInsensitiveASCII(
            element.GetAttribute("aria-readonly").Utf8(), "true") ||
        (field.FormControlType() != FormControlType::kTextArea &&
         (field.FormControlType() != FormControlType::kInputText ||
          field.FormControlTypeForAutofill() != FormControlType::kInputText)) ||
        !element.IsFocusable()) {
      return false;
    }
    if (form.IsNull() && !element.GetDocument()
                              .QuerySelector("input[type=password i]")
                              .IsNull()) {
      return false;
    }
    const auto autocomplete = element.GetAttribute("autocomplete");
    if (!autocomplete.IsEmpty() &&
        !base::EqualsCaseInsensitiveASCII(autocomplete.Utf8(), "off") &&
        !base::EqualsCaseInsensitiveASCII(autocomplete.Utf8(), "on")) {
      return false;
    }
  }

  auto* widget = frame.FrameWidget();
  gfx::Rect visible = element.VisibleBoundsInWidget();
  if (!widget || visible.IsEmpty()) {
    return false;
  }
  visible.Intersect(gfx::Rect(widget->VisibleViewportSize()));
  if (visible.IsEmpty()) {
    return false;
  }
  const auto hit =
      widget->HitTestResultAt(gfx::PointF(visible.CenterPoint())).GetNode();
  return element.IsConnected() &&
         element.GetDocument().Equals(frame.GetDocument()) && !hit.IsNull() &&
         element.ContainsViaFlatTree(&hit);
}

class NativeControlAgent final : public content::RenderFrameObserver,
                                 public mojom::NativeControlAgent {
 public:
  explicit NativeControlAgent(content::RenderFrame* frame)
      : content::RenderFrameObserver(frame) {
    frame->GetAssociatedInterfaceRegistry()
        ->AddInterface<mojom::NativeControlAgent>(base::BindRepeating(
            &NativeControlAgent::Bind, base::Unretained(this)));
  }

 private:
  void OnDestruct() override { delete this; }

  void Bind(
      mojo::PendingAssociatedReceiver<mojom::NativeControlAgent> receiver) {
    receivers_.Add(this, std::move(receiver));
  }

  void Prepare(const std::string& selector,
               NativeControlAction action,
               PrepareCallback callback) override {
    auto* frame = render_frame()->GetWebFrame();
    auto doc = frame ? frame->GetDocument() : blink::WebDocument();
    if (doc.IsNull()) {
      std::move(callback).Run(nullptr);
      return;
    }
    const auto matches =
        doc.QuerySelectorAll(blink::WebString::FromUtf8(selector));
    if (matches.size() != 1 || !IsAllowedControl(*frame, matches[0], action)) {
      std::move(callback).Run(nullptr);
      return;
    }
    std::move(callback).Run(
        NativeControlTarget::New(doc.Token(), matches[0].GetDomNodeId()));
  }

  void Dispatch(mojom::NativeControlTargetPtr target,
                NativeControlAction action,
                const std::string& text,
                base::TimeTicks deadline,
                int32_t bottom_inset_dips,
                DispatchCallback callback) override {
    auto* frame = render_frame()->GetWebFrame();
    auto doc = frame ? frame->GetDocument() : blink::WebDocument();
    if (doc.IsNull() || doc.Token() != target->document ||
        base::TimeTicks::Now() >= deadline) {
      std::move(callback).Run(NativeControlDispatch::kRejected);
      return;
    }
    auto element = blink::WebNode::FromDomNodeId(target->node_id)
                       .DynamicTo<blink::WebElement>();
    if (!IsAllowedControl(*frame, element, action) ||
        base::TimeTicks::Now() >= deadline) {
      std::move(callback).Run(NativeControlDispatch::kRejected);
      return;
    }

    if (bottom_inset_dips > 0) {
      auto* widget = frame->FrameWidget();
      const int viewport_height = widget->VisibleViewportSize().height();
      const int inset = static_cast<int>(std::ceil(
          widget->DIPsToBlinkSpace(gfx::RectF(0, 0, 1, bottom_inset_dips))
              .height()));
      const int safe_bottom = std::max(0, viewport_height - inset);
      if (element.VisibleBoundsInWidget().bottom() > safe_bottom) {
        element.ScrollIntoViewIfNeeded(inset);
        const gfx::Rect visible = element.VisibleBoundsInWidget();
        if (visible.IsEmpty() || visible.bottom() > safe_bottom ||
            !IsAllowedControl(*frame, element, action) ||
            base::TimeTicks::Now() >= deadline) {
          std::move(callback).Run(NativeControlDispatch::kRejected);
          return;
        }
      }
    }

    switch (action) {
      case NativeControlAction::kActivate:
        std::move(callback).Run(element.SimulateAccessibilityClick()
                                    ? NativeControlDispatch::kDispatched
                                    : NativeControlDispatch::kRejected);
        return;
      case NativeControlAction::kFocus:
        element.Focus();
        break;
      case NativeControlAction::kEdit:
        element.To<blink::WebFormControlElement>().SetValue(
            blink::WebString::FromUtf8(text), /*send_events=*/true);
        break;
    }
    std::move(callback).Run(NativeControlDispatch::kDispatched);
  }

  mojo::AssociatedReceiverSet<mojom::NativeControlAgent> receivers_;
};

}  // namespace

void InstallNativeControlAgent(content::RenderFrame* frame) {
  if (frame->IsMainFrame()) {
    new NativeControlAgent(frame);
  }
}

}  // namespace magican
