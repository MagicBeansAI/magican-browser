// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_MAGICAN_MENU_OBSERVER_H_
#define CHROME_BROWSER_MAGICAN_MENUS_MAGICAN_MENU_OBSERVER_H_

#include <optional>

#include "base/memory/raw_ptr.h"
#include "components/renderer_context_menu/render_view_context_menu_observer.h"
#include "content/public/browser/context_menu_params.h"
#include "content/public/browser/weak_document_ptr.h"

class RenderViewContextMenuProxy;

namespace content {
class BrowserContext;
}  // namespace content

namespace magican::menus {

// Adds the extension's three context menu items natively: "Magican"
// (selection and editable), "Ask Magican about this page" and "Save
// selection to Magican Notes". RenderViewContextMenu owns it and appends it
// where extension items go.
class MagicanMenuObserver : public RenderViewContextMenuObserver {
 public:
  explicit MagicanMenuObserver(RenderViewContextMenuProxy* proxy);
  MagicanMenuObserver(const MagicanMenuObserver&) = delete;
  MagicanMenuObserver& operator=(const MagicanMenuObserver&) = delete;
  ~MagicanMenuObserver() override;

  // Whether the items belong in menus of `context`: only with
  // --magican-native-automation, and only in the automation profile, the one
  // the extension lived in (never off the record).
  static bool ShouldShow(content::BrowserContext* context);

  // RenderViewContextMenuObserver:
  void InitMenu(const content::ContextMenuParams& params) override;
  bool IsCommandIdSupported(int command_id) override;
  bool IsCommandIdEnabled(int command_id) override;
  void ExecuteCommand(int command_id) override;

 private:
  const raw_ptr<RenderViewContextMenuProxy> proxy_;
  // Copied in InitMenu (copy construction only: ContextMenuParams declares
  // no copy assignment).
  std::optional<content::ContextMenuParams> params_;
  content::WeakDocumentPtr ask_document_;
};

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_MAGICAN_MENU_OBSERVER_H_
