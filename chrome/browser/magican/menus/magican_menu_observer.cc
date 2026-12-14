// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/magican_menu_observer.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "base/feature_list.h"
#include "build/build_config.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/magican/common/brand_mark.h"
#include "chrome/browser/magican/menus/assist_payloads.h"
#include "chrome/browser/magican/menus/host_gateway_client.h"
#include "chrome/browser/magican/menus/menu_actions.h"
#include "chrome/browser/magican/menus/menus_bridge.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/grit/generated_resources.h"
#include "components/renderer_context_menu/render_view_context_menu_proxy.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/base_window.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/models/image_model.h"
#include "ui/color/color_id.h"
#include "ui/gfx/geometry/rect.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/everyday_magic/everyday_magic_enabled.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#endif

#if BUILDFLAG(IS_MAC)
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/uuid.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/menus/contextual_assist_dom.h"
#include "chrome/browser/magican/menus/visible_tab_capture.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/render_widget_host_view.h"
#endif

namespace magican::menus {

namespace {

constexpr int kActionIconSize = 16;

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
        row != ContextMenuRow::kEverydayMagic &&
        row != ContextMenuRow::kDrawOverlay) {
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
    case ContextMenuRow::kSavePageDrop:
      return IDS_CONTENT_CONTEXT_MAGICAN_SAVE_PAGE_DROP;
    case ContextMenuRow::kSaveToNotes:
      return IDS_CONTENT_CONTEXT_MAGICAN_SAVE_TO_NOTES;
    case ContextMenuRow::kAskPage:
      return IDS_CONTENT_CONTEXT_MAGICAN_ASK_PAGE;
    case ContextMenuRow::kSummarizePage:
      return IDS_CONTENT_CONTEXT_MAGICAN_SUMMARIZE_PAGE;
    case ContextMenuRow::kEverydayMagic:
      return IDS_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC;
    case ContextMenuRow::kDrawOverlay:
      return IDS_CONTENT_CONTEXT_MAGICAN_DRAW;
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
    case ContextMenuRow::kSavePageDrop:
      return IDC_CONTENT_CONTEXT_MAGICAN_SAVE_PAGE_DROP;
    case ContextMenuRow::kSaveToNotes:
      return IDC_CONTENT_CONTEXT_MAGICAN_SAVE_TO_NOTES;
    case ContextMenuRow::kAskPage:
      return IDC_CONTENT_CONTEXT_MAGICAN_ASK_PAGE;
    case ContextMenuRow::kSummarizePage:
      return IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE_PAGE;
    case ContextMenuRow::kEverydayMagic:
      return IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC;
    case ContextMenuRow::kDrawOverlay:
      return IDC_CONTENT_CONTEXT_MAGICAN_DRAW;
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
    case ContextMenuRow::kSavePageDrop:
    case ContextMenuRow::kSaveToNotes:
      icon = &vector_icons::kStickyNote2Icon;
      break;
    case ContextMenuRow::kDrawOverlay:
      icon = &vector_icons::kHandGestureIcon;
      break;
    case ContextMenuRow::kMore:
      icon = &vector_icons::kArrowRightAltIcon;
      break;
    case ContextMenuRow::kEverydayMagic:
    case ContextMenuRow::kSeparator:
      return {};
  }
  return ui::ImageModel::FromVectorIcon(*icon, ui::kColorMenuIcon,
                                        kActionIconSize);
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

bool DrawOverlayRowVisible(content::BrowserContext* context) {
  // The overlay is the signed helper's draw panel, so the row is macOS-only.
  // The gateway call carries no page or selection context, so the row needs
  // no engine and no admission: it shows whenever the menu does.
#if BUILDFLAG(IS_MAC)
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

#if BUILDFLAG(IS_MAC)
namespace {
struct PageDropMotionOrigin {
  std::string capture_id;
  base::WeakPtr<BrowserWindowInterface> window;
  scoped_refptr<startup::WorkspaceWindowSession> session;
  gfx::Rect screen_bounds;
  std::string jpeg_base64;
  gfx::Rect window_bounds;
  base::TimeTicks expires;
};

std::vector<PageDropMotionOrigin>& PageDropOrigins() {
  static base::NoDestructor<std::vector<PageDropMotionOrigin>> origins;
  return *origins;
}

void PrunePageDropOrigins() {
  auto& origins = PageDropOrigins();
  std::erase_if(origins, [](const PageDropMotionOrigin& origin) {
    return !origin.window || !origin.session->current() ||
           base::TimeTicks::Now() >= origin.expires;
  });
}
void SchedulePageDropOriginExpiry() {
  static base::NoDestructor<base::OneShotTimer> timer;
  const auto& origins = PageDropOrigins();
  if (origins.empty()) {
    timer->Stop();
    return;
  }
  const base::TimeDelta delay =
      std::max(base::TimeDelta(), origins.front().expires - base::TimeTicks::Now());
  timer->Start(FROM_HERE, delay, base::BindOnce([] {
    PrunePageDropOrigins();
    SchedulePageDropOriginExpiry();
  }));
}
}  // namespace

std::optional<PageDropMotion> ClaimPageDropMotionOrigin(
    BrowserWindowInterface& window, std::string_view capture_id) {
  PrunePageDropOrigins();
  auto& origins = PageDropOrigins();
  for (auto it = origins.begin(); it != origins.end(); ++it) {
    if (it->capture_id == capture_id && it->window.get() == &window &&
        startup::WorkspaceSessionForWindow(window) == it->session &&
        window.GetWindow() && window.GetWindow()->GetBounds() == it->window_bounds) {
      PageDropMotion motion{it->screen_bounds, std::move(it->jpeg_base64)};
      origins.erase(it);
      return motion;
    }
  }
  return std::nullopt;
}

struct MagicanMenuObserver::PageDrop {
  static BrowserWindowInterface* SourceWindow(
      content::RenderFrameHost* frame,
      const GURL& url) {
    if (!frame || !frame->IsActive() || !frame->IsInPrimaryMainFrame() ||
        frame->IsErrorDocument() || frame->GetLastCommittedURL() != url ||
        !url.SchemeIsHTTPOrHTTPS() || IsWebstorePage(url)) {
      return nullptr;
    }
    auto* contents = content::WebContents::FromRenderFrameHost(frame);
    if (!contents || contents->GetVisibleURL() != url || NoAiTab(contents) ||
        contents->GetController().GetPendingEntry()) {
      return nullptr;
    }
    auto* tab = tabs::TabInterface::MaybeGetFromContents(contents);
    auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
    return window && window->IsActive() && tab->IsActivated() ? window : nullptr;
  }

  static std::unique_ptr<PageDrop> Create(
      content::RenderFrameHost* frame,
      const content::ContextMenuParams& params) {
    if (!ShowsAskPageItem(params) || params.page_url != params.frame_url) {
      return nullptr;
    }
    auto* window = SourceWindow(frame, params.frame_url);
    auto session = window ? startup::WorkspaceSessionForWindow(*window)
                          : nullptr;
    if (!session || !session->current()) {
      return nullptr;
    }
    auto* contents = content::WebContents::FromRenderFrameHost(frame);
    const std::string capture_id =
        base::Uuid::GenerateRandomV4().AsLowercaseString();
    const auto payload = BuildPageDropPayload(
        params.frame_url, contents->GetTitle(), capture_id);
    auto body = payload ? base::WriteJson(*payload) : std::nullopt;
    if (!body) {
      return nullptr;
    }
    return std::make_unique<PageDrop>(PageDrop{
        .document = frame->GetWeakDocumentPtr(),
        .navigation_id = frame->GetNavigationId(),
        .url = params.frame_url,
        .window = window->GetWeakPtr(),
        .session = std::move(session),
        .capture_id = capture_id,
        .body = std::move(*body),
    });
  }

  bool IsCurrent() const {
    auto* frame = document.AsRenderFrameHostIfValid();
    auto* source_window = SourceWindow(frame, url);
    return source_window && source_window == window.get() &&
           frame->GetNavigationId() == navigation_id &&
           startup::WorkspaceSessionForWindow(*source_window) == session &&
           session->current();
  }

  bool IsBoundDocument() const {
    auto* frame = document.AsRenderFrameHostIfValid();
    return frame && frame->IsActive() && frame->GetNavigationId() == navigation_id &&
           frame->GetLastCommittedURL() == url && window && session &&
           startup::WorkspaceSessionForWindow(*window) == session && session->current();
  }

  void FinishCapture(base::expected<VisibleTabJpeg, std::string> image) {
    if (completed) {
      return;
    }
    completed = true;
    if (timeout) {
      timeout->Stop();
    }
    if (cancellation) {
      cancellation->data.Set();
    }
    if (!IsCurrent()) {
      return;
    }
    auto payload = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
    if (!payload) {
      return;
    }
    if (image.has_value()) {
      payload->Set("page_snapshot_jpeg", image->base64);
    }
    auto request_body = base::WriteJson(*payload);
    if (!request_body) {
      return;
    }
    auto* frame = document.AsRenderFrameHostIfValid();
    auto* contents = frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
    auto* view = contents ? contents->GetRenderWidgetHostView() : nullptr;
    const gfx::Rect source_bounds = image.has_value() && view &&
                                    view->GetViewBounds() == capture_bounds
                                        ? capture_bounds
                                        : gfx::Rect();
    const gfx::Rect window_bounds = window && window->GetWindow()
                                        ? window->GetWindow()->GetBounds()
                                        : gfx::Rect();
    std::string motion_jpeg = !source_bounds.IsEmpty() && image.has_value()
                                  ? image->base64
                                  : std::string();
    auto attempt = std::make_shared<PageDrop>(*this);
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(
            [](scoped_refptr<startup::WorkspaceWindowSession> session,
               std::string capture_id, std::string body) {
              auto reply = session->Request(
                  "POST", "/api/magician/v2/notes/capture-selection",
                  std::move(body));
              auto receipt = reply && reply->status == 200
                  ? base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC)
                  : std::nullopt;
              const auto* id = receipt ? receipt->FindString("capture_id") : nullptr;
              const auto* drop = receipt ? receipt->FindString("drop_id") : nullptr;
              return id && *id == capture_id && drop &&
                     *drop == "excerpt:" + capture_id;
            }, session, capture_id, std::move(*request_body)),
        base::BindOnce(
            [](std::shared_ptr<PageDrop> attempt, gfx::Rect bounds,
               gfx::Rect window_bounds, std::string jpeg, bool confirmed) {
              if (!confirmed) {
                LOG(WARNING) << "Magican did not confirm the page Drop";
                return;
              }
              if (bounds.IsEmpty() || window_bounds.IsEmpty() || jpeg.empty() ||
                  !attempt->IsBoundDocument() || !attempt->window->GetWindow() ||
                  attempt->window->GetWindow()->GetBounds() != window_bounds) return;
              PrunePageDropOrigins();
              auto& origins = PageDropOrigins();
              if (origins.size() >= 4) origins.erase(origins.begin());
              origins.push_back({attempt->capture_id, attempt->window,
                                 attempt->session, bounds, std::move(jpeg), window_bounds,
                                 base::TimeTicks::Now() + base::Seconds(30)});
              SchedulePageDropOriginExpiry();
            }, attempt, source_bounds, window_bounds, std::move(motion_jpeg)));
  }

  void Save() {
    if (!IsCurrent() || body.empty()) {
      return;
    }
    // The menu closes before capture returns, so pin only the exact document,
    // window and scoped session, never the menu observer.
    auto attempt = std::make_shared<PageDrop>(*this);
    body.clear();
    auto* frame = attempt->document.AsRenderFrameHostIfValid();
    auto* contents = content::WebContents::FromRenderFrameHost(frame);
    auto* view = contents ? contents->GetRenderWidgetHostView() : nullptr;
    attempt->capture_bounds = view ? view->GetViewBounds() : gfx::Rect();
    attempt->cancellation =
        base::MakeRefCounted<VisibleTabCaptureCancellation>();
    attempt->timeout = std::make_shared<base::OneShotTimer>();
    std::weak_ptr<PageDrop> weak_attempt = attempt;
    attempt->timeout->Start(
        FROM_HERE, base::Seconds(2),
        base::BindOnce([](std::weak_ptr<PageDrop> weak) {
          if (auto active = weak.lock()) {
            active->FinishCapture(base::unexpected(std::string("capture timed out")));
          }
        }, weak_attempt));
    CaptureVisibleTabJpeg(
        content::WebContents::FromRenderFrameHost(frame),
        base::BindRepeating([](std::shared_ptr<PageDrop> attempt) {
          return !attempt->completed && attempt->IsCurrent();
        }, attempt),
        attempt->cancellation,
        base::BindOnce(
            [](std::shared_ptr<PageDrop> attempt,
               base::expected<VisibleTabJpeg, std::string> image) {
              attempt->FinishCapture(std::move(image));
            }, attempt));
  }

  content::WeakDocumentPtr document;
  int64_t navigation_id;
  GURL url;
  base::WeakPtr<BrowserWindowInterface> window;
  scoped_refptr<startup::WorkspaceWindowSession> session;
  std::string capture_id;
  std::string body;
  bool completed = false;
  gfx::Rect capture_bounds;
  scoped_refptr<VisibleTabCaptureCancellation> cancellation;
  std::shared_ptr<base::OneShotTimer> timeout;
};
#endif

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

  bool show_page_drop = false;
#if BUILDFLAG(IS_MAC)
  page_drop_ = PageDrop::Create(proxy_->GetRenderFrameHost(), params);
  show_page_drop = page_drop_ != nullptr;
#endif
  const ContextMenuLayout layout = LayoutContextMenu(
      params, EverydayMagicRowVisible(proxy_->GetBrowserContext()),
      show_page_drop, DrawOverlayRowVisible(proxy_->GetBrowserContext()));
  if (!layout.top_level_ask && layout.submenu.empty()) {
    return;
  }
  // No live engine probe. Rows start enabled so the native menu does not
  // snapshot them grey. The page Drop uses native session custody and never
  // exposes credentials to the tab.
  if (NeedsEngine(layout)) {
    actions_enabled_ = true;
  }
  params_.emplace(params);
  if (NeedsEngine(layout)) {
    if (auto* frame = proxy_->GetRenderFrameHost()) {
      ask_document_ = frame->GetWeakDocumentPtr();
    }
  }
  const ui::ImageModel star = MakeStaticFrameBrandMark16();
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
#if BUILDFLAG(IS_MAC)
    case IDC_CONTENT_CONTEXT_MAGICAN_SAVE_PAGE_DROP:
#endif
    case IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE:
    case IDC_CONTENT_CONTEXT_MAGICAN_REWRITE:
    case IDC_CONTENT_CONTEXT_MAGICAN_SHORTEN:
    case IDC_CONTENT_CONTEXT_MAGICAN_CLARIFY:
    case IDC_CONTENT_CONTEXT_MAGICAN_SUMMARIZE_PAGE:
    case IDC_CONTENT_CONTEXT_MAGICAN_REPLY:
    case IDC_CONTENT_CONTEXT_MAGICAN_MORE:
    case IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC:
    case IDC_CONTENT_CONTEXT_MAGICAN_DRAW:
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
  if (command_id == IDC_CONTENT_CONTEXT_MAGICAN_DRAW) {
    return DrawOverlayRowVisible(proxy_->GetBrowserContext());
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
        command_id == IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC ||
        command_id == IDC_CONTENT_CONTEXT_MAGICAN_DRAW) {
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
  if (!ShouldShow(proxy_->GetBrowserContext())) {
    return;
  }
  // The Draw open is a local loopback call with no page or selection
  // context, so it runs without the engine click fields (params_): a menu
  // whose only row is Draw never fills them.
  if (command_id == IDC_CONTENT_CONTEXT_MAGICAN_DRAW) {
    PostDrawOverlayOpen();
    return;
  }
  if (!params_) {
    return;
  }
  if (command_id == IDC_CONTENT_CONTEXT_MAGICAN_EVERYDAY_MAGIC) {
    ToggleEverydayMagicFromMenu(proxy_->GetBrowserContext());
    return;
  }
#if BUILDFLAG(IS_MAC)
  if (command_id == IDC_CONTENT_CONTEXT_MAGICAN_SAVE_PAGE_DROP) {
    if (page_drop_) {
      page_drop_->Save();
    }
    return;
  }
#endif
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
      RunAskFromMenu(std::move(click), frame_id, /*open_menu=*/true);
      return;
    case IDC_CONTENT_CONTEXT_MAGICAN_ASK_PAGE:
      RunAskAboutPage(std::move(click), /*open_menu=*/true);
      return;
    case IDC_CONTENT_CONTEXT_MAGICAN_MORE:
      // Ask and More both open Assist on the same payload path.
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
