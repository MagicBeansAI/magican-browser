// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/assist_payloads.h"

#include <string_view>
#include <utility>

#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "content/public/browser/context_menu_params.h"
#include "third_party/blink/public/mojom/context_menu/context_menu.mojom.h"

namespace magican::menus {

namespace {

// The extension's payload values, kept as they are: Desktop's
// excluded_apps check and the note's provenance key on them.
constexpr char kSource[] = "chrome_context_menu";
constexpr char kApp[] = "Google Chrome";

// ECMAScript WhiteSpace and LineTerminator, what String.prototype.trim()
// removes. It differs from base's whitespace set: U+FEFF is trimmed here,
// U+0085 is not (v8/src/builtins/string-trim.tq).
bool IsEcmaScriptSpace(char16_t c) {
  switch (c) {
    case 0x0009:
    case 0x000A:
    case 0x000B:
    case 0x000C:
    case 0x000D:
    case 0x0020:
    case 0x00A0:
    case 0x1680:
    case 0x2028:
    case 0x2029:
    case 0x202F:
    case 0x205F:
    case 0x3000:
    case 0xFEFF:
      return true;
    default:
      return c >= 0x2000 && c <= 0x200A;
  }
}

// String.prototype.trim().
std::u16string Trimmed(const std::u16string& text) {
  size_t begin = 0;
  size_t end = text.size();
  while (begin < end && IsEcmaScriptSpace(text[begin])) {
    ++begin;
  }
  while (end > begin && IsEcmaScriptSpace(text[end - 1])) {
    --end;
  }
  return text.substr(begin, end - begin);
}

// Writes `value`, or null when it is empty (the extension's `x || null`).
void SetStringOrNull(base::DictValue& dict,
                     std::string_view key,
                     const std::string& value) {
  if (value.empty()) {
    dict.Set(key, base::Value());
  } else {
    dict.Set(key, value);
  }
}

void SetIntOrNull(base::DictValue& dict,
                  std::string_view key,
                  const std::optional<int>& value) {
  if (value) {
    dict.Set(key, *value);
  } else {
    dict.Set(key, base::Value());
  }
}

// AddURLProperty (menu_manager.cc:683-688) leaves an empty URL out of
// `info`, so `info.pageUrl || tab.url || null` falls through.
std::string UrlOrEmpty(const GURL& url) {
  return url.is_empty() ? std::string() : url.possibly_invalid_spec();
}

std::string PageUrl(const MenuClick& click) {
  std::string url = UrlOrEmpty(click.page_url);
  return url.empty() ? UrlOrEmpty(click.tab_url) : url;
}

// `...anchor` (contextual_assist_menu.js:143, :178): only when both are
// known.
void SetAnchor(base::DictValue& dict, const MenuClick& click) {
  if (click.anchor_x && click.anchor_y) {
    dict.Set("anchorX", *click.anchor_x);
    dict.Set("anchorY", *click.anchor_y);
  }
}

bool PageContextFlag(const base::DictValue* page_context,
                     std::string_view key) {
  return page_context && page_context->FindBool(key) == true;
}

// contextual_assist_menu.js:86-95.
std::optional<std::string> StateFromContextText(
    const MenuClick& click,
    const base::DictValue* page_context,
    const std::u16string& context_text) {
  const bool has_selection = !Trimmed(click.selection_text).empty() ||
                             PageContextFlag(page_context, "hasSelection");
  if (has_selection && click.editable) {
    return "selection-field";
  }
  if (has_selection) {
    return "selection";
  }
  if (click.editable && !context_text.empty()) {
    return "draft";
  }
  if (click.editable) {
    return "empty-context";
  }
  return std::nullopt;
}

// contextual_assist_menu.js:78-84. Reached only when the state above is
// null, which it already covers; kept so the port stays line for line.
std::optional<std::string> StateFromContext(const MenuClick& click) {
  const bool has_selection = !Trimmed(click.selection_text).empty();
  if (has_selection && click.editable) {
    return "selection-field";
  }
  if (has_selection) {
    return "selection";
  }
  if (click.editable) {
    return "empty-context";
  }
  return std::nullopt;
}

}  // namespace

MenuClick::MenuClick() = default;
MenuClick::MenuClick(const MenuClick&) = default;
MenuClick& MenuClick::operator=(const MenuClick&) = default;
MenuClick::MenuClick(MenuClick&&) = default;
MenuClick& MenuClick::operator=(MenuClick&&) = default;
MenuClick::~MenuClick() = default;

bool ShowsAskItem(const content::ContextMenuParams& params) {
  return !params.selection_text.empty() || params.is_editable;
}

bool ShowsAskPageItem(const content::ContextMenuParams& params) {
  // PAGE applies only when no more specific context does
  // (context_menu_helpers.cc:226-233); the document patterns match the
  // frame's URL (:246).
  return params.link_url.is_empty() && params.selection_text.empty() &&
         !params.is_editable &&
         params.media_type == blink::mojom::ContextMenuDataMediaType::kNone &&
         (params.frame_url.SchemeIsHTTPOrHTTPS() ||
          params.frame_url.SchemeIsFile());
}

bool ShowsNotesItem(const content::ContextMenuParams& params) {
  return !params.selection_text.empty();
}

ContextMenuLayout LayoutContextMenu(const content::ContextMenuParams& params,
                                    bool show_everyday_magic,
                                    bool show_page_drop,
                                    bool show_draw_overlay) {
  ContextMenuLayout layout;
  const bool ask_about_page = ShowsAskPageItem(params);
  layout.top_level_ask = ShowsAskItem(params) || ask_about_page;
  if (!params.selection_text.empty() && params.is_editable) {
    layout.submenu = {ContextMenuRow::kRewrite, ContextMenuRow::kShorten,
                      ContextMenuRow::kClarify};
  } else if (!params.selection_text.empty()) {
    layout.submenu = {ContextMenuRow::kSummarize, ContextMenuRow::kReply,
                      ContextMenuRow::kSaveToNotes};
  } else if (ask_about_page) {
    layout.submenu = {ContextMenuRow::kSummarizePage, ContextMenuRow::kAskPage};
    if (show_page_drop && params.frame_url.SchemeIsHTTPOrHTTPS()) {
      layout.submenu.push_back(ContextMenuRow::kSavePageDrop);
    }
  }
  if (!layout.submenu.empty()) {
    layout.submenu.push_back(ContextMenuRow::kSeparator);
    layout.submenu.push_back(ContextMenuRow::kMore);
  }
  if (show_draw_overlay) {
    if (!layout.submenu.empty()) {
      layout.submenu.push_back(ContextMenuRow::kSeparator);
    }
    layout.submenu.push_back(ContextMenuRow::kDrawOverlay);
  }
  if (show_everyday_magic) {
    if (!layout.submenu.empty()) {
      layout.submenu.push_back(ContextMenuRow::kSeparator);
    }
    layout.submenu.push_back(ContextMenuRow::kEverydayMagic);
  }
  return layout;
}

std::optional<base::DictValue> BuildAskPayload(
    const MenuClick& click,
    const base::DictValue* page_context) {
  if (PageContextFlag(page_context, "secure")) {
    return std::nullopt;
  }
  const std::u16string menu_selection = Trimmed(click.selection_text);
  std::u16string context_text = menu_selection;
  if (context_text.empty() && page_context) {
    if (const std::string* text = page_context->FindString("contextText")) {
      context_text = base::UTF8ToUTF16(*text);
    }
  }
  std::optional<std::string> state =
      StateFromContextText(click, page_context, context_text);
  if (!state) {
    state = StateFromContext(click);
  }
  if (!state) {
    return std::nullopt;
  }

  int selected_text_length = static_cast<int>(menu_selection.size());
  if (selected_text_length == 0 && page_context) {
    selected_text_length =
        page_context->FindInt("selectedTextLength").value_or(0);
  }

  base::DictValue payload;
  payload.Set("source", kSource);
  payload.Set("state", *state);
  payload.Set("app", kApp);
  SetStringOrNull(payload, "windowTitle", base::UTF16ToUTF8(click.tab_title));
  SetStringOrNull(payload, "url", PageUrl(click));
  SetStringOrNull(payload, "frameUrl", UrlOrEmpty(click.frame_url));
  payload.Set("editable", click.editable);
  payload.Set("hasSelection", !menu_selection.empty() ||
                                  PageContextFlag(page_context, "hasSelection"));
  payload.Set("selectedTextLength", selected_text_length);
  SetIntOrNull(payload, "tabId", click.tab_id);
  SetIntOrNull(payload, "windowId", click.window_id);
  SetAnchor(payload, click);
  const std::u16string trimmed_context = Trimmed(context_text);
  if (!trimmed_context.empty()) {
    payload.Set("contextText", base::UTF16ToUTF8(trimmed_context));
  }
  return payload;
}

std::optional<base::DictValue> BuildAskPagePayload(const MenuClick& click) {
  const std::string url = PageUrl(click);
  const GURL parsed(url);
  // PAGE_MENU_URL = /^(https?|file):/i (contextual_assist_menu.js:12).
  if (url.empty() || !(parsed.SchemeIsHTTPOrHTTPS() || parsed.SchemeIsFile())) {
    return std::nullopt;
  }
  base::DictValue payload;
  payload.Set("source", kSource);
  payload.Set("state", "page-context");
  payload.Set("app", kApp);
  SetStringOrNull(payload, "windowTitle", base::UTF16ToUTF8(click.tab_title));
  payload.Set("url", url);
  SetIntOrNull(payload, "tabId", click.tab_id);
  SetIntOrNull(payload, "windowId", click.window_id);
  SetAnchor(payload, click);
  return payload;
}

std::optional<base::DictValue> BuildAdmissionFailurePayload(
    const MenuClick& click) {
  if (!click.tab_id) {
    return std::nullopt;
  }
  base::DictValue payload;
  payload.Set("source", kSource);
  payload.Set("state", "admission-failed");
  payload.Set("app", kApp);
  SetStringOrNull(payload, "windowTitle", base::UTF16ToUTF8(click.tab_title));
  SetStringOrNull(payload, "url", PageUrl(click));
  // The menu probe reads this as a string. An empty frame URL stays a
  // string so that read does not see a missing value.
  payload.Set("frameUrl", UrlOrEmpty(click.frame_url));
  payload.Set("hasSelection", false);
  payload.Set("selectedTextLength", 0);
  SetIntOrNull(payload, "tabId", click.tab_id);
  SetIntOrNull(payload, "windowId", click.window_id);
  SetAnchor(payload, click);
  return payload;
}

std::optional<base::DictValue> BuildNotesPayload(
    const MenuClick& click,
    const std::string& capture_id) {
  const std::u16string text = Trimmed(click.selection_text);
  if (text.empty()) {
    return std::nullopt;
  }
  base::DictValue payload;
  payload.Set("text", base::UTF16ToUTF8(text));
  SetStringOrNull(payload, "source_url", PageUrl(click));
  SetStringOrNull(payload, "source_title", base::UTF16ToUTF8(click.tab_title));
  payload.Set("source_app", kApp);
  payload.Set("capture_id", capture_id);
  return payload;
}

std::optional<base::DictValue> BuildPageDropPayload(
    const GURL& url,
    std::u16string_view title,
    const std::string& capture_id) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || capture_id.empty()) {
    return std::nullopt;
  }
  GURL::Replacements replacements;
  replacements.ClearUsername();
  replacements.ClearPassword();
  replacements.ClearQuery();
  replacements.ClearRef();
  const GURL clean_url = url.ReplaceComponents(replacements);
  if (!clean_url.is_valid() || clean_url.spec().size() > 2048) {
    return std::nullopt;
  }
  const auto title_utf8 =
      base::UTF16ToUTF8(base::CollapseWhitespace(title, false));
  const std::string clean_title(base::TruncateUTF8ToByteSize(title_utf8, 512));
  return base::DictValue()
      .Set("text", clean_title.empty() ? clean_url.spec() : clean_title)
      .Set("source_url", clean_url.spec())
      .Set("source_title", clean_title)
      .Set("source_app", kApp)
      .Set("capture_id", capture_id);
}

}  // namespace magican::menus
