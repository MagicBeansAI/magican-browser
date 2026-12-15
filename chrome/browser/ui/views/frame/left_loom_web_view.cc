// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/left_loom_web_view.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/json/string_escape.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/raw_ref.h"
#include "base/memory/weak_ptr.h"
#include "base/metrics/histogram_functions.h"
#include "base/scoped_observation.h"
#include "base/strings/escape.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/automation/automation_service.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/automation/lane_observers.h"
#include "chrome/browser/magican/automation/lane_registry.h"
#include "chrome/browser/magican/automation/tab_key.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/wheel/wheel_state.h"
#include "chrome/browser/magican_url.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/reading_list/reading_list_model_factory.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/chrome_pages.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/views/frame/custom_corners_background.h"
#include "chrome/browser/ui/views/frame/left_loom_coordinator.h"
#include "chrome/browser/ui/views/frame/shadow_frame_view.h"
#include "chrome/browser/ui/views/side_panel/magican/magican_side_panel_coordinator.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/reading_list/core/reading_list_entry.h"
#include "components/reading_list/core/reading_list_model.h"
#include "components/reading_list/core/reading_list_model_observer.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/color/color_provider.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/paint_vector_icon.h"
#include "ui/views/border.h"
#include "ui/views/controls/native/native_view_host.h"
#include "ui/views/controls/separator.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_utils.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#elif BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/startup/linux_workspace_window_session.h"
#endif

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#include "chrome/browser/ui/views/frame/installed_app_origin.h"
#endif

namespace magican {
namespace {

// A CSS colour the page can use wherever a colour stands (`color`,
// `color-mix`). Not the bare "r,g,b" channel list of SkColorToRgbString.
std::string CssRgb(SkColor color) {
  return base::StringPrintf("rgb(%d, %d, %d)", SkColorGetR(color),
                            SkColorGetG(color), SkColorGetB(color));
}

constexpr char kLoomUrl[] = "chrome-untrusted://magican-app/loom?left-loom=1";

bool IsLoomDocument(const GURL& url) {
  return chrome::IsPackagedMagicanUiUrl(url) && url.path() == "/loom" &&
         url.query() == "left-loom=1";
}

// A Loom conversation or room id, as the engine writes them.
bool IsLoomRoomId(const std::string& id) {
  return id.size() <= 128 &&
         std::ranges::all_of(id, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '.' || c == '_' ||
                  c == ':' || c == '-';
         });
}

// App navigation in the scoped directory uses /apps/<installation>[/surface].
// This is only tab placement. The app route still checks its grants.
bool IsInstalledAppSurfaceUrl(const GURL& url) {
  constexpr std::string_view kAppsPrefix = "/apps/";
  std::string_view path = url.path();
  if (!chrome::IsPackagedMagicanUiUrl(url) || !path.starts_with(kAppsPrefix)) {
    return false;
  }
  path.remove_prefix(kAppsPrefix.size());
  const auto installation = path.substr(0, path.find('/'));
  return installation != "updates" && !installation.empty() &&
         installation.size() <= 128 &&
         base::IsAsciiAlphaNumeric(installation.front()) &&
         std::ranges::all_of(installation, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '_' || c == '.' ||
                  c == '-';
         });
}

bool CanOpenInBrowser(const GURL& url) {
  return url.is_valid() && !url.has_username() && !url.has_password() &&
         (chrome::IsPackagedMagicanUiUrl(url) || url.SchemeIsHTTPOrHTTPS());
}

class LeftLoomTag : public content::WebContentsUserData<LeftLoomTag> {
 private:
  friend class content::WebContentsUserData<LeftLoomTag>;

  explicit LeftLoomTag(content::WebContents* contents);

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

LeftLoomTag::LeftLoomTag(content::WebContents* contents)
    : content::WebContentsUserData<LeftLoomTag>(*contents) {}

WEB_CONTENTS_USER_DATA_KEY_IMPL(LeftLoomTag);

class LeftLoomWebView : public views::WebView,
                        public TabStripModelObserver,
                        public ReadingListModelObserver {
  METADATA_HEADER(LeftLoomWebView, views::WebView)

 public:
  LeftLoomWebView(
      BrowserWindowInterface& browser,
      BrowserView& browser_view,
      base::RepeatingCallback<void(LeftLoomDocumentEvent)> on_event);
  ~LeftLoomWebView() override;

#if BUILDFLAG(IS_MAC)
  void RegisterConversationHost(content::WebContents& contents) {
    composer::RegisterLoomConversationHost(
        contents, *browser_,
        base::BindRepeating(
            [](base::WeakPtr<LeftLoomWebView> view) {
              return view && view->IsDrawn();
            },
            weak_factory_.GetWeakPtr()));
  }
#endif
  void BeginLoading();
  void ResetDocument();
  bool ShowRuns();
  bool show_loading_skeleton_for_testing() const {
    return show_loading_skeleton_;
  }
  void OnPaint(gfx::Canvas* canvas) override;
  void Layout(PassKey) override;
  void OnThemeChanged() override {
    views::WebView::OnThemeChanged();
    PublishPresentation();
  }

  void DidFinishNavigation(content::NavigationHandle* handle) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;
  void OnTabStripModelChanged(
      TabStripModel* tab_strip_model,
      const TabStripModelChange& change,
      const TabStripSelectionChange& selection) override;
  void OnTabGroupChanged(const TabGroupChange& change) override;
  void OnTabChangedAt(tabs::TabInterface* tab,
                      TabChangeType change_type) override;

  void SetDocumentDockState(bool docked,
                            std::optional<int> pin_width_shortfall) {
    const std::pair state(docked, pin_width_shortfall);
    auto* frame =
        web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
    if (document_dock_state_ == state || !frame ||
        !frame->IsRenderFrameLive() ||
        !IsLoomDocument(frame->GetLastCommittedURL())) {
      return;
    }
    document_dock_state_ = state;
    // Keep the DOM in sync with the native gate. The renderer receives a
    // presentation hint, and native rechecks the budget when it gets a click.
    std::u16string script =
        docked ? u"document.documentElement?.setAttribute("
                 u"'data-magican-loom-docked', '');"
               : u"document.documentElement?.removeAttribute("
                 u"'data-magican-loom-docked');";
    if (pin_width_shortfall) {
      script += u"document.documentElement?.setAttribute("
                u"'data-magican-loom-pin-width','" +
                base::NumberToString16(*pin_width_shortfall) + u"');";
    } else {
      script += u"document.documentElement?.setAttribute("
                u"'data-magican-loom-pin-width','unavailable');";
    }
    frame->ExecuteJavaScriptInIsolatedWorld(
        script, {}, ISOLATED_WORLD_ID_CHROME_INTERNAL);
  }

  void UpdatePanelChrome(int preferred_width,
                         bool width_settled,
                         bool reveal_labels,
                         double peek_progress,
                         bool glass) {
    if (preferred_width != preferred_width_) {
      preferred_width_ = preferred_width;
      open_width_ = preferred_width - 2 * views::Separator::kThickness;
    }
    if (width_settled && width() >= LeftLoomCoordinator::kMinOpenWidth) {
      open_width_ = GetContentsBounds().width();
    }
    reveal_labels_ = reveal_labels;
    PublishPresentation();

    auto* const chrome = background()->AsA<CustomCornersBackground>();
    const auto corner_type =
        glass || peek_progress > 0.0
            ? CustomCornersBackground::CornerType::kRounded
            : CustomCornersBackground::CornerType::kRoundedWithBackground;
    CustomCornersBackground::Corners corners;
    for (auto corner :
         {CornerOrientation::kTopLeading, CornerOrientation::kTopTrailing,
          CornerOrientation::kBottomLeading,
          CornerOrientation::kBottomTrailing}) {
      corners[corner].type = corner_type;
    }
    chrome->SetCorners(corners);
    chrome->SetPrimaryColor(CustomCornersBackground::ColorChoiceWithAlpha(
        CustomCornersBackground::FrameTheme(),
        glass && peek_progress == 0.0 ? 0.0f : 1.0f));

    chrome->SetOutline({
        .color = {.color = kColorMagicanFrameLine,
                  .opacity = 1.0f},
        .top = true,
        .leading = true,
        .bottom = true,
        .trailing = true,
    });
    const float radius = chrome->default_radius();
    shadow_frame_->SetShadowCornerRadius(chrome->default_radius());
    shadow_frame_->SetShadowVisible(peek_progress > 0.0);
    if (holder()->native_view()) {
      const gfx::RoundedCornersF inner_corners(
          std::max(0.0f, radius - views::Separator::kThickness));
      if (holder()->GetNativeViewCornerRadii() != inner_corners) {
        holder()->SetNativeViewCornerRadii(inner_corners);
      }
    }
  }

  content::WebContents* OpenURLFromTab(
      content::WebContents* source,
      const content::OpenURLParams& params,
      base::OnceCallback<void(content::NavigationHandle&)>
          navigation_handle_callback) override;
  content::WebContents* AddNewContents(
      content::WebContents* source,
      std::unique_ptr<content::WebContents> new_contents,
      const GURL& target_url,
      WindowOpenDisposition disposition,
      const blink::mojom::WindowFeatures& window_features,
      bool user_gesture,
      bool* was_blocked) override;

 private:
  void PublishPresentation() {
    // The frame's guarded accent, as the browser resolved it (a driver hue in the
    // theme accent has already given way to neutral). The page reads these two
    // variables and does no colour maths of its own. Zero when there is no
    // colour provider yet; the page then keeps its own token.
    const auto* colors = GetColorProvider();
    const SkColor accent =
        colors ? colors->GetColor(kColorMagicanComposerAccent) : SK_ColorTRANSPARENT;
    const SkColor accent_ink =
        colors ? colors->GetColor(kColorMagicanComposerAccentInk)
               : SK_ColorTRANSPARENT;
    const std::tuple presentation(open_width_, reveal_labels_, accent,
                                  accent_ink);
    auto* frame =
        web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
    if (published_presentation_ == presentation || !frame ||
        !frame->IsRenderFrameLive() ||
        !IsLoomDocument(frame->GetLastCommittedURL())) {
      return;
    }
    published_presentation_ = presentation;
    frame->ExecuteJavaScriptInIsolatedWorld(
        u"document.documentElement?.style.setProperty("
        u"'--magican-loom-open-width','" +
            base::NumberToString16(open_width_) +
            u"px');document.documentElement?.setAttribute("
            u"'data-magican-loom-labels','" +
            (reveal_labels_ ? u"open" : u"folded") + u"')" +
            (SkColorGetA(accent) == SK_AlphaOPAQUE
                 ? u";document.documentElement?.style.setProperty("
                   u"'--mg-native-frame-accent','" +
                       base::ASCIIToUTF16(CssRgb(accent)) +
                       u"');document.documentElement?.style.setProperty("
                       u"'--mg-native-frame-accent-ink','" +
                       base::ASCIIToUTF16(CssRgb(accent_ink)) +
                       u"')"
                 : std::u16string()),
        {}, ISOLATED_WORLD_ID_CHROME_INTERNAL);
  }

  void StopLoading();
  void RevealDocument();
  void SetDocumentVisible(bool visible);
  void ShowLoadingSkeleton();

  class ActiveTabObserver : public content::WebContentsObserver {
   public:
    explicit ActiveTabObserver(LeftLoomWebView& owner);
    ~ActiveTabObserver() override;

    void Watch(content::WebContents* contents);
    void DidFinishNavigation(content::NavigationHandle* handle) override;

   private:
    const raw_ref<LeftLoomWebView> owner_;
  };

  // Use the document URL because the tab strip can show a magican:// alias.
  const GURL* ActivePackagedAppUrl() const {
    TabStripModel* tabs = browser_->GetTabStripModel();
    const auto* active = tabs ? tabs->GetActiveWebContents() : nullptr;
    const auto* frame = active ? active->GetPrimaryMainFrame() : nullptr;
    if (!frame || frame->IsErrorDocument()) {
      return nullptr;
    }
    const GURL& url = frame->GetLastCommittedURL();
    return chrome::IsPackagedMagicanUiUrl(url) ? &url : nullptr;
  }

  // Path and query of the active tab when it is a packaged app page.
  // A web page, the rail itself, and a URL with credentials publish nothing.
  std::string ActiveAppLocation() const {
    const GURL* url = ActivePackagedAppUrl();
    if (!url || IsLoomDocument(*url) || url->path().empty() ||
        url->path().front() != '/' || url->path().starts_with("//")) {
      return std::string();
    }
    std::string location(url->path());
    if (url->has_query()) {
      location.push_back('?');
      location.append(url->query());
    }
    return location;
  }

  void WatchActiveTab() {
    content::WebContents* active = nullptr;
    if (TabStripModel* tabs = browser_->GetTabStripModel()) {
      active = tabs->GetActiveWebContents();
    }
    active_tab_observer_.Watch(active);
  }

  void PublishActiveAppSoon() {
    const uint64_t generation = ++publish_generation_;
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&LeftLoomWebView::PublishActiveApp,
                                  weak_factory_.GetWeakPtr(), generation,
                                  ActiveAppLocation()));
  }

  void PublishActiveApp(uint64_t generation, const std::string& location) {
    if (generation != publish_generation_ || !web_contents()) {
      return;
    }
    auto* frame = web_contents()->GetPrimaryMainFrame();
    if (!frame || !frame->IsRenderFrameLive() ||
        !IsLoomDocument(frame->GetLastCommittedURL())) {
      return;
    }
    // JSON quotes the path so the page cannot treat it as script.
    const std::optional<std::string> quoted =
        base::WriteJson(base::Value(location));
    if (!quoted || quoted->empty()) {
      return;
    }
    std::u16string script = u"(()=>{const next=";
    script += base::UTF8ToUTF16(*quoted);
    script += u";const root=document.documentElement;if(!root)return;";
#if BUILDFLAG(IS_MAC)
    script += magican::startup::WorkspaceSessionForWindow(*browser_)
                  ? u"root.dataset.magicanIsolatedApps='true';"
                    u"root.dataset.magicanIsolatedScriptedApps='true';"
                  : u"delete root.dataset.magicanIsolatedApps;"
                    u"delete root.dataset.magicanIsolatedScriptedApps;";
#elif BUILDFLAG(IS_LINUX)
    script +=
        magican::startup::LinuxWorkspaceWindowSession::CurrentKey(*browser_)
            ? u"root.dataset.magicanIsolatedApps='true';"
            : u"delete root.dataset.magicanIsolatedApps;";
#endif
    script +=
        u"if((root.dataset.magicanActiveApp??'')===next)return;"
        u"if(next)root.dataset.magicanActiveApp=next;"
        u"else delete root.dataset.magicanActiveApp;"
        u"root.dispatchEvent(new Event('magican-active-app'));})()";
    frame->ExecuteJavaScriptInIsolatedWorld(script, {},
                                            ISOLATED_WORLD_ID_CHROME_INTERNAL);
  }

  void OpenAppPage(content::WeakDocumentPtr document, const std::string& path) {
    auto* frame = document.AsRenderFrameHostIfValid();
    if (!frame || !web_contents() || !frame->IsActive() ||
        frame != web_contents()->GetPrimaryMainFrame() ||
        browser_->IsDeleteScheduled() ||
        !IsLoomDocument(frame->GetLastCommittedURL())) {
      return;
    }
    if (path.empty() || path.front() != '/' || path.starts_with("//") ||
        path.find('\\') != std::string::npos) {
      return;
    }
    GURL url = chrome::GetMagicanUiOrigin().Resolve(path);
    if (!url.is_valid() || url.has_username() || url.has_password() ||
        !chrome::IsPackagedMagicanUiUrl(url) || IsLoomDocument(url)) {
      return;
    }
    const bool installed_app = IsInstalledAppSurfaceUrl(url);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    // A pinned app opens as its own tab at the app's isolated origin. The
    // packaged /apps/<installation> page stays the management fallback: it
    // still takes links that carry other state (an explicit ?open=managed, a
    // ref, or a query native does not own), and every non-installed path
    // below.
    bool isolate = !url.has_ref() &&
                   (url.query().empty() || url.query() == "open=isolated");
#if BUILDFLAG(IS_MAC)
    isolate = isolate || (!url.has_ref() && url.query() == "open=scripted");
#else
    if (installed_app && url.query() == "open=scripted") {
      // The packaged app page renders the Mac handoff for this exact route.
      GURL::Replacements handoff;
      handoff.SetQueryStr("open=page");
      url = url.ReplaceComponents(handoff);
    }
    if (installed_app && isolate &&
        !startup::LinuxWorkspaceWindowSession::CurrentKey(*browser_)) {
      if (url.query() == "open=isolated") {
        return;
      }
      isolate = false;
    }
#endif
    if (installed_app && isolate) {
      const auto path = url.path().substr(std::string_view("/apps/").size());
      const auto slash = path.find('/');
      const auto route = slash == std::string_view::npos
                             ? std::string_view("/")
                             : path.substr(slash);
      magican::OpenIsolatedInstalledApp(*browser_, document,
                                       std::string(path.substr(0, slash)),
                                       std::string(route),
                                       url.query() == "open=scripted");
      return;
    }
#endif
    const GURL public_url = chrome::PublicMagicanAppUrl(url);
    if (installed_app) {
      // Reuse only in the window that owns this Loom. Another window can
      // belong to a different workspace even when the app paths match.
      auto* tabs = browser_->GetTabStripModel();
      for (int i = 0; i < tabs->count(); ++i) {
        auto* tab = tabs->GetWebContentsAt(i);
        if (chrome::PublicMagicanAppUrl(tab->GetVisibleURL()) == public_url) {
          tabs->ActivateTabAt(i);
          return;
        }
      }
    }
    NavigateParams params(&*browser_, public_url, ui::PAGE_TRANSITION_LINK);
    params.user_gesture = true;
    params.disposition = WindowOpenDisposition::kNewForegroundTab;
    if (chrome::IsPlainMagicanFeedTabUrl(public_url)) {
      params.disposition = WindowOpenDisposition::kSingletonTab;
    } else if (const GURL* active_app = ActivePackagedAppUrl();
               !installed_app && active_app &&
               !IsInstalledAppSurfaceUrl(*active_app)) {
      // Reuse product pages while keeping installed apps and sites in their
      // own tabs.
      params.disposition = WindowOpenDisposition::kCurrentTab;
    }
    ::Navigate(&params);
  }

  void OpenConversationSearch(content::WeakDocumentPtr document) {
    auto* frame = document.AsRenderFrameHostIfValid();
    if (!web_contents() || !frame || !frame->IsActive() ||
        web_contents()->GetPrimaryMainFrame() != frame ||
        !IsLoomDocument(frame->GetLastCommittedURL())) {
      return;
    }
    if (auto* panel = MagicanSidePanelCoordinator::From(&*browser_)) {
      panel->ShowConversationSearch();
    }
  }

  bool MaybeOpenInBrowser(content::WebContents* source,
                          const GURL& url,
                          bool user_gesture) {
    auto* frame = source ? source->GetPrimaryMainFrame() : nullptr;
    if (!user_gesture || source != web_contents() || !frame ||
        !frame->IsActive() || frame->IsErrorDocument() ||
        !IsLoomDocument(frame->GetLastCommittedURL()) ||
        !CanOpenInBrowser(url)) {
      return false;
    }
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&LeftLoomWebView::OpenInBrowser,
                                  weak_factory_.GetWeakPtr(),
                                  frame->GetWeakDocumentPtr(), url));
    return true;
  }

  void OpenInBrowser(content::WeakDocumentPtr document, const GURL& url) {
    auto* frame = document.AsRenderFrameHostIfValid();
    if (!frame || !web_contents() ||
        frame != web_contents()->GetPrimaryMainFrame() ||
        !frame->IsActive() || browser_->IsDeleteScheduled() ||
        !IsLoomDocument(frame->GetLastCommittedURL())) {
      return;
    }
    const GURL public_url = chrome::PublicMagicanAppUrl(url);
    NavigateParams params(&*browser_, public_url, ui::PAGE_TRANSITION_LINK);
    params.disposition =
        chrome::IsPlainMagicanFeedTabUrl(public_url)
            ? WindowOpenDisposition::kSingletonTab
            : WindowOpenDisposition::kNewForegroundTab;
    params.user_gesture = true;
    ::Navigate(&params);
  }

  void RunLibraryAction(content::WeakDocumentPtr document, std::string action) {
    auto* frame = document.AsRenderFrameHostIfValid();
    if (!frame || !web_contents() ||
        frame != web_contents()->GetPrimaryMainFrame() ||
        !IsLoomDocument(frame->GetLastCommittedURL()) ||
        !browser_->GetProfile()->IsRegularProfile() ||
        browser_->GetProfile()->IsOffTheRecord()) {
      return;
    }
    if (action == "bookmarks") {
      chrome::ShowBookmarkManager(&*browser_);
      return;
    }
    if (action == "history") {
      chrome::ShowHistory(&*browser_);
      return;
    }

    auto* model =
        ReadingListModelFactory::GetForBrowserContext(browser_->GetProfile());
    if (action == "close-reading-list") {
      CloseLibrary();
      return;
    }
    if (action == "reading-list") {
      reading_list_document_ = document;
      if (model && !reading_list_observation_.IsObserving()) {
        reading_list_observation_.Observe(model);
      }
      PublishReadingList(*frame, model);
      return;
    }
    if (!model || !model->loaded() ||
        reading_list_document_.AsRenderFrameHostIfValid() != frame) {
      return;
    }
    if (action == "add-current") {
      auto* contents = browser_->GetTabStripModel()->GetActiveWebContents();
      if (!contents || contents->GetController().GetPendingEntry()) {
        return;
      }
      const GURL& url = contents->GetLastCommittedURL();
      if (!url.SchemeIsHTTPOrHTTPS() || !model->IsUrlSupported(url)) {
        return;
      }
      if (!model->GetEntryByURL(url)) {
        model->AddOrReplaceEntry(
            url, base::UTF16ToUTF8(contents->GetTitle()),
            reading_list::EntrySource::ADDED_VIA_CURRENT_APP, std::nullopt,
            std::nullopt);
      }
    } else {
      const auto command = base::SplitStringPiece(
          action, "/", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
      unsigned generation = 0;
      size_t item = 0;
      if (command.size() != 3 || !base::StringToUint(command[1], &generation) ||
          generation != reading_list_revision_ ||
          !base::StringToSizeT(command[2], &item) ||
          item >= reading_list_urls_.size()) {
        return;
      }
      const GURL url = reading_list_urls_[item];
      if (!model->GetEntryByURL(url)) {
        PublishReadingList(*frame, model);
        return;
      }
      if (command[0] == "read" || command[0] == "unread") {
        model->SetReadStatusIfExists(url, command[0] == "read");
      } else if (command[0] == "remove") {
        model->RemoveEntryByURL(url, FROM_HERE);
      } else if (command[0] == "open") {
        content::OpenURLParams params =
            content::OpenURLParams::CreateBrowserInitiated(
                url, WindowOpenDisposition::kNewForegroundTab,
                ui::PAGE_TRANSITION_AUTO_BOOKMARK);
        browser_->OpenURL(params, {});
        return;
      } else {
        return;
      }
    }
  }

  void CloseLibrary() {
    reading_list_observation_.Reset();
    reading_list_document_ = {};
    reading_list_urls_.clear();
    ++reading_list_revision_;
  }

  void RefreshReadingList(const ReadingListModel* model) {
    if (auto* frame = reading_list_document_.AsRenderFrameHostIfValid();
        frame && frame->IsActive() && web_contents() &&
        frame == web_contents()->GetPrimaryMainFrame()) {
      PublishReadingList(*frame, model);
    }
  }

  void ReadingListModelLoaded(const ReadingListModel* model) override {
    RefreshReadingList(model);
  }

  void ReadingListDidApplyChanges(ReadingListModel* model) override {
    if (!model->IsPerformingBatchUpdates()) {
      RefreshReadingList(model);
    }
  }

  void ReadingListModelCompletedBatchUpdates(
      const ReadingListModel* model) override {
    RefreshReadingList(model);
  }

  void ReadingListModelBeingShutdown(const ReadingListModel* model) override {
    CloseLibrary();
  }

  void PublishReadingList(content::RenderFrameHost& frame,
                          const ReadingListModel* model) {
    reading_list_urls_.clear();
    ++reading_list_revision_;
    const bool ready = model && model->loaded();
    base::ListValue rows;
    if (ready) {
      for (const auto& url : model->GetKeys()) {
        auto entry = model->GetEntryByURL(url);
        if (!entry || !url.SchemeIsHTTPOrHTTPS() || url.has_username() ||
            url.has_password()) {
          continue;
        }
        rows.Append(
            base::DictValue()
                .Set("index", static_cast<int>(reading_list_urls_.size()))
                .Set("title", entry->Title())
                .Set("read", entry->IsRead()));
        reading_list_urls_.push_back(url);
      }
    }
    auto json = base::WriteJson(
        base::DictValue()
            .Set("revision", static_cast<double>(reading_list_revision_))
            .Set("ready", ready)
            .Set("items", std::move(rows)));
    if (!json) {
      return;
    }
    const std::u16string source =
        u"document.documentElement.dataset.magicanReadingList=" +
        base::UTF8ToUTF16(base::GetQuotedJSONString(*json)) +
        u";window.dispatchEvent(new Event('magican-loom-reading-list'));";
    frame.ExecuteJavaScriptInIsolatedWorld(source, {},
                                           ISOLATED_WORLD_ID_CHROME_INTERNAL);
  }

  uint32_t reading_list_revision_ = 0;
  content::WeakDocumentPtr reading_list_document_;
  std::vector<GURL> reading_list_urls_;
  base::ScopedObservation<ReadingListModel, ReadingListModelObserver>
      reading_list_observation_{this};
  const raw_ref<BrowserWindowInterface> browser_;
  base::RepeatingCallback<void(LeftLoomDocumentEvent)> on_event_;
  std::optional<std::pair<bool, std::optional<int>>> document_dock_state_;
  int preferred_width_ = LeftLoomCoordinator::kDefaultWidth;
  int open_width_ =
      LeftLoomCoordinator::kDefaultWidth - 2 * views::Separator::kThickness;
  bool reveal_labels_ = false;
  std::optional<std::tuple<int, bool, SkColor, SkColor>> published_presentation_;
  uint64_t publish_generation_ = 0;
  base::TimeTicks load_started_;
  base::OneShotTimer loading_skeleton_timer_;
  void PublishFinishedTaskTabs();
  void PublishFinishedTaskTabsSoon();
  void OpenFinishedTaskTab(int id);
  void PublishNeedsYouTabs();
  void PublishNeedsYouTabsSoon();
  void OpenNeedsYouTab(int id);
  void OnWheelChanged(magican::wheel::WheelSnapshot) {
    PublishNeedsYouTabsSoon();
  }
  // One observation per Magican-owned tab, so a Wheel change republishes
  // without waiting for a tab strip event.
  std::map<magican::automation::TabKey,
           std::unique_ptr<magican::wheel::WheelStateObservation>>
      wheel_watches_;
  std::string published_finished_tabs_;
  bool finished_tabs_publish_pending_ = false;
  std::string published_needs_you_tabs_;
  // Held while a browser automation host exists, so a lane's pending item
  // changing on its own republishes the list.
  base::CallbackListSubscription pending_item_subscription_;
  bool needs_you_publish_pending_ = false;
  bool show_loading_skeleton_ = false;
  bool show_runs_when_ready_ = false;
  raw_ptr<ShadowFrameView> shadow_frame_ = nullptr;
  ActiveTabObserver active_tab_observer_{*this};
  base::WeakPtrFactory<LeftLoomWebView> weak_factory_{this};
};

LeftLoomWebView::LeftLoomWebView(
    BrowserWindowInterface& browser,
    BrowserView& browser_view,
    base::RepeatingCallback<void(LeftLoomDocumentEvent)> on_event)
    : views::WebView(browser.GetProfile()),
      browser_(browser),
      on_event_(std::move(on_event)) {
  SetBorder(
      views::CreateEmptyBorder(gfx::Insets(views::Separator::kThickness)));
  SetBackground(std::make_unique<CustomCornersBackground>(
      *this, browser_view, CustomCornersBackground::FrameTheme(),
      CustomCornersBackground::ToolbarTheme()));
  shadow_frame_ = AddChildView(ShadowFrameView::CreateForExpandOnHover());
  shadow_frame_->SetProperty(views::kViewIgnoredByLayoutKey, true);
  SetAcceleratorHandling(views::WebContentsAcceleratorHandling::kEnabled);
  if (TabStripModel* tabs = browser_->GetTabStripModel()) {
    tabs->AddObserver(this);
  }
  WatchActiveTab();
}

LeftLoomWebView::~LeftLoomWebView() {
  active_tab_observer_.Watch(nullptr);
  if (TabStripModel* tabs = browser_->GetTabStripModel()) {
    tabs->RemoveObserver(this);
  }
}

void LeftLoomWebView::Layout(PassKey) {
  LayoutSuperclass<views::WebView>(this);
  shadow_frame_->SetBoundsRect(GetLocalBounds());
}

void LeftLoomWebView::BeginLoading() {
  SetDocumentVisible(false);
  if (!load_started_.is_null()) {
    return;
  }
  load_started_ = base::TimeTicks::Now();
  loading_skeleton_timer_.Start(
      FROM_HERE, base::Seconds(3),
      base::BindOnce(&LeftLoomWebView::ShowLoadingSkeleton,
                     weak_factory_.GetWeakPtr()));
  on_event_.Run(LeftLoomDocumentEvent::kLoading);
}

void LeftLoomWebView::ResetDocument() {
  CloseLibrary();
  document_dock_state_.reset();
  published_presentation_.reset();
  StopLoading();
  SetDocumentVisible(false);
  SetWebContents(nullptr);
}

void LeftLoomWebView::StopLoading() {
  show_runs_when_ready_ = false;
  load_started_ = base::TimeTicks();
  loading_skeleton_timer_.Stop();
  if (show_loading_skeleton_) {
    show_loading_skeleton_ = false;
    SchedulePaint();
  }
}

void LeftLoomWebView::ShowLoadingSkeleton() {
  show_loading_skeleton_ = true;
  SchedulePaint();
}

void LeftLoomWebView::OnPaint(gfx::Canvas* canvas) {
  views::WebView::OnPaint(canvas);
  const auto* colors = GetColorProvider();
  if (!show_loading_skeleton_ || !colors) {
    return;
  }
  constexpr int kIconSize = 18;
  constexpr int kStep = 36;
  const int x = (LeftLoomCoordinator::kFoldedWidth - kIconSize) / 2;
  const SkColor color = colors->GetColor(kColorToolbarButtonIconInactive);
  canvas->DrawImageInt(
      gfx::CreateVectorIcon(vector_icons::kHomeIcon, kIconSize, color), x, 14);
  canvas->DrawImageInt(
      gfx::CreateVectorIcon(vector_icons::kFolderOpenIcon, kIconSize, color), x,
      14 + kStep);
  canvas->DrawImageInt(
      gfx::CreateVectorIcon(vector_icons::kSearchIcon, kIconSize, color), x,
      14 + 2 * kStep);
  canvas->DrawImageInt(
      gfx::CreateVectorIcon(vector_icons::kSettingsIcon, kIconSize, color), x,
      14 + 3 * kStep);
}

void LeftLoomWebView::SetDocumentVisible(bool visible) {
  SetFocusBehavior(visible ? FocusBehavior::ALWAYS : FocusBehavior::NEVER);
  if (holder()->GetVisible() == visible) {
    return;
  }
  auto* frame =
      web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
  if (frame && frame->IsRenderFrameLive() &&
      IsLoomDocument(frame->GetLastCommittedURL())) {
    frame->ExecuteJavaScriptInIsolatedWorld(
        visible ? u"document.documentElement?.setAttribute("
                  u"'data-magican-loom-revealed', '')"
                : u"document.documentElement?.removeAttribute("
                  u"'data-magican-loom-revealed')",
        {}, ISOLATED_WORLD_ID_CHROME_INTERNAL);
  }
  holder()->SetVisible(visible);
}

void LeftLoomWebView::RevealDocument() {
  if (!load_started_.is_null()) {
    base::UmaHistogramMediumTimes("Magican.LeftLoom.LoadToReady",
                                  base::TimeTicks::Now() - load_started_);
  }
  const bool show_runs = show_runs_when_ready_;
  StopLoading();
  PublishPresentation();
  SetDocumentVisible(true);
  if (show_runs) {
    ShowRuns();
  }
}

bool LeftLoomWebView::ShowRuns() {
  if (!IsDrawn() || !web_contents()) {
    return false;
  }
  if (!holder()->GetVisible()) {
    show_runs_when_ready_ = !load_started_.is_null();
    return show_runs_when_ready_;
  }
  auto* frame = web_contents()->GetPrimaryMainFrame();
  if (!frame || !frame->IsActive() || !frame->IsRenderFrameLive() ||
      !IsLoomDocument(frame->GetLastCommittedURL())) {
    return false;
  }
  frame->ExecuteJavaScriptInIsolatedWorld(
      u"(()=>{const heading=document.getElementById('loom-running-heading');"
      u"if(!heading)return;heading.scrollIntoView({block:'start'});"
      u"if(document.hasFocus()){heading.tabIndex=-1;"
      u"heading.focus({preventScroll:true});}})()",
      {}, ISOLATED_WORLD_ID_CHROME_INTERNAL);
  return true;
}

void LeftLoomWebView::DidFinishNavigation(content::NavigationHandle* handle) {
  if (!handle->IsInPrimaryMainFrame() || !handle->HasCommitted()) {
    return;
  }
  if (handle->IsErrorPage() || !IsLoomDocument(handle->GetURL())) {
    CloseLibrary();
    document_dock_state_.reset();
    published_presentation_.reset();
    // The next Loom document starts without the attribute, so what was
    // written to this one must be written again.
    published_needs_you_tabs_.clear();
    StopLoading();
    SetDocumentVisible(false);
    on_event_.Run(LeftLoomDocumentEvent::kUnavailable);
    return;
  }
  PublishActiveAppSoon();
  if (!handle->IsSameDocument()) {
    CloseLibrary();
    published_finished_tabs_.clear();
    published_needs_you_tabs_.clear();
    document_dock_state_.reset();
    published_presentation_.reset();
    BeginLoading();
    return;
  }
  std::string_view fragment = handle->GetURL().ref();
  if (fragment.starts_with("library/")) {
    fragment.remove_prefix(sizeof("library/") - 1);
    if (fragment.ends_with("-again")) {
      fragment.remove_suffix(6);
    }
    auto* frame = handle->GetRenderFrameHost();
    if (fragment.size() <= 96 && frame &&
        (handle->HasUserGesture() || frame->HasTransientUserActivation())) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE,
          base::BindOnce(&LeftLoomWebView::RunLibraryAction,
                         weak_factory_.GetWeakPtr(),
                         frame->GetWeakDocumentPtr(), std::string(fragment)));
    }
    return;
  }
  if (fragment.starts_with("finished-tab/")) {
    fragment.remove_prefix(sizeof("finished-tab/") - 1);
    if (fragment.ends_with("-again")) {
      fragment.remove_suffix(6);
    }
    int id = 0;
    if (base::StringToInt(fragment, &id) && id > 0 &&
        (handle->HasUserGesture() ||
         handle->GetRenderFrameHost()->HasTransientUserActivation())) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(&LeftLoomWebView::OpenFinishedTaskTab,
                                    weak_factory_.GetWeakPtr(), id));
    }
    return;
  }
  if (fragment.starts_with("needs-you-tab/")) {
    fragment.remove_prefix(sizeof("needs-you-tab/") - 1);
    if (fragment.ends_with("-again")) {
      fragment.remove_suffix(6);
    }
    int id = 0;
    if (base::StringToInt(fragment, &id) && id > 0 &&
        (handle->HasUserGesture() ||
         handle->GetRenderFrameHost()->HasTransientUserActivation())) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(&LeftLoomWebView::OpenNeedsYouTab,
                                    weak_factory_.GetWeakPtr(), id));
    }
    return;
  }
  // #open/<path> opens in the browser that owns this Loom. A repeat uses
  // #open-again/ so the same path is a new same-document navigation.
  if (fragment.starts_with("open/") || fragment.starts_with("open-again/")) {
    const auto slash = fragment.find('/');
    const std::string path = base::UnescapeURLComponent(
        fragment.substr(slash + 1),
        base::UnescapeRule::NORMAL | base::UnescapeRule::SPACES |
            base::UnescapeRule::PATH_SEPARATORS |
            base::UnescapeRule::URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS);
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&LeftLoomWebView::OpenAppPage,
                                  weak_factory_.GetWeakPtr(),
                                  handle->GetRenderFrameHost()
                                      ->GetWeakDocumentPtr(),
                                  path));
    return;
  }
  if (fragment.ends_with("-again")) {
    fragment.remove_suffix(6);
  }
  std::string_view mode;
  const auto separator = fragment.find('/');
  if (separator != std::string_view::npos) {
    auto motion = fragment.substr(separator + 1);
    fragment = fragment.substr(0, separator);
    if (const auto mode_separator = motion.find('/');
        mode_separator != std::string_view::npos) {
      mode = motion.substr(mode_separator + 1);
      motion = motion.substr(0, mode_separator);
    }
    if (motion == "full") {
      on_event_.Run(LeftLoomDocumentEvent::kFullMotion);
    } else if (motion == "calm") {
      on_event_.Run(LeftLoomDocumentEvent::kCalmMotion);
    } else if (motion == "still") {
      on_event_.Run(LeftLoomDocumentEvent::kStillMotion);
    }
  }
  if (fragment == "ready" || fragment == "unavailable") {
    if (mode == "lite") {
      on_event_.Run(LeftLoomDocumentEvent::kLiteDisplayMode);
    } else if (mode == "power") {
      on_event_.Run(LeftLoomDocumentEvent::kPowerDisplayMode);
    } else if (mode == "work" || (mode.empty() && fragment == "ready")) {
      // Older hosted documents only report ready in Work and Power.
      on_event_.Run(LeftLoomDocumentEvent::kWorkDisplayMode);
    }
  }
  if (fragment == "ready") {
    RevealDocument();
    PublishFinishedTaskTabsSoon();
    PublishNeedsYouTabsSoon();
    on_event_.Run(LeftLoomDocumentEvent::kReady);
  } else if (fragment == "expand") {
    on_event_.Run(LeftLoomDocumentEvent::kExpand);
  } else if (fragment == "fold") {
    on_event_.Run(LeftLoomDocumentEvent::kFold);
  } else if (fragment == "toggle") {
    on_event_.Run(LeftLoomDocumentEvent::kToggle);
  } else if (fragment == "unavailable") {
    StopLoading();
    SetDocumentVisible(false);
    on_event_.Run(LeftLoomDocumentEvent::kUnavailable);
  } else if (fragment == "search") {
    auto* frame = handle->GetRenderFrameHost();
    if (!frame ||
        (!handle->HasUserGesture() && !frame->HasTransientUserActivation())) {
      return;
    }
    // Focus or navigation must run after the committed Loom fragment update.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&LeftLoomWebView::OpenConversationSearch,
                                  weak_factory_.GetWeakPtr(),
                                  frame->GetWeakDocumentPtr()));
  }
}

void LeftLoomWebView::PrimaryMainFrameRenderProcessGone(
    base::TerminationStatus status) {
  document_dock_state_.reset();
  published_presentation_.reset();
  published_needs_you_tabs_.clear();
  StopLoading();
  SetDocumentVisible(false);
  on_event_.Run(LeftLoomDocumentEvent::kUnavailable);
}

void LeftLoomWebView::OnTabStripModelChanged(
    TabStripModel*,
    const TabStripModelChange&,
    const TabStripSelectionChange& selection) {
  PublishFinishedTaskTabsSoon();
  PublishNeedsYouTabsSoon();
  if (!selection.active_tab_changed()) {
    return;
  }
  WatchActiveTab();
  PublishActiveAppSoon();
}

void LeftLoomWebView::OnTabGroupChanged(const TabGroupChange&) {
  PublishFinishedTaskTabsSoon();
  PublishNeedsYouTabsSoon();
}

void LeftLoomWebView::PublishFinishedTaskTabsSoon() {
  if (finished_tabs_publish_pending_) {
    return;
  }
  finished_tabs_publish_pending_ = true;
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&LeftLoomWebView::PublishFinishedTaskTabs,
                                weak_factory_.GetWeakPtr()));
}

void LeftLoomWebView::PublishFinishedTaskTabs() {
  finished_tabs_publish_pending_ = false;
  auto* frame =
      web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
  auto* model = browser_->GetTabStripModel();
  if (!frame || !frame->IsRenderFrameLive() ||
      !IsLoomDocument(frame->GetLastCommittedURL()) || !model) {
    return;
  }
  base::ListValue finished;
  std::set<tab_groups::TabGroupId> seen;
  for (const auto* tab : *model) {
    const auto group = tab->GetGroup();
    if (!tab->IsMagicanOwned() || !tab->IsMagicanTabFinished() || !group ||
        !model->IsGroupCollapsed(*group) ||
        magican::NoAiTab(tab->GetContents()) || !seen.insert(*group).second) {
      continue;
    }
    const auto id = sessions::SessionTabHelper::IdForTab(tab->GetContents());
    finished.Append(
        base::DictValue()
            .Set("id", id.id())
            .Set("title", base::UTF16ToUTF8(tab->GetContents()->GetTitle())));
    if (finished.size() == 20u) {
      break;
    }
  }
  auto json = base::WriteJson(finished);
  if (!json || *json == published_finished_tabs_) {
    return;
  }
  published_finished_tabs_ = std::move(*json);
  frame->ExecuteJavaScriptInIsolatedWorld(
      base::UTF8ToUTF16(
          "document.documentElement.dataset.magicanLoomFinishedTabs = " +
          base::GetQuotedJSONString(published_finished_tabs_) +
          ";window.dispatchEvent(new Event('magican-loom-finished-tabs'));"),
      {}, ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

void LeftLoomWebView::OpenFinishedTaskTab(int id) {
  auto* model = browser_->GetTabStripModel();
  if (!model || !web_contents() ||
      !IsLoomDocument(web_contents()->GetLastCommittedURL())) {
    return;
  }
  for (int i = 0; i < model->count(); ++i) {
    const auto* tab = model->GetTabAtIndex(i);
    if (tab->IsMagicanOwned() && tab->IsMagicanTabFinished() &&
        tab->GetGroup() && !magican::NoAiTab(tab->GetContents()) &&
        sessions::SessionTabHelper::IdForTab(tab->GetContents()).id() == id) {
      model->ActivateTabAt(i);
      return;
    }
  }
}

void LeftLoomWebView::PublishNeedsYouTabsSoon() {
  if (needs_you_publish_pending_) {
    return;
  }
  needs_you_publish_pending_ = true;
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&LeftLoomWebView::PublishNeedsYouTabs,
                                weak_factory_.GetWeakPtr()));
}

// Publishes the Magican-owned tabs whose Wheel is waiting on the person, so
// the Loom shows the same amber needs-you state the tab strip shows. The page
// reads data-magican-loom-needs-you-tabs and opens one with #needs-you-tab/id.
// The attention item this tab's run waits on, only when the run is still open,
// is waiting on the person, and its own status carries a verified link.
std::optional<std::string> PendingItemFor(magican::automation::TabKey key) {
  auto* host = magican::automation::GetBrowserAutomationHost();
  if (!host) {
    return std::nullopt;
  }
  const std::optional<std::string> lane = host->registry().LaneOf(key);
  if (!lane || !host->registry().RunIsOpen(*lane)) {
    return std::nullopt;
  }
  const magican::automation::LaneStatus* status =
      host->registry().observers().GetStatus(*lane);
  return magican::automation::LaneObservers::ShownPendingItem(status);
}

void LeftLoomWebView::PublishNeedsYouTabs() {
  needs_you_publish_pending_ = false;
  auto* frame =
      web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
  auto* model = browser_->GetTabStripModel();
  if (!frame || !frame->IsRenderFrameLive() ||
      !IsLoomDocument(frame->GetLastCommittedURL()) || !model) {
    return;
  }
  if (!pending_item_subscription_) {
    if (auto* host = magican::automation::GetBrowserAutomationHost()) {
      pending_item_subscription_ =
          host->registry().observers().AddPendingItemObserver(
              base::BindRepeating(&LeftLoomWebView::PublishNeedsYouTabsSoon,
                                  weak_factory_.GetWeakPtr()));
    }
  }
  std::set<magican::automation::TabKey> watched;
  for (const auto* tab : *model) {
    if (!tab->IsMagicanOwned()) {
      continue;
    }
    const magican::automation::TabKey key = tab->GetHandle().raw_value();
    watched.insert(key);
    if (!wheel_watches_.contains(key)) {
      wheel_watches_[key] =
          std::make_unique<magican::wheel::WheelStateObservation>(
              key, base::BindRepeating(&LeftLoomWebView::OnWheelChanged,
                                       weak_factory_.GetWeakPtr()));
    }
  }
  std::erase_if(wheel_watches_, [&watched](const auto& entry) {
    return !watched.contains(entry.first);
  });
  base::ListValue waiting;
  for (const auto* tab : *model) {
    if (!tab->IsMagicanOwned() || magican::NoAiTab(tab->GetContents()) ||
        magican::wheel::ReadWheelState(tab->GetHandle().raw_value()).driver !=
            magican::wheel::WheelDriver::kNeedsYou) {
      continue;
    }
    const auto id = sessions::SessionTabHelper::IdForTab(tab->GetContents());
    base::DictValue row;
    row.Set("id", id.id());
    row.Set("title", base::UTF16ToUTF8(tab->GetContents()->GetTitle()));
    if (std::optional<std::string> item =
            PendingItemFor(tab->GetHandle().raw_value())) {
      row.Set("item", std::move(*item));
    }
    waiting.Append(std::move(row));
    if (waiting.size() == 20u) {
      break;
    }
  }
  auto json = base::WriteJson(waiting);
  if (!json || *json == published_needs_you_tabs_) {
    return;
  }
  published_needs_you_tabs_ = std::move(*json);
  frame->ExecuteJavaScriptInIsolatedWorld(
      base::UTF8ToUTF16(
          "document.documentElement.dataset.magicanLoomNeedsYouTabs = " +
          base::GetQuotedJSONString(published_needs_you_tabs_) + ";"),
      {}, ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

void LeftLoomWebView::OpenNeedsYouTab(int id) {
  auto* model = browser_->GetTabStripModel();
  if (!model || !web_contents() ||
      !IsLoomDocument(web_contents()->GetLastCommittedURL())) {
    return;
  }
  for (int i = 0; i < model->count(); ++i) {
    const auto* tab = model->GetTabAtIndex(i);
    if (tab->IsMagicanOwned() && !magican::NoAiTab(tab->GetContents()) &&
        magican::wheel::ReadWheelState(tab->GetHandle().raw_value()).driver ==
            magican::wheel::WheelDriver::kNeedsYou &&
        sessions::SessionTabHelper::IdForTab(tab->GetContents()).id() == id) {
      model->ActivateTabAt(i);
      return;
    }
  }
}

// A loading or title update does not always follow a selection change.
// Read the active tab again. Do not call through the changed tab.
void LeftLoomWebView::OnTabChangedAt(tabs::TabInterface*, TabChangeType) {
  PublishActiveAppSoon();
  PublishNeedsYouTabsSoon();
}

content::WebContents* LeftLoomWebView::OpenURLFromTab(
    content::WebContents* source,
    const content::OpenURLParams& params,
    base::OnceCallback<void(content::NavigationHandle&)>
        navigation_handle_callback) {
  MaybeOpenInBrowser(source, params.url, params.user_gesture);
  return nullptr;
}

content::WebContents* LeftLoomWebView::AddNewContents(
    content::WebContents* source,
    std::unique_ptr<content::WebContents> new_contents,
    const GURL& target_url,
    WindowOpenDisposition disposition,
    const blink::mojom::WindowFeatures& window_features,
    bool user_gesture,
    bool* was_blocked) {
  const bool opened = MaybeOpenInBrowser(source, target_url, user_gesture);
  if (was_blocked) {
    *was_blocked = !opened;
  }
  // Open a new tab ourselves so the rail never shares scripting authority
  // with the opened page.
  return nullptr;
}

LeftLoomWebView::ActiveTabObserver::ActiveTabObserver(LeftLoomWebView& owner)
    : owner_(owner) {}

LeftLoomWebView::ActiveTabObserver::~ActiveTabObserver() = default;

void LeftLoomWebView::ActiveTabObserver::Watch(content::WebContents* contents) {
  Observe(contents);
}

void LeftLoomWebView::ActiveTabObserver::DidFinishNavigation(
    content::NavigationHandle* handle) {
  if (handle->IsInPrimaryMainFrame() && handle->HasCommitted()) {
    owner_->PublishActiveAppSoon();
  }
}

BEGIN_METADATA(LeftLoomWebView)
END_METADATA

class LeftLoomNavigationThrottle : public content::NavigationThrottle {
 public:
  explicit LeftLoomNavigationThrottle(
      content::NavigationThrottleRegistry& registry);
  ~LeftLoomNavigationThrottle() override;

  ThrottleCheckResult WillStartRequest() override;
  ThrottleCheckResult WillRedirectRequest() override;
  ThrottleCheckResult WillCommitWithoutUrlLoader() override;
  const char* GetNameForLogging() override;

 private:
  ThrottleCheckResult Check() {
    content::NavigationHandle& handle = *navigation_handle();
    if (handle.IsInPrimaryMainFrame() && IsLoomDocument(handle.GetURL())) {
      return PROCEED;
    }
    return CANCEL_AND_IGNORE;
  }
};

LeftLoomNavigationThrottle::LeftLoomNavigationThrottle(
    content::NavigationThrottleRegistry& registry)
    : content::NavigationThrottle(registry) {}

LeftLoomNavigationThrottle::~LeftLoomNavigationThrottle() = default;

content::NavigationThrottle::ThrottleCheckResult
LeftLoomNavigationThrottle::WillStartRequest() {
  return Check();
}

content::NavigationThrottle::ThrottleCheckResult
LeftLoomNavigationThrottle::WillRedirectRequest() {
  return Check();
}

content::NavigationThrottle::ThrottleCheckResult
LeftLoomNavigationThrottle::WillCommitWithoutUrlLoader() {
  return Check();
}

const char* LeftLoomNavigationThrottle::GetNameForLogging() {
  return "LeftLoomNavigationThrottle";
}

}  // namespace

std::unique_ptr<views::WebView> CreateLeftLoomWebView(
    BrowserWindowInterface& browser,
    BrowserView& browser_view,
    base::RepeatingCallback<void(LeftLoomDocumentEvent)> on_event) {
  auto view = std::make_unique<LeftLoomWebView>(browser, browser_view,
                                                std::move(on_event));
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  magican::theme::AssociateThemeWindow(*view->GetWebContents(GURL(kLoomUrl)),
                                       browser);
#endif
  return view;
}

bool IsValidLeftLoomRoom(const std::string& session,
                         const std::string& thread) {
  return IsLoomRoomId(session) && IsLoomRoomId(thread);
}

bool FocusLeftLoomRoom(views::WebView& view,
                       const std::string& session,
                       const std::string& thread) {
  auto* contents = view.web_contents();
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || !frame->IsRenderFrameLive() ||
      !IsLoomDocument(frame->GetLastCommittedURL()) || !IsLoomRoomId(session) ||
      !IsLoomRoomId(thread)) {
    return false;
  }
  if (session.empty() && thread.empty()) {
    return true;  // Just the rail, no room to focus.
  }
  static int sequence = 0;
  const auto json = base::WriteJson(base::DictValue()
                                        .Set("session", session)
                                        .Set("thread", thread)
                                        .Set("seq", ++sequence));
  if (!json) {
    return false;
  }
  frame->ExecuteJavaScriptInIsolatedWorld(
      base::UTF8ToUTF16(
          "document.documentElement.dataset.magicanLoomFocusRoom = " +
          base::GetQuotedJSONString(*json) + ";"),
      {}, ISOLATED_WORLD_ID_CHROME_INTERNAL);
  return true;
}

void LoadLeftLoomDocument(views::WebView& view) {
  const GURL url(kLoomUrl);
  // Set the tag before the first navigation so both throttle paths see it.
  auto* contents = view.GetWebContents(url);
  LeftLoomTag::CreateForWebContents(contents);
#if BUILDFLAG(IS_MAC)
  if (auto* loom = views::AsViewClass<LeftLoomWebView>(&view)) {
    loom->RegisterConversationHost(*contents);
  }
#endif
  contents->SetPageBaseBackgroundColor(SK_ColorTRANSPARENT);
  if (auto* loom = views::AsViewClass<LeftLoomWebView>(&view)) {
    loom->BeginLoading();
  }
  view.LoadInitialURL(url, views::WebView::HttpsUpgradePolicy::kNoUpgrade);
}

void ResetLeftLoomDocument(views::WebView& view) {
  if (auto* loom = views::AsViewClass<LeftLoomWebView>(&view)) {
    loom->ResetDocument();
  }
}

bool ShowLeftLoomRuns(views::WebView& view) {
  auto* loom = views::AsViewClass<LeftLoomWebView>(&view);
  return loom && loom->ShowRuns();
}

void SetLeftLoomDocumentDockState(views::WebView& view,
                                 bool docked,
                                 std::optional<int> pin_width_shortfall) {
  if (auto* loom = views::AsViewClass<LeftLoomWebView>(&view)) {
    loom->SetDocumentDockState(docked, pin_width_shortfall);
  }
}

void SetLeftLoomPanelChrome(views::View& view,
                            int preferred_width,
                            bool width_settled,
                            bool reveal_labels,
                            double peek_progress,
                            bool glass) {
  if (auto* loom = views::AsViewClass<LeftLoomWebView>(&view)) {
    loom->UpdatePanelChrome(preferred_width, width_settled, reveal_labels,
                            peek_progress, glass);
  }
}

bool IsLeftLoomSkeletonVisibleForTesting(views::WebView& view) {
  auto* loom = views::AsViewClass<LeftLoomWebView>(&view);
  return loom && loom->show_loading_skeleton_for_testing();
}

void MaybeAddLeftLoomNavigationThrottle(
    content::NavigationThrottleRegistry& registry) {
  if (LeftLoomTag::FromWebContents(
          registry.GetNavigationHandle().GetWebContents())) {
    registry.AddThrottle(
        std::make_unique<LeftLoomNavigationThrottle>(registry));
  }
}

}  // namespace magican
