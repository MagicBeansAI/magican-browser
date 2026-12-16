// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican/em_page_agent.h"

#include <stddef.h>

#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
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
  CancelVisibleExcerpt();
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
  if (!armed_ || !host_.is_bound() || !poll_timer_.IsRunning()) {
    return;
  }
  // kUser is the keyboard and scrollbar user-scroll path. kCompositor is also
  // how a programmatic scroll is reported, so it does not count, and it
  // clears a kUser sample that has not been sent yet.
  user_scroll_unreported_ = type == blink::mojom::ScrollType::kUser;
  Poll();
}

void EmPageAgent::Arm(
    mojo::PendingAssociatedRemote<mojom::EmPageHost> host,
    bool reading_enabled) {
  host_.reset();
  host_.Bind(std::move(host));
  host_.set_disconnect_handler(
      base::BindOnce(&EmPageAgent::Stop, weak_factory_.GetWeakPtr()));
  armed_ = true;
  poll_timer_.Stop();
  if (reading_enabled) {
    poll_timer_.Start(FROM_HERE, base::Milliseconds(450), this,
                      &EmPageAgent::Poll);
    Poll();
  }
}

void EmPageAgent::Disarm() {
  Stop();
}

void EmPageAgent::SelectionIsPrivate(SelectionIsPrivateCallback callback) {
  bool is_private = true;
  std::vector<gfx::Rect> line_rects;
  if (armed_) {
    if (blink::WebLocalFrame* frame = render_frame()->GetWebFrame()) {
      is_private = !frame->HasSelection() || SelectionInControl(frame);
      if (!is_private) {
        line_rects = frame->SelectionTextRectsInDIPs();
      }
    }
  }
  std::move(callback).Run(is_private, std::move(line_rects));
}

void EmPageAgent::ReadVisibleExcerpt(ReadVisibleExcerptCallback callback) {
  auto* frame = render_frame()->GetWebFrame();
  if (!armed_ || !host_.is_bound() || !frame) {
    std::move(callback).Run(std::string());
    return;
  }
  CancelVisibleExcerpt();
  auto authority = excerpt_authority_.GetWeakPtr();
  frame->RequestVisibleReadingExcerpt(
      base::BindRepeating([](base::WeakPtr<EmPageAgent> guard) {
        return !!guard;
      }, authority),
      base::BindOnce(
          [](base::WeakPtr<EmPageAgent> guard, ReadVisibleExcerptCallback reply,
             const blink::WebString& text) {
            std::move(reply).Run(guard ? text.Utf8() : std::string());
          },
          authority, std::move(callback)));
}

void EmPageAgent::CancelVisibleExcerpt() {
  excerpt_authority_.InvalidateWeakPtrs();
}

void EmPageAgent::Poll() {
  if (!armed_ || !host_.is_bound() || !poll_timer_.IsRunning()) {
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
