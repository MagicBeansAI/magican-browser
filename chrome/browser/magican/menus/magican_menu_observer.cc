// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/magican_menu_observer.h"

#include <utility>
#include <vector>

#include "base/feature_list.h"
#include "build/build_config.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/magican/menus/assist_payloads.h"
#include "chrome/browser/magican/menus/menu_actions.h"
#include "chrome/browser/magican/menus/menus_bridge.h"
#include "chrome/browser/magican/menus/thread_ask_handler.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/grit/chrome_unscaled_resources.h"
#include "chrome/grit/generated_resources.h"
#include "components/renderer_context_menu/render_view_context_menu_proxy.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "skia/ext/image_operations.h"
#include "ui/base/base_window.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/models/image_model.h"
#include "ui/base/resource/resource_bundle.h"
#include "ui/color/color_id.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/image/image_skia_operations.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/everyday_magic/everyday_magic_enabled.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#endif

namespace magican::menus {

namespace {

constexpr int kStarDip = 16;

ui::ImageModel StarIcon() {
  // Cocoa's legacy context-menu scheme only shows raster icons.
  return ui::ImageModel::FromImageSkia(
      gfx::ImageSkiaOperations::CreateResizedImage(
          *ui::ResourceBundle::GetSharedInstance().GetImageSkiaNamed(
              IDR_MAGICAN_THREAD_STAR_LIGHT),
          skia::ImageOperations::RESIZE_BEST, gfx::Size(kStarDip, kStarDip)));
}

bool UsableProfile(content::BrowserContext* context) {
  const auto* profile = Profile::FromBrowserContext(context);
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord() &&
         !profile->IsGuestSession();
}

bool NeedsEngine(const ContextMenuLayout& layout) {
  if (layout.top_level_ask) {
    return true;
  }
  for (const ContextMenuRow row : layout.submenu) {
    if (row != ContextMenuRow::kSeparator &&
        row != ContextMenuRow::kEverydayMagic) {
      return true;
    }
  }
  return false;
}

int StringIdFor(ContextMenuRow row) {
  switch (row) {
    case ContextMenuRow::kSummarize:
      return IDS_CONTENT_CONTEXT_MAGICAN_SUMMARIZE;
    case ContextMenuRow::kReply:
      return IDS_CONTENT_CONTEXT_MAGICAN_REPLY;
    case ContextMenuRow::kMore:
      return IDS_CONTENT_CONTEXT_MAGICAN_MORE;
    case ContextMenuRow::kRewrite:
      return IDS_CONTENT_CONTEXT_MAGICAN_REWRITE;
    case ContextMenuRow::kShorten:
      return IDS_CONTENT_CONTEXT_MAGICAN_SHORTEN;
    case ContextMenuRow::kClarify:
      return IDS_CONTENT_CONTEXT_MAGICAN_CLARIFY;
    case ContextMenuRow::kSaveToNotes:
      return IDS_CONTENT_CONTEXT_MAGICAN_SAVE_TO_NOTES;
    case ContextMenuRow::kAskPage:
      return IDS_CONTENT_CONTEXT_MAGICAN_ASK_PAGE;
    case ContextMenuRow::kSummarizePage:
      return IDS_CONTENT_CONTEXT_MAGICAN_SUMMARIZE_PAGE;
    case ContextMenuRow::kEverydayMagic:
      return IDS_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC;
    case ContextMenuRow::kSeparator:
      return 0;
  }
}

int CommandIdFor(ContextMenuRow row) {
  switch (row) {
    case ContextMenuRow::kSummarize:
      return IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE;
    case ContextMenuRow::kReply:
      return IDC_CONTENT_CONTEXT_MAGICAN_REPLY;
    case ContextMenuRow::kMore:
      return IDC_CONTENT_CONTEXT_MAGICAN_MORE;
    case ContextMenuRow::kRewrite:
      return IDC_CONTENT_CONTEXT_MAGICAN_REWRITE;
    case ContextMenuRow::kShorten:
      return IDC_CONTENT_CONTEXT_MAGICAN_SHORTEN;
    case ContextMenuRow::kClarify:
      return IDC_CONTENT_CONTEXT_MAGICAN_CLARIFY;
    case ContextMenuRow::kSaveToNotes:
      return IDC_CONTENT_CONTEXT_MAGICAN_SAVE_TO_NOTES;
    case ContextMenuRow::kAskPage:
      return IDC_CONTENT_CONTEXT_MAGICAN_ASK_PAGE;
    case ContextMenuRow::kSummarizePage:
      return IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE_PAGE;
    case ContextMenuRow::kEverydayMagic:
      return IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC;
    case ContextMenuRow::kSeparator:
      return 0;
  }
}

ui::ImageModel ActionIconFor(ContextMenuRow row) {
  const gfx::VectorIcon* icon = nullptr;
  switch (row) {
    case ContextMenuRow::kSummarize:
    case ContextMenuRow::kSummarizePage:
      icon = &vector_icons::kDescriptionIcon;
      break;
    case ContextMenuRow::kReply:
    case ContextMenuRow::kAskPage:
      icon = &vector_icons::kChatIcon;
      break;
    case ContextMenuRow::kRewrite:
      icon = &vector_icons::kEditIcon;
      break;
    case ContextMenuRow::kShorten:
      icon = &vector_icons::kExpandMoreOldIcon;
      break;
    case ContextMenuRow::kClarify:
      icon = &vector_icons::kHelpIcon;
      break;
    case ContextMenuRow::kSaveToNotes:
      icon = &vector_icons::kStickyNote2Icon;
      break;
    case ContextMenuRow::kMore:
      icon = &vector_icons::kArrowRightAltIcon;
      break;
    case ContextMenuRow::kEverydayMagic:
    case ContextMenuRow::kSeparator:
      return {};
  }
  return ui::ImageModel::FromVectorIcon(*icon, ui::kColorMenuIcon, kStarDip);
}

void FillTabFields(content::WebContents* contents, MenuClick& click) {
  if (!contents) {
    return;
  }
  contents = contents->GetOutermostWebContents();
  click.tab_title = contents->GetTitle();
  click.tab_url = contents->GetLastCommittedURL();
  const SessionID tab_id = sessions::SessionTabHelper::IdForTab(contents);
  if (tab_id.is_valid()) {
    click.tab_id = tab_id.id();
  }
  const SessionID window_id =
      sessions::SessionTabHelper::IdForWindowContainingTab(contents);
  if (window_id.is_valid()) {
    click.window_id = window_id.id();
  }
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  BrowserWindowInterface* window =
      tab ? tab->GetBrowserWindowInterface() : nullptr;
  ui::BaseWindow* base_window = window ? window->GetWindow() : nullptr;
  if (!base_window) {
    return;
  }
  const gfx::Rect bounds = base_window->GetBounds();
  if (bounds.width() > 0 && bounds.height() > 0) {
    click.anchor_x = bounds.x() + bounds.width() / 2.0;
    click.anchor_y = bounds.y() + bounds.height() / 2.0;
  }
}

const char* WritingActionId(int command_id) {
  switch (command_id) {
    case IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE:
      return "summarize";
    case IDC_CONTENT_CONTEXT_MAGICAN_REPLY:
      // The selection catalog maps this id to draft_reply_to_selection.
      return "draft_reply";
    case IDC_CONTENT_CONTEXT_MAGICAN_REWRITE:
      return "rewrite";
    case IDC_CONTENT_CONTEXT_MAGICAN_SHORTEN:
      return "shorten";
    case IDC_CONTENT_CONTEXT_MAGICAN_CLARIFY:
      return "clarify";
    case IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE_PAGE:
      return "summarize_page";
    default:
      return nullptr;
  }
}

}  // namespace

bool EverydayMagicRowVisible(content::BrowserContext* context) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  return UsableProfile(context);
#else
  (void)context;
  return false;
#endif
}

bool EverydayMagicItemEnabled(content::BrowserContext* context) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  return UsableProfile(context) &&
         !base::FeatureList::GetStateIfOverridden(
              chrome::features::kMagicanEverydayMagic)
              .has_value();
#else
  (void)context;
  return false;
#endif
}

bool EverydayMagicItemChecked(content::BrowserContext* context) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  return everyday_magic::IsEnabled(context);
#else
  (void)context;
  return false;
#endif
}

void ToggleEverydayMagicFromMenu(content::BrowserContext* context) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (!EverydayMagicItemEnabled(context)) {
    return;
  }
  const bool next = !Profile::FromBrowserContext(context)->GetPrefs()->GetBoolean(
      prefs::kMagicanEverydayMagicEnabled);
  base::DictValue args;
  args.Set("enabled", next);
  everyday_magic::ApplySettingsCommand(context, "everydayMagicSet", args);
#else
  (void)context;
#endif
}

MagicanMenuObserver::MagicanMenuObserver(
    RenderViewContextMenuProxy* proxy,
    ui::SimpleMenuModel::Delegate* delegate)
    : proxy_(proxy), submenu_model_(delegate) {}

MagicanMenuObserver::~MagicanMenuObserver() = default;

// static
bool MagicanMenuObserver::ShouldShow(content::BrowserContext* context) {
  return IsNativeAutomationEnabled() && UsableProfile(context);
}

void MagicanMenuObserver::InitMenu(const content::ContextMenuParams& params) {
  submenu_model_.Clear();
  params_.reset();
  ask_document_ = content::WeakDocumentPtr();
  top_level_ask_ = false;
  actions_enabled_ = false;

  const ContextMenuLayout layout =
      LayoutContextMenu(params, EverydayMagicRowVisible(proxy_->GetBrowserContext()));
  if (!layout.top_level_ask && layout.submenu.empty()) {
    return;
  }
  // No live probe. A missing credential is not evidence the engine is down,
  // and a bearer is never sent from this menu. Rows start enabled so the
  // native menu does not snapshot them grey. A click reports a missing engine.
  if (NeedsEngine(layout)) {
    actions_enabled_ = true;
  }
  params_.emplace(params);
  if (NeedsEngine(layout)) {
    if (auto* frame = proxy_->GetRenderFrameHost()) {
      ask_document_ = frame->GetWeakDocumentPtr();
    }
  }
  const ui::ImageModel star = StarIcon();
  if (layout.top_level_ask) {
    top_level_ask_ = true;
    proxy_->AddMenuItemWithIcon(
        IDC_CONTENT_CONTEXT_MAGICAN_ASK,
        l10n_util::GetStringUTF16(IDS_CONTENT_CONTEXT_MAGICAN_ASK), star);
  }
  if (!layout.submenu.empty()) {
    for (const ContextMenuRow row : layout.submenu) {
      if (row == ContextMenuRow::kSeparator) {
        submenu_model_.AddSeparator(ui::NORMAL_SEPARATOR);
        continue;
      }
      const std::u16string title =
          l10n_util::GetStringUTF16(StringIdFor(row));
      if (row == ContextMenuRow::kEverydayMagic) {
        submenu_model_.AddCheckItem(CommandIdFor(row), title);
      } else {
        submenu_model_.AddItemWithIcon(CommandIdFor(row), title,
                                       ActionIconFor(row));
      }
    }
    proxy_->AddSubMenuWithStringIdAndIcon(IDC_CONTENT_CONTEXT_MAGICAN,
                                          IDS_CONTENT_CONTEXT_MAGICAN,
                                          &submenu_model_, star);
  }
  proxy_->AddSeparator();
}

bool MagicanMenuObserver::IsCommandIdSupported(int command_id) {
  switch (command_id) {
    case IDC_CONTENT_CONTEXT_MAGICAN:
    case IDC_CONTENT_CONTEXT_MAGICAN_ASK:
    case IDC_CONTENT_CONTEXT_MAGICAN_ASK_PAGE:
    case IDC_CONTENT_CONTEXT_MAGICAN_SAVE_TO_NOTES:
    case IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE:
    case IDC_CONTENT_CONTEXT_MAGICAN_REWRITE:
    case IDC_CONTENT_CONTEXT_MAGICAN_SHORTEN:
    case IDC_CONTENT_CONTEXT_MAGICAN_CLARIFY:
    case IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE_PAGE:
    case IDC_CONTENT_CONTEXT_MAGICAN_REPLY:
    case IDC_CONTENT_CONTEXT_MAGICAN_MORE:
    case IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC:
      return true;
    default:
      return false;
  }
}

bool MagicanMenuObserver::IsCommandIdChecked(int command_id) {
  if (command_id != IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC) {
    return false;
  }
  return EverydayMagicItemChecked(proxy_->GetBrowserContext());
}

bool MagicanMenuObserver::IsCommandIdEnabled(int command_id) {
  if (!IsCommandIdSupported(command_id)) {
    return false;
  }
  if (command_id == IDC_CONTENT_CONTEXT_MAGICAN) {
    return true;
  }
  if (command_id == IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC) {
    return EverydayMagicItemEnabled(proxy_->GetBrowserContext());
  }
  return actions_enabled_;
}

std::vector<int> MarkEngineActionsEnabled(ui::SimpleMenuModel& model,
                                          bool top_level_ask,
                                          bool enabled) {
  std::vector<int> commands;
  if (top_level_ask) {
    commands.push_back(IDC_CONTENT_CONTEXT_MAGICAN_ASK);
  }
  for (size_t index = 0; index < model.GetItemCount(); ++index) {
    if (model.GetTypeAt(index) == ui::MenuModel::TYPE_SEPARATOR) {
      continue;
    }
    const int command_id = model.GetCommandIdAt(index);
    if (command_id == 0 ||
        command_id == IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC) {
      continue;
    }
    model.SetEnabledAt(index, enabled);
    commands.push_back(command_id);
  }
  return commands;
}

void MagicanMenuObserver::ExecuteCommand(int command_id) {
  if (command_id == IDC_CONTENT_CONTEXT_MAGICAN) {
    return;
  }
  if (!params_ || !ShouldShow(proxy_->GetBrowserContext())) {
    return;
  }
  if (command_id == IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC) {
    ToggleEverydayMagicFromMenu(proxy_->GetBrowserContext());
    return;
  }
  if (command_id == IDC_CONTENT_CONTEXT_MAGICAN_ASK &&
      ShowsAskPageItem(*params_)) {
    command_id = IDC_CONTENT_CONTEXT_MAGICAN_ASK_PAGE;
  }
  MenuClick click;
  click.selection_text = params_->selection_text;
  click.document = ask_document_;
  click.editable = params_->is_editable;
  click.page_url = params_->page_url;
  click.frame_url = params_->frame_url;
  FillTabFields(proxy_->GetWebContents(), click);
  content::RenderFrameHost* frame = proxy_->GetRenderFrameHost();
  const content::GlobalRenderFrameHostId frame_id =
      frame ? frame->GetGlobalId() : content::GlobalRenderFrameHostId();

  switch (command_id) {
    case IDC_CONTENT_CONTEXT_MAGICAN_ASK:
      if (!click.selection_text.empty() &&
          ThreadAskHandler::TryOpen(proxy_->GetWebContents(), frame,
                                    /*require_selection=*/true)) {
        return;
      }
      RunAskFromMenu(std::move(click), frame_id);
      return;
    case IDC_CONTENT_CONTEXT_MAGICAN_ASK_PAGE:
      if (ThreadAskHandler::TryOpen(proxy_->GetWebContents(), nullptr,
                                    /*require_selection=*/false)) {
        return;
      }
      RunAskAboutPage(std::move(click));
      return;
    case IDC_CONTENT_CONTEXT_MAGICAN_MORE:
      // The submenu always opens Assist, including on a page where the
      // explicit Ask action can instead route the user to Thread.
      if (ShowsAskPageItem(*params_)) {
        RunAskAboutPage(std::move(click), /*open_menu=*/true);
      } else if (ShowsAskItem(*params_)) {
        RunAskFromMenu(std::move(click), frame_id, /*open_menu=*/true);
      }
      return;
    case IDC_CONTENT_CONTEXT_MAGICAN_SAVE_TO_NOTES:
      RunSaveSelectionToNotes(std::move(click));
      return;
    case IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE:
    case IDC_CONTENT_CONTEXT_MAGICAN_REWRITE:
    case IDC_CONTENT_CONTEXT_MAGICAN_SHORTEN:
    case IDC_CONTENT_CONTEXT_MAGICAN_CLARIFY:
    case IDC_CONTENT_CONTEXT_MAGICAN_REPLY:
      RunMenuWritingAction(std::move(click), frame_id, WritingActionId(command_id),
                           /*page=*/false);
      return;
    case IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE_PAGE:
      RunMenuWritingAction(std::move(click), frame_id, WritingActionId(command_id),
                           /*page=*/true);
      return;
    default:
      return;
  }
}

}  // namespace magican::menus
