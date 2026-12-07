// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican/em_page_agent.h"

#include <stddef.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "content/public/renderer/render_frame.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_registry.h"
#include "third_party/blink/public/platform/web_string.h"
#include "third_party/blink/public/web/web_document.h"
#include "third_party/blink/public/web/web_element.h"
#include "third_party/blink/public/web/web_local_frame.h"
#include "third_party/blink/public/web/web_node.h"
#include "third_party/blink/public/web/web_view.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size_f.h"

namespace magican {
namespace {

constexpr size_t kMaxControls = 64;
constexpr size_t kMaxExcerptScalars = 4000;
constexpr int kMaxCssPx = 10000000;

blink::WebString Ascii(const char* text) {
  return blink::WebString::FromAscii(text);
}

bool IsPassword(const blink::WebElement& element) {
  if (!element || !element.HasHTMLTagName(Ascii("input"))) {
    return false;
  }
  return base::EqualsCaseInsensitiveASCII(element.GetAttribute(Ascii("type")).Utf8(),
                                          "password");
}

bool IsTypingControl(const blink::WebElement& element) {
  if (!element) {
    return false;
  }
  if (element.IsEditable() || element.IsContentEditable() || IsPassword(element)) {
    return true;
  }
  return element.HasHTMLTagName(Ascii("input")) ||
         element.HasHTMLTagName(Ascii("textarea"));
}

// True when the selection sits in an editable or password control, or when
// there are too many candidates to be sure. Does not read the selection text.
bool SelectionInControl(blink::WebLocalFrame* frame) {
  const blink::WebDocument document = frame->GetDocument();
  const blink::WebElement focused = document.FocusedElement();
  if (IsTypingControl(focused)) {
    return true;
  }
  for (blink::WebNode node = focused; node;
       node = node.ParentOrShadowHostNode()) {
    if (node.IsContentEditable()) {
      return true;
    }
  }
  const std::vector<blink::WebElement> controls = document.QuerySelectorAll(
      Ascii("input, textarea, [contenteditable]"));
  if (controls.size() > kMaxControls) {
    return true;
  }
  for (const blink::WebElement& control : controls) {
    if (control.ContainsFrameSelection() && IsTypingControl(control)) {
      return true;
    }
  }
  return false;
}

bool LooksLikeArticle(const blink::WebDocument& document) {
  if (document.QuerySelector(Ascii("article"))) {
    return true;
  }
  const blink::WebElement main = document.QuerySelector(Ascii("main"));
  if (!main) {
    return false;
  }
  return main.QuerySelectorAll(Ascii("p")).size() >= 3;
}

int ClampPx(float value) {
  if (!(value > 0.f)) {
    return 0;
  }
  if (value > static_cast<float>(kMaxCssPx)) {
    return kMaxCssPx;
  }
  return static_cast<int>(value);
}

void Wipe(std::string* value) {
  if (!value) {
    return;
  }
  value->assign(value->size(), '\0');
  value->clear();
}

// Keeps the last `max_scalars` Unicode scalars. Invalid UTF-8 yields empty.
std::string TailScalars(std::string_view text, size_t max_scalars) {
  std::vector<size_t> starts;
  for (size_t i = 0; i < text.size();) {
    const auto lead = static_cast<unsigned char>(text[i]);
    size_t need = 1;
    if (lead < 0x80) {
      need = 1;
    } else if ((lead & 0xE0) == 0xC0 && lead >= 0xC2) {
      need = 2;
    } else if ((lead & 0xF0) == 0xE0) {
      need = 3;
    } else if ((lead & 0xF8) == 0xF0 && lead <= 0xF4) {
      need = 4;
    } else {
      return std::string();
    }
    if (i + need > text.size()) {
      return std::string();
    }
    starts.push_back(i);
    i += need;
  }
  if (starts.size() <= max_scalars) {
    return std::string(text);
  }
  return std::string(text.substr(starts[starts.size() - max_scalars]));
}

std::string HeadScalars(std::string_view text, size_t max_scalars) {
  size_t scalars = 0;
  size_t i = 0;
  for (; i < text.size() && scalars < max_scalars;) {
    const auto lead = static_cast<unsigned char>(text[i]);
    size_t need = 1;
    if (lead < 0x80) {
      need = 1;
    } else if ((lead & 0xE0) == 0xC0 && lead >= 0xC2) {
      need = 2;
    } else if ((lead & 0xF0) == 0xE0) {
      need = 3;
    } else if ((lead & 0xF8) == 0xF0 && lead <= 0xF4) {
      need = 4;
    } else {
      return std::string();
    }
    if (i + need > text.size()) {
      return std::string();
    }
    i += need;
    ++scalars;
  }
  return std::string(text.substr(0, i));
}

bool IsReadingElement(const blink::WebElement& element) {
  if (!element || element.IsEditable() || element.IsContentEditable() ||
      IsTypingControl(element) || element.RootEditableElement()) {
    return false;
  }
  if (element.HasHTMLTagName(Ascii("script")) ||
      element.HasHTMLTagName(Ascii("style")) ||
      element.HasHTMLTagName(Ascii("noscript")) ||
      element.HasHTMLTagName(Ascii("textarea")) ||
      element.HasHTMLTagName(Ascii("input"))) {
    return false;
  }
  return true;
}

std::string_view TrimAscii(std::string_view text) {
  while (!text.empty() && base::IsAsciiWhitespace(text.front())) {
    text.remove_prefix(1);
  }
  while (!text.empty() && base::IsAsciiWhitespace(text.back())) {
    text.remove_suffix(1);
  }
  return text;
}

// Computed colors serialize as rgb()/rgba() or a modern functional form.
// An unparsed value is not proof the glyphs paint.
bool AlphaIsPositive(std::string_view raw) {
  std::string_view text = TrimAscii(raw);
  if (text.empty()) {
    return false;
  }
  if (text.back() == '%') {
    text.remove_suffix(1);
    text = TrimAscii(text);
    double percent = 0.0;
    return base::StringToDouble(text, &percent) && percent > 0.0;
  }
  double value = 0.0;
  return base::StringToDouble(text, &value) && value > 0.0;
}

bool ColorIsOpaque(std::string_view css) {
  // Computed sRGB is `rgb(...)` when opaque and `rgba(...)` otherwise.
  // `rgba` shares the `rgb` prefix, so the alpha form is matched first.
  const std::string lower = base::ToLowerASCII(TrimAscii(css));
  css = lower;
  if (css.empty() || css == "transparent") {
    return false;
  }
  const size_t slash = css.rfind('/');
  if (slash != std::string_view::npos) {
    const size_t end = css.rfind(')');
    if (end == std::string_view::npos || end <= slash) {
      return false;
    }
    return AlphaIsPositive(css.substr(slash + 1, end - slash - 1));
  }
  if ((css.starts_with("rgba(") || css.starts_with("hsla(") ||
       css.starts_with("hwba(")) &&
      css.ends_with(")")) {
    const size_t comma = css.rfind(',');
    if (comma == std::string_view::npos) {
      return false;
    }
    return AlphaIsPositive(css.substr(comma + 1, css.size() - comma - 2));
  }
  if (css.starts_with("rgb(") && css.ends_with(")")) {
    return true;
  }
  return css.find('(') != std::string_view::npos && css.ends_with(")");
}

// The fill color paints the glyphs when it is set. Otherwise `color` does.
// Transparent in either role rejects the text. An empty fill is not an
// override. GetComputedValue is non-const; the caller holds a mutable element.
bool GlyphColorPaints(blink::WebElement element) {
  const std::string fill =
      element.GetComputedValue(Ascii("-webkit-text-fill-color")).Utf8();
  if (!fill.empty()) {
    return ColorIsOpaque(fill);
  }
  return ColorIsOpaque(element.GetComputedValue(Ascii("color")).Utf8());
}

// Computed opacity is the element's own opacity, not the multiplied ancestor
// value, so a child of opacity:0 still has to be rejected by the walk.
// visibility:hidden, display:none, and content-visibility:hidden do not paint.
// An empty or unparsed value is not proof.
bool ComputedAllowsPaint(blink::WebElement element) {
  if (!element || !element.IsConnected()) {
    return false;
  }
  const std::string opacity = element.GetComputedValue(Ascii("opacity")).Utf8();
  double parsed = 0.0;
  if (opacity.empty() || !base::StringToDouble(opacity, &parsed) ||
      !(parsed > 0.0)) {
    return false;
  }
  if (element.GetComputedValue(Ascii("visibility")).Utf8() != "visible") {
    return false;
  }
  const std::string display = element.GetComputedValue(Ascii("display")).Utf8();
  if (display.empty() || display == "none") {
    return false;
  }
  const std::string content_visibility =
      element.GetComputedValue(Ascii("content-visibility")).Utf8();
  if (content_visibility.empty() || content_visibility == "hidden") {
    return false;
  }
  return true;
}

gfx::Rect ViewportRect(const blink::WebView* view) {
  if (!view) {
    return gfx::Rect();
  }
  const gfx::SizeF size = view->VisualViewportSize();
  const int view_w = static_cast<int>(size.width());
  const int view_h = static_cast<int>(size.height());
  if (view_w <= 0 || view_h <= 0) {
    return gfx::Rect();
  }
  return gfx::Rect(0, 0, view_w, view_h);
}

bool IntersectsViewport(const gfx::Rect& bounds, const gfx::SizeF& viewport) {
  if (bounds.IsEmpty()) {
    return false;
  }
  const int view_w = static_cast<int>(viewport.width());
  const int view_h = static_cast<int>(viewport.height());
  if (view_w <= 0 || view_h <= 0) {
    return false;
  }
  if (bounds.x() >= view_w || bounds.right() <= 0) {
    return false;
  }
  if (bounds.y() >= view_h || bounds.bottom() <= 0) {
    return false;
  }
  return true;
}

// Every element from `node` through the document. One opacity:0 ancestor
// hides the text even when the child's own computed opacity is 1.
bool AncestorsPaint(const blink::WebNode& node) {
  bool saw_element = false;
  for (blink::WebNode up = node; up; up = up.ParentOrShadowHostNode()) {
    blink::WebElement element = up.DynamicTo<blink::WebElement>();
    if (!element) {
      continue;
    }
    saw_element = true;
    if (!ComputedAllowsPaint(element)) {
      return false;
    }
  }
  return saw_element;
}

bool NearestInViewport(const blink::WebNode& node, blink::WebView* view) {
  if (!view) {
    return false;
  }
  const blink::WebElement element =
      node.ParentOrShadowHostNode().DynamicTo<blink::WebElement>();
  if (!element) {
    return false;
  }
  return IntersectsViewport(element.VisibleBoundsInWidget(),
                            view->VisualViewportSize());
}

// Text under `root` only when every element from the text node up through
// the document paints, the glyphs are not transparent, and the line box is
// inside the visible rect. Editable and layout-less descendants are omitted.
// A line that crosses the visible rect is omitted with it. Empty when that
// cannot be established.
std::string RenderedText(const blink::WebElement& root, blink::WebView* view) {
  const gfx::Rect viewport = ViewportRect(view);
  if (viewport.IsEmpty() || !IsReadingElement(root) || !AncestorsPaint(root) ||
      !IntersectsViewport(root.VisibleBoundsInWidget(),
                          view->VisualViewportSize())) {
    return std::string();
  }
  std::string joined;
  for (blink::WebNode node = root.NextInFlatTree(root); node;
       node = node.NextInFlatTree(root)) {
    if (!node.IsTextNode() || node.IsInUserAgentShadowRoot() ||
        node.RootEditableElement()) {
      continue;
    }
    bool rendered = false;
    blink::WebElement owner;
    for (blink::WebNode up = node.ParentOrShadowHostNode(); up;
         up = up.ParentOrShadowHostNode()) {
      const blink::WebElement element = up.DynamicTo<blink::WebElement>();
      if (element && !IsReadingElement(element)) {
        rendered = false;
        break;
      }
      if (element && !owner) {
        owner = element;
      }
      if (up.Equals(root)) {
        rendered = true;
        break;
      }
    }
    if (!rendered || !owner || !AncestorsPaint(node) ||
        !GlyphColorPaints(owner) || !NearestInViewport(node, view)) {
      continue;
    }
    gfx::Rect visible = viewport;
    visible.Intersect(owner.VisibleBoundsInWidget());
    const std::string piece = node.TextInsideViewport(visible).Utf8(
        blink::WebString::Utf8ConversionMode::kStrict);
    if (piece.empty()) {
      continue;
    }
    if (!joined.empty()) {
      joined.push_back(' ');
    }
    joined.append(piece);
    if (joined.size() > kMaxExcerptScalars * 4) {
      break;
    }
  }
  return joined;
}

std::string VisibleExcerpt(blink::WebLocalFrame* frame) {
  blink::WebView* view = frame->View();
  if (!view) {
    return std::string();
  }
  const blink::WebDocument document = frame->GetDocument();
  const std::vector<blink::WebElement> nodes =
      document.QuerySelectorAll(Ascii("p, li, h1, h2, h3, blockquote"));
  std::vector<blink::WebElement> visible;
  for (const blink::WebElement& node : nodes) {
    if (visible.size() >= kMaxControls) {
      break;
    }
    if (!IsReadingElement(node) ||
        !IntersectsViewport(node.VisibleBoundsInWidget(),
                            view->VisualViewportSize())) {
      continue;
    }
    visible.push_back(node);
  }
  std::string joined;
  for (const blink::WebElement& node : visible) {
    const std::string piece = RenderedText(node, view);
    if (piece.empty()) {
      continue;
    }
    if (!joined.empty()) {
      joined.push_back(' ');
    }
    joined.append(piece);
    if (joined.size() > kMaxExcerptScalars * 4) {
      break;
    }
  }
  return HeadScalars(joined, kMaxExcerptScalars);
}

std::string TailExcerpt(blink::WebLocalFrame* frame) {
  blink::WebView* view = frame->View();
  if (!view) {
    return std::string();
  }
  const blink::WebDocument document = frame->GetDocument();
  const std::vector<blink::WebElement> nodes =
      document.QuerySelectorAll(Ascii("p, li, h1, h2, h3, blockquote"));
  std::vector<blink::WebElement> visible;
  for (const blink::WebElement& node : nodes) {
    if (!IsReadingElement(node) ||
        !IntersectsViewport(node.VisibleBoundsInWidget(),
                            view->VisualViewportSize())) {
      continue;
    }
    visible.push_back(node);
  }
  if (visible.empty()) {
    return std::string();
  }
  const size_t begin = visible.size() > 40 ? visible.size() - 40 : 0;
  std::string joined;
  for (size_t i = begin; i < visible.size(); ++i) {
    const std::string piece = RenderedText(visible[i], view);
    if (piece.empty()) {
      continue;
    }
    if (!joined.empty()) {
      joined.push_back(' ');
    }
    joined.append(piece);
  }
  return TailScalars(joined, kMaxExcerptScalars);
}

}  // namespace

// static
void EmPageAgent::MaybeCreate(content::RenderFrame* frame,
                              blink::AssociatedInterfaceRegistry* registry) {
  if (frame->IsMainFrame()) {
    new EmPageAgent(frame, registry);
  }
}

EmPageAgent::EmPageAgent(content::RenderFrame* frame,
                         blink::AssociatedInterfaceRegistry* registry)
    : content::RenderFrameObserver(frame) {
  registry->AddInterface<mojom::EmPageAgent>(base::BindRepeating(
      &EmPageAgent::Bind, weak_factory_.GetWeakPtr()));
}

EmPageAgent::~EmPageAgent() = default;

void EmPageAgent::Bind(
    mojo::PendingAssociatedReceiver<mojom::EmPageAgent> pending) {
  receiver_.reset();
  receiver_.Bind(std::move(pending));
  receiver_.set_disconnect_handler(
      base::BindOnce(&EmPageAgent::Stop, weak_factory_.GetWeakPtr()));
}

void EmPageAgent::Stop() {
  armed_ = false;
  user_scroll_unreported_ = false;
  poll_timer_.Stop();
  if (host_.is_bound()) {
    host_.set_disconnect_handler(base::DoNothing());
    host_.reset();
  }
}

void EmPageAgent::OnDestruct() {
  Stop();
  delete this;
}

void EmPageAgent::DidCreateNewDocument() {
  Stop();
  receiver_.reset();
}

void EmPageAgent::DidChangeScrollOffset(blink::mojom::ScrollType type) {
  if (!armed_ || !host_.is_bound()) {
    return;
  }
  // kUser is the keyboard and scrollbar user-scroll path. kCompositor is also
  // how a programmatic scroll is reported, so it does not count, and it
  // clears a kUser sample that has not been sent yet.
  user_scroll_unreported_ = type == blink::mojom::ScrollType::kUser;
  Poll();
}

void EmPageAgent::Arm(
    mojo::PendingAssociatedRemote<mojom::EmPageHost> host) {
  host_.reset();
  host_.Bind(std::move(host));
  host_.set_disconnect_handler(
      base::BindOnce(&EmPageAgent::Stop, weak_factory_.GetWeakPtr()));
  armed_ = true;
  poll_timer_.Start(FROM_HERE, base::Milliseconds(450), this,
                    &EmPageAgent::Poll);
  Poll();
}

void EmPageAgent::Disarm() {
  Stop();
}

void EmPageAgent::SelectionIsPrivate(SelectionIsPrivateCallback callback) {
  bool is_private = true;
  if (armed_) {
    if (blink::WebLocalFrame* frame = render_frame()->GetWebFrame()) {
      is_private = !frame->HasSelection() || SelectionInControl(frame);
    }
  }
  std::move(callback).Run(is_private);
}

void EmPageAgent::PullExcerpt(bool tail, PullExcerptCallback callback) {
  std::string text;
  if (armed_) {
    if (blink::WebLocalFrame* frame = render_frame()->GetWebFrame()) {
      text = tail ? TailExcerpt(frame) : VisibleExcerpt(frame);
    }
  }
  std::move(callback).Run(text);
  Wipe(&text);
}

void EmPageAgent::Poll() {
  if (!armed_ || !host_.is_bound()) {
    return;
  }
  const bool user_operation = user_scroll_unreported_;
  user_scroll_unreported_ = false;
  blink::WebLocalFrame* frame = render_frame()->GetWebFrame();
  if (!frame) {
    return;
  }
  const blink::WebDocument document = frame->GetDocument();
  blink::WebView* view = frame->View();
  const int scroll_y = ClampPx(frame->GetScrollOffset().y());
  const int doc_h = ClampPx(static_cast<float>(frame->DocumentSize().height()));
  const int view_h =
      view ? ClampPx(view->VisualViewportSize().height()) : 0;
  const bool article = LooksLikeArticle(document);
  host_->Reading(scroll_y, doc_h, view_h, article, user_operation);
}

}  // namespace magican
