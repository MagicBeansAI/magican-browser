// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "cc/paint/paint_op.h"
#include "components/viz/common/frame_timing_details.h"
#include "third_party/blink/public/platform/web_string.h"
#include "third_party/blink/renderer/core/dom/document.h"
#include "third_party/blink/renderer/core/dom/element.h"
#include "third_party/blink/renderer/core/dom/flat_tree_traversal.h"
#include "third_party/blink/renderer/core/dom/node_traversal.h"
#include "third_party/blink/renderer/core/dom/text.h"
#include "third_party/blink/renderer/core/editing/editing_utilities.h"
#include "third_party/blink/renderer/core/frame/local_frame.h"
#include "third_party/blink/renderer/core/frame/local_frame_view.h"
#include "third_party/blink/renderer/core/frame/visual_viewport.h"
#include "third_party/blink/renderer/core/frame/web_frame_widget_impl.h"
#include "third_party/blink/renderer/core/frame/web_local_frame_impl.h"
#include "third_party/blink/renderer/core/html/html_element.h"
#include "third_party/blink/renderer/core/html_names.h"
#include "third_party/blink/renderer/core/input/event_handler.h"
#include "third_party/blink/renderer/core/layout/hit_test_location.h"
#include "third_party/blink/renderer/core/layout/hit_test_request.h"
#include "third_party/blink/renderer/core/layout/hit_test_result.h"
#include "third_party/blink/renderer/core/layout/inline/fragment_item.h"
#include "third_party/blink/renderer/core/layout/inline/inline_cursor.h"
#include "third_party/blink/renderer/core/layout/layout_text.h"
#include "third_party/blink/renderer/core/page/frame_tree.h"
#include "third_party/blink/renderer/core/page/page.h"
#include "third_party/blink/renderer/core/paint/paint_layer_scrollable_area.h"
#include "third_party/blink/renderer/core/paint/paint_phase.h"
#include "third_party/blink/renderer/core/style/computed_style.h"
#include "third_party/blink/renderer/platform/graphics/paint/drawing_display_item.h"
#include "third_party/blink/renderer/platform/graphics/paint/float_clip_rect.h"
#include "third_party/blink/renderer/platform/graphics/paint/geometry_mapper.h"
#include "third_party/blink/renderer/platform/graphics/paint/paint_artifact.h"
#include "third_party/blink/renderer/platform/graphics/paint/scroll_paint_property_node.h"
#include "third_party/blink/renderer/platform/heap/persistent.h"
#include "third_party/blink/renderer/platform/wtf/functional.h"
#include "third_party/blink/renderer/platform/wtf/text/atomic_string.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/gfx/geometry/insets_f.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/transform.h"

namespace blink {
namespace {

constexpr size_t kExcerptBytes = 4000;
constexpr size_t kMaxPaintItems = 2048;
constexpr size_t kMaxNodes = 4096;
constexpr size_t kMaxFragments = 256;

struct MappedItem {
  const DisplayItem* item;
  gfx::RectF bounds;
  gfx::RectF raster_bounds;
  bool fully_unclipped;
};

std::optional<std::vector<MappedItem>> MapPaint(
    const PaintArtifact& artifact,
    const gfx::RectF& viewport,
    CompositorElementId layout_scroll_id,
    CompositorElementId visual_scroll_id) {
  if (artifact.GetDisplayItemList().size() > kMaxPaintItems) {
    return std::nullopt;
  }
  const PropertyTreeState root = PropertyTreeState::Root();
  std::vector<MappedItem> mapped;
  for (const auto& chunk : artifact.GetPaintChunks()) {
    const auto state = chunk.properties.Unalias();
    for (const auto& item : artifact.GetDisplayItemList().ItemsInRange(
             chunk.begin_index, chunk.end_index)) {
      if (item.IsTombstone()) {
        return std::nullopt;
      }
      if (item.IsForeignLayer()) {
        return std::nullopt;
      }
      if ((!item.DrawsContent() && !item.IsScrollbar()) ||
          item.VisualRect().IsEmpty()) {
        continue;
      }
      size_t ancestors = 0;
      for (const auto* transform = &state.Transform(); transform;
           transform = transform->UnaliasedParent()) {
        const auto* scroll = transform->ScrollNode();
        if (++ancestors > 32 || !transform->IsIdentityOr2dTranslation() ||
            transform->HasActiveTransformAnimation() ||
            (scroll && !scroll->IsRoot() &&
             scroll->GetCompositorElementId() != layout_scroll_id &&
             scroll->GetCompositorElementId() != visual_scroll_id)) {
          return std::nullopt;
        }
      }
      gfx::Transform projection;
      if (!GeometryMapper::SourceToDestinationProjection(
              state.Transform(), root.Transform(), projection) ||
          !projection.IsIdentityOr2dTranslation()) {
        return std::nullopt;
      }
      if (!item.IsScrollbar() && &state.Effect() != &root.Effect()) {
        // Unknown coverage can extend beyond the item's original bounds.
        return std::nullopt;
      }
      const gfx::RectF ink(item.VisualRect());
      FloatClipRect clip(ink);
      if (!GeometryMapper::LocalToAncestorVisualRect(state, root, clip)) {
        continue;
      }
      if (item.IsScrollbar() && !clip.Rect().Intersects(viewport)) {
        continue;
      }
      if (!clip.IsTight() || &state.Effect() != &root.Effect()) {
        // Reject masks, filters, blending, opacity and animated effect nodes.
        return std::nullopt;
      }
      gfx::RectF raster_bounds = clip.Rect();
      if (item.GetRasterEffectOutset() != RasterEffectOutset::kNone) {
        raster_bounds.Outset(1.f);
      }
      mapped.push_back({&item, clip.Rect(), raster_bounds,
                        clip.Rect() == projection.MapRect(ink)});
    }
  }
  return mapped;
}

bool EligibleText(const Text& text) {
  if (!text.IsUnmodifiedDocumentParserText() || !text.IsInDocumentTree() ||
      IsEditable(text)) {
    return false;
  }
  size_t ancestors = 0;
  for (const Node* node = FlatTreeTraversal::Parent(text); node;
       node = FlatTreeTraversal::Parent(*node)) {
    if (++ancestors > 32) {
      return false;
    }
    const auto* element = DynamicTo<Element>(node);
    if (!element) {
      continue;
    }
    const auto* style = element->GetComputedStyle();
    if (!element->IsHTMLElement() || !style ||
        style->Visibility() != EVisibility::kVisible || style->Opacity() != 1 ||
        element->FastHasAttribute(html_names::kHiddenAttr) ||
        element->FastHasAttribute(html_names::kInertAttr) ||
        element->FastHasAttribute(html_names::kContenteditableAttr) ||
        (element->hasAttribute(AtomicString("aria-hidden")) &&
         element->getAttribute(AtomicString("aria-hidden")) != "false") ||
        element->HasTagName(html_names::kInputTag) ||
        element->HasTagName(html_names::kTextareaTag) ||
        element->HasTagName(html_names::kSelectTag) ||
        element->HasTagName(html_names::kButtonTag) ||
        (element->HasTagName(html_names::kDetailsTag) &&
         !element->FastHasAttribute(html_names::kOpenAttr))) {
      return false;
    }
  }
  return true;
}

bool IsBlackTextDraw(const DisplayItem& item) {
  const auto* drawing = DynamicTo<DrawingDisplayItem>(item);
  if (!drawing) {
    return false;
  }
  const auto& record = drawing->GetPaintRecord();
  if (record.size() != 1) {
    return false;
  }
  const auto& op = record.GetFirstOp();
  const cc::PaintFlags* flags = nullptr;
  if (op.GetType() == cc::PaintOpType::kDrawTextBlob) {
    flags = &static_cast<const cc::DrawTextBlobOp&>(op).flags;
  } else if (op.GetType() == cc::PaintOpType::kDrawSlug) {
    flags = &static_cast<const cc::DrawSlugOp&>(op).flags;
  }
  return flags && flags->getColor4f() == SkColors::kBlack &&
         flags->getBlendMode() == SkBlendMode::kSrcOver &&
         !flags->getShader() && !flags->getColorFilter() &&
         !flags->getImageFilter() && !flags->getLooper() &&
         !flags->getPathEffect();
}

bool OnOpaqueWhiteBackdrop(const MappedItem& behind,
                           const gfx::RectF& text_bounds) {
  if ((behind.item->GetType() != DisplayItem::kDocumentBackground &&
       behind.item->GetType() != DisplayItem::kDocumentRootBackdrop) ||
      !behind.bounds.Contains(text_bounds)) {
    return false;
  }
  const auto* drawing = DynamicTo<DrawingDisplayItem>(*behind.item);
  if (!drawing) {
    return false;
  }
  const auto color = drawing->BackgroundColor();
  return color.is_solid_color && color.color == SkColors::kWhite &&
         drawing->RectKnownToBeOpaque().Contains(drawing->VisualRect());
}

const MappedItem* VisibleTextPaint(const std::vector<MappedItem>& paint,
                                   const DisplayItem::Id::HashKey& id,
                                   const gfx::RectF& viewport) {
  auto draw = std::ranges::find_if(paint, [&](const auto& entry) {
    return entry.item->GetId().AsHashKey() == id;
  });
  if (draw == paint.end() || !draw->fully_unclipped ||
      !viewport.Contains(draw->raster_bounds) ||
      !IsBlackTextDraw(*draw->item)) {
    return nullptr;
  }
  for (auto above = draw + 1; above != paint.end(); ++above) {
    if (above->raster_bounds.Intersects(draw->raster_bounds)) {
      return nullptr;
    }
  }
  for (auto behind = draw; behind != paint.begin();) {
    --behind;
    if (behind->raster_bounds.Intersects(draw->raster_bounds)) {
      return OnOpaqueWhiteBackdrop(*behind, draw->raster_bounds) ? &*draw
                                                                 : nullptr;
    }
  }
  return nullptr;
}

std::string ExtractExcerpt(LocalFrame& frame,
                           const PaintArtifact& artifact,
                           const gfx::RectF& viewport) {
  if (viewport.width() < 320 || viewport.height() < 320) {
    return {};
  }
  // The native host audits a larger region and can discard this sample if
  // browser chrome covers it. Keep rendered glyphs away from pane edges.
  gfx::RectF text_area = viewport;
  text_area.Inset(
      gfx::InsetsF::VH(viewport.height() / 4.f, viewport.width() / 4.f));
  auto mapped = MapPaint(
      artifact, viewport, frame.View()->LayoutViewport()->GetScrollElementId(),
      frame.GetPage()->GetVisualViewport().GetScrollElementId());
  auto* body = frame.GetDocument()->body();
  if (!mapped || !body) {
    return {};
  }

  std::string excerpt;
  size_t nodes = 0;
  size_t fragments = 0;
  for (const Node& node : NodeTraversal::DescendantsOf(*body)) {
    if (++nodes > kMaxNodes) {
      break;
    }
    const auto* text = DynamicTo<Text>(node);
    if (!text || !text->GetLayoutObject() || !EligibleText(*text)) {
      continue;
    }
    const auto* layout = text->GetLayoutObject();
    if (layout->TransformedText() != text->data()) {
      continue;
    }
    InlineCursor cursor;
    for (cursor.MoveTo(*layout); cursor;
         cursor.MoveToNextForSameLayoutObject()) {
      if (++fragments > kMaxFragments) {
        return excerpt;
      }
      const auto* item = cursor.CurrentItem();
      if (item->GetLayoutObject() != layout) {
        break;
      }
      if (item->IsText() && !item->IsGeneratedText() && !item->IsSvgText() &&
          item->TextShapeResult()) {
        const DisplayItem::Id id(
            item->GetDisplayItemClient()->Id(),
            DisplayItem::PaintPhaseToDrawingType(PaintPhase::kForeground),
            item->FragmentId());
        if (const auto* draw =
                VisibleTextPaint(*mapped, id.AsHashKey(), text_area)) {
          const auto hit = frame.GetEventHandler().HitTestResultAtLocation(
              HitTestLocation(draw->bounds.CenterPoint()),
              HitTestRequest::kReadOnly |
                  HitTestRequest::kIgnorePointerEventsNone,
              /*stop_node=*/nullptr, /*no_lifecycle_update=*/true);
          if (hit.InnerPossiblyPseudoNode() == text) {
            const auto fragment = item->Text(cursor.Items())
                                      .ToString()
                                      .SimplifyWhiteSpace()
                                      .Utf8();
            if (!fragment.empty() &&
                excerpt.size() + fragment.size() + (excerpt.empty() ? 0 : 1) <=
                    kExcerptBytes) {
              if (!excerpt.empty()) {
                excerpt.push_back(' ');
              }
              excerpt.append(fragment);
            }
          }
        }
      }
    }
  }
  return excerpt;
}

bool HasStaticPaint(LocalFrame* frame) {
  return frame && frame->IsOutermostMainFrame() &&
         !frame->Tree().FirstChild() && frame->View() &&
         frame->View()->LayoutViewport() &&
         !frame->View()->ShouldThrottleRendering() && frame->GetDocument() &&
         frame->GetPage() &&
         frame->GetDocument()->Lifecycle().GetState() ==
             DocumentLifecycle::kPaintClean &&
         !frame->GetDocument()->HasScriptInsertedMarkup() &&
         frame->GetPage()->GetVisualViewport().Scale() == 1.f;
}

gfx::RectF ViewportBounds(LocalFrame& frame) {
  // Draw records projected to the property-tree root are in root-frame
  // coordinates. This viewport is expressed in those same coordinates.
  return frame.GetPage()->GetVisualViewport().VisibleRect(kExcludeScrollbars);
}

}  // namespace

void WebLocalFrameImpl::RequestVisibleReadingExcerpt(
    base::RepeatingCallback<bool()> still_authorized,
    base::OnceCallback<void(const WebString&)> callback) {
  auto* frame = GetFrame();
  auto* widget = FrameWidgetImpl();
  if (!widget || !HasStaticPaint(frame) || HasSelection() ||
      !still_authorized.Run()) {
    std::move(callback).Run(WebString());
    return;
  }
  widget->RequestVisibleExcerptPresentation(BindOnce(
      [](WebLocalFrameImpl* source, Document* document,
         const PaintArtifact* paint, gfx::RectF viewport, ScrollOffset scroll,
         uint64_t tree_version,
         base::RepeatingCallback<bool()> still_authorized,
         base::OnceCallback<void(const WebString&)> reply,
         const viz::FrameTimingDetails& details) {
        auto* frame = source ? source->GetFrame() : nullptr;
        // A synthetic swap callback has no Viz submission feedback.
        if (!still_authorized.Run() ||
            details.received_compositor_frame_timestamp.is_null() ||
            details.presentation_feedback.timestamp.is_null() ||
            !details.presentation_feedback.flags ||
            details.presentation_feedback.failed() || !HasStaticPaint(frame) ||
            frame->GetDocument() != document ||
            document->DomTreeVersion() != tree_version ||
            &frame->View()->GetPaintArtifact() != paint ||
            frame->View()->LayoutViewport()->GetScrollOffset() != scroll ||
            ViewportBounds(*frame) != viewport || source->HasSelection()) {
          std::move(reply).Run(WebString());
          return;
        }
        std::move(reply).Run(
            WebString::FromUTF8(ExtractExcerpt(*frame, *paint, viewport)));
      },
      WrapWeakPersistent(this), WrapPersistent(frame->GetDocument()),
      WrapPersistent(&frame->View()->GetPaintArtifact()),
      ViewportBounds(*frame),
      frame->View()->LayoutViewport()->GetScrollOffset(),
      frame->GetDocument()->DomTreeVersion(), std::move(still_authorized),
      std::move(callback)));
}

}  // namespace blink
