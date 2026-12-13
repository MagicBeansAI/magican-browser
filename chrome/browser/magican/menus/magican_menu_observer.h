// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_MAGICAN_MENU_OBSERVER_H_
#define CHROME_BROWSER_MAGICAN_MENUS_MAGICAN_MENU_OBSERVER_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "build/build_config.h"
#include "components/renderer_context_menu/render_view_context_menu_observer.h"
#include "content/public/browser/context_menu_params.h"
#include "content/public/browser/weak_document_ptr.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/gfx/geometry/rect.h"

class RenderViewContextMenuProxy;
class BrowserWindowInterface;

namespace content {
class BrowserContext;
}  // namespace content

namespace magican::menus {

#if BUILDFLAG(IS_MAC)
// Consume a short-lived, receipt-confirmed page snapshot origin for this
// exact native window. Other windows and expired or already consumed IDs fail.
struct PageDropMotion {
  gfx::Rect screen_bounds;
  std::string jpeg_base64;
};
std::optional<PageDropMotion> ClaimPageDropMotionOrigin(
    BrowserWindowInterface& window, std::string_view capture_id);
#endif


// Writes `enabled` onto the engine rows in `model` and returns the command
// ids a native menu must refresh. A top-level Ask is included when
// `top_level_ask` is set, even though it is not a child of `model`.
// Everyday Magic and separators are left alone.
std::vector<int> MarkEngineActionsEnabled(ui::SimpleMenuModel& model,
                                          bool top_level_ask,
                                          bool enabled);

// Hybrid Magican menu: a top-level "Ask Magican" and a "Magican" submenu of
// the per-context actions. Shown on regular windows when native automation
// is on. Off-the-record and guest windows stay hidden. Engine actions start
// enabled. The menu does not probe the engine. A page Drop uses the invoking
// window's native session. The Everyday Magic check, on macOS and
// Linux, is independent of that.
class MagicanMenuObserver : public RenderViewContextMenuObserver {
 public:
  MagicanMenuObserver(RenderViewContextMenuProxy* proxy,
                      ui::SimpleMenuModel::Delegate* delegate);
  MagicanMenuObserver(const MagicanMenuObserver&) = delete;
  MagicanMenuObserver& operator=(const MagicanMenuObserver&) = delete;
  ~MagicanMenuObserver() override;

  // Native automation, and a regular non-off-the-record non-guest profile.
  static bool ShouldShow(content::BrowserContext* context);

  // RenderViewContextMenuObserver:
  void InitMenu(const content::ContextMenuParams& params) override;
  bool IsCommandIdSupported(int command_id) override;
  bool IsCommandIdChecked(int command_id) override;
  bool IsCommandIdEnabled(int command_id) override;
  void ExecuteCommand(int command_id) override;

 private:
  const raw_ptr<RenderViewContextMenuProxy> proxy_;
  ui::SimpleMenuModel submenu_model_;
  std::optional<content::ContextMenuParams> params_;
  content::WeakDocumentPtr ask_document_;
#if BUILDFLAG(IS_MAC)
  struct PageDrop;
  std::unique_ptr<PageDrop> page_drop_;
#endif
  bool top_level_ask_ = false;
  // False until InitMenu sees an engine row. There is no live probe, so
  // those rows are enabled before the native menu snapshots them.
  bool actions_enabled_ = false;
};

// The Everyday Magic row. Visible for a usable profile on macOS and Linux.
// A command-line override still shows the row and disables it. The check
// follows IsEnabled, so the override wins. Toggle writes the stored pref
// through the settings helper and refuses while the override is set.
bool EverydayMagicRowVisible(content::BrowserContext* context);
bool EverydayMagicItemEnabled(content::BrowserContext* context);
bool EverydayMagicItemChecked(content::BrowserContext* context);
void ToggleEverydayMagicFromMenu(content::BrowserContext* context);

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_MAGICAN_MENU_OBSERVER_H_
