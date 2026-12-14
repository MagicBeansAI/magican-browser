// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_ASSIST_PAYLOADS_H_
#define CHROME_BROWSER_MAGICAN_MENUS_ASSIST_PAYLOADS_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/values.h"
#include "content/public/browser/weak_document_ptr.h"
#include "url/gurl.h"

namespace content {
struct ContextMenuParams;
}  // namespace content

// The extension's menu rules and request bodies, as pure functions so they
// can be checked against the extension line by line. Nothing here talks to
// the network or the page.
namespace magican::menus {

// What one click needs, copied off the menu before it closes. The fields
// are the extension's `info` and `tab` (menu_manager.cc:728-736 builds
// `info` from ContextMenuParams).
struct MenuClick {
  MenuClick();
  MenuClick(const MenuClick&);
  MenuClick& operator=(const MenuClick&);
  MenuClick(MenuClick&&);
  MenuClick& operator=(MenuClick&&);
  ~MenuClick();

  // info.selectionText, info.editable, info.pageUrl, info.frameUrl.
  std::u16string selection_text;
  bool editable = false;
  // Native dispatch uses the document from menu creation. Payload builders
  // only use the menu and tab fields.
  content::WeakDocumentPtr document;
  GURL page_url;
  GURL frame_url;
  // tab.title, tab.url, tab.id, tab.windowId.
  std::u16string tab_title;
  GURL tab_url;
  std::optional<int> tab_id;
  std::optional<int> window_id;
  // The browser window's centre in screen coordinates
  // (contextual_assist_menu.js:97-118); unset when the bounds are unknown.
  std::optional<double> anchor_x;
  std::optional<double> anchor_y;
};

// Which items a menu shows, ported from the extension's contexts and
// document patterns through context_menu_helpers.cc:181-247.
// "Magican": contexts selection and editable (contextual_assist_menu.js:28).
bool ShowsAskItem(const content::ContextMenuParams& params);
// "Ask Magican about this page": context page, documents http, https and
// file (contextual_assist_menu.js:11, :51-52).
bool ShowsAskPageItem(const content::ContextMenuParams& params);
// "Save selection to Magican Notes": context selection
// (notes_capture_menu.js:37).
bool ShowsNotesItem(const content::ContextMenuParams& params);

// One row of the Magican submenu.
enum class ContextMenuRow {
  kSummarize,
  kReply,
  kRewrite,
  kShorten,
  kClarify,
  kSaveToNotes,
  kSavePageDrop,
  kAskPage,
  kSummarizePage,
  kMore,
  kSeparator,
  kEverydayMagic,
  // "Draw": opens the draw overlay. A local loopback open, not an engine
  // action; like Everyday Magic it does not use the engine rows' admission.
  kDrawOverlay,
};

// Top-level Ask, plus the submenu rows for this click. `show_everyday_magic`
// adds the check last, after a separator when the submenu already has an
// action. `show_draw_overlay` adds the Draw row before Everyday Magic, the
// same separator rule. An empty layout is a menu with nothing to show.
struct ContextMenuLayout {
  bool top_level_ask = false;
  std::vector<ContextMenuRow> submenu;
};

ContextMenuLayout LayoutContextMenu(const content::ContextMenuParams& params,
                                    bool show_everyday_magic,
                                    bool show_page_drop = false,
                                    bool show_draw_overlay = false);

// The body of POST /host/contextual-assist/open for the "Magican" item
// (contextual_assist_menu.js:120-147). `page_context` is the clicked frame's
// contextualAssistContext() answer, or null. Returns std::nullopt when the
// extension would not have posted: a secure field, or no state.
std::optional<base::DictValue> BuildAskPayload(
    const MenuClick& click,
    const base::DictValue* page_context);

// The body for "Ask Magican about this page" (contextual_assist_menu.js:
// 163-179). std::nullopt when the URL is not http, https or file.
std::optional<base::DictValue> BuildAskPagePayload(const MenuClick& click);

// Menu body for an Ask that could not be admitted. No field text. nullopt
// when the click has no tab id, because the menu probe requires one.
std::optional<base::DictValue> BuildAdmissionFailurePayload(
    const MenuClick& click);

// The params of Magican.saveSelectionToNotes: the extension's capture
// payload (notes_capture_menu.js:71-85). std::nullopt when the trimmed
// selection is empty.
std::optional<base::DictValue> BuildNotesPayload(const MenuClick& click,
                                                 const std::string& capture_id);

// Saves the page link and title only. Credentials, query and fragment are
// excluded from the reference before it enters Notes and the Drop feed.
std::optional<base::DictValue> BuildPageDropPayload(
    const GURL& url,
    std::u16string_view title,
    const std::string& capture_id);

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_ASSIST_PAYLOADS_H_
