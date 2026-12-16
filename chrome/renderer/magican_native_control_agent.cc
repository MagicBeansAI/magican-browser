// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican_native_control_agent.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "base/unguessable_token.h"
#include "chrome/common/magican/native_control.mojom.h"
#include "content/public/renderer/render_frame.h"
#include "content/public/renderer/render_frame_observer.h"
#include "crypto/hash.h"
#include "mojo/public/cpp/bindings/associated_receiver_set.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_registry.h"
#include "third_party/blink/public/mojom/forms/form_control_type.mojom-shared.h"
#include "third_party/blink/public/platform/web_string.h"
#include "third_party/blink/public/web/web_ax_context.h"
#include "third_party/blink/public/web/web_ax_object.h"
#include "third_party/blink/public/web/web_document.h"
#include "third_party/blink/public/web/web_element.h"
#include "third_party/blink/public/web/web_form_control_element.h"
#include "third_party/blink/public/web/web_form_element.h"
#include "third_party/blink/public/web/web_frame_widget.h"
#include "third_party/blink/public/web/web_hit_test_result.h"
#include "third_party/blink/public/web/web_local_frame.h"
#include "third_party/blink/public/web/web_node.h"
#include "third_party/re2/src/re2/re2.h"
#include "ui/accessibility/ax_enums.mojom-shared.h"
#include "ui/accessibility/ax_mode.h"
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

std::optional<std::string> TapeButtonName(const blink::WebElement& element) {
  // Accept only a name derived from this button's own aria-label or one
  // text node. Referenced labels can include a form's current field values.
  const auto aria_label = element.GetAttribute("aria-label");
  const auto child = element.FirstChild();
  const bool only_text =
      !child.IsNull() && child.IsTextNode() && child.NextSibling().IsNull();
  if ((aria_label.IsEmpty() && !only_text) ||
      element.HasAttribute("aria-labelledby")) {
    return std::nullopt;
  }
  blink::WebAXContext context(element.GetDocument(),
                              ui::kAXModeWebContentsOnly);
  context.UpdateAXForAllDocuments();
  auto object = blink::WebAXObject::FromWebNode(element);
  if (object.IsDetached() || object.Role() != ax::mojom::Role::kButton) {
    return std::nullopt;
  }
  ax::mojom::NameFrom source = ax::mojom::NameFrom::kNone;
  std::vector<blink::WebAXObject> related;
  const auto name = object.GetName(source, related);
  if (!related.empty() || name.IsEmpty() || name.length() > 160 ||
      !((source == ax::mojom::NameFrom::kAttribute && !aria_label.IsEmpty() &&
         name == aria_label) ||
        (source == ax::mojom::NameFrom::kContents && only_text &&
         name == child.NodeValue()))) {
    return std::nullopt;
  }
  return name.Utf8();
}

bool IsRenderedPaymentTerm(const blink::WebElement& element) {
  if (element.IsNull() || !element.IsConnected() ||
      element.InteractionDisallowedReason(/*check_aria=*/true) ||
      element.IsContentEditable()) {
    return false;
  }
  int depth = 0;
  for (blink::WebNode node = element; !node.IsNull();
       node = node.ParentOrShadowHostNode()) {
    if (++depth > 128) {
      return false;
    }
    const auto ancestor = node.DynamicTo<blink::WebElement>();
    if (!ancestor.IsNull() &&
        (ancestor.HasAttribute("hidden") || ancestor.HasAttribute("inert") ||
         ancestor.HasAttribute("data-private") ||
         ancestor.HasAttribute("data-sensitive") ||
         ancestor.HasAttribute("data-secret") ||
         base::EqualsCaseInsensitiveASCII(
             ancestor.GetAttribute("aria-hidden").Utf8(), "true") ||
         ancestor.GetComputedValue("visibility") != "visible" ||
         ancestor.GetComputedValue("overflow") != "visible" ||
         ancestor.GetComputedValue("clip") != "auto" ||
         ancestor.GetComputedValue("clip-path") != "none" ||
         ancestor.GetComputedValue("mask-image") != "none" ||
         ancestor.GetComputedValue("filter") != "none" ||
         ancestor.GetComputedValue("content-visibility") != "visible" ||
         ancestor.GetComputedValue("text-overflow") != "clip" ||
         ancestor.GetComputedValue("-webkit-line-clamp") != "none")) {
      return false;
    }
  }
  return element.HasFullyVisiblePlainText();
}

blink::WebElement FindPaymentOrderContext(const blink::WebElement& element) {
  // Support only an explicit visible Schema.org Order. Its orderNumber is a
  // stable payable identity; generic product IDs can be reused for purchases.
  int depth = 0;
  for (blink::WebNode node = element; !node.IsNull();
       node = node.ParentOrShadowHostNode()) {
    if (++depth > 128) {
      return {};
    }
    const auto ancestor = node.DynamicTo<blink::WebElement>();
    if (ancestor.IsNull()) {
      continue;
    }
    const std::string type = ancestor.GetAttribute("itemtype").Utf8();
    if (type == "https://schema.org/Order" ||
        type == "http://schema.org/Order") {
      return ancestor;
    }
  }
  return {};
}

using mojom::NativePagePaymentOutcome;

// Only a unique, inline Schema.org Invoice attached to this Order can
// supply a claim. Never read document-wide banners, attributes containing a
// hidden value, an invoice that lists other orders, or payment inputs.
// Microdata property names are whitespace-separated tokens.
std::optional<std::string> ReadOrderInvoicePaymentStatus(
    const blink::WebElement& order) {
  const auto invoices = order.QuerySelectorAll("[itemprop~='partOfInvoice']");
  if (invoices.empty()) {
    return std::string();
  }
  if (invoices.size() != 1) {
    return std::nullopt;
  }
  const auto& invoice = invoices[0];
  const auto invoice_type = invoice.GetAttribute("itemtype").Utf8();
  if (!invoice.HasAttribute("itemscope") || invoice.HasAttribute("itemref") ||
      !(invoice_type == "https://schema.org/Invoice" ||
        invoice_type == "http://schema.org/Invoice") ||
      !invoice.QuerySelector("[itemprop~='referencesOrder'], [itemscope]")
           .IsNull()) {
    return std::nullopt;
  }
  const auto owner = FindPaymentOrderContext(invoice);
  if (owner.IsNull() || owner.GetDomNodeId() != order.GetDomNodeId()) {
    return std::nullopt;
  }
  const auto statuses = invoice.QuerySelectorAll("[itemprop~='paymentStatus']");
  if (statuses.empty()) {
    return std::string();
  }
  if (statuses.size() != 1 || statuses[0].HasAttribute("content") ||
      statuses[0].HasAttribute("itemref") ||
      !IsRenderedPaymentTerm(statuses[0])) {
    return std::nullopt;
  }
  return base::ToLowerASCII(base::TrimWhitespaceASCII(
      statuses[0].TextContent().Utf8(), base::TRIM_ALL));
}

bool CanReadNewPaymentResult(const blink::WebElement& order) {
  if (order.IsNull() || order.HasAttribute("itemref")) {
    return false;
  }
  const auto before = ReadOrderInvoicePaymentStatus(order);
  return before && (before->empty() || *before == "payment due" ||
                    *before == "payment pending" || *before == "pending");
}

std::optional<mojom::NativePagePaymentTermsPtr> ReadRenderedPaymentTerms(
    const blink::WebElement& target) {
  const auto context = FindPaymentOrderContext(target);
  if (context.IsNull()) {
    return std::nullopt;
  }
  const auto prices = context.QuerySelectorAll("[itemprop~='price']");
  const auto currencies =
      context.QuerySelectorAll("[itemprop~='priceCurrency']");
  const auto payees = context.QuerySelectorAll("[itemprop~='seller']");
  const auto payable_ids = context.QuerySelectorAll("[itemprop~='orderNumber']");
  const auto belongs_to_order = [&context](const blink::WebElement& element) {
    const auto order = FindPaymentOrderContext(element);
    return !order.IsNull() &&
           order.GetDomNodeId() == context.GetDomNodeId();
  };
  if (prices.size() != 1 || currencies.size() != 1 || payees.size() != 1 ||
      payable_ids.size() != 1 || !IsRenderedPaymentTerm(prices[0]) ||
      !IsRenderedPaymentTerm(currencies[0]) ||
      !IsRenderedPaymentTerm(payees[0]) ||
      !IsRenderedPaymentTerm(payable_ids[0]) ||
      !belongs_to_order(prices[0]) || !belongs_to_order(currencies[0]) ||
      !belongs_to_order(payees[0]) || !belongs_to_order(payable_ids[0])) {
    return std::nullopt;
  }

  const std::string price =
      base::TrimWhitespaceASCII(prices[0].TextContent().Utf8(), base::TRIM_ALL);
  const std::string currency = base::ToUpperASCII(base::TrimWhitespaceASCII(
      currencies[0].TextContent().Utf8(), base::TRIM_ALL));
  const std::string payee =
      base::TrimWhitespaceASCII(payees[0].TextContent().Utf8(), base::TRIM_ALL);
  const std::string payable_id = base::TrimWhitespaceASCII(
      payable_ids[0].TextContent().Utf8(), base::TRIM_ALL);
  if (price.empty() || price.size() > 32 || payee.empty() ||
      payee.size() > 160 || currency.size() != 3 || payable_id.empty() ||
      payable_id.size() > 256 || !base::IsStringASCII(payable_id) ||
      payable_id.find_first_of("\r\n\t") != std::string::npos) {
    return std::nullopt;
  }

  std::string whole;
  std::string fraction;
  if (!RE2::FullMatch(price, R"(([0-9]{1,12})(?:\.([0-9]{1,4}))?)", &whole,
                      &fraction)) {
    return std::nullopt;
  }
  int scale = 0;
  if (currency == "JPY" || currency == "KRW") {
    scale = 0;
  } else if (currency == "KWD" || currency == "BHD") {
    scale = 3;
  } else if (currency == "USD" || currency == "EUR" || currency == "GBP" ||
             currency == "CAD" || currency == "AUD" || currency == "NZD" ||
             currency == "CHF" || currency == "CNY" || currency == "INR" ||
             currency == "SGD" || currency == "HKD") {
    scale = 2;
  } else {
    return std::nullopt;
  }
  if (fraction.size() > static_cast<size_t>(scale)) {
    return std::nullopt;
  }
  fraction.append(static_cast<size_t>(scale) - fraction.size(), '0');
  std::string amount_minor = whole + fraction;
  const size_t first_nonzero = amount_minor.find_first_not_of('0');
  amount_minor = first_nonzero == std::string::npos
                     ? "0"
                     : amount_minor.substr(first_nonzero);
  if (amount_minor == "0" || payee.find('\n') != std::string::npos ||
      payee.find('\r') != std::string::npos ||
      currency.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") !=
          std::string::npos) {
    return std::nullopt;
  }
  return mojom::NativePagePaymentTerms::New(payee, currency, amount_minor,
                                            scale, std::string(), payable_id);
}

// Re-read in Blink after layout and scrolling. A document and node can
// survive a relabel, focus transfer or edit while the IPC is in flight.
bool MatchesObservation(const blink::WebElement& element,
                        const NativeControlTarget& target,
                        NativeControlAction action) {
  const auto& expected = target.observed;
  if (!expected) {
    return true;  // Selector-prepared controls keep their existing contract.
  }
  if (expected->name.empty() || expected->name.size() > 160 ||
      (action != NativeControlAction::kActivate &&
       action != NativeControlAction::kEdit)) {
    return false;
  }
  auto document = element.GetDocument();
  blink::WebAXContext context(document, ui::kAXModeWebContentsOnly);
  context.UpdateAXForAllDocuments();
  auto object = blink::WebAXObject::FromWebNode(element);
  auto focus = blink::WebAXObject::FromWebDocumentFocused(document);
  const auto role = action == NativeControlAction::kEdit
                        ? ax::mojom::Role::kTextField
                        : ax::mojom::Role::kButton;
  if (object.IsDetached() || object.IsIgnored() || !object.IsIncludedInTree() ||
      object.AxID() != target.node_id || object.Role() != role ||
      focus.IsDetached() || focus.AxID() != expected->focus_id) {
    return false;
  }
  const auto name = object.GetName();
  const auto value = object.GetValueForControl();
  return name.length() <= 160 && value.length() <= 256 &&
         name.Utf8() == expected->name &&
         std::ranges::equal(crypto::hash::Sha256(value.Utf8()),
                            expected->value_digest);
}

std::string_view TapePointerRole(const blink::WebElement& element) {
  const auto role = element.GetAttribute("role");
  if (!role.IsEmpty()) {
    if (role.length() > 16) {
      return {};
    }
    const std::string raw_role = role.Utf8();
    // Multiple roles, unknown roles and presentation are ambiguous here.
    constexpr std::string_view kRoles[] = {"button",  "link",     "checkbox",
                                           "radio",   "menuitem", "tab",
                                           "textbox", "combobox"};
    for (std::string_view supported : kRoles) {
      if (raw_role == supported) {
        return supported;
      }
    }
    return {};
  }
  if (element.HasHTMLTagName(blink::WebString::FromAscii("a")) &&
      element.HasAttribute("href")) {
    return "link";
  }
  const auto field = element.DynamicTo<blink::WebFormControlElement>();
  if (field.IsNull()) {
    return {};
  }
  switch (field.FormControlType()) {
    case FormControlType::kButtonButton:
    case FormControlType::kButtonSubmit:
    case FormControlType::kButtonReset:
    case FormControlType::kButtonPopover:
    case FormControlType::kInputButton:
    case FormControlType::kInputSubmit:
    case FormControlType::kInputReset:
      return "button";
    case FormControlType::kInputCheckbox:
      return "checkbox";
    case FormControlType::kInputRadio:
      return "radio";
    case FormControlType::kTextArea:
    case FormControlType::kInputText:
    case FormControlType::kInputEmail:
    case FormControlType::kInputTelephone:
    case FormControlType::kInputUrl:
      return element.HasAttribute("list") ? "combobox" : "textbox";
    case FormControlType::kSelectOne:
      return "combobox";
    default:
      return {};
  }
}

bool IsPrivateTapeTarget(const blink::WebElement& hit) {
  int depth = 0;
  for (blink::WebNode node = hit; !node.IsNull();
       node = node.ParentOrShadowHostNode()) {
    if (++depth > 128) {
      return true;
    }
    const auto element = node.DynamicTo<blink::WebElement>();
    if (!element.IsNull() &&
        (HasSensitiveDescriptor(element) ||
         element.HasAttribute("data-private") ||
         element.HasAttribute("data-sensitive") ||
         element.HasAttribute("data-secret") ||
         element.HasAttribute("data-contextual-assist-private") ||
         element.HasAttribute("data-contextual-assist-exclude") ||
         element.HasAttribute("hidden") || element.HasAttribute("inert") ||
         base::EqualsCaseInsensitiveASCII(
             element.GetAttribute("aria-hidden").Utf8(), "true"))) {
      return true;
    }
  }
  return false;
}

mojom::TapePointerReleaseDescriptionPtr DescribeTapePointerRelease(
    const blink::WebElement& hit) {
  if (!hit.IsConnected() || IsPrivateTapeTarget(hit)) {
    return nullptr;
  }

  // Walk only through neutral inline wrappers. Stop at another semantic
  // target rather than describing an unrelated outer control.
  for (blink::WebElement element = hit; !element.IsNull();
       element = element.ParentNode().DynamicTo<blink::WebElement>()) {
    const auto role = TapePointerRole(element);
    if (role.empty()) {
      if (!element.HasAttribute("role") &&
          (element.HasHTMLTagName(blink::WebString::FromAscii("span")) ||
           element.HasHTMLTagName(blink::WebString::FromAscii("b")) ||
           element.HasHTMLTagName(blink::WebString::FromAscii("em")) ||
           element.HasHTMLTagName(blink::WebString::FromAscii("strong")))) {
        continue;
      }
      return nullptr;
    }

    std::optional<std::string> name;
    const bool value_control =
        element.HasHTMLTagName(blink::WebString::FromAscii("input")) ||
        element.HasHTMLTagName(blink::WebString::FromAscii("textarea")) ||
        element.HasHTMLTagName(blink::WebString::FromAscii("select"));
    if (!value_control && role != "textbox" && role != "combobox" &&
        !element.HasAttribute("aria-labelledby")) {
      // These are the accessible-name sources we can verify without a layout
      // update, referenced content, generated text or form-value reads.
      auto source = element.GetAttribute("aria-label");
      if (source.IsEmpty() && (role == "button" || role == "link" ||
                               role == "menuitem" || role == "tab")) {
        const auto child = element.FirstChild();
        if (!child.IsNull() && child.IsTextNode() &&
            child.NextSibling().IsNull()) {
          source = child.NodeValue();
        }
      }
      if (!source.IsEmpty() && source.length() <= 160) {
        auto label = base::CollapseWhitespaceASCII(source.Utf8(), false);
        // Drop suspicious labels before leaving the renderer. The engine
        // still applies its canonical redactor and display bound.
        static const base::NoDestructor<RE2> private_name(
            R"((?i)(https?://|[^ \t]+@[^ \t]+|[0-9]{4,}|\b(password|token|secret|bearer|credential|passcode|api[-_ ]?key)\b))");
        if (!label.empty() && !RE2::PartialMatch(label, *private_name)) {
          name = std::move(label);
        }
      }
    }
    return mojom::TapePointerReleaseDescription::New(std::string(role),
                                                     std::move(name));
  }
  return nullptr;
}

mojom::TapePointerReleaseDescriptionPtr DescribeTapeInputWitness(
    const blink::WebElement& hit,
    blink::WebLocalFrame::TapeInputWitnessType type) {
  using blink::WebLocalFrame::TapeInputWitnessType;
  if (type == TapeInputWitnessType::kTouch) {
    return DescribeTapePointerRelease(hit);
  }
  if (!hit.IsConnected() || IsPrivateTapeTarget(hit)) {
    return nullptr;
  }
  if (type == TapeInputWitnessType::kWheelDocument) {
    return mojom::TapePointerReleaseDescription::New("document", std::nullopt);
  }
  if (type == TapeInputWitnessType::kWheelRegion) {
    return mojom::TapePointerReleaseDescription::New("region", std::nullopt);
  }
  const auto role = TapePointerRole(hit);
  if (role.empty() ||
      (type == TapeInputWitnessType::kInsertText && role != "textbox" &&
       role != "combobox")) {
    return nullptr;
  }
  return mojom::TapePointerReleaseDescription::New(std::string(role),
                                                   std::nullopt);
}

class NativeControlAgent final : public content::RenderFrameObserver,
                                 public mojom::NativeControlAgent {
 public:
  explicit NativeControlAgent(content::RenderFrame* frame)
      : content::RenderFrameObserver(frame) {
    frame->GetAssociatedInterfaceRegistry()
        ->AddInterface<mojom::NativeControlAgent>(base::BindRepeating(
            &NativeControlAgent::Bind, base::Unretained(this)));
    if (auto* web_frame = frame->GetWebFrame()) {
      web_frame->SetPointerReleaseObserver(
          base::BindRepeating(&NativeControlAgent::RecordTapePointerRelease,
                              weak_factory_.GetWeakPtr()));
      web_frame->SetInputWitnessObserver(
          base::BindRepeating(&NativeControlAgent::RecordTapeInputWitness,
                              weak_factory_.GetWeakPtr()));
    }
  }

 private:
  void OnDestruct() override { delete this; }

  void RecordTapePointerRelease(const base::UnguessableToken& token,
                                const blink::WebElement& hit) {
    const auto document = hit.GetDocument().Token();
    if (pointer_release_ && pointer_release_->token == token) {
      pointer_release_->description.reset();
      return;
    }
    pointer_release_.emplace(
        PointerRelease{token, document, DescribeTapePointerRelease(hit)});
  }

  void RecordTapeInputWitness(
      const base::UnguessableToken& token,
      const blink::WebElement& hit,
      blink::WebLocalFrame::TapeInputWitnessType type) {
    const auto document = hit.GetDocument().Token();
    if (pointer_release_ && pointer_release_->token == token) {
      pointer_release_->description.reset();
      return;
    }
    pointer_release_.emplace(PointerRelease{
        token, document, DescribeTapeInputWitness(hit, type)});
  }

  void TakeTapePointerRelease(
      const base::UnguessableToken& token,
      TakeTapePointerReleaseCallback callback) override {
    auto* frame = render_frame()->GetWebFrame();
    const auto document = frame ? frame->GetDocument() : blink::WebDocument();
    if (document.IsNull() || !pointer_release_ ||
        pointer_release_->token != token ||
        document.Token() != pointer_release_->document) {
      std::move(callback).Run(nullptr);
      return;
    }
    auto description = std::move(pointer_release_->description);
    // Keep the spent token so duplicate delivery cannot refill this slot.
    std::move(callback).Run(std::move(description));
  }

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
        NativeControlTarget::New(doc.Token(), matches[0].GetDomNodeId(),
                                 /*observed=*/nullptr));
  }

  void Dispatch(mojom::NativeControlTargetPtr target,
                NativeControlAction action,
                const std::string& text,
                base::TimeTicks deadline,
                int32_t bottom_inset_dips,
                bool describe_for_tape,
                DispatchCallback callback) override {
    auto* frame = render_frame()->GetWebFrame();
    auto doc = frame ? frame->GetDocument() : blink::WebDocument();
    if (doc.IsNull() || doc.Token() != target->document ||
        base::TimeTicks::Now() >= deadline) {
      std::move(callback).Run(NativeControlDispatch::kRejected, std::nullopt,
                              std::nullopt);
      return;
    }
    auto element = blink::WebNode::FromDomNodeId(target->node_id)
                       .DynamicTo<blink::WebElement>();
    if (!IsAllowedControl(*frame, element, action) ||
        base::TimeTicks::Now() >= deadline) {
      std::move(callback).Run(NativeControlDispatch::kRejected, std::nullopt,
                              std::nullopt);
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
          std::move(callback).Run(NativeControlDispatch::kRejected,
                                  std::nullopt, std::nullopt);
          return;
        }
      }
    }

    if (target->observed &&
        (describe_for_tape || !MatchesObservation(element, *target, action) ||
         !IsAllowedControl(*frame, element, action) ||
         base::TimeTicks::Now() >= deadline)) {
      std::move(callback).Run(NativeControlDispatch::kRejected, std::nullopt);
      return;
    }
    switch (action) {
      case NativeControlAction::kActivate: {
        auto name = describe_for_tape ? TapeButtonName(element) : std::nullopt;
        if (describe_for_tape && (!IsAllowedControl(*frame, element, action) ||
                                  base::TimeTicks::Now() >= deadline)) {
          std::move(callback).Run(NativeControlDispatch::kRejected,
                                  std::nullopt, std::nullopt);
          return;
        }
        if (!element.SimulateAccessibilityClick()) {
          std::move(callback).Run(NativeControlDispatch::kRejected,
                                  std::nullopt, std::nullopt);
          return;
        }
        std::move(callback).Run(NativeControlDispatch::kDispatched,
                                std::move(name), std::nullopt);
        return;
      }
      case NativeControlAction::kFocus:
        element.Focus();
        break;
      case NativeControlAction::kEdit: {
        // Read the role before input/change handlers can mutate the control.
        auto tape_role = describe_for_tape
                             ? std::optional<std::string>(
                                   TapePointerRole(element))
                             : std::nullopt;
        element.To<blink::WebFormControlElement>().SetValue(
            blink::WebString::FromUtf8(text), /*send_events=*/true);
        std::move(callback).Run(NativeControlDispatch::kDispatched,
                                std::nullopt, std::move(tape_role));
        return;
      }
    }
    std::move(callback).Run(NativeControlDispatch::kDispatched, std::nullopt,
                            std::nullopt);
  }

  void PreparePagePayment(const std::string& selector,
                          PreparePagePaymentCallback callback) override {
    auto* frame = render_frame()->GetWebFrame();
    auto document = frame ? frame->GetDocument() : blink::WebDocument();
    if (document.IsNull()) {
      std::move(callback).Run(nullptr, nullptr);
      return;
    }
    const auto matches =
        document.QuerySelectorAll(blink::WebString::FromUtf8(selector));
    if (matches.size() != 1 ||
        !IsAllowedControl(*frame, matches[0], NativeControlAction::kActivate)) {
      std::move(callback).Run(nullptr, nullptr);
      return;
    }
    auto terms = ReadRenderedPaymentTerms(matches[0]);
    const auto action_name = TapeButtonName(matches[0]);
    if (!terms || !action_name || !document.Equals(frame->GetDocument())) {
      std::move(callback).Run(nullptr, nullptr);
      return;
    }
    (*terms)->action_name = *action_name;
    std::move(callback).Run(
        NativeControlTarget::New(document.Token(), matches[0].GetDomNodeId(),
                                 /*observed=*/nullptr),
        std::move(*terms));
  }

  void CommitPagePayment(mojom::NativeControlTargetPtr target,
                         mojom::NativePagePaymentTermsPtr expected_terms,
                         base::TimeTicks deadline,
                         CommitPagePaymentCallback callback) override {
    auto* frame = render_frame()->GetWebFrame();
    auto document = frame ? frame->GetDocument() : blink::WebDocument();
    if (!target || target->observed || target->node_id <= 0 ||
        !expected_terms || document.IsNull() ||
        document.Token() != target->document ||
        base::TimeTicks::Now() >= deadline) {
      std::move(callback).Run(NativeControlDispatch::kRejected, std::nullopt);
      return;
    }
    auto element = blink::WebNode::FromDomNodeId(target->node_id)
                       .DynamicTo<blink::WebElement>();
    if (!IsAllowedControl(*frame, element, NativeControlAction::kActivate)) {
      std::move(callback).Run(NativeControlDispatch::kRejected, std::nullopt);
      return;
    }
    const auto order = FindPaymentOrderContext(element);
    const bool read_result = CanReadNewPaymentResult(order);
    const int order_id = read_result ? order.GetDomNodeId() : 0;
    auto current_terms = ReadRenderedPaymentTerms(element);
    if (!current_terms ||
        !IsAllowedControl(*frame, element, NativeControlAction::kActivate) ||
        !document.Equals(frame->GetDocument())) {
      std::move(callback).Run(NativeControlDispatch::kRejected, std::nullopt);
      return;
    }
    const auto action_name = TapeButtonName(element);
    if (!action_name || (*current_terms)->payee != expected_terms->payee ||
        (*current_terms)->currency != expected_terms->currency ||
        (*current_terms)->amount_minor != expected_terms->amount_minor ||
        (*current_terms)->scale != expected_terms->scale ||
        (*current_terms)->payable_id != expected_terms->payable_id ||
        *action_name != expected_terms->action_name || !element.IsConnected() ||
        (read_result && !order.Equals(FindPaymentOrderContext(element))) ||
        !element.GetDocument().Equals(frame->GetDocument()) ||
        !document.Equals(frame->GetDocument()) ||
        base::TimeTicks::Now() >= deadline) {
      std::move(callback).Run(NativeControlDispatch::kRejected, std::nullopt);
      return;
    }
    const auto self = weak_factory_.GetWeakPtr();
    if (!element.SimulateAccessibilityClick()) {
      std::move(callback).Run(NativeControlDispatch::kRejected, std::nullopt);
      return;
    }
    if (!self) {
      std::move(callback).Run(NativeControlDispatch::kUnconfirmed, std::nullopt);
      return;
    }
    self->page_payment_result_.reset();
    std::optional<base::UnguessableToken> result_read_token;
    if (read_result) {
      result_read_token = base::UnguessableToken::Create();
      self->page_payment_result_.emplace(PendingPagePaymentResult{
          .token = *result_read_token,
          .document = target->document,
          .order_id = order_id,
          .payable_id = std::move(expected_terms->payable_id),
          .expires = base::TimeTicks::Now() + base::Seconds(4),
      });
    }
    std::move(callback).Run(NativeControlDispatch::kDispatched,
                            result_read_token);
  }

  void ReadPagePaymentResult(const base::UnguessableToken& token,
                             ReadPagePaymentResultCallback callback) override {
    if (!page_payment_result_ || page_payment_result_->token != token) {
      std::move(callback).Run(NativePagePaymentOutcome::kUnknown);
      return;
    }
    const auto attempt = std::exchange(page_payment_result_, std::nullopt);
    const auto current = [&]() -> blink::WebDocument {
      auto* frame = render_frame()->GetWebFrame();
      return frame ? frame->GetDocument() : blink::WebDocument();
    };
    const auto document = current();
    auto order = blink::WebNode::FromDomNodeId(attempt->order_id)
                     .DynamicTo<blink::WebElement>();
    if (document.IsNull() || document.Token() != attempt->document || order.IsNull() ||
        !order.IsConnected() || !order.GetDocument().Equals(document) ||
        order.HasAttribute("itemref") || base::TimeTicks::Now() >= attempt->expires) {
      std::move(callback).Run(NativePagePaymentOutcome::kUnknown);
      return;
    }
    const auto ids = order.QuerySelectorAll("[itemprop~='orderNumber']");
    if (ids.size() != 1 || !IsRenderedPaymentTerm(ids[0])) {
      std::move(callback).Run(NativePagePaymentOutcome::kUnknown);
      return;
    }
    const auto owner = FindPaymentOrderContext(ids[0]);
    if (owner.IsNull() || owner.GetDomNodeId() != attempt->order_id ||
        base::TrimWhitespaceASCII(ids[0].TextContent().Utf8(),
                                  base::TRIM_ALL) != attempt->payable_id) {
      std::move(callback).Run(NativePagePaymentOutcome::kUnknown);
      return;
    }
    const auto status = ReadOrderInvoicePaymentStatus(order);
    auto outcome = NativePagePaymentOutcome::kUnknown;
    if (status && order.IsConnected() && document.Equals(current()) &&
        base::TimeTicks::Now() < attempt->expires) {
      if (*status == "payment complete" || *status == "paid") {
        outcome = NativePagePaymentOutcome::kPageReportedPaid;
      } else if (*status == "payment declined" || *status == "declined") {
        outcome = NativePagePaymentOutcome::kPageReportedDeclined;
      }
    }
    std::move(callback).Run(outcome);
  }

  struct PendingPagePaymentResult {
    base::UnguessableToken token;
    blink::DocumentToken document;
    int order_id;
    std::string payable_id;
    base::TimeTicks expires;
  };
  std::optional<PendingPagePaymentResult> page_payment_result_;

  struct PointerRelease {
    base::UnguessableToken token;
    blink::DocumentToken document;
    mojom::TapePointerReleaseDescriptionPtr description;
  };
  std::optional<PointerRelease> pointer_release_;
  mojo::AssociatedReceiverSet<mojom::NativeControlAgent> receivers_;
  base::WeakPtrFactory<NativeControlAgent> weak_factory_{this};
};

}  // namespace

void InstallNativeControlAgent(content::RenderFrame* frame) {
  if (frame->IsMainFrame()) {
    new NativeControlAgent(frame);
  }
}

}  // namespace magican
