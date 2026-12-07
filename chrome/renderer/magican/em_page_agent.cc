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
#include "base/strings/string_util.h"
#include "content/public/renderer/render_frame.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_registry.h"
#include "third_party/blink/public/platform/web_string.h"
#include "third_party/blink/public/web/web_document.h"
#include "third_party/blink/public/web/web_element.h"
#include "third_party/blink/public/web/web_local_frame.h"
#include "third_party/blink/public/web/web_view.h"
#include "ui/gfx/geometry/rect.h"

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
  return !element.VisibleBoundsInWidget().IsEmpty();
}

// Text under `root` only when every element from the text node up to `root`
// is a rendered, non-editable reading element. Hidden and editable descendants
// are omitted. Empty when that cannot be established.
std::string RenderedText(const blink::WebElement& root) {
  if (!IsReadingElement(root)) {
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
    for (blink::WebNode up = node.ParentOrShadowHostNode(); up;
         up = up.ParentOrShadowHostNode()) {
      const blink::WebElement element = up.DynamicTo<blink::WebElement>();
      if (element && !IsReadingElement(element)) {
        rendered = false;
        break;
      }
      if (up.Equals(root)) {
        rendered = true;
        break;
      }
    }
    if (!rendered) {
      continue;
    }
    const std::string piece = node.NodeValue().Utf8(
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
  const float view_h = view->VisualViewportSize().height();
  const blink::WebDocument document = frame->GetDocument();
  const std::vector<blink::WebElement> nodes =
      document.QuerySelectorAll(Ascii("p, li, h1, h2, h3, blockquote"));
  std::vector<blink::WebElement> visible;
  for (const blink::WebElement& node : nodes) {
    if (visible.size() >= kMaxControls) {
      break;
    }
    const gfx::Rect bounds = node.VisibleBoundsInWidget();
    if (bounds.IsEmpty() || bounds.y() >= static_cast<int>(view_h) ||
        bounds.bottom() <= 0) {
      continue;
    }
    if (!IsReadingElement(node)) {
      continue;
    }
    visible.push_back(node);
  }
  std::string joined;
  for (const blink::WebElement& node : visible) {
    const std::string piece = RenderedText(node);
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
  const blink::WebDocument document = frame->GetDocument();
  const std::vector<blink::WebElement> nodes =
      document.QuerySelectorAll(Ascii("p, li, h1, h2, h3, blockquote"));
  std::vector<blink::WebElement> visible;
  for (const blink::WebElement& node : nodes) {
    if (!IsReadingElement(node)) {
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
    const std::string piece = RenderedText(visible[i]);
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
  (void)type;
  if (!armed_ || !host_.is_bound()) {
    return;
  }
  // Geometry only. Blink can report a programmatic scroll as kCompositor,
  // so this callback does not authorize a moment.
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
  host_->Reading(scroll_y, doc_h, view_h, article);
}

}  // namespace magican
