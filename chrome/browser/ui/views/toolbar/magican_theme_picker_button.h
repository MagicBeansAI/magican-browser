// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_TOOLBAR_MAGICAN_THEME_PICKER_BUTTON_H_
#define CHROME_BROWSER_UI_VIEWS_TOOLBAR_MAGICAN_THEME_PICKER_BUTTON_H_

#include <array>
#include <memory>

#include "base/memory/raw_ref.h"
#include "base/scoped_observation.h"
#include "chrome/browser/ui/views/toolbar/toolbar_button.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/gfx/animation/animation_delegate.h"
#include "ui/gfx/animation/slide_animation.h"
#include "ui/views/widget/widget_observer.h"

class BrowserWindowInterface;

namespace magican::theme {

class ThemePickerBubble;

// views::Button is already a gfx::AnimationDelegate. Discovery, the swatch
// crossfade and the apply spark report through its overrides below.
class ThemePickerButton final : public ToolbarButton,
                                public views::WidgetObserver {
  METADATA_HEADER(ThemePickerButton, ToolbarButton)

 public:
  explicit ThemePickerButton(BrowserWindowInterface& browser);
  ~ThemePickerButton() override;

  void TogglePicker();

 private:
  gfx::Size CalculatePreferredSize(
      const views::SizeBounds& available_size) const override;
  void PaintButtonContents(gfx::Canvas* canvas) override;
  void OnThemeChanged() override;
  void AddedToWidget() override;
  void RemovedFromWidget() override;
  void OnWidgetVisibilityChanged(views::Widget* widget, bool visible) override;
  void OnWidgetBoundsChanged(views::Widget* widget,
                             const gfx::Rect& new_bounds) override;
  void OnWidgetDestroying(views::Widget* widget) override;
  void AnimationProgressed(const gfx::Animation* animation) override;
  void AnimationEnded(const gfx::Animation* animation) override;

  std::array<SkColor, 3> CommittedSwatches() const;
  SkColor CommittedInk() const;
  void MaybeBreathe();

  const raw_ref<BrowserWindowInterface> browser_;
  std::unique_ptr<ThemePickerBubble> bubble_;
  base::ScopedObservation<views::Widget, views::WidgetObserver> observation_{
      this};
  std::array<SkColor, 3> previous_;
  std::array<SkColor, 3> committed_;
  SkColor previous_ink_ = SK_ColorTRANSPARENT;
  SkColor committed_ink_ = SK_ColorTRANSPARENT;
  gfx::SlideAnimation breathe_{this};
  gfx::SlideAnimation swap_{this};
  gfx::SlideAnimation spark_{this};
};

}  // namespace magican::theme

#endif  // CHROME_BROWSER_UI_VIEWS_TOOLBAR_MAGICAN_THEME_PICKER_BUTTON_H_
