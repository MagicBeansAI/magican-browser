// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/side_panel/magican/magican_side_panel_coordinator.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/everyday_magic/em_profile_service.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#endif

#include "chrome/browser/ui/views/frame/browser_view.h"

#include <algorithm>
#include <utility>

#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "chrome/browser/magican/bind_ticket/bind_ticket_store.h"
#include "chrome/browser/magican_url.h"
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/startup/workspace_session.h"
#endif
#include "chrome/browser/performance_manager/public/side_panel_loading_policy.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/side_panel/side_panel_entry.h"
#include "chrome/browser/ui/side_panel/side_panel_entry_id.h"
#include "chrome/browser/ui/side_panel/side_panel_registry.h"
#include "chrome/browser/ui/side_panel/side_panel_ui.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/window_feature_controller/window_feature_controller.h"
#include "chrome/browser/ui/views/side_panel/magican/magican_panel_document_path.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/performance_manager/public/graph/page_node.h"
#include "components/performance_manager/public/performance_manager.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/message_port_provider.h"
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_delegate.h"
#include "content/public/browser/web_contents_user_data.h"
#include "third_party/blink/public/common/frame/user_activation_state.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "third_party/blink/public/common/messaging/string_message_codec.h"
#include "third_party/blink/public/mojom/window_features/window_features.mojom.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/views/controls/webview/webview.h"
#include "url/origin.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "base/memory/self_deleting.h"
#include "chrome/browser/magican/browser_ui/browser_ui.h"
#include "chrome/browser/magican/browser_ui/everyday_magic_frames.h"
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/magican/everyday_magic/everyday_magic_enabled.h"
#include "chrome/browser/magican/menus/thread_ask_handler.h"
#include "chrome/browser/magican/purposes/tab_purposes.h"
#include "chrome/browser/magican/thread_binding/binding_capture.h"
#include "chrome/browser/ui/side_panel/side_panel_enums.h"
#include "chrome/browser/ui/views/side_panel/magican/magican_thread_action_state.h"
#include "chrome/common/magican_thread_binding.mojom.h"
#include "content/public/browser/document_service.h"
#include "mojo/public/cpp/bindings/remote.h"
#endif

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#include "chrome/common/webui_url_constants.h"
#endif

namespace {

constexpr char kSidePanelPath[] = "/side-panel";
constexpr char kOfflineUiHost[] = "magican-offline";
constexpr char kEmptyTabFragment[] = "tab=";

bool IsLeftLoomFocusRef(std::string_view ref) {
  return ref == "focus-left-loom" || ref == "focus-left-loom-again";
}

bool IsRightPanelLoom(const GURL& url) {
  return url.path() == "/loom" && url.query() != "left-loom=1";
}
static_assert(magican::kMagicanSidePanelPath ==
              std::string_view(kSidePanelPath));

// AU2.composer.77 host 3: on the platforms with no Composer bar (BrowserView
// builds the bar only on Mac/Linux, browser_view.cc; the composer panel is
// Mac-only, magican_features.cc) the floor cannot own chat —
// MagicanFloorOwnsChat is false there (magican_ui_origin.h) — and this
// Thread ask/capture binding stays compiled out with it. That platform is
// not chat-less, and the panel is not its chat surface: AU1.shell.R5
// retired the Thread panel document on every host, so the side panel is a
// tools surface everywhere. Chat custody there is the full Chat page,
// which keeps its in-page composer when no live bar owns reply
// (ChatPanel.svelte shows the "reply from the bar" hint only while the bar
// owns reply, and renders the page composer otherwise), and panel link
// opens land in a normal tab (OpenInBrowserTab), where old Thread
// addresses forward to it (/thread redirects 308 to /chat,
// routes/thread/+page.ts; the LL27 companion keeps the Tools action as the
// surviving panel action).
bool ThreadBindingEnabled() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  return magican::IsThreadBindingEnabled();
#else
  return false;
#endif
}

bool IsLegacyThreadDocumentPath(std::string_view escaped_path) {
  const std::string decoded =
      base::UnescapeURLComponent(escaped_path, base::UnescapeRule::NORMAL);
  return decoded == chrome::kMagicanLegacyThreadDocumentPath ||
         decoded == "/side-panel/thread/";
}

bool IsPanelSearchRoute(const GURL& url) {
  return url.path() == "/search" || url.path() == "/search/";
}

bool IsPanelChatRoute(std::string_view escaped_path) {
  // Match encoded route names as the packaged router does, while keeping
  // escaped separators inside their original path segment.
  const std::string decoded =
      base::UnescapeURLComponent(escaped_path, base::UnescapeRule::NORMAL);
  std::string_view path = decoded;
  if (path.ends_with('/')) {
    path.remove_suffix(1);
  }
  if (path == "/chat" || path == "/thread") {
    return true;
  }
  if (!path.starts_with("/t/")) {
    return false;
  }
  const std::string_view thread = path.substr(3);
  const size_t separator = thread.find('/');
  return separator != 0 && separator != std::string_view::npos &&
         thread.substr(separator) == "/chat";
}

bool IsBindTicketPath(std::string_view path) {
  return path == kSidePanelPath || path == "/side-panel/";
}

class MagicanSidePanelTag
    : public content::WebContentsUserData<MagicanSidePanelTag> {
 public:
  explicit MagicanSidePanelTag(
      content::WebContents* web_contents,
      base::WeakPtr<MagicanSidePanelCoordinator> coordinator)
      : content::WebContentsUserData<MagicanSidePanelTag>(*web_contents),
        coordinator_(std::move(coordinator)) {}

  ~MagicanSidePanelTag() override = default;

  MagicanSidePanelCoordinator* coordinator() const {
    return coordinator_.get();
  }

  WEB_CONTENTS_USER_DATA_KEY_DECL();

 private:
  base::WeakPtr<MagicanSidePanelCoordinator> coordinator_;
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(MagicanSidePanelTag);

// Subclasses views::WebView so standard WebView delegate behavior
// (accelerators, auto-resize, focus) stays intact while confining link opens
// and popups to normal browser tabs.
class MagicanSidePanelWebView : public views::WebView {
  METADATA_HEADER(MagicanSidePanelWebView, views::WebView)

 public:
  MagicanSidePanelWebView(
      content::BrowserContext* browser_context,
      base::WeakPtr<MagicanSidePanelCoordinator> coordinator)
      : views::WebView(browser_context), coordinator_(std::move(coordinator)) {
    SetAcceleratorHandling(views::WebContentsAcceleratorHandling::kEnabled);
  }

  MagicanSidePanelWebView(const MagicanSidePanelWebView&) = delete;
  MagicanSidePanelWebView& operator=(const MagicanSidePanelWebView&) = delete;
  ~MagicanSidePanelWebView() override = default;

  // views::WebView (WebContentsDelegateViews):
  content::WebContents* OpenURLFromTab(
      content::WebContents* source,
      const content::OpenURLParams& params,
      base::OnceCallback<void(content::NavigationHandle&)>
          navigation_handle_callback) override {
    return coordinator_ ? coordinator_->HandleOpenURLFromTab(source, params)
                        : nullptr;
  }

  bool IsWebContentsCreationOverridden(
      content::RenderFrameHost* opener,
      content::SiteInstance* source_site_instance,
      content::mojom::WindowContainerType window_container_type,
      const GURL& opener_url,
      const std::string& frame_name,
      const GURL& target_url) override {
    return ThreadBindingEnabled();
  }

  content::WebContents* CreateCustomWebContents(
      content::RenderFrameHost* opener,
      content::SiteInstance* source_site_instance,
      bool is_new_browsing_instance,
      const GURL& opener_url,
      const std::string& frame_name,
      const GURL& target_url,
      WindowOpenDisposition disposition,
      const blink::mojom::WindowFeatures& window_features,
      const content::StoragePartitionConfig& partition_config,
      content::SessionStorageNamespaceHandle* session_storage_namespace)
      override {
    // The browser opens an independent tab. Returning no FrameTree here
    // prevents the renderer from getting a script-related popup to the panel.
    if (coordinator_) {
      coordinator_->HandleIsolatedPopup(target_url);
    }
    return nullptr;
  }

  content::WebContents* AddNewContents(
      content::WebContents* source,
      std::unique_ptr<content::WebContents> new_contents,
      const GURL& target_url,
      WindowOpenDisposition disposition,
      const blink::mojom::WindowFeatures& window_features,
      bool user_gesture,
      bool* was_blocked) override {
    return coordinator_
               ? coordinator_->HandleAddNewContents(std::move(new_contents),
                                                    target_url, user_gesture)
               : nullptr;
  }

  void CloseContents(content::WebContents* source) override {
    if (coordinator_) {
      coordinator_->HandleCloseContents();
    }
  }

 private:
  base::WeakPtr<MagicanSidePanelCoordinator> coordinator_;
};

BEGIN_METADATA(MagicanSidePanelWebView)
END_METADATA

class MagicanSidePanelNavigationThrottle : public content::NavigationThrottle {
 public:
  explicit MagicanSidePanelNavigationThrottle(
      content::NavigationThrottleRegistry& registry)
      : content::NavigationThrottle(registry) {}

  MagicanSidePanelNavigationThrottle(
      const MagicanSidePanelNavigationThrottle&) = delete;
  MagicanSidePanelNavigationThrottle& operator=(
      const MagicanSidePanelNavigationThrottle&) = delete;
  ~MagicanSidePanelNavigationThrottle() override = default;

  // content::NavigationThrottle:
  ThrottleCheckResult WillStartRequest() override {
    return Check(/*is_start=*/true);
  }
  ThrottleCheckResult WillRedirectRequest() override {
    return Check(/*is_start=*/false);
  }
  ThrottleCheckResult WillCommitWithoutUrlLoader() override {
    return Check(/*is_start=*/true);
  }
  const char* GetNameForLogging() override {
    return "MagicanSidePanelNavigationThrottle";
  }

 private:
  ThrottleCheckResult Check(bool is_start) {
    content::NavigationHandle& handle = *navigation_handle();
    MagicanSidePanelTag* tag =
        MagicanSidePanelTag::FromWebContents(handle.GetWebContents());
    MagicanSidePanelCoordinator* coordinator =
        tag ? tag->coordinator() : nullptr;
    if (!coordinator || coordinator->AllowNavigation(handle, is_start)) {
      return PROCEED;
    }
    return CANCEL_AND_IGNORE;
  }
};

}  // namespace

DEFINE_USER_DATA(MagicanSidePanelCoordinator);

// static
MagicanSidePanelCoordinator* MagicanSidePanelCoordinator::From(
    BrowserWindowInterface* browser) {
  return browser ? Get(browser->GetUnownedUserDataHost()) : nullptr;
}

// static
bool MagicanSidePanelCoordinator::IsSupported(Profile* profile) {
  return profile && profile->IsRegularProfile() &&
         base::FeatureList::IsEnabled(
             chrome::features::kMagicanNativeAutomation);
}

// static
void MagicanSidePanelCoordinator::MaybeAddNavigationThrottle(
    content::NavigationThrottleRegistry& registry) {
  content::NavigationHandle& handle = registry.GetNavigationHandle();
  auto* contents = handle.GetWebContents();
  if (!MagicanSidePanelTag::FromWebContents(contents)) {
    return;
  }
  if (!handle.IsInPrimaryMainFrame() && !handle.IsInPrerenderedMainFrame()) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    // The Ear confines its children even when a navigation, such as srcdoc,
    // commits without a URL loader. Other panel documents keep the usual
    // main-frame scope.
    if (!magican::browser_ui::IsEverydayMagicEarDocument(*contents)) {
      return;
    }
#else
    return;
#endif
  }
  registry.AddThrottle(
      std::make_unique<MagicanSidePanelNavigationThrottle>(registry));
}

// static
GURL MagicanSidePanelCoordinator::ResolveUiOrigin(std::string_view raw_origin) {
  return chrome::ResolveMagicanUiOrigin(raw_origin);
}

// static
bool MagicanSidePanelCoordinator::IsAllowedNavigationUrl(const GURL& ui_origin,
                                                         const GURL& url) {
  if (!url.is_valid() || url.has_username() || url.has_password()) {
    return false;
  }
  if (!url::Origin::Create(ui_origin).IsSameOriginWith(url)) {
    return false;
  }
  // The packaged panel loads chrome-untrusted://magican-app. Rejecting every
  // non-HTTP(S) URL cancels that navigation, including the panel's own page.
  if (chrome::IsPackagedMagicanUiUrl(ui_origin)) {
    return chrome::IsPackagedMagicanUiUrl(url);
  }
  return url.SchemeIsHTTPOrHTTPS();
}

// static
bool MagicanSidePanelCoordinator::IsAllowedPanelNavigationUrl(
    const GURL& ui_origin,
    const GURL& url,
    bool allow_offline_ui) {
  const std::string_view path = url.path();
  // AU2.composer.77: the side panel is a tools surface on every host, so
  // chat routes never mount in it. IsPanelChatRoute also covers the plain
  // and trailing-slash /thread forms the raw check used to catch. Where the
  // Composer floor owns chat the refused navigation lands there; elsewhere
  // the full Chat page in a normal tab owns it (AllowNavigation and
  // HandleOpenURLFromTab fall refused HTTP(S) URLs to OpenInBrowserTab, and
  // hand a refused packaged chat URL to PackagedChatTabDestination).
  if (IsPanelChatRoute(path) || IsLegacyThreadDocumentPath(path)) {
    return false;
  }
  // The panel search surface retires with the floor; on hosts the floor
  // does not reach, search stays an in-panel tools route.
  if (chrome::MagicanFloorOwnsChat(ui_origin) && IsPanelSearchRoute(url)) {
    return false;
  }
  if (IsAllowedNavigationUrl(ui_origin, url)) {
    return true;
  }
  return allow_offline_ui && url.is_valid() && url.SchemeIs("chrome") &&
         url.host() == kOfflineUiHost;
}

// static
GURL MagicanSidePanelCoordinator::PackagedChatTabDestination(
    const GURL& ui_origin,
    const GURL& refused) {
  // R1 on AU2.composer.77: the unconditional chat-route refusal canceled a
  // formerly admitted packaged bar-off Chat navigation with no destination —
  // the packaged origin is chrome-untrusted, so neither HTTP(S) fallback nor
  // OpenInBrowserTab (HTTP(S)-only) could carry it. With the floor switched
  // off the refused navigation's old outcome was the full Chat page, so the
  // verified packaged chat route hands there, in a normal tab. Where the
  // floor owns chat the refused navigation lands there instead and this
  // handoff stays out of it.
  if (!chrome::IsPackagedMagicanUiUrl(ui_origin) ||
      chrome::MagicanFloorOwnsChat(ui_origin) ||
      !IsAllowedNavigationUrl(ui_origin, refused)) {
    return GURL();
  }
  // Retired thread addresses forward to the Chat page with the query and
  // fragment preserved — the same rewrite the app applies to them
  // (RetiredPackagedThreadDestination, magican_url.cc).
  const std::string decoded =
      base::UnescapeURLComponent(refused.path(), base::UnescapeRule::NORMAL);
  std::string_view thread_path = decoded;
  if (thread_path.ends_with('/')) {
    thread_path.remove_suffix(1);
  }
  if (IsLegacyThreadDocumentPath(refused.path()) ||
      thread_path == "/thread") {
    GURL::Replacements replacements;
    replacements.SetPathStr("/chat");
    return refused.ReplaceComponents(replacements);
  }
  // The chat family is its own full-page route (the panel refusal is about
  // the panel document, not the route), so the verified URL passes through
  // with its query and fragment unchanged. IsPanelChatRoute also covers
  // /thread, handled by the retired-address rewrite above.
  if (!IsPanelChatRoute(refused.path())) {
    return GURL();
  }
  return refused;
}

// static
MagicanSidePanelCoordinator::RetiredPanelSurface
MagicanSidePanelCoordinator::RetiredPanelSurfaceForUrl(
    const GURL& ui_origin,
    const GURL& url) {
  if (!chrome::MagicanFloorOwnsChat(ui_origin) ||
      !IsAllowedNavigationUrl(ui_origin, url)) {
    return RetiredPanelSurface::kNone;
  }
  if (url.path() == "/loom") {
    return RetiredPanelSurface::kLoom;
  }
  if (url.path() == magican::browser_ui::kEverydayMagicEarPath &&
      !url.has_query()) {
    return RetiredPanelSurface::kEar;
  }
  if (url.path() == kSidePanelPath || url.path() == "/side-panel/") {
    return RetiredPanelSurface::kRuns;
  }
  return RetiredPanelSurface::kFullPage;
}

// static
GURL MagicanSidePanelCoordinator::EarSettingsUrlForOrigin(
    const GURL& ui_origin) {
#if BUILDFLAG(IS_MAC)
  return GURL(base::StrCat({chrome::kChromeUIMagicanSettingsURL, "#browser"}));
#else
  if (!IsAllowedNavigationUrl(ui_origin, ui_origin)) {
    return GURL();
  }
  return ui_origin.Resolve("/everyday-magic");
#endif
}

// static
std::optional<GURL> MagicanSidePanelCoordinator::FragmentPushTarget(
    const GURL& ui_origin,
    const GURL& committed,
    std::optional<std::string_view> pending_ref,
    std::string_view fragment) {
  if (!IsAllowedNavigationUrl(ui_origin, committed) ||
      !IsBindTicketPath(committed.path()) ||
      pending_ref.value_or(committed.ref()) == fragment) {
    return std::nullopt;
  }
  GURL::Replacements replacements;
  replacements.SetRefStr(fragment);
  return committed.ReplaceComponents(replacements);
}

// static
std::optional<MagicanSidePanelCoordinator::BindTicketRequest>
MagicanSidePanelCoordinator::ParseBindTicketRequest(const GURL& ui_origin,
                                                    const GURL& committed) {
  constexpr std::string_view kPrefix = "bind=";
  constexpr std::string_view kGeneration = "&gen=";
  constexpr std::string_view kNonce = "&nonce=";
  if (!IsAllowedNavigationUrl(ui_origin, committed) ||
      !IsBindTicketPath(committed.path())) {
    return std::nullopt;
  }
  const std::string_view ref = committed.ref();
  if (!ref.starts_with(kPrefix)) {
    return std::nullopt;
  }
  const std::string_view rest = ref.substr(kPrefix.size());
  const size_t split = rest.find(kGeneration);
  if (split == std::string_view::npos) {
    return std::nullopt;
  }
  const std::string_view tab_digits = rest.substr(0, split);
  const std::string_view after_tab = rest.substr(split + kGeneration.size());
  const size_t nonce_split = after_tab.find(kNonce);
  if (nonce_split == std::string_view::npos) {
    return std::nullopt;
  }
  const std::string_view generation_digits = after_tab.substr(0, nonce_split);
  const std::string_view nonce = after_tab.substr(nonce_split + kNonce.size());
  if (nonce.size() < 8 || nonce.size() > 64 ||
      !std::ranges::all_of(nonce, [](char c) {
        return base::IsAsciiAlphaNumeric(c) || c == '_' || c == '-';
      })) {
    return std::nullopt;
  }
  auto is_decimal = [](std::string_view digits) {
    return !digits.empty() && (digits == "0" || digits.front() != '0') &&
           std::ranges::all_of(digits, base::IsAsciiDigit<char>);
  };
  BindTicketRequest request;
  if (!is_decimal(tab_digits) || !is_decimal(generation_digits) ||
      !base::StringToInt(tab_digits, &request.tab_id) || request.tab_id <= 0 ||
      !base::StringToUint64(generation_digits, &request.generation)) {
    return std::nullopt;
  }
  request.nonce = std::string(nonce);
  return request;
}

// static
std::string MagicanSidePanelCoordinator::WithDocumentGeneration(
    std::string_view tab_fragment,
    uint64_t generation) {
  if (tab_fragment == kEmptyTabFragment) {
    return std::string(tab_fragment);
  }
  return base::StrCat(
      {tab_fragment, "&gen=", base::NumberToString(generation)});
}

uint64_t MagicanSidePanelCoordinator::DocumentGeneration(
    int tab_id,
    int64_t navigation_id) const {
  if (tab_id != generation_tab_ || navigation_id != generation_navigation_) {
    generation_tab_ = tab_id;
    generation_navigation_ = navigation_id;
    ++generation_;
  }
  return generation_;
}

bool MagicanSidePanelCoordinator::PanelHasSubframe() const {
  content::WebContents* const contents = web_contents();
  if (!contents) {
    return false;
  }
  bool has_subframe = false;
  content::RenderFrameHost* const main_frame = contents->GetPrimaryMainFrame();
  main_frame->ForEachRenderFrameHost([&](content::RenderFrameHost* each) {
    if (each != main_frame) {
      has_subframe = true;
    }
  });
  return has_subframe;
}

// static
std::string MagicanSidePanelCoordinator::BindTicketMessage(
    int tab_id,
    std::string_view ticket,
    std::string_view nonce) {
  base::DictValue message;
  message.Set("type", "magican.bindTicket");
  if (!nonce.empty()) {
    message.Set("nonce", nonce);
  }
  if (ticket.empty()) {
    message.Set("tabId", 0);
    message.Set("ticket", base::Value());
  } else {
    message.Set("tabId", tab_id);
    message.Set("ticket", ticket);
  }
  return base::WriteJson(message).value_or(std::string());
}

// static
std::string MagicanSidePanelCoordinator::FormatTabFragment(
    const GURL& ui_origin,
    const GURL& committed_url,
    const GURL& visible_url,
    bool is_off_the_record,
    int tab_id) {
  if (is_off_the_record || tab_id <= 0) {
    return kEmptyTabFragment;
  }
  if (!committed_url.is_valid() || !committed_url.SchemeIsHTTPOrHTTPS()) {
    return kEmptyTabFragment;
  }
  if (url::Origin::Create(ui_origin).IsSameOriginWith(committed_url) ||
      magican::automation::IsMagicianUiUrl(committed_url) ||
      magican::automation::IsMagicianUiUrl(visible_url)) {
    return kEmptyTabFragment;
  }
  return base::StrCat({"tab=", base::NumberToString(tab_id)});
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
struct MagicanSidePanelCoordinator::PendingThreadAction {
  uint64_t generation = 0;
  chrome::mojom::ThreadActionKind kind;
  magican::ThreadActionState state;
  std::unique_ptr<magican::ThreadBindingCapture> capture;
};

struct MagicanSidePanelCoordinator::DeliveredThreadAction {
  chrome::mojom::ThreadActionKind kind;
  content::WeakDocumentPtr panel_document;
  scoped_refptr<RetainedThreadCapture> capture;
  std::optional<tab_groups::TabGroupPurpose> purpose;
  bool purpose_applied = false;
  base::ScopedClosureRunner live_work;
  bool floor = false;
};
#endif

MagicanSidePanelCoordinator::MagicanSidePanelCoordinator(
    BrowserWindowInterface* browser)
    : browser_(browser),
      scoped_unowned_user_data_(browser->GetUnownedUserDataHost(), *this) {
  auto* registry = SidePanelRegistry::From(browser);
  const bool register_entry = ShouldRegisterPanelEntry(UsesFloorChat());
  if (register_entry) {
    registry->Register(std::make_unique<SidePanelEntry>(
        SidePanelEntry::Key(SidePanelEntry::Id::kMagican),
        base::BindRepeating(&MagicanSidePanelCoordinator::CreateMagicanWebView,
                            base::Unretained(this)),
        /*default_content_width_callback=*/base::NullCallback()));
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (ThreadBindingEnabled() && register_entry) {
    entry_observation_.Observe(registry->GetEntryForKey(
        SidePanelEntry::Key(SidePanelEntry::Id::kMagican)));
  }
  // A floor menu Ask reports refusal even when Thread capture is disabled.
  thread_ask_handler_ = std::make_unique<magican::menus::ThreadAskHandler>(
      *browser_,
      base::BindRepeating(
          [](base::WeakPtr<MagicanSidePanelCoordinator> coordinator,
             content::WebContents& source,
             content::RenderFrameHost* selection_frame, bool require_selection,
             const std::string& draft_prompt, bool report_refusal) {
            return coordinator && coordinator->MaybeOpenThreadFromAsk(
                                      source, selection_frame, require_selection,
                                      draft_prompt, report_refusal);
          },
          weak_factory_.GetWeakPtr()));
#endif
  browser_->GetTabStripModel()->AddObserver(this);
}

MagicanSidePanelCoordinator::~MagicanSidePanelCoordinator() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  entry_observation_.Reset();
  thread_ask_handler_.reset();
#endif
  if (TabStripModel* tab_strip_model = browser_->GetTabStripModel()) {
    tab_strip_model->RemoveObserver(this);
  }
  DetachObservedWebContents();
}

bool MagicanSidePanelCoordinator::AllowNavigation(
    content::NavigationHandle& handle,
    bool is_start) {
  if (handle.IsInPrimaryMainFrame() &&
      HandleRetiredPanelSearch(handle.GetWebContents(), handle.GetURL(),
                               handle.IsRendererInitiated() &&
                                   handle.HasUserGesture())) {
    return false;
  }
  const GURL& url = handle.GetURL();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  const bool from_ear =
      magican::browser_ui::IsEverydayMagicEarDocument(*handle.GetWebContents());
  if (from_ear && !handle.IsInPrimaryMainFrame()) {
    const auto* parent = handle.GetParentFrame();
    return parent && !parent->IsErrorDocument() &&
           magican::browser_ui::IsEverydayMagicEarChildNavigation(
               parent->GetLastCommittedURL(), url, browser_->GetProfile());
  }
  if (url.path() == magican::browser_ui::kEverydayMagicEarPath &&
      chrome::IsPackagedMagicanUiUrl(url)) {
    const auto* primary = handle.GetWebContents()->GetPrimaryMainFrame();
    const bool returning_from_login =
        primary && primary->GetLastCommittedURL().path() == "/login" &&
        IsAllowedNavigationUrl(GetUiOrigin(), primary->GetLastCommittedURL());
    const bool loudness_change =
        from_ear && handle.IsSameDocument() && handle.HasUserGesture() &&
        magican::browser_ui::IsEverydayMagicLoudnessRef(url.ref());
    return IsSupported(browser_->GetProfile()) &&
           chrome::IsPackagedMagicanUiUrl(GetUiOrigin()) &&
           magican::everyday_magic::IsEnabled(browser_->GetProfile()) &&
           handle.IsInPrimaryMainFrame() && !url.has_query() &&
           (!url.has_ref() || loudness_change) &&
           (!handle.IsRendererInitiated() || handle.HasUserGesture() ||
            from_ear || returning_from_login);
  }
  if (from_ear && !IsAllowedNavigationUrl(GetUiOrigin(), url) &&
      !handle.HasUserGesture() && handle.IsRendererInitiated()) {
    return false;
  }
#endif
  if (IsAllowedPanelNavigationUrl(
          GetUiOrigin(), url,
          base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3))) {
    return true;
  }
  if ((handle.IsInPrimaryMainFrame() || handle.IsInPrerenderedMainFrame()) &&
      url.SchemeIsHTTPOrHTTPS()) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&MagicanSidePanelCoordinator::OpenInBrowserTab,
                                  weak_factory_.GetWeakPtr(), url,
                                  /*user_gesture=*/true));
  }
  // A refused packaged chat navigation is not HTTP(S), so the fallback above
  // cannot carry it; hand the verified source its full Chat page destination
  // in a normal tab instead of canceling with no destination.
  const GURL chat_tab = PackagedChatTabDestination(GetUiOrigin(), url);
  if (chat_tab.is_valid() &&
      (handle.IsInPrimaryMainFrame() || handle.IsInPrerenderedMainFrame())) {
#if BUILDFLAG(IS_MAC)
    // A posted handoff must remain bound to the window's exact live grant,
    // not merely to a profile which can own several workspace windows.
    const auto authority = magican::startup::LiveWindowScope(*browser_);
    const bool requires_session =
        magican::startup::RequiresWorkspaceWindowSession(*browser_);
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
            [](base::WeakPtr<MagicanSidePanelCoordinator> coordinator,
               std::optional<magican::startup::WindowScopeAuthority> expected,
               bool required, GURL destination) {
              if (!coordinator || coordinator->browser_->IsDeleteScheduled() ||
                  (required && !expected) ||
                  magican::startup::LiveWindowScope(*coordinator->browser_) !=
                      expected ||
                  magican::startup::RequiresWorkspaceWindowSession(
                      *coordinator->browser_) != required) {
                return;
              }
              coordinator->OpenChatTab(destination, /*user_gesture=*/true);
            },
            weak_factory_.GetWeakPtr(), authority, requires_session, chat_tab));
#else
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&MagicanSidePanelCoordinator::OpenChatTab,
                                  weak_factory_.GetWeakPtr(), chat_tab,
                                  /*user_gesture=*/true));
#endif
  }
  return false;
}

void MagicanSidePanelCoordinator::OnTabStripModelChanged(
    TabStripModel* tab_strip_model,
    const TabStripModelChange& change,
    const TabStripSelectionChange& selection) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (ThreadBindingEnabled()) {
    bool ask_source_removed = false;
    if (change.type() == TabStripModelChange::kRemoved) {
      for (const auto& removed : change.GetRemove()->contents) {
        if (pending_ask_capture_) {
          auto* source = pending_ask_capture_->data->SourceIfCurrent();
          ask_source_removed |= !source || source == removed.contents;
        }
        std::erase_if(delivered_thread_actions_, [&removed](const auto& entry) {
          auto* source = entry.second->capture->data->SourceIfCurrent();
          return !source || source == removed.contents;
        });
      }
    }
    if (change.type() == TabStripModelChange::kReplaced) {
      if (pending_ask_capture_) {
        auto* source = pending_ask_capture_->data->SourceIfCurrent();
        ask_source_removed =
            !source || source == change.GetReplace()->old_contents;
      }
      std::erase_if(delivered_thread_actions_, [&change](const auto& entry) {
        auto* source = entry.second->capture->data->SourceIfCurrent();
        return !source || source == change.GetReplace()->old_contents;
      });
    }
    if (ask_source_removed) {
      ClearPendingCapturedAsk();
    }
    if (selection.active_tab_changed()) {
      ++thread_capture_request_;
      // An outstanding floor offer and its Retry belong to the original
      // active tab. The newly active tab has no right to either.
      if (offered_floor_ask_ || retry_ask_timer_.IsRunning()) {
        ClearPendingCapturedAsk();
      }
      CancelOmniboxThreadEdit();
      pending_thread_action_.reset();
    }
    if (selection.active_tab_changed() || ask_source_removed) {
      NotifyThreadBindingChanged();
    }
  }
#endif
  if (selection.active_tab_changed()) {
    UpdateTabFragment();
  }
}

void MagicanSidePanelCoordinator::OnTabChangedAt(tabs::TabInterface* tab,
                                                 TabChangeType change_type) {
  if (!tab || !tab->IsActivated()) {
    return;
  }
  UpdateTabFragment();
}

content::WebContents* MagicanSidePanelCoordinator::HandleOpenURLFromTab(
    content::WebContents* source,
    const content::OpenURLParams& params) {
  if (HandleRetiredPanelSearch(source, params.url, params.user_gesture)) {
    return nullptr;
  }
  if (params.disposition == WindowOpenDisposition::kCurrentTab &&
      IsAllowedPanelNavigationUrl(
          GetUiOrigin(), params.url,
          base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3))) {
    source->GetController().LoadURLWithParams(
        content::NavigationController::LoadURLParams(params));
    return source;
  }
  if (params.url.is_valid() && params.url.SchemeIsHTTPOrHTTPS()) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    if (magican::browser_ui::IsEverydayMagicEarDocument(*source) &&
        !params.user_gesture) {
      return nullptr;
    }
#endif
    OpenInBrowserTab(params.url, params.user_gesture);
    return nullptr;
  }
  // The packaged Chat handoff (see AllowNavigation): a refused packaged chat
  // URL is not HTTP(S), so only the verified destination reaches a tab.
  const GURL chat_tab = PackagedChatTabDestination(GetUiOrigin(), params.url);
  if (chat_tab.is_valid()) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    if (magican::browser_ui::IsEverydayMagicEarDocument(*source) &&
        !params.user_gesture) {
      return nullptr;
    }
#endif
    OpenChatTab(chat_tab, params.user_gesture);
  }
  return nullptr;
}

content::WebContents* MagicanSidePanelCoordinator::HandleAddNewContents(
    std::unique_ptr<content::WebContents> new_contents,
    const GURL& target_url,
    bool user_gesture) {
  NavigateParams params(browser_->GetProfile(), target_url,
                        ui::PAGE_TRANSITION_LINK);
  params.contents_to_insert = std::move(new_contents);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  params.user_gesture = user_gesture;
  ::Navigate(&params);
  return nullptr;
}

void MagicanSidePanelCoordinator::HandleIsolatedPopup(const GURL& target_url) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&MagicanSidePanelCoordinator::OpenInBrowserTab,
                                weak_factory_.GetWeakPtr(), target_url,
                                /*user_gesture=*/false));
}

void MagicanSidePanelCoordinator::HandleCloseContents() {
  SidePanelUI* const side_panel_ui = SidePanelUI::From(browser_);
  if (side_panel_ui && side_panel_ui->IsSidePanelEntryShowing(
                           SidePanelEntry::Key(SidePanelEntry::Id::kMagican))) {
    side_panel_ui->Close();
  }
}

void MagicanSidePanelCoordinator::DidFinishNavigation(
    content::NavigationHandle* navigation_handle) {
  // Same-document commits count too: the panel's own fragment pushes, and
  // the client-side routing that brings the page back to /side-panel after
  // /login, which drops the hash (contract v1 §4.6).
  if (!navigation_handle || !navigation_handle->IsInPrimaryMainFrame()) {
    return;
  }
  // Our own push finishing, committed or cancelled, ends the coalescing;
  // the check then runs on whatever the panel now shows.
  const bool own_push =
      pending_push_id_ &&
      *pending_push_id_ == navigation_handle->GetNavigationId();
  if (own_push) {
    ClearPendingPush();
  }
  if (!navigation_handle->HasCommitted() && !own_push) {
    return;
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (navigation_handle->HasCommitted() &&
      chrome::IsPackagedMagicanUiUrl(navigation_handle->GetURL())) {
    if (auto* service =
            magican::em::EmProfileService::Get(browser_->GetProfile())) {
      if (magican::browser_ui::IsEverydayMagicEarDocument(*web_contents())) {
        click_.reset();
        if (explicit_ear_open_ || (!navigation_handle->IsSameDocument() &&
                                   navigation_handle->IsRendererInitiated() &&
                                   navigation_handle->HasUserGesture())) {
          explicit_ear_open_ = false;
          service->NoteEarOpened();
        }
        const auto& url = navigation_handle->GetURL();
        if (navigation_handle->IsSameDocument() &&
            navigation_handle->HasUserGesture() &&
            magican::browser_ui::IsEverydayMagicLoudnessRef(url.ref())) {
          if (const auto mode = magican::em::ParseLoudness(url.ref().substr(9))) {
            service->SetSelectionLoudness(*mode);
          }
        }
      }
      if (!ear_status_subscription_) {
        ear_status_subscription_ = service->AddListener(base::BindRepeating(
            &MagicanSidePanelCoordinator::PublishPackagedPanelState,
            weak_factory_.GetWeakPtr()));
      }
    }
    PublishPackagedPanelState();
  }
#endif
  // The page asks for a bind ticket by moving to #bind on the user's click
  // (contract v1 §4.6, amendment 7). The answer comes by postMessage, never
  // in a URL; the re-check below then restores the plain #tab=.
  if (navigation_handle->HasCommitted() &&
      navigation_handle->IsSameDocument() &&
      navigation_handle->IsRendererInitiated() &&
      ParseBindTicketRequest(GetUiOrigin(), navigation_handle->GetURL())) {
    HandleBindTicketRequest(navigation_handle);
  }
  // Never navigate from inside DidFinishNavigation: a push that is
  // cancelled by a newer navigation finishes inside that navigation's start
  // (or inside FrameTree shutdown), and loading again there trips
  // NavigationController's re-entrancy CHECK (self-C2-p1panel-x3fix-r2,
  // Critical). The re-check runs as a task, against what the panel shows
  // then.
  // Steer before the fragment restore so a #focus-left-loom request is seen
  // before UpdateTabFragment clears it. Neither task loads from inside this
  // callback.
  // A cancelled own push may finish before a frame is selected; only a
  // committed navigation has a frame to pin the deferred steering task to.
  if (navigation_handle->HasCommitted()) {
    content::RenderFrameHost* committed_frame =
        navigation_handle->GetRenderFrameHost();
    const auto* committed_entry =
        web_contents()->GetController().GetLastCommittedEntry();
    const GURL committed_url = web_contents()->GetLastCommittedURL();
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&MagicanSidePanelCoordinator::SteerRetiredPanelSurface,
                       weak_factory_.GetWeakPtr(),
                       committed_frame ? committed_frame->GetWeakDocumentPtr()
                                       : content::WeakDocumentPtr(),
                       committed_entry ? committed_entry->GetUniqueID() : 0,
                       committed_url, navigation_handle->HasUserGesture()));
  }
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&MagicanSidePanelCoordinator::SteerPanelLoomToLeftRail,
                     weak_factory_.GetWeakPtr()));
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&MagicanSidePanelCoordinator::UpdateTabFragment,
                                weak_factory_.GetWeakPtr()));
}

void MagicanSidePanelCoordinator::WebContentsDestroyed() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  ClearThreadBindings();
#endif
  ClearPendingPush();
  click_.reset();
  Observe(nullptr);
}

std::unique_ptr<views::View>
MagicanSidePanelCoordinator::CreateMagicanWebView(
    SidePanelEntryScope& scope) {
  DetachObservedWebContents();
  GURL initial_url = focus_search_ ? SearchUrl()
                    : focus_loom_ ? LoomUrl()
                                  : BuildSidePanelUrl(CurrentTabFragment());
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (explicit_ear_open_) {
    initial_url = GetUiOrigin().Resolve(magican::browser_ui::kEverydayMagicEarPath);
  }
#endif
  focus_search_ = false;
  focus_loom_ = false;

  auto web_view = std::make_unique<MagicanSidePanelWebView>(
      browser_->GetProfile(), weak_factory_.GetWeakPtr());
  content::WebContents* contents = web_view->GetWebContents(initial_url);
#if BUILDFLAG(IS_MAC)
  magican::theme::AssociateThemeWindow(*contents, *browser_);
  magican::startup::RegisterWorkspaceHostedView(*contents, *browser_);
  magican::composer::RegisterPanelSearchConversationHost(
      *contents, *browser_,
      base::BindRepeating(
          [](base::WeakPtr<MagicanSidePanelCoordinator> coordinator,
             base::WeakPtr<content::WebContents> registered_contents) {
            if (!coordinator || !registered_contents ||
                coordinator->web_contents() != registered_contents.get()) {
              return false;
            }
            auto* panel = SidePanelUI::From(coordinator->browser_);
            return panel && panel->IsSidePanelEntryShowing(
                                SidePanelEntry::Key(SidePanelEntry::Id::kMagican));
          },
          weak_factory_.GetWeakPtr(), contents->GetWeakPtr()));
#endif
  MagicanSidePanelTag::CreateForWebContents(contents,
                                            weak_factory_.GetWeakPtr());
  Observe(contents);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  magican::browser_ui::SetEverydayMagicPanel(*contents, true);
#endif
  web_view->LoadInitialURL(initial_url,
                           views::WebView::HttpsUpgradePolicy::kNoUpgrade);
  MaybeMarkSidePanel(contents);
  return web_view;
}

void MagicanSidePanelCoordinator::MaybeMarkSidePanel(
    content::WebContents* contents) {
  if (side_panel_marked_ || !contents) {
    return;
  }
  base::WeakPtr<performance_manager::PageNode> page =
      performance_manager::PerformanceManager::
          GetPrimaryPageNodeForWebContents(contents);
  if (!page || !page->GetPrimaryMainFrameNode()) {
    return;
  }
  performance_manager::priority::MarkAsSidePanel(contents);
  side_panel_marked_ = true;
}

GURL MagicanSidePanelCoordinator::GetUiOrigin() {
  return chrome::GetMagicanUiOrigin();
}

// static
bool MagicanSidePanelCoordinator::UsesFloorChat() {
  return chrome::MagicanFloorOwnsChat(GetUiOrigin());
}

GURL MagicanSidePanelCoordinator::LoomUrl() const {
  GURL::Replacements replacements;
  replacements.SetPathStr("/loom");
  replacements.ClearQuery();
  replacements.ClearRef();
  return GetUiOrigin().ReplaceComponents(replacements);
}

bool MagicanSidePanelCoordinator::FocusLoom() {
  if (BrowserView* view = BrowserView::GetBrowserViewForBrowser(browser_)) {
    if (!BrowserView::ShouldUseLoomFallback(view->FocusLeftLoom())) {
      focus_loom_ = false;
      return true;
    }
  }
  // On the packaged floor, a missing left-Loom host must not recreate the
  // retired duplicate in the right panel. Open the same validated Loom in a
  // tab instead; leave any existing panel and its unfinished work untouched.
  if (UsesFloorChat()) {
    const GURL loom = LoomUrl();
    if (!IsAllowedNavigationUrl(GetUiOrigin(), loom)) {
      return false;
    }
    return chrome::AddSelectedTabWithURL(browser_, loom,
                                         ui::PAGE_TRANSITION_LINK) != nullptr;
  }
  content::WebContents* contents = web_contents();
  if (contents) {
    const GURL& visible = contents->GetVisibleURL();
    if (visible.is_valid() &&
        (visible.path() != "/loom" ||
         !IsAllowedNavigationUrl(GetUiOrigin(), visible))) {
      return false;
    }
  }
  SidePanelUI* panel = SidePanelUI::From(browser_);
  if (!panel) {
    return false;
  }
  if (BrowserView* view = BrowserView::GetBrowserViewForBrowser(browser_)) {
    if (auto* widget = view->GetWidget()) {
      if (auto* focus = widget->GetFocusManager()) {
        loom_fallback_focus_.SetView(focus->GetFocusedView());
      }
    }
  }
  focus_loom_ = true;
  focus_search_ = false;
  panel->Show(SidePanelEntry::Key(SidePanelEntry::Id::kMagican));
  LoadLoom();
  return true;
}

bool MagicanSidePanelCoordinator::CloseLoom() {
  SidePanelUI* panel = SidePanelUI::From(browser_);
  if (!panel || !panel->IsSidePanelEntryShowing(
                     SidePanelEntry::Key(SidePanelEntry::Id::kMagican))) {
    return false;
  }
  content::WebContents* contents = web_contents();
  if (!contents) {
    return false;
  }
  const GURL& visible = contents->GetVisibleURL();
  if (visible.path() != "/loom" ||
      !IsAllowedNavigationUrl(GetUiOrigin(), visible)) {
    return false;
  }
  panel->Close();
  focus_loom_ = false;
  if (BrowserView* view = BrowserView::GetBrowserViewForBrowser(browser_)) {
    if (auto* widget = view->GetWidget()) {
      widget->Activate();
    }
    views::View* focused = loom_fallback_focus_.view();
    if (focused && focused->IsDrawn()) {
      focused->RequestFocus();
    } else {
      view->SetFocusToLocationBar(/*is_user_initiated=*/false);
    }
  }
  loom_fallback_focus_.SetView(nullptr);
  return true;
}

bool MagicanSidePanelCoordinator::HandleRetiredPanelSearch(
    content::WebContents* source, const GURL& target, bool user_gesture) {
  if (!UsesFloorChat() || !IsPanelSearchRoute(target) ||
      !IsAllowedNavigationUrl(GetUiOrigin(), target)) {
    return false;
  }
  auto* frame = source ? source->GetPrimaryMainFrame() : nullptr;
  if (user_gesture && source == web_contents() && frame && frame->IsActive() &&
      !frame->IsErrorDocument() &&
      IsAllowedNavigationUrl(GetUiOrigin(), frame->GetLastCommittedURL())) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(
            &MagicanSidePanelCoordinator::OpenSearchFromCurrentPanel,
            weak_factory_.GetWeakPtr(), frame->GetWeakDocumentPtr()));
  }
  return true;
}

void MagicanSidePanelCoordinator::OpenSearchFromCurrentPanel(
    content::WeakDocumentPtr document) {
  auto* frame = document.AsRenderFrameHostIfValid();
  auto* panel = SidePanelUI::From(browser_);
  if (!frame || !frame->IsActive() || !web_contents() ||
      frame != web_contents()->GetPrimaryMainFrame() ||
      !panel || !panel->IsSidePanelEntryShowing(
                    SidePanelEntry::Key(SidePanelEntry::Id::kMagican))) {
    return;
  }
  ShowConversationSearch();
}

void MagicanSidePanelCoordinator::ShowConversationSearch() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (auto* view = BrowserView::GetBrowserViewForBrowser(browser_);
      view && view->FocusComposerCommand()) {
    return;
  }
  if (UsesFloorChat()) {
    // Keep Search reachable without opening a right panel when the composer
    // cannot accept focus. This is the same validated UI route the legacy
    // panel used; it carries no search text or page data in the URL.
    const GURL search = SearchUrl();
    if (IsAllowedNavigationUrl(GetUiOrigin(), search) &&
        chrome::AddSelectedTabWithURL(browser_, search,
                                      ui::PAGE_TRANSITION_LINK)) {
      return;
    }
    if (auto* toasts = ToastController::From(browser_)) {
      toasts->MaybeShowToast(
          ToastParams(ToastId::kMagicanCommandSearchUnavailable));
    }
    return;
  }
#endif
  focus_search_ = true;
  focus_loom_ = false;
  if (SidePanelUI* panel = SidePanelUI::From(browser_)) {
    panel->Show(SidePanelEntry::Key(SidePanelEntry::Id::kMagican));
  }
  LoadSearch();
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
void MagicanSidePanelCoordinator::PublishPackagedPanelState() {
  auto* contents = web_contents();
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  auto* profile = browser_->GetProfile();
  if (!frame || !frame->IsActive() || frame->IsErrorDocument() ||
      !chrome::IsPackagedMagicanUiUrl(frame->GetLastCommittedURL())) {
    return;
  }
  const auto path = frame->GetLastCommittedURL().path();
  const bool ear = magican::browser_ui::IsEverydayMagicEarDocument(*contents);
  if (!ear && path != "/loom" && path != kSidePanelPath &&
      path != "/side-panel/") {
    return;
  }
  auto* service = magican::em::EmProfileService::Get(profile);
  const bool enabled = service && magican::everyday_magic::IsEnabled(profile);
  const std::string count =
      base::NumberToString(enabled ? service->EarUnread() : 0);
  // Use the same policy as the panel navigation throttle. Chat routes
  // remain available to the legacy panel when the floor is switched off.
  std::string attributes =
      "root.dataset.floorOwnsChat = '" +
      std::string(UsesFloorChat() ? "true" : "false") +
      "'; root.dataset.emEarAvailable = '" +
      std::string(enabled ? "true" : "false") +
      "'; root.dataset.emEarUnread = '" + count + "';";
  if (ear && service) {
    attributes +=
        "root.dataset.emSelectionLoudness = '" +
        std::string(magican::em::LoudnessName(service->selection_loudness())) +
        "'; root.dataset.emCaptureStatus = '" +
        std::string(service->CaptureStatus()) + "';";
  }
  frame->ExecuteJavaScriptInIsolatedWorld(
      base::UTF8ToUTF16(
          "(() => { const publish = () => {"
          "const root = document.documentElement;" +
          attributes +
          "}; if (document.documentElement) publish(); else "
          "document.addEventListener('DOMContentLoaded', publish, {once:true});"
          "})();"),
      {}, ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

bool MagicanSidePanelCoordinator::ShowEverydayMagicEar() {
  if (!IsSupported(browser_->GetProfile()) ||
      !chrome::IsPackagedMagicanUiUrl(GetUiOrigin()) ||
      !magican::everyday_magic::IsEnabled(browser_->GetProfile())) {
    return false;
  }
  if (UsesFloorChat()) {
    // On the packaged floor, Ear lives in the floating Ear notifier. Never
    // allocate right-panel width for it; when Ear is idle or the overlay is
    // unavailable, open the full-page Ear fallback in a tab instead.
    if (auto* view = BrowserView::GetBrowserViewForBrowser(browser_);
        view && view->OpenEarNotifier()) {
      return true;
    }
    const GURL settings = EarSettingsUrlForOrigin(GetUiOrigin());
    return settings.is_valid() &&
           chrome::AddSelectedTabWithURL(browser_, settings,
                                         ui::PAGE_TRANSITION_LINK);
  }
  SidePanelUI* panel = SidePanelUI::From(browser_);
  if (!panel) {
    return false;
  }
  explicit_ear_open_ = true;
  focus_loom_ = false;
  focus_search_ = false;
  auto* existing = web_contents();
  panel->Show(SidePanelEntry::Key(SidePanelEntry::Id::kMagican));
  // A newly created view already loads the Ear as its initial document.
  if (!existing || existing != web_contents()) {
    return web_contents() != nullptr;
  }
  if (magican::browser_ui::IsEverydayMagicEarDocument(*existing)) {
    explicit_ear_open_ = false;
    if (auto* service =
            magican::em::EmProfileService::Get(browser_->GetProfile())) {
      service->NoteEarOpened();
    }
    return true;
  }
  content::NavigationController::LoadURLParams params(
      GetUiOrigin().Resolve(magican::browser_ui::kEverydayMagicEarPath));
  params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  existing->GetController().LoadURLWithParams(params);
  return true;
}
#endif

GURL MagicanSidePanelCoordinator::SearchUrl() const {
  GURL::Replacements replacements;
  replacements.SetPathStr("/search");
  replacements.ClearQuery();
  replacements.ClearRef();
  return GetUiOrigin().ReplaceComponents(replacements);
}

void MagicanSidePanelCoordinator::LoadSearch() {
  if (!focus_search_) {
    return;
  }
  content::WebContents* contents = web_contents();
  if (!contents) {
    return;
  }
  const GURL search = SearchUrl();
  focus_search_ = false;
  if (!IsAllowedNavigationUrl(GetUiOrigin(), search)) {
    return;
  }
  const GURL& committed = contents->GetLastCommittedURL();
  if (committed.path() == "/search" &&
      IsAllowedNavigationUrl(GetUiOrigin(), committed)) {
    return;
  }
  content::NavigationController::LoadURLParams params(search);
  params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  params.force_no_https_upgrade = true;
  contents->GetController().LoadURLWithParams(params);
}

bool MagicanSidePanelCoordinator::ShouldSteerRetiredPanelSurface(
    RetiredPanelSurface surface,
    bool has_pending_action) {
  return (surface == RetiredPanelSurface::kEar ||
          surface == RetiredPanelSurface::kRuns ||
          surface == RetiredPanelSurface::kFullPage) &&
         !has_pending_action;
}

// static
bool MagicanSidePanelCoordinator::IsCurrentPanelCommit(bool same_document,
                                                       bool same_entry,
                                                       bool same_url) {
  return same_document && same_entry && same_url;
}

void MagicanSidePanelCoordinator::SteerRetiredPanelSurface(
    content::WeakDocumentPtr document,
    int entry_unique_id,
    const GURL& committed_url,
    bool user_initiated) {
  content::WebContents* contents = web_contents();
  if (!UsesFloorChat() || !contents) {
    return;
  }
  const auto* frame = contents->GetPrimaryMainFrame();
  const auto* entry = contents->GetController().GetLastCommittedEntry();
  if (!IsCurrentPanelCommit(
          frame && document.AsRenderFrameHostIfValid() == frame,
          entry && entry->GetUniqueID() == entry_unique_id,
          contents->GetLastCommittedURL() == committed_url)) {
    return;
  }
  const RetiredPanelSurface surface =
      RetiredPanelSurfaceForUrl(GetUiOrigin(), committed_url);
  const bool has_pending_action =
      pending_ask_capture_ || pending_thread_action_ || omnibox_thread_draft_;
  if (!ShouldSteerRetiredPanelSurface(surface, has_pending_action)) {
    return;
  }
  SidePanelUI* panel = SidePanelUI::From(browser_);
  if (!panel || !panel->IsSidePanelEntryShowing(
                    SidePanelEntry::Key(SidePanelEntry::Id::kMagican))) {
    return;
  }
  explicit_ear_open_ = false;
  // A restored or programmatically opened floor panel gives its width back
  // without popping a notifier or tab at startup; the toolbar pills stay
  // available.
  if (!user_initiated) {
    panel->Close();
    return;
  }
  if (surface == RetiredPanelSurface::kEar) {
    // As with Runs, do not discard the old view unless its replacement opens.
    if (ShowEverydayMagicEar()) panel->Close();
    return;
  }
  if (surface == RetiredPanelSurface::kFullPage) {
    if (IsAllowedNavigationUrl(GetUiOrigin(), committed_url) &&
        chrome::AddSelectedTabWithURL(browser_, committed_url,
                                      ui::PAGE_TRANSITION_LINK)) {
      panel->Close();
    }
    return;
  }
  // Keep the existing Runs view until its replacement is actually open.
  // Otherwise an unavailable overlay and a failed tab open lose the view.
  if (auto* view = BrowserView::GetBrowserViewForBrowser(browser_);
      view && view->OpenRunsNotifier()) {
    panel->Close();
    return;
  }
  const GURL live_work = GetUiOrigin().Resolve("/live-work");
  if (IsAllowedNavigationUrl(GetUiOrigin(), live_work) &&
      chrome::AddSelectedTabWithURL(browser_, live_work,
                                    ui::PAGE_TRANSITION_LINK)) {
    panel->Close();
  }
}

void MagicanSidePanelCoordinator::SteerPanelLoomToLeftRail() {
  content::WebContents* contents = web_contents();
  if (!contents) {
    return;
  }
  const GURL& url = contents->GetLastCommittedURL();
  if (!IsAllowedNavigationUrl(GetUiOrigin(), url)) {
    return;
  }
  const bool panel_loom = IsRightPanelLoom(url);
  const bool focus_request = IsLeftLoomFocusRef(url.ref());
  if (!panel_loom && !focus_request) {
    return;
  }
  BrowserView* view = BrowserView::GetBrowserViewForBrowser(browser_);
  const bool fallback =
      !view || BrowserView::ShouldUseLoomFallback(view->FocusLeftLoom());
  if (!fallback) {
    if (!panel_loom) {
      return;
    }
    if (UsesFloorChat()) {
      // Do not retire the duplicate while it still owns an in-flight action.
      // The Left Loom is already focused; the old panel can close after that
      // action has been delivered or cancelled.
      if (pending_ask_capture_ || pending_thread_action_ ||
          omnibox_thread_draft_) {
        return;
      }
      if (auto* panel = SidePanelUI::From(browser_)) {
        panel->Close();
      }
      return;
    }
    const GURL panel = BuildSidePanelUrl(CurrentTabFragment());
    if (!IsAllowedNavigationUrl(GetUiOrigin(), panel) || panel == url) {
      return;
    }
    content::NavigationController::LoadURLParams params(panel);
    params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
    params.should_replace_current_entry = true;
    params.force_no_https_upgrade = true;
    contents->GetController().LoadURLWithParams(params);
    return;
  }
  if (!focus_request || panel_loom) {
    return;
  }
  GURL::Replacements replacements;
  replacements.SetPathStr("/loom");
  replacements.ClearRef();
  const GURL loom = url.ReplaceComponents(replacements);
  if (!IsAllowedNavigationUrl(GetUiOrigin(), loom) || loom == url) {
    return;
  }
  content::NavigationController::LoadURLParams params(loom);
  params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  params.should_replace_current_entry = true;
  params.force_no_https_upgrade = true;
  contents->GetController().LoadURLWithParams(params);
}

void MagicanSidePanelCoordinator::LoadLoom() {
  if (!focus_loom_) {
    return;
  }
  content::WebContents* contents = web_contents();
  if (!contents) {
    return;
  }
  const GURL loom = LoomUrl();
  const GURL& committed = contents->GetLastCommittedURL();
  const GURL& visible = contents->GetVisibleURL();
  focus_loom_ = false;
  if ((committed.path() == "/loom" &&
       IsAllowedNavigationUrl(GetUiOrigin(), committed)) ||
      (visible.path() == "/loom" &&
       IsAllowedNavigationUrl(GetUiOrigin(), visible))) {
    return;
  }
  content::NavigationController::LoadURLParams params(loom);
  params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  params.force_no_https_upgrade = true;
  contents->GetController().LoadURLWithParams(params);
}

GURL MagicanSidePanelCoordinator::CommittedPanelUrlForTesting() const {
  content::WebContents* contents = web_contents();
  return contents ? contents->GetLastCommittedURL() : GURL();
}

GURL MagicanSidePanelCoordinator::BuildSidePanelUrl(
    std::string_view fragment) const {
  GURL::Replacements replacements;
  replacements.SetPathStr(magican::MagicanPanelDocumentPath());
  replacements.SetRefStr(fragment);
  return GetUiOrigin().ReplaceComponents(replacements);
}

std::string MagicanSidePanelCoordinator::CurrentTabFragment() const {
  TabStripModel* const tab_strip_model = browser_->GetTabStripModel();
  content::WebContents* const active_contents =
      tab_strip_model ? tab_strip_model->GetActiveWebContents() : nullptr;
  if (!active_contents) {
    return kEmptyTabFragment;
  }
  Profile* const profile =
      Profile::FromBrowserContext(active_contents->GetBrowserContext());
  const bool is_off_the_record = !profile || profile->IsOffTheRecord();
  const int tab_id =
      sessions::SessionTabHelper::IdForTab(active_contents).id();
  return WithDocumentGeneration(
      FormatTabFragment(GetUiOrigin(), active_contents->GetLastCommittedURL(),
                        active_contents->GetVisibleURL(), is_off_the_record,
                        tab_id),
      DocumentGeneration(
          tab_id, active_contents->GetPrimaryMainFrame()->GetNavigationId()));
}

std::optional<MagicanSidePanelCoordinator::ClickSnapshot>
MagicanSidePanelCoordinator::SnapshotActiveTab(Profile** profile) const {
  TabStripModel* const tab_strip_model = browser_->GetTabStripModel();
  content::WebContents* const active_contents =
      tab_strip_model ? tab_strip_model->GetActiveWebContents() : nullptr;
  if (!active_contents) {
    return std::nullopt;
  }
  Profile* const tab_profile =
      Profile::FromBrowserContext(active_contents->GetBrowserContext());
  if (!tab_profile || tab_profile->IsOffTheRecord()) {
    return std::nullopt;
  }
  const int tab_id = sessions::SessionTabHelper::IdForTab(active_contents).id();
  // Only an eligible tab: the same rule as the fragment.
  if (FormatTabFragment(GetUiOrigin(), active_contents->GetLastCommittedURL(),
                        active_contents->GetVisibleURL(),
                        /*is_off_the_record=*/false,
                        tab_id) == kEmptyTabFragment) {
    return std::nullopt;
  }
  content::RenderFrameHost* const main_frame =
      active_contents->GetPrimaryMainFrame();
  if (profile) {
    *profile = tab_profile;
  }
  return ClickSnapshot{
      base::TimeTicks::Now(), tab_id,
      DocumentGeneration(tab_id, main_frame->GetNavigationId()),
      magican::BindTicketDocument{
          main_frame->GetNavigationId(),
          main_frame->GetLastCommittedOrigin().Serialize()}};
}

void MagicanSidePanelCoordinator::DidGetUserInteraction(
    const blink::WebInputEvent& event) {
  // The user's own activating input only, as SD7 counts it: not a scroll
  // start, not input a debugger injected.
  if (event.GetType() == blink::WebInputEvent::Type::kGestureScrollBegin ||
      (event.GetModifiers() & blink::WebInputEvent::kFromDebugger)) {
    return;
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (web_contents() &&
      magican::browser_ui::IsEverydayMagicEarDocument(*web_contents())) {
    click_.reset();
    return;
  }
#endif
  // Input with a subframe present never arms: the activation must be the
  // panel document's own (re-check, Important).
  if (PanelHasSubframe()) {
    click_.reset();
    return;
  }
  std::optional<ClickSnapshot> now = SnapshotActiveTab(/*profile=*/nullptr);
  if (click_ && now && now->tab_id == click_->tab_id &&
      now->generation == click_->generation) {
    // The same document: the approval stays, with a fresh time.
    click_->time = now->time;
    return;
  }
  if (click_ &&
      base::TimeTicks::Now() - click_->time <= blink::kActivationLifespan) {
    // A live approval is never replaced (C1, 2 Dec 01:50): an input that
    // sees another tab or document cancels it and arms nothing.
    click_.reset();
    return;
  }
  click_ = std::move(now);
}

void MagicanSidePanelCoordinator::RenderFrameCreated(
    content::RenderFrameHost* render_frame_host) {
  if (render_frame_host &&
      render_frame_host == render_frame_host->GetOutermostMainFrame()) {
    MaybeMarkSidePanel(
        content::WebContents::FromRenderFrameHost(render_frame_host));
  }
  // A change in the panel's frame tree cancels the armed approval (re-check,
  // Important): a child that took input and then went away must not leave
  // it behind.
  if (render_frame_host && render_frame_host->GetParentOrOuterDocument()) {
    click_.reset();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    if (ThreadBindingEnabled()) {
      // A same-origin child could access the parent's JS API. Revoke this
      // snapshot for the panel before a new child can use it.
      ClearThreadBindings();
    }
#endif
  }
}

void MagicanSidePanelCoordinator::RenderFrameDeleted(
    content::RenderFrameHost* render_frame_host) {
  if (render_frame_host && render_frame_host->GetParentOrOuterDocument()) {
    click_.reset();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    if (ThreadBindingEnabled()) {
      // Re-evaluate after the child is out of the primary frame tree.
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE,
          base::BindOnce(
              &MagicanSidePanelCoordinator::NotifyThreadBindingChanged,
              weak_factory_.GetWeakPtr()));
    }
#endif
  }
}

void MagicanSidePanelCoordinator::HandleBindTicketRequest(
    content::NavigationHandle* navigation_handle) {
  // One click, one request: the snapshot is taken whatever happens.
  const std::optional<ClickSnapshot> click =
      std::exchange(click_, std::nullopt);
  content::RenderFrameHost* const frame =
      navigation_handle->GetRenderFrameHost();
  if (!frame) {
    return;
  }
  const url::Origin ui_origin = url::Origin::Create(GetUiOrigin());
  // Parsed first so even a denial echoes the request's nonce.
  const std::optional<BindTicketRequest> requested =
      ParseBindTicketRequest(GetUiOrigin(), navigation_handle->GetURL());
  // The activation must be the panel document's own (Important 1): with no
  // subframe in the panel, no other frame can have lent it. The request
  // must also be initiated by the UI origin (self r2 M1).
  bool only_frame = true;
  frame->ForEachRenderFrameHost([&](content::RenderFrameHost* each) {
    if (each != frame) {
      only_frame = false;
    }
  });
  const std::optional<url::Origin>& initiator =
      navigation_handle->GetInitiatorOrigin();
  std::string ticket;
  int tab_id = 0;
  // The packaged floor owns page attachment. A stale side-panel request
  // still receives the denial for its nonce, without minting a Bind ticket.
  const bool admitted_path = !UsesFloorChat();
  if (admitted_path && click && only_frame && initiator &&
      initiator->IsSameOriginWith(ui_origin) &&
      base::TimeTicks::Now() - click->time <= blink::kActivationLifespan &&
      frame->ConsumeTransientUserActivation()) {
    // The tab and document the user saw at the click, and only if the tab
    // still shows them now (Critical 1).
    Profile* profile = nullptr;
    const std::optional<ClickSnapshot> now = SnapshotActiveTab(&profile);
    // The page names the tab and document generation it displayed. All
    // three must agree: the request, the armed approval and what the tab
    // shows now (self r2 M1; re-check, Critical).
    if (now && profile && requested && requested->tab_id == click->tab_id &&
        requested->generation == click->generation &&
        now->tab_id == click->tab_id && now->generation == click->generation &&
        now->document == click->document) {
      ticket = magican::GetBindTicketStore().Mint(
          click->tab_id, profile, click->document, base::TimeTicks::Now());
      tab_id = ticket.empty() ? 0 : click->tab_id;
    }
  }
  // Delivered to the panel's own document only, never in a URL, history or
  // a navigation trace (Critical 2; C1, 2 Dec 00:40). A null ticket tells
  // the page no bind was approved.
  content::MessagePortProvider::PostMessageToFrame(
      frame->GetPage(), &ui_origin, &ui_origin,
      blink::WebMessagePayload(base::UTF8ToUTF16(BindTicketMessage(
          tab_id, ticket, requested ? requested->nonce : std::string()))));
}

void MagicanSidePanelCoordinator::UpdateTabFragment() {
  content::WebContents* const contents = web_contents();
  if (!contents) {
    return;
  }
  // Compares with the committed ref, or with our own push still in flight
  // (FragmentPushTarget). Each push finishing re-runs this, so the fragment
  // converges on the active tab even when tab switches outrun the panel's
  // renderer.
  // While a push is in flight, compare with it instead: unchanged tab
  // notifications (a title update) must not restart a load that is still
  // recovering the panel (swap-X3-p1panel-fixes I2).
  std::optional<std::string_view> pending_ref;
  if (pending_push_id_) {
    pending_ref = pending_push_ref_;
  }
  const std::optional<GURL> next_url =
      FragmentPushTarget(GetUiOrigin(), contents->GetLastCommittedURL(),
                         pending_ref, CurrentTabFragment());
  if (!next_url) {
    return;
  }

  content::NavigationController::LoadURLParams params(*next_url);
  params.referrer = content::Referrer();
  params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  params.should_replace_current_entry = true;
  params.force_no_https_upgrade = true;
  base::WeakPtr<content::NavigationHandle> handle =
      contents->GetController().LoadURLWithParams(params);
  // A null handle means nothing started, so an earlier push still in
  // flight keeps its marker.
  if (handle) {
    pending_push_id_ = handle->GetNavigationId();
    pending_push_ref_ = std::string(next_url->ref());
  }
}

void MagicanSidePanelCoordinator::ClearPendingPush() {
  pending_push_id_.reset();
  pending_push_ref_.clear();
}

void MagicanSidePanelCoordinator::OpenInBrowserTab(const GURL& url,
                                                   bool user_gesture) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
    return;
  }
  NavigateParams params(browser_->GetProfile(), url, ui::PAGE_TRANSITION_LINK);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  params.user_gesture = user_gesture;
  ::Navigate(&params);
}

void MagicanSidePanelCoordinator::OpenChatTab(const GURL& url,
                                              bool user_gesture) {
  if (!chrome::IsPackagedMagicanUiUrl(url) || browser_->IsDeleteScheduled() ||
      browser_->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !WindowFeatureController::From(browser_)->CanSupportWindowFeature(
          WindowFeatureController::WindowFeature::kFeatureTabStrip)) {
    return;
  }
  // The initiating window, not a profile-wide fallback, owns the workspace.
  NavigateParams params(browser_, url, ui::PAGE_TRANSITION_LINK);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  params.user_gesture = user_gesture;
  ::Navigate(&params);
}

void MagicanSidePanelCoordinator::DetachObservedWebContents() {
  side_panel_marked_ = false;
  if (content::WebContents* contents = web_contents()) {
    contents->RemoveUserData(MagicanSidePanelTag::UserDataKey());
#if BUILDFLAG(IS_MAC)
    magican::startup::UnregisterWorkspaceHostedView(*contents);
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    magican::browser_ui::SetEverydayMagicPanel(*contents, false);
#endif
    Observe(nullptr);
  }
  ClearPendingPush();
  click_.reset();
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)

// static
void MagicanSidePanelCoordinator::BindThreadBinding(
    content::RenderFrameHost*,
    mojo::PendingReceiver<chrome::mojom::MagicanThreadBinding>) {
  // The native Thread document host is retired; no frame binds it.
}

void MagicanSidePanelCoordinator::BeginOmniboxThreadAction(
    content::WebContents*,
    chrome::mojom::ThreadActionKind) {
  CancelOmniboxThreadEdit();
}

void MagicanSidePanelCoordinator::CancelOmniboxThreadEdit() {
  omnibox_thread_draft_.reset();
}

bool MagicanSidePanelCoordinator::SubmitOmniboxThreadAction(std::string) {
  omnibox_thread_draft_.reset();
  return false;
}

chrome::mojom::ThreadActionPtr MagicanSidePanelCoordinator::ClaimAskPurpose(
    content::RenderFrameHost& panel_frame,
    bool floor) {
  if (!pending_ask_capture_ || !pending_ask_capture_->data->SourceIfCurrent()) {
    return nullptr;
  }
  // ClaimFloorAsk already requires the active tab and no pending navigation.
  // Thread may claim the same capture after that tab goes into the background.
  auto capture = std::move(pending_ask_capture_);
  const uint64_t generation = ++thread_action_;
  auto binding = capture->data->snapshot()->Clone();
  binding->purpose.reset();
  RememberDeliveredThreadAction(panel_frame, generation,
                                chrome::mojom::ThreadActionKind::kThread,
                                std::move(capture), floor);
  if (!floor) {
    ClearPendingCapturedAsk();
    NotifyThreadBindingChanged();
  }
  return chrome::mojom::ThreadAction::New(
      base::NumberToString(generation),
      chrome::mojom::ThreadActionKind::kThread, std::string(),
      std::move(binding));
}

bool MagicanSidePanelCoordinator::MatchesFloorAskSource() const {
  auto* source =
      pending_ask_capture_ ? pending_ask_capture_->data->SourceIfCurrent()
                           : nullptr;
  return source && browser_->IsActive() && pending_ask_authority_ &&
         pending_ask_authority_.Run() &&
         magican::CanCaptureThreadBinding(*source) &&
         !source->GetController().GetPendingEntry() &&
         source == browser_->GetTabStripModel()->GetActiveWebContents();
}

chrome::mojom::ThreadActionPtr MagicanSidePanelCoordinator::ClaimFloorAsk(
    content::RenderFrameHost& frame,
    uint64_t capture_request) {
  if (offered_floor_ask_ != capture_request ||
      pending_ask_request_ != capture_request || !MatchesFloorAskSource()) {
    return nullptr;
  }
  return ClaimAskPurpose(frame, true);
}

chrome::mojom::ThreadBindingSnapshotPtr MagicanSidePanelCoordinator::ReadFloorAsk(
    content::RenderFrameHost& frame,
    const std::string& generation) {
  uint64_t action = 0;
  if (!base::StringToUint64(generation, &action)) {
    return nullptr;
  }
  auto found = delivered_thread_actions_.find(action);
  if (found == delivered_thread_actions_.end() || !found->second->floor ||
      found->second->panel_document.AsRenderFrameHostIfValid() != &frame) {
    return nullptr;
  }
  auto& capture = *found->second->capture->data;
  auto* source = capture.SourceIfCurrent();
  if (!source || source != browser_->GetTabStripModel()->GetActiveWebContents()) {
    return nullptr;
  }
  auto snapshot = capture.snapshot()->Clone();
  snapshot->purpose.reset();
  return snapshot;
}

void MagicanSidePanelCoordinator::ReportFloorAskPurpose(
    content::RenderFrameHost& frame,
    const std::string& generation,
    const std::string& purpose_id,
    const std::string& principal,
    const std::string& workspace,
    bool live) {
  ApplyThreadPurpose(frame, generation, purpose_id, principal, workspace, live);
}

void MagicanSidePanelCoordinator::RememberDeliveredThreadAction(
    content::RenderFrameHost& panel_frame,
    uint64_t generation,
    chrome::mojom::ThreadActionKind kind,
    scoped_refptr<RetainedThreadCapture> capture,
    bool floor) {
  auto delivered = std::make_unique<DeliveredThreadAction>();
  delivered->kind = kind;
  delivered->floor = floor;
  delivered->panel_document = panel_frame.GetWeakDocumentPtr();
  capture->data->SetInvalidatedCallback(base::BindRepeating(
      [](base::WeakPtr<MagicanSidePanelCoordinator> coordinator,
         uint64_t action_generation) {
        if (coordinator) {
          base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
              FROM_HERE,
              base::BindOnce(
                  &MagicanSidePanelCoordinator::RemoveDeliveredThreadAction,
                  coordinator, action_generation));
          coordinator->NotifyThreadBindingChanged();
        }
      },
      weak_factory_.GetWeakPtr(), generation));
  delivered->capture = std::move(capture);
  delivered_thread_actions_.emplace(generation, std::move(delivered));
}

void MagicanSidePanelCoordinator::RemoveDeliveredThreadAction(
    uint64_t generation) {
  delivered_thread_actions_.erase(generation);
}

void MagicanSidePanelCoordinator::ApplyThreadPurpose(
    content::RenderFrameHost& panel_frame,
    const std::string& generation,
    const std::string& purpose_id,
    const std::string& principal,
    const std::string& workspace,
    bool live) {
  uint64_t action_generation = 0;
  if (!base::StringToUint64(generation, &action_generation)) {
    return;
  }
  const auto found = delivered_thread_actions_.find(action_generation);
  if (found == delivered_thread_actions_.end() ||
      found->second->panel_document.AsRenderFrameHostIfValid() !=
          &panel_frame) {
    return;
  }
  auto& delivered = *found->second;
  auto* source = delivered.capture->data->SourceIfCurrent();
  auto* tab =
      source ? tabs::TabInterface::MaybeGetFromContents(source) : nullptr;
  if (purpose_id.empty() || !tab ||
      tab->GetBrowserWindowInterface() != browser_) {
    delivered_thread_actions_.erase(found);
    return;
  }
  if (principal.empty() || workspace.empty() || purpose_id.size() > 256 ||
      principal.size() > 256 || workspace.size() > 256) {
    return;
  }
  const auto storage_scope = base::StrCat(
      {panel_frame.GetLastCommittedOrigin().Serialize(), "#",
       base::NumberToString(principal.size()), ":", principal, workspace});
  if (storage_scope.size() > 256) {
    return;
  }
  using Kind = tab_groups::TabGroupPurposeKind;
  Kind kind = Kind::kThread;
  switch (delivered.kind) {
    case chrome::mojom::ThreadActionKind::kDo:
      kind = Kind::kTask;
      break;
    case chrome::mojom::ThreadActionKind::kTeach:
      kind = Kind::kLesson;
      break;
    case chrome::mojom::ThreadActionKind::kThread:
      break;
  }
  tab_groups::TabGroupPurpose purpose{kind, purpose_id, storage_scope};
  if (!purpose.HasValidId() ||
      (delivered.purpose &&
       !magican::MatchesThreadPurpose(delivered.purpose->id,
                                      delivered.purpose->storage_scope,
                                      purpose.id, storage_scope))) {
    return;
  }
  if (!delivered.purpose) {
    delivered.purpose = purpose;
  }
  if (live && !delivered.live_work) {
    delivered.live_work =
        magican::purposes::ProtectTabWhilePurposeActive(*source);
  } else if (!live) {
    delivered.live_work.RunAndReset();
  }
  if (!delivered.purpose_applied) {
    // Keep the authenticated purpose ID pinned even if group storage or
    // editability declined this update. A later report can retry that ID.
    const bool applied = magican::purposes::AssignPurposeToTab(
        *tab, delivered.capture->data->source_navigation_id(), purpose);
    // Assigning a group may notify observers synchronously.
    const auto updated = delivered_thread_actions_.find(action_generation);
    if (updated != delivered_thread_actions_.end()) {
      updated->second->purpose_applied = applied;
    }
  }

}

chrome::mojom::ThreadBindingUpdatePtr
MagicanSidePanelCoordinator::ReadThreadBinding(content::RenderFrameHost&,
                                               bool notify) const {
  return notify ? chrome::mojom::ThreadBindingUpdate::New(thread_revision_,
                                                          nullptr, false)
                : nullptr;
}

void MagicanSidePanelCoordinator::NotifyThreadBindingChanged() {
  ++thread_revision_;
}

void MagicanSidePanelCoordinator::ClearThreadBindings() {
  ++thread_capture_request_;
  // Hiding or clearing the retired tools panel never cancels a pending floor
  // Ask; its lifetime is bound to the original source document.
  CancelOmniboxThreadEdit();
  pending_thread_action_.reset();
  std::erase_if(delivered_thread_actions_,
                [](const auto& entry) { return !entry.second->floor; });
  NotifyThreadBindingChanged();
}

void MagicanSidePanelCoordinator::OnEntryShown(SidePanelEntry*) {
  NotifyThreadBindingChanged();
}

void MagicanSidePanelCoordinator::OnEntryWillHide(
    SidePanelEntry*, SidePanelEntryHideReason) {
  explicit_ear_open_ = false;
  ClearThreadBindings();
}

void MagicanSidePanelCoordinator::OnEntryHideCancelled(SidePanelEntry*) {
  NotifyThreadBindingChanged();
}

void MagicanSidePanelCoordinator::DidStartNavigation(
    content::NavigationHandle* navigation) {
  if (!ThreadBindingEnabled() || !navigation->IsInPrimaryMainFrame()) {
    return;
  }
  if (!navigation->IsSameDocument() ||
      !navigation->GetURL().EqualsIgnoringRef(
          web_contents()->GetLastCommittedURL())) {
    // Panel navigation no longer supersedes a floor Ask.
    std::erase_if(delivered_thread_actions_,
                  [](const auto& entry) { return !entry.second->floor; });
    pending_thread_action_.reset();
  }
}

bool MagicanSidePanelCoordinator::MaybeOpenThreadFromAsk(
    content::WebContents& source,
    content::RenderFrameHost* selection_frame,
    bool require_selection,
    const std::string& draft_prompt,
    bool report_refusal) {
  // The Ask always routes to the Composer floor, never to the retired
  // side-panel Thread document.
  if (!ThreadBindingEnabled() || draft_prompt.size() > 512 ||
      draft_prompt.find('\0') != std::string::npos ||
      !magican::CanCaptureThreadBinding(source)) {
    if (report_refusal) {
      if (auto* toasts = ToastController::From(browser_)) {
        toasts->MaybeShowToast(ToastParams(ToastId::kMagicanAskUnavailable));
      }
    }
    return false;
  }
  ClearPendingCapturedAsk();
  const uint64_t action = ++thread_capture_request_;
  pending_ask_request_ = action;
  pending_ask_authority_ = magican::composer::PinFloorAskAuthority(*browser_);
  pending_ask_draft_prompt_ = draft_prompt;
  magican::CaptureThreadBinding(
      source, selection_frame, require_selection,
      /*keep_on_tab_switch=*/true,
      base::BindOnce(&MagicanSidePanelCoordinator::AcceptThreadCapture,
                     weak_factory_.GetWeakPtr(), action));
  return true;
}

void MagicanSidePanelCoordinator::AcceptThreadCapture(
    uint64_t action,
    std::unique_ptr<magican::ThreadBindingCapture> capture) {
  if (pending_ask_request_ != action) {
    return;
  }
  if (!capture || !capture->SourceIfCurrent()) {
    // The page or its selection could not be captured (a secure field, a
    // selection that did not answer, a page that moved on). The Ask already
    // belongs to the floor, so it is refused the way a floor decline is:
    // the one-shot capture clears and the refusal toast shows, rather than
    // the Ask doing nothing.
    ClearPendingCapturedAsk();
    if (auto* toasts = ToastController::From(browser_)) {
      toasts->MaybeShowToast(ToastParams(ToastId::kMagicanAskUnavailable));
    }
    return;
  }
  capture->SetInvalidatedCallback(base::BindRepeating(
      &MagicanSidePanelCoordinator::NotifyThreadBindingChanged,
      weak_factory_.GetWeakPtr()));
  pending_ask_capture_ =
      base::MakeRefCounted<RetainedThreadCapture>(std::move(capture));
  OfferPendingCapturedAsk(action);
}

void MagicanSidePanelCoordinator::OfferPendingCapturedAsk(
    uint64_t capture_request) {
  offered_floor_ask_ = capture_request;
  if (!MatchesFloorAskSource()) {
    ShowCapturedAskFallback(capture_request, false);
    return;
  }
  auto* source = pending_ask_capture_->data->SourceIfCurrent();
  magican::composer::OfferCapturedAsk(
      *browser_, *source, capture_request, pending_ask_draft_prompt_,
      base::BindOnce(&MagicanSidePanelCoordinator::ShowCapturedAskFallback,
                     weak_factory_.GetWeakPtr(), capture_request));
  NotifyThreadBindingChanged();
}

void MagicanSidePanelCoordinator::ShowCapturedAskFallback(
    uint64_t capture_request,
    bool accepted) {
  if (offered_floor_ask_ != capture_request ||
      pending_ask_request_ != capture_request) {
    return;
  }
  offered_floor_ask_.reset();
  auto* toasts = ToastController::From(browser_);
  if (!accepted && !retried_ask_ && MatchesFloorAskSource() && toasts) {
    retry_ask_timer_.Start(
        FROM_HERE, base::Seconds(10),
        base::BindOnce(&MagicanSidePanelCoordinator::ExpireCapturedAskRetry,
                       weak_factory_.GetWeakPtr(), capture_request));
    ToastParams retry(ToastId::kMagicanAskRetry);
    retry.action_button_callback_data =
        base::Value(base::NumberToString(capture_request));
    retry.toast_close_callback = base::ScopedClosureRunner(
        base::BindOnce(&MagicanSidePanelCoordinator::ExpireCapturedAskRetry,
                       weak_factory_.GetWeakPtr(), capture_request));
    if (toasts->MaybeShowToast(std::move(retry))) {
      return;
    }
  }
  ClearPendingCapturedAsk();
  if (!accepted && toasts) {
    toasts->MaybeShowToast(ToastParams(ToastId::kMagicanAskUnavailable));
  }
}

void MagicanSidePanelCoordinator::RetryCapturedAsk(const std::string& request) {
  uint64_t id = 0;
  if (!base::StringToUint64(request, &id) || pending_ask_request_ != id ||
      !retry_ask_timer_.IsRunning()) {
    return;
  }
  retry_ask_timer_.Stop();
  retried_ask_ = true;
  OfferPendingCapturedAsk(id);
}

void MagicanSidePanelCoordinator::ExpireCapturedAskRetry(
    uint64_t capture_request) {
  if (pending_ask_request_ == capture_request && !retried_ask_ &&
      !offered_floor_ask_) {
    ClearPendingCapturedAsk();
  }
}

void MagicanSidePanelCoordinator::ClearPendingCapturedAsk() {
  retry_ask_timer_.Stop();
  retried_ask_ = false;
  pending_ask_authority_.Reset();
  pending_ask_capture_.reset();
  pending_ask_draft_prompt_.clear();
  pending_ask_request_.reset();
  offered_floor_ask_.reset();
}
#endif  // BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
