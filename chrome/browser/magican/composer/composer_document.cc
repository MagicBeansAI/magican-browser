// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/composer/composer_document.h"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <set>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "base/callback_list.h"
#include "base/containers/flat_set.h"
#include "base/containers/span.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/functional/function_ref.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/self_deleting.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/numerics/byte_conversions.h"
#include "base/scoped_observation.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/task/cancelable_task_tracker.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/types/expected.h"
#include "base/unguessable_token.h"
#include "base/uuid.h"
#include "build/build_config.h"
#include "chrome/browser/autocomplete/autocomplete_classifier_factory.h"
#include "chrome/browser/autocomplete/chrome_autocomplete_provider_client.h"
#include "chrome/browser/autocomplete/chrome_autocomplete_scheme_classifier.h"
#include "chrome/browser/history/history_service_factory.h"
#include "chrome/browser/magican/automation/automation_service.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/automation/lane_observers.h"
#include "chrome/browser/magican/automation/lane_registry.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/purposes/purpose_strip.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/menus/contextual_assist_dom.h"
#include "chrome/browser/magican/menus/host_gateway_client.h"
#include "chrome/browser/magican/menus/page_text_route.h"
#include "chrome/browser/magican/menus/visible_tab_capture.h"
#include "chrome/browser/magican/shell/tutor_coach_overlay.h"
#include "chrome/browser/magican/startup/linux_workspace_window_session.h"
#include "chrome/browser/magican/startup/startup_document.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/magican/startup/startup_types.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/magican/thread_binding/binding_capture.h"
#include "chrome/browser/magican_url.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/search_engines/template_url_service_factory.h"
#include "chrome/browser/ssl/chrome_security_state_util.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_init_state.h"
#if BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/composer/linux_studio_pin.h"
#endif
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/browser_ui/vibedev_preview_frame.h"
#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "chrome/browser/ui/views/profiles/magican_workspace_switcher.h"
#endif
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/common/magican/composer.mojom.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_feed_first_url.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/pref_names.h"
#include "chrome/common/url_constants.h"
#include "components/history/core/browser/history_service.h"
#include "components/history/core/browser/history_types.h"
#include "components/omnibox/browser/autocomplete_classifier.h"
#include "components/omnibox/browser/autocomplete_controller.h"
#include "components/omnibox/browser/autocomplete_controller_config.h"
#include "components/omnibox/browser/autocomplete_input.h"
#include "components/omnibox/browser/autocomplete_match.h"
#include "components/omnibox/browser/autocomplete_match_type.h"
#include "components/omnibox/browser/autocomplete_provider.h"
#include "components/omnibox/browser/autocomplete_result.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/search_engines/template_url.h"
#include "components/search_engines/template_url_service.h"
#include "components/security_state/core/security_state.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/sessions/core/session_id.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/context_menu_params.h"
#include "content/public/browser/document_service.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crypto/hash.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "net/base/ip_endpoint.h"
#include "net/base/proxy_chain.h"
#include "net/base/url_util.h"
#include "services/network/public/cpp/resource_request_body.h"
#include "third_party/blink/public/common/chrome_debug_urls.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "ui/base/base_window.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/geometry/rect.h"
#include "url/gurl.h"
#include "url/origin.h"
#include "url/url_constants.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/startup/startup_custody.h"
#include "chrome/browser/magican/startup/tape_branch_target.h"
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#include "chrome/browser/ui/views/side_panel/magican/magican_side_panel_coordinator.h"
#endif

#if BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/startup/linux_workspace_tape.h"
#include "chrome/browser/magican/startup/linux_workspace_window_session.h"
#endif

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/drop_lite/drop_lite_document.h"
#include "chrome/browser/magican/runtime/runtime_lifecycle_service.h"
#include "chrome/browser/magican/settings_ui/vibedev_project_tabs.h"
#include "chrome/browser/magican/startup/vibedev_tab_history.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#endif

namespace magican::composer {
namespace {

constexpr size_t kMaxSelectionBytes = 8192;
constexpr size_t kMaxInputBytes = 16384;
constexpr size_t kMaxSuggestions = 12;
constexpr size_t kMaxRecentPlaces = 3;

struct DevStudioTerminalTarget {
  std::string thread;
  std::string session;
};

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
std::string StudioRunTerminalPath(std::string_view project,
                                  std::string_view task,
                                  std::string_view session) {
  return base::StrCat({"/api/magician/v2/vibedev/projects/", project, "/runs/",
                       task, "/terminal?session_id=", session});
}

bool MatchesStudioRunTerminal(
    const std::optional<credential::InboundHttp>& reply,
    std::string_view project,
    std::string_view task,
    const DevStudioTerminalTarget& terminal) {
  if (!reply || reply->status != 200 || reply->body.size() > 16 * 1024) {
    return false;
  }
  const auto record =
      base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  if (!record) {
    return false;
  }
  const auto matches = [&](std::string_view field, std::string_view expected) {
    const auto* reported = record->FindString(field);
    return reported && *reported == expected;
  };
  return matches("project_id", project) && matches("run_id", task) &&
         matches("session_id", terminal.session) &&
         matches("thread", terminal.thread);
}
#endif

#if BUILDFLAG(IS_MAC)
bool CanOpenDevStudioTarget(const startup::WorkspaceWindowSession& workspace,
                            std::string_view project,
                            std::string_view task,
                            const DevStudioTerminalTarget& terminal) {
  if (terminal.session.empty()) {
    return CanOpenVibeDevProject(workspace, project, task);
  }
  return MatchesStudioRunTerminal(
      workspace.Request(
          "GET", StudioRunTerminalPath(project, task, terminal.session), {}),
      project, task, terminal);
}
#endif

void OpenFloorLinkDraft(content::RenderFrameHost& source,
                        const GURL& landing,
                        base::OnceCallback<void(bool)> reply);

struct FeedStarter {
  mojom::ComposerMode mode;
  std::optional<std::string> draft;
  // Ask-across only (AU1.shell.SC15): the exact admitted group, revalidated
  // by the rail before staging. Nullopt for every other starter lane.
  std::optional<std::vector<AskAcrossDraftMember>> ask_across_members;
  tab_groups::TabGroupPurposeKind ask_across_kind =
      tab_groups::TabGroupPurposeKind::kLoose;
  std::string ask_across_purpose_id;
};

class ComposerSession;

auto& FloorOwners() {
  static base::NoDestructor<std::map<int32_t, raw_ptr<ComposerSession>>> owners;
  return *owners;
}

class ComposerSession : public content::WebContentsUserData<ComposerSession> {
 public:
  ~ComposerSession() override;

  base::WeakPtr<BrowserWindowInterface> browser;
#if BUILDFLAG(IS_MAC)
  // Product custody is selected on summon, independently of the Go target.
  base::WeakPtr<BrowserWindowInterface> panel_workspace_owner;
  std::optional<base::UnguessableToken> panel_workspace_key;
#endif
  base::RepeatingCallback<void(bool)> ready;
  base::RepeatingCallback<void(uint32_t)> height;
  base::RepeatingCallback<void(uint32_t)> dock_width;
  base::RepeatingCallback<void(std::vector<mojom::ComposerDockRegionPtr>)>
      dock_regions;
  base::RepeatingCallback<uint32_t()> dock_room;
  base::RepeatingCallback<bool()> focus_dock;
  base::RepeatingClosure show_page_info;
  base::RepeatingCallback<bool()> panel_interactive;
  base::RepeatingClosure panel_dismiss;
  base::RepeatingCallback<void(bool)> panel_expanded;
  base::RepeatingCallback<void(uint32_t, uint32_t, bool)> panel_envelope;
  base::RepeatingCallback<mojom::ComposerPanelRoomPtr()> panel_room;
  base::RepeatingCallback<void(bool)> adjust_panel_position;
  base::RepeatingCallback<void(bool, bool, bool, mojom::ComposerPanelFace)>
      panel_voice;
  base::RepeatingCallback<void(mojom::ComposerPanelRoomPtr)> publish_panel_room;
  base::RepeatingCallback<void(mojom::ComposerMode, mojom::ComposerMotion)>
      panel_mode;
  base::RepeatingCallback<void(content::WebContents&)> panel_page_info;
  bool panel_visible = false;
#if BUILDFLAG(IS_MAC)
  scoped_refptr<menus::VisibleTabCaptureCancellation> region_preview;
  std::optional<base::UnguessableToken> live_ptt_hold;
#endif
  base::RepeatingClosure panel_visibility_changed;
  base::RepeatingCallback<void(bool, const startup::WorkspaceWindowSession*)>
      runs_attention;
  ToolbarModeCallback toolbar_mode;
  base::RepeatingCallback<void(mojom::ComposerDockRegionPtr)> address_anchor;
  base::RepeatingCallback<void(const std::string&)> publish_displayed_run;
  base::RepeatingCallback<bool(uint32_t)> glance;
  base::RepeatingCallback<void(content::RenderFrameHost&,
                               const std::string&,
                               const std::string&,
                               std::optional<FeedStarter>,
                               bool,
                               base::OnceCallback<void(bool)>)>
      select_conversation;
  base::RepeatingCallback<void(content::RenderFrameHost&,
                               const std::string&,
                               base::RepeatingCallback<bool()>,
                               base::OnceCallback<void(bool)>)>
      offer_meeting_quick_chat;
  base::RepeatingClosure revalidate_meeting_quick_chat;
  base::RepeatingCallback<void(content::WebContents&,
                               uint64_t,
                               const std::string&,
                               base::OnceCallback<void(bool)>)>
      offer_captured_ask;
  // AU3.first-days.8: a finished Drop Lite dictation asks the floor for the
  // same draft custody as a typed hand-off. The native capture is the user
  // gesture, so this entry does not consume renderer activation. The offer
  // carries the scope authority frozen at capture start so the starter
  // admission can re-check it against the window's live authority.
  base::RepeatingCallback<void(
      content::RenderFrameHost&,
      const std::optional<startup::WindowScopeAuthority>&,
      FeedStarter,
      base::OnceCallback<void(bool)>)>
      offer_dictated_draft;
  // AU1.shell.F7 (openFloorDraft): a draft-bearing /chat link hands its
  // words to this floor. The same custody and gesture as a Feed draft, but
  // the source is admitted on the floor-focus pages (ForegroundFloorWindow).
  base::RepeatingCallback<void(content::RenderFrameHost&,
                               FeedStarter,
                               std::optional<GURL>,
                               base::OnceCallback<void(bool)>)>
      offer_floor_page_draft;
  base::RepeatingCallback<void(content::WebContents&,
                               std::string,
                               mojom::ComposerMode,
                               base::OnceCallback<void(bool)>)>
      offer_omnibox_draft;
#if BUILDFLAG(IS_MAC)
  base::RepeatingCallback<bool(helpers::ScreenAction)> offer_screen_ask;
#endif
  // The group-wide Ask has no single source tab: its source is a validated
  // purpose group, admitted as browser chrome like the omnibox draft. The
  // offer carries the exact admitted group so the staged draft keeps it as
  // typed context, not just prefill text.
  base::RepeatingCallback<
      void(std::string, mojom::ComposerMode,
           tab_groups::TabGroupPurposeKind, std::string,
           std::vector<AskAcrossDraftMember>, base::OnceCallback<void(bool)>)>
      offer_ask_across_draft;
  base::RepeatingCallback<void(content::RenderFrameHost&,
                               mojom::ComposerMode,
                               base::OnceCallback<void(bool)>)>
      request_mode;
  base::RepeatingCallback<void(content::RenderFrameHost&,
                               mojom::ComposerMode,
                               base::OnceCallback<void(bool)>)>
      open_run_bar;
  base::RepeatingCallback<bool(content::RenderFrameHost&)> focus_hosted_start;
#if BUILDFLAG(IS_MAC)
  base::RepeatingCallback<bool(content::RenderFrameHost&)> studio_reply_ready;
  base::RepeatingCallback<bool(content::RenderFrameHost&)> focus_studio_reply;
  base::RepeatingCallback<void(content::RenderFrameHost&,
                               double,
                               double,
                               base::OnceCallback<void(bool)>)>
      pick_studio_element;
  base::RepeatingCallback<void(content::RenderFrameHost&,
                               const std::string&,
                               const std::string&,
                               base::OnceCallback<void(bool)>)>
      offer_studio_draft;
#endif
  base::RepeatingCallback<bool(const content::ContextMenuParams&)> go_edit_menu;
  std::unique_ptr<GoChrome> go_chrome;

  bool IsPanel() const { return !panel_interactive.is_null(); }
  bool IsInteractive() const {
    return IsPanel() ? panel_interactive.Run() : browser && browser->IsActive();
  }
  base::RepeatingCallback<bool(mojom::ComposerFocusReason)> focus;
  uint64_t generation = 0;

 private:
  friend class content::WebContentsUserData<ComposerSession>;
  ComposerSession(content::WebContents* contents,
                  BrowserWindowInterface* window,
                  base::RepeatingCallback<void(bool)> ready_callback,
                  base::RepeatingCallback<void(uint32_t)> height_callback,
                  base::RepeatingClosure page_info_callback);
  std::optional<int32_t> floor_window_id_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

ComposerSession::ComposerSession(
    content::WebContents* contents,
    BrowserWindowInterface* window,
    base::RepeatingCallback<void(bool)> ready_callback,
    base::RepeatingCallback<void(uint32_t)> height_callback,
    base::RepeatingClosure page_info_callback)
    : content::WebContentsUserData<ComposerSession>(*contents),
      browser(window ? window->GetWeakPtr() : nullptr),
      ready(std::move(ready_callback)),
      height(std::move(height_callback)),
      show_page_info(std::move(page_info_callback)) {
  if (window) {
    floor_window_id_ = window->GetSessionID().id();
    FloorOwners().insert_or_assign(*floor_window_id_, this);
  }
}

ComposerSession::~ComposerSession() {
  if (floor_window_id_) {
    auto owner = FloorOwners().find(*floor_window_id_);
    if (owner != FloorOwners().end() && owner->second == this) {
      FloorOwners().erase(owner);
    }
  }
}

WEB_CONTENTS_USER_DATA_KEY_IMPL(ComposerSession);

class ComposerNavigationThrottle final : public content::NavigationThrottle {
 public:
  explicit ComposerNavigationThrottle(
      content::NavigationThrottleRegistry& registry);
  ~ComposerNavigationThrottle() override;

 private:
  ThrottleCheckResult WillStartRequest() override;
  ThrottleCheckResult WillRedirectRequest() override;
  ThrottleCheckResult WillCommitWithoutUrlLoader() override;
  const char* GetNameForLogging() override;

  ThrottleCheckResult CheckNavigation();
};

ComposerNavigationThrottle::ComposerNavigationThrottle(
    content::NavigationThrottleRegistry& registry)
    : NavigationThrottle(registry) {}

ComposerNavigationThrottle::~ComposerNavigationThrottle() = default;

content::NavigationThrottle::ThrottleCheckResult
ComposerNavigationThrottle::CheckNavigation() {
  auto* handle = navigation_handle();
  return handle->IsInPrimaryMainFrame() &&
                 handle->GetURL().GetWithoutRef() == GURL(kComposerUrl)
             ? PROCEED
             : CANCEL_AND_IGNORE;
}

content::NavigationThrottle::ThrottleCheckResult
ComposerNavigationThrottle::WillStartRequest() {
  return CheckNavigation();
}

content::NavigationThrottle::ThrottleCheckResult
ComposerNavigationThrottle::WillRedirectRequest() {
  return CheckNavigation();
}

content::NavigationThrottle::ThrottleCheckResult
ComposerNavigationThrottle::WillCommitWithoutUrlLoader() {
  return CheckNavigation();
}

const char* ComposerNavigationThrottle::GetNameForLogging() {
  return "ComposerNavigationThrottle";
}

ComposerSession* AdmittedSession(content::RenderFrameHost& frame) {
  if (!frame.IsActive() || !frame.IsInPrimaryMainFrame() ||
      frame.IsErrorDocument() || frame.GetParentOrOuterDocument() ||
      frame.GetLastCommittedURL().GetWithoutRef() != GURL(kComposerUrl)) {
    return nullptr;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* session =
      contents ? ComposerSession::FromWebContents(contents) : nullptr;
  if (!session || contents->GetPrimaryMainFrame() != &frame) {
    return nullptr;
  }
  if (session->IsPanel() ? !chrome::features::IsMagicanComposerPanelEnabled()
                         : (!base::FeatureList::IsEnabled(
                                chrome::features::kMagicanComposerBar) ||
                            !session->browser)) {
    return nullptr;
  }
  auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  if (!profile || !profile->IsRegularProfile() || profile->IsOffTheRecord() ||
      (session->browser && profile != session->browser->GetProfile())) {
    return nullptr;
  }
  return session;
}

mojom::ComposerSecurity SecurityFor(content::WebContents& contents) {
  switch (chrome_security_state::GetSecurityLevel(&contents)) {
    case security_state::SECURE:
      return mojom::ComposerSecurity::kSecure;
    case security_state::WARNING:
      return mojom::ComposerSecurity::kWarning;
    case security_state::DANGEROUS:
      return mojom::ComposerSecurity::kDangerous;
    default:
      return mojom::ComposerSecurity::kNeutral;
  }
}

bool ModeAllowed(const mojom::ComposerModePolicy& policy,
                 mojom::ComposerMode mode) {
  using Mode = mojom::ComposerMode;
  return std::ranges::contains(policy.allowed, mode) ||
         (!policy.is_studio && policy.allowed.size() > 1 &&
          (mode == Mode::kCommand || mode == Mode::kAnswer));
}

bool CanSharePageContext(content::WebContents& tab) {
  auto* frame = tab.GetPrimaryMainFrame();
  return frame && frame->IsActive() && !frame->IsErrorDocument() &&
         frame->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() &&
         tab.GetVisibleURL() == frame->GetLastCommittedURL() &&
         !tab.GetController().GetPendingEntry() && !NoAiTab(&tab);
}

bool CanNavigate(const GURL& url) {
  return url.is_valid() && !blink::IsRendererDebugURL(url) &&
         !url.SchemeIs(url::kJavaScriptScheme);
}

bool IsGoAddress(const AutocompleteInput& input, const GURL& public_url) {
  return (input.type() == metrics::OmniboxInputType::URL &&
          CanNavigate(input.canonicalized_url())) ||
         (public_url.SchemeIs(chrome::kMagicanScheme) &&
          !chrome::MagicanAppPathForAlias(public_url).empty());
}

enum class ConversationSource { kLoom, kPanelSearch };

class FloorConversationHost
    : public content::WebContentsUserData<FloorConversationHost> {
 public:
  const base::WeakPtr<BrowserWindowInterface> browser;
  const base::RepeatingCallback<bool()> is_drawn;
  const ConversationSource source;

 private:
  friend class content::WebContentsUserData<FloorConversationHost>;
  FloorConversationHost(content::WebContents* contents,
                        BrowserWindowInterface* owner,
                        base::RepeatingCallback<bool()> drawn,
                        ConversationSource source)
      : content::WebContentsUserData<FloorConversationHost>(*contents),
        browser(owner->GetWeakPtr()),
        is_drawn(std::move(drawn)),
        source(source) {}

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(FloorConversationHost);

FloorConversationHost* GetFloorConversationHost(
    content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  const auto& url = frame.GetLastCommittedURL();
  if (!contents || contents->GetPrimaryMainFrame() != &frame ||
      !frame.IsActive() || frame.GetParentOrOuterDocument() ||
      frame.IsErrorDocument() || !frame.GetWebUI() ||
      !chrome::IsPackagedMagicanUiUrl(url) ||
      !frame.GetLastCommittedOrigin().IsSameOriginWith(url) ||
      contents->GetController().GetPendingEntry()) {
    return nullptr;
  }
  auto* host = FloorConversationHost::FromWebContents(contents);
  if (!host || (host->source == ConversationSource::kLoom
                    ? url.path() != "/loom" || url.query() != "left-loom=1"
                    : url.path() != "/search")) {
    return nullptr;
  }
  auto* window = host->browser.get();
  return window && !window->IsDeleteScheduled() &&
                 window->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
                 window->GetProfile()->IsRegularProfile() &&
                 !window->GetProfile()->IsOffTheRecord() &&
                 frame.GetBrowserContext() == window->GetProfile()
             ? host
             : nullptr;
}

BrowserWindowInterface* ForegroundConversationWindow(
    content::RenderFrameHost& frame) {
  auto* host = GetFloorConversationHost(frame);
  if (!host || !host->browser->IsActive() || !host->is_drawn.Run()) {
    return nullptr;
  }
  if (host->source == ConversationSource::kPanelSearch &&
      content::WebContents::FromRenderFrameHost(&frame)->GetVisibility() !=
          content::Visibility::VISIBLE) {
    return nullptr;
  }
  return host->browser.get();
}

BrowserWindowInterface* ForegroundPackagedWindow(
    content::RenderFrameHost& frame,
    base::FunctionRef<bool(const GURL&)> admitted_path) {
  const auto& url = frame.GetLastCommittedURL();
  if (!frame.IsActive() || !frame.IsInPrimaryMainFrame() ||
      frame.GetParentOrOuterDocument() || frame.IsErrorDocument() ||
      !frame.GetWebUI() || !chrome::IsPackagedMagicanUiUrl(url) ||
      !admitted_path(url) ||
      !frame.GetLastCommittedOrigin().IsSameOriginWith(url)) {
    return nullptr;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  if (!contents || contents->GetPrimaryMainFrame() != &frame ||
      contents->GetVisibility() != content::Visibility::VISIBLE ||
      contents->GetController().GetPendingEntry()) {
    return nullptr;
  }
  auto* collection = GlobalBrowserCollection::GetInstance();
  auto* window =
      collection ? collection->FindBrowserWithTab(contents) : nullptr;
  auto* profile = window ? window->GetProfile() : nullptr;
  return window && window->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
                 !window->IsDeleteScheduled() && window->IsActive() &&
                 profile && profile->IsRegularProfile() &&
                 !profile->IsOffTheRecord() &&
                 window->GetTabStripModel()->GetActiveWebContents() == contents
             ? window
             : nullptr;
}

BrowserWindowInterface* ForegroundFeedWindow(content::RenderFrameHost& frame) {
  return ForegroundPackagedWindow(
      frame, [](const GURL& url) { return chrome::IsMagicanFeedPath(url); });
}

// AU1.shell.F7 (focusBar): the packaged chat family may ask for floor focus
// without gaining any feed claim admission.
BrowserWindowInterface* ForegroundFloorWindow(content::RenderFrameHost& frame) {
  return ForegroundPackagedWindow(frame, [](const GURL& url) {
    return chrome::IsMagicanFloorFocusPath(url);
  });
}

BrowserWindowInterface* ForegroundRunBarWindow(
    content::RenderFrameHost& frame) {
  return ForegroundPackagedWindow(frame, [](const GURL& url) {
    auto path = url.path();
    if (path.size() > 1 && path.back() == '/') {
      path.remove_suffix(1);
    }
    return chrome::IsMagicanFeedPath(url) || path == "/loom" ||
           path == "/live-work" || path == "/coding-runs";
  });
}

bool FeedComposerIsVisible(content::WebContents& contents) {
  const auto* window =
      BrowserWindow::FindBrowserWindowWithWebContents(&contents);
  return window && window->CanReplyFromComposer(contents);
}

struct FeedAuthority {
  std::string grant;
  std::string principal;
  std::string workspace;
#if BUILDFLAG(IS_MAC)
  scoped_refptr<startup::WorkspaceWindowSession> workspace_session;
#endif

  bool operator==(const FeedAuthority&) const = default;
};

std::optional<FeedAuthority> LiveFeedAuthority(
    [[maybe_unused]] BrowserWindowInterface& window,
    [[maybe_unused]] bool admit_linux_profile = false) {
#if BUILDFLAG(IS_MAC)
  if (startup::RequiresWorkspaceWindowSession(window)) {
    auto session = startup::WorkspaceSessionForWindow(window);
    if (!session) {
      return std::nullopt;
    }
    return FeedAuthority{.grant = {},
                         .principal = session->roster().login_scope.principal,
                         .workspace = session->workspace().id,
                         .workspace_session = std::move(session)};
  }
#elif BUILDFLAG(IS_LINUX)
  // Explicit native callers can use the verified Linux profile grant. It
  // cannot stand in for a Workspace window's own session.
  const auto* init = BrowserInitState::From(&window);
  if (!admit_linux_profile || !window.GetProfile()->IsRegularProfile() ||
      !init || init->RequiresMagicanWorkspaceSession()) {
    return std::nullopt;
  }
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  const auto key = reinterpret_cast<uintptr_t>(window.GetProfile());
  auto grant = startup::GetStartupSession().SessionAuthority(key);
  auto scope = startup::GetStartupSession().VerifiedScope(key);
  if (grant && scope) {
    return FeedAuthority{
        .grant = std::move(*grant),
        .principal = std::move(scope->principal),
        .workspace = std::move(scope->workspace),
#if BUILDFLAG(IS_MAC)
        .workspace_session = nullptr,
#endif
    };
  }
#endif
  return std::nullopt;
}

std::optional<FeedAuthority> LiveFloorAskAuthority(
    BrowserWindowInterface& window) {
  return LiveFeedAuthority(window, /*admit_linux_profile=*/true);
}

std::optional<FeedAuthority> LiveTutorPageAuthority(
    BrowserWindowInterface& window) {
#if BUILDFLAG(IS_MAC)
  return LiveFeedAuthority(window);
#else
  const auto key = reinterpret_cast<uintptr_t>(window.GetProfile());
  auto grant = startup::GetStartupSession().SessionAuthority(key);
  auto scope = startup::GetStartupSession().VerifiedScope(key);
  if (!grant || !scope) {
    return std::nullopt;
  }
  return FeedAuthority{.grant = std::move(*grant),
                       .principal = std::move(scope->principal),
                       .workspace = std::move(scope->workspace)};
#endif
}

bool MatchesDraftCaptureScope(
    [[maybe_unused]] const startup::WindowScopeAuthority& capture,
    [[maybe_unused]] const FeedAuthority& live) {
#if BUILDFLAG(IS_MAC)
  return capture.scope.principal == live.principal &&
         capture.scope.workspace == live.workspace &&
         capture.grant == live.grant &&
         capture.workspace_session == live.workspace_session;
#else
  return false;
#endif
}

tabs::TabInterface* FindAskAcrossSessionTab(TabStripModel& model,
                                            int32_t session_id) {
  for (int i = 0; i < model.count(); ++i) {
    tabs::TabInterface* tab = model.GetTabAtIndex(i);
    content::WebContents* contents = tab ? tab->GetContents() : nullptr;
    if (contents && sessions::SessionTabHelper::IdForTab(contents).id() ==
                        session_id) {
      return tab;
    }
  }
  return nullptr;
}

std::optional<AskAcrossGroupLease> BuildAskAcrossGroupLease(
    const base::UnguessableToken& request_id,
    const FeedAuthority& authority,
    tab_groups::TabGroupPurposeKind kind,
    const std::string& purpose_id,
    const std::vector<AskAcrossDraftMember>& members,
    BrowserWindowInterface* window) {
  TabStripModel* model = window ? window->GetTabStripModel() : nullptr;
  if (!window || !model || members.empty() ||
      members.size() > kMaxAskAcrossDraftMembers) {
    return std::nullopt;
  }
  AskAcrossGroupLease lease;
  lease.request_id = request_id;
  lease.group_token = base::UnguessableToken::Create().ToString();
  lease.principal = authority.principal;
  lease.workspace = authority.workspace;
  lease.kind = kind;
  lease.purpose_id = purpose_id;
  lease.browser = window->GetWeakPtr();
  std::set<int32_t> seen_sessions;
  for (const AskAcrossDraftMember& member : members) {
    if (!seen_sessions.insert(member.session_id).second) {
      return std::nullopt;
    }
    tabs::TabInterface* tab = FindAskAcrossSessionTab(*model, member.session_id);
    content::WebContents* contents = tab ? tab->GetContents() : nullptr;
    content::RenderFrameHost* frame =
        contents && !contents->WasDiscarded()
            ? contents->GetPrimaryMainFrame()
            : nullptr;
    if (!frame || frame->GetNavigationId() != member.navigation_id ||
        NoAiTab(contents)) {
      return std::nullopt;
    }
    const GURL clean =
        purposes::CleanAskAcrossMemberUrl(frame->GetLastCommittedURL());
    if (clean.is_empty()) {
      return std::nullopt;
    }
    lease.members.push_back(
        {member.session_id, member.navigation_id,
         base::UnguessableToken::Create().ToString(), clean.spec()});
  }
  return lease;
}

bool AskAcrossGroupLeaseIsCurrent(const AskAcrossGroupLease& lease,
                                  BrowserWindowInterface* window,
                                  TabStripModel* model) {
  if (!window || !model || lease.members.empty() ||
      lease.browser.get() != window) {
    return false;
  }
  const std::optional<FeedAuthority> live = LiveFeedAuthority(*window);
  if (!live || live->principal != lease.principal ||
      live->workspace != lease.workspace) {
    return false;
  }
  for (const AskAcrossGroupMember& member : lease.members) {
    tabs::TabInterface* tab = FindAskAcrossSessionTab(*model, member.session_id);
    content::WebContents* contents = tab ? tab->GetContents() : nullptr;
    content::RenderFrameHost* frame =
        contents && !contents->WasDiscarded()
            ? contents->GetPrimaryMainFrame()
            : nullptr;
    if (!frame || frame->GetNavigationId() != member.navigation_id ||
        NoAiTab(contents) ||
        purposes::CleanAskAcrossMemberUrl(frame->GetLastCommittedURL())
                .spec() != member.url) {
      return false;
    }
  }
  purposes::AskAcrossTicketEntry entry;
  entry.kind = lease.kind;
  entry.purpose_id = lease.purpose_id;
  for (const AskAcrossGroupMember& member : lease.members) {
    entry.members.push_back({member.session_id, member.navigation_id});
  }
  return purposes::AskAcrossMembershipCurrentInModel(entry, *model);
}

std::string SerializeAskAcrossGroupContext(const AskAcrossGroupLease& lease) {
  base::ListValue documents;
  for (const AskAcrossGroupMember& member : lease.members) {
    documents.Append(base::DictValue()
                         .Set("documentToken", member.document_token)
                         .Set("url", member.url));
  }
  return base::WriteJson(base::DictValue()
                             .Set("token", lease.group_token)
                             .Set("workspace", lease.workspace)
                             .Set("documents", std::move(documents)))
      .value_or(std::string());
}

#if BUILDFLAG(IS_MAC)
// The floating panel is signed in with its profile's grant. That grant's
// verified scope is the panel's own identity, whatever window is in front.
struct PanelGrant {
  std::string authority;
  startup::Scope scope;

  bool operator==(const PanelGrant&) const = default;
};

std::optional<PanelGrant> LivePanelGrant(Profile& profile) {
  const auto key = reinterpret_cast<uintptr_t>(&profile);
  auto authority = startup::GetStartupSession().SessionAuthority(key);
  auto scope = startup::GetStartupSession().VerifiedScope(key);
  if (!authority || !scope) {
    return std::nullopt;
  }
  return PanelGrant{.authority = std::move(*authority),
                    .scope = std::move(*scope)};
}
#endif

class FloorConversationSourceObserver : public content::WebContentsObserver {
 public:
  explicit FloorConversationSourceObserver(base::RepeatingClosure cancel)
      : cancel_(std::move(cancel)) {}

  void Watch(content::WebContents* source) { Observe(source); }

 private:
  void DidStartNavigation(content::NavigationHandle* handle) override {
    if (handle->IsInPrimaryMainFrame() && !handle->IsSameDocument()) {
      cancel_.Run();
    }
  }

  void DidFinishNavigation(content::NavigationHandle* handle) override {
    // The Loom keeps the same document across hash and history changes.
    if (handle->IsInPrimaryMainFrame() && handle->IsSameDocument() &&
        handle->HasCommitted()) {
      cancel_.Run();
    }
  }

  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility != content::Visibility::VISIBLE) {
      cancel_.Run();
    }
  }

  void WebContentsDestroyed() override { cancel_.Run(); }

  const base::RepeatingClosure cancel_;
};

class ComposerDocument;

content::RenderFrameHost* FindOriginalLessonFrame(std::string_view stage_id,
                                                  std::string_view lesson_id,
                                                  std::string_view tab_revision,
                                                  std::string_view scope_key);

base::flat_set<ComposerDocument*>& LiveTutorCoachDocuments() {
  // All accesses are on the browser UI sequence. StopTutorPageCoach removes
  // the entry before clearing the coach, including at document destruction.
  static base::NoDestructor<base::flat_set<ComposerDocument*>> documents;
  return *documents;
}

std::string TeachStageScopeKey(const FeedAuthority& authority) {
  constexpr char kDomain[] = "magican-teach-stage-v1";
  const auto size = base::U64ToBigEndian(authority.principal.size());
  crypto::hash::Hasher hash(crypto::hash::kSha256);
  hash.Update(std::string_view(kDomain, sizeof(kDomain)));
  hash.Update(size);
  hash.Update(authority.principal);
  hash.Update(authority.workspace);
  std::array<uint8_t, crypto::hash::kSha256Size> digest;
  hash.Finish(digest);
  return base::HexEncodeLower(digest);
}

class ComposerDocument final
    : public content::DocumentService<mojom::ComposerHost>,
      public content::WebContentsObserver,
      public TabStripModelObserver,
      public BrowserCollectionObserver,
      public automation::LaneStatusObserver,
      public AutocompleteController::Observer {
 public:
  ComposerDocument(content::RenderFrameHost& frame,
                   mojo::PendingReceiver<mojom::ComposerHost> receiver,
                   base::SelfDeletingPassKey key);

  content::RenderFrameHost* MatchOriginalLessonFrame(
      std::string_view stage_id,
      std::string_view lesson_id,
      std::string_view tab_revision,
      std::string_view scope_key);

 private:
  ~ComposerDocument() override;

  ComposerSession* CurrentSession();
  bool IsCurrentStartupFloor();
  std::optional<startup::Scope> StartupDevScope();
#if BUILDFLAG(IS_MAC)
  void RevokeRecoveryTicket();
  void OnRecoveryStatus(uint64_t document_generation,
                        uint64_t recovery_epoch,
                        ReadRecoveryCallback reply,
                        std::string status);
#endif
  content::WebContents* ActiveTab();
  std::optional<FeedAuthority> PanelContextAuthority();
  bool MatchesPanelContextAuthority(
      const std::optional<FeedAuthority>& authority);
  content::WebContents* NavigationTarget();
  mojom::ComposerTabStatePtr ReadState();
  void SetRunsAttention(
      bool active,
      const startup::WorkspaceWindowSession* workspace_session);
  void BeginCapturedAsk(content::WebContents& source,
                        uint64_t capture_request,
                        const std::string& draft_prompt,
                        base::OnceCallback<void(bool)> reply);
  void BeginOmniboxDraft(content::WebContents& source,
                         std::string text,
                         mojom::ComposerMode mode,
                         base::OnceCallback<void(bool)> reply);
  void BeginAskAcrossDraft(
      std::string text,
      mojom::ComposerMode mode,
      tab_groups::TabGroupPurposeKind kind,
      const std::string& purpose_id,
      std::vector<AskAcrossDraftMember> members,
      base::OnceCallback<void(bool)> reply);
  void ClaimCapturedAsk(const std::string& id,
                        ClaimCapturedAskCallback reply) override;
  void ReadCapturedAsk(const std::string& id,
                       ReadCapturedAskCallback reply) override;
  void ReportCapturedAsk(const std::string& id,
                         const std::string& session_id,
                         bool live) override;
  void ReleaseCapturedAsk();
  void CaptureThreadTab(bool follow, CaptureThreadTabCallback reply) override;
  void ReadThreadTab(const std::string& id,
                     bool for_send,
                     ReadThreadTabCallback reply) override;
  void SetThreadTabFollow(const std::string& id,
                          bool follow,
                          SetThreadTabFollowCallback reply) override;
  void ReleaseThreadTab(const std::string& id) override;
  void ReadPageContext(ReadPageContextCallback reply) override;
  void ReadTapeExecution(const std::string& tab_revision,
                         ReadTapeExecutionCallback reply) override;
  void BranchTapeFromWindow(const std::string& tab_revision,
                            const std::string& execution_id,
                            const std::string& observation_id,
                            const std::string& body_json,
                            BranchTapeFromWindowCallback reply) override;
  void ReadLinuxWorkspaceTape(const std::string& tab_revision,
                              ReadLinuxWorkspaceTapeCallback reply) override;
  void ReadLinuxWorkspaceTapePage(
      const std::string& tab_revision,
      const std::string& execution_id,
      const std::string& before_cursor_json,
      ReadLinuxWorkspaceTapePageCallback reply) override;
  void ReadLinuxWorkspaceTapeFrame(
      const std::string& tab_revision,
      const std::string& execution_id,
      const std::string& observation_id,
      const std::string& frame_execution_id,
      ReadLinuxWorkspaceTapeFrameCallback reply) override;
  void ActLinuxWorkspaceTapeEnding(
      const std::string& tab_revision,
      const std::string& execution_id,
      const std::string& action,
      const std::string& body_json,
      ActLinuxWorkspaceTapeEndingCallback reply) override;
  void ResetTapeRun();
  std::string CurrentTapeExecution(const std::string& tab_revision,
                                   bool use_linux_workspace = false);
#if BUILDFLAG(IS_LINUX)
  void FinishLinuxWorkspaceTape(
      std::string tab_revision,
      std::string execution,
      base::UnguessableToken workspace_key,
      uint64_t route_revision,
      ReadLinuxWorkspaceTapeCallback reply,
      std::optional<credential::InboundHttp> response);
#endif
  void ReadPageTextOptIn(ReadPageTextOptInCallback reply) override;
  void SetPageTextOptIn(bool enabled, SetPageTextOptInCallback reply) override;
  void ReadPageText(const std::string& tab_revision,
                    const std::string& engine_origin,
                    ReadPageTextCallback reply) override;
  void ConfirmPageTextRoute(const std::string& permit,
                            const std::string& engine_origin,
                            ConfirmPageTextRouteCallback reply) override;
  void ObserveTapeRuns(automation::BrowserAutomationHost& host);
  void OnLaneStatusChanged(const automation::LaneStatus& status) override;
  void OnLaneRunOpened(const std::string& lane) override;
  void OnLaneRunEnded(const std::string& lane) override;
  void OnLaneRevoked(const std::string& lane) override;
  void ReportDisplayedRun(const std::string& tab_revision,
                          const std::string& run_id) override;
  void SetTutorPageCoach(const std::string& tab_revision,
                         const std::string& cue_json) override;
  void ReadTutorPageDigest(const std::string& tab_revision,
                           ReadTutorPageDigestCallback reply) override;
  void MintOriginalLessonGrant(const std::string& approval_json,
                               MintOriginalLessonGrantCallback reply) override;
  void RevealTutorControl(const std::string& tab_revision,
                          const std::string& stage_id,
                          const std::string& step_id,
                          RevealTutorControlCallback reply) override;
  content::WebContents* TutorPageCoachSource(
      bool require_window_authority = false);
  void SampleTutorPageCoach();
  void OnTutorPageCoachSample(uint64_t generation,
                              std::optional<shell::DrawRect> rect);
  void ClearTutorPageCoachMark();
  void StopTutorPageCoach();
  void ReportDropMicMounted(const std::string& tab_revision,
                            bool mounted) override;
  void ToggleDropMic(const std::string& tab_revision,
                     ToggleDropMicCallback reply) override;
#if BUILDFLAG(IS_MAC)
  drop_lite::DropLiteDocument* ActiveDropMic();
  void ReleaseDropMic();
#endif
  void CaptureTabView(const std::string& tab_revision,
                      CaptureTabViewCallback reply) override;
  void ArmSelection(const std::string& tab_revision,
                    ArmSelectionCallback reply) override;
  void SubmitGoSplit(const std::string& text,
                     SubmitGoSplitCallback reply) override;
  void FinishTabView(
      CaptureTabViewCallback reply,
      base::WeakPtr<content::WebContents> source,
      scoped_refptr<menus::VisibleTabCaptureCancellation> cancellation,
      std::string revision,
      std::optional<FeedAuthority> authority,
      base::expected<menus::VisibleTabJpeg, std::string> jpeg);
  void SamplePageMetadata(ReadPageContextCallback reply,
                          std::string revision,
                          std::optional<FeedAuthority> authority,
                          std::unique_ptr<ThreadBindingCapture> capture);
  void FinishPageContext(ReadPageContextCallback reply,
                         std::string revision,
                         std::optional<FeedAuthority> authority,
                         std::unique_ptr<ThreadBindingCapture> capture,
                         std::optional<base::DictValue> metadata);
  // Whether `tab` may hand its visible text to the engine's fingerprint now:
  // the opt-in is on, this is a regular profile (never private or guest), and
  // the tab is shareable and not a no-AI tab.
  bool PageTextAdmitted(content::WebContents& tab);
  // The page-text checks that must hold at every step: the tab, the revision,
  // the panel authority, the opt-in and the privacy state.
  bool PageTextStillCurrent(const std::string& revision,
                            const std::optional<FeedAuthority>& authority,
                            const base::WeakPtr<content::WebContents>& tab);
  // Step 2: the selected engine route was read off the UI thread. The route
  // must be on this device and the composer page's own origin (see
  // menus::PageTextRouteFence) before the script may run. Admitting it issues
  // this read's own permit, and the same permit is carried to Step 4 and
  // returned with the text.
  void ReadPageTextOnRoute(ReadPageTextCallback reply,
                           std::string revision,
                           std::string engine_origin,
                           std::optional<FeedAuthority> authority,
                           base::WeakPtr<content::WebContents> tab,
                           std::optional<edge::SelectedEngineRoute> route);
  // Step 3: the script answered. The route is read again before release.
  void FinishPageText(ReadPageTextCallback reply,
                      std::string permit,
                      std::string revision,
                      std::string engine_origin,
                      std::optional<FeedAuthority> authority,
                      base::WeakPtr<content::WebContents> tab,
                      std::optional<base::DictValue> answer);
  // Step 4: the text leaves only if the route is still the one this read's
  // permit was admitted under.
  void ReleasePageText(ReadPageTextCallback reply,
                       std::string text,
                       std::string permit,
                       std::string revision,
                       std::string engine_origin,
                       std::optional<FeedAuthority> authority,
                       base::WeakPtr<content::WebContents> tab,
                       std::optional<edge::SelectedEngineRoute> route);
  void FinishConfirmPageTextRoute(
      ConfirmPageTextRouteCallback reply,
      std::string permit,
      std::string engine_origin,
      std::optional<edge::SelectedEngineRoute> route);
  // The routes page-text reads were admitted under, one permit per read, for
  // this document. A route switch, a failed admit and teardown retire them.
  menus::PageTextRouteFence page_text_route_;
  // What each live permit was also admitted under: the tab revision and the
  // panel authority of its read. Kept in step with `page_text_route_`.
  struct PageTextPin {
    std::string tab_revision;
    std::optional<FeedAuthority> authority;
  };
  std::map<std::string, PageTextPin> page_text_pins_;
  void ClearPageTextPermits();
  // Whether `permit` is held and still pinned to the current tab revision and
  // panel authority, with the opt-in and privacy state intact.
  bool PageTextPermitCurrent(const std::string& permit,
                             const base::WeakPtr<content::WebContents>& tab);
  struct OfferedContextTab {
    std::string token;
    content::WeakDocumentPtr document;
    GURL url;
  };
  std::map<int, OfferedContextTab> offered_context_tabs_;
  struct BoundTab {
    std::unique_ptr<ThreadBindingCapture> capture;
    base::WeakPtr<BrowserWindowInterface> window;
    std::optional<FeedAuthority> authority;
    bool follow;
    uint64_t revision;
  };
  void FinishThreadCapture(std::string id,
                           uint64_t revision,
                           bool follow,
                           bool create,
                           base::WeakPtr<BrowserWindowInterface> window,
                           std::optional<FeedAuthority> authority,
                           CaptureThreadTabCallback reply,
                           std::unique_ptr<ThreadBindingCapture> capture);
  std::map<std::string, BoundTab> bound_tabs_;
  uint64_t next_binding_revision_ = 0;
  Profile* GetProfile();
  void WatchActiveTab();
  void OnPanelVisibilityChanged();
  void RefreshPanelTarget();
  void PublishState();
  mojom::ComposerModePolicyPtr ReadModePolicy(content::WebContents* tab);
  void ApplyModePolicy();
  void InvalidateContext();
  void UpdateGoChrome(bool new_document = false);
  void PublishGoChrome(mojom::ComposerGoChromePtr chrome);
  bool SendFocus(mojom::ComposerFocusReason reason);
  void DisconnectClient();
  bool FocusHostedStart(content::RenderFrameHost& source);
#if BUILDFLAG(IS_MAC)
  bool StudioReplyReady(content::RenderFrameHost& source);
  bool StudioDraftOfferIsCurrent();
  bool FocusStudioReply(content::RenderFrameHost& source);
  void PickStudioElement(content::RenderFrameHost& source,
                         double x,
                         double y,
                         base::OnceCallback<void(bool)> reply);
  void BeginStudioDraft(content::RenderFrameHost& source,
                        const std::string& text,
                        const std::string& context_json,
                        base::OnceCallback<void(bool)> reply);
#endif
  void BeginModeRequest(content::RenderFrameHost& source,
                        mojom::ComposerMode mode,
                        base::OnceCallback<void(bool)> reply);
  void OpenRunBar(content::RenderFrameHost& source,
                  mojom::ComposerMode mode,
                  base::OnceCallback<void(bool)> reply);
  bool CanOpenRunBar(content::RenderFrameHost& source,
                     mojom::ComposerMode mode);
  void FinishRunBarRequest(const std::string& request_id, bool opened) override;
  void CancelRunBarRequest();
  void BeginFloorConversation(content::RenderFrameHost& source,
                              const std::string& loom_kind,
                              const std::string& id,
                              std::optional<FeedStarter> starter,
                              bool blank_starter,
                              base::OnceCallback<void(bool)> reply,
                              bool browser_chrome_draft = false);
  // AU3.first-days.8: the same custody as BeginFloorConversation for a
  // drafted starter, but the native Drop Lite capture is the user gesture,
  // so no renderer transient activation is consumed.
  void BeginDictatedFloorDraft(
      content::RenderFrameHost& source,
      const std::optional<startup::WindowScopeAuthority>& capture_scope,
      FeedStarter starter,
      base::OnceCallback<void(bool)> reply);
  // AU1.shell.F7 (openFloorDraft): BeginFloorConversation for a typed draft
  // whose source page is admitted on the floor-focus paths (feed and chat
  // family) instead of the feed paths only. A browser-read link can use
  // the same draft lease without requiring a page gesture.
  void BeginFloorPageDraft(content::RenderFrameHost& source,
                           FeedStarter starter,
                           std::optional<GURL> landing_url,
                           base::OnceCallback<void(bool)> reply);
  void BeginFloorConversationInternal(
      content::RenderFrameHost& source,
      const std::string& loom_kind,
      const std::string& id,
      std::optional<FeedStarter> starter,
      bool blank_starter,
      bool consume_activation,
      bool browser_chrome_draft,
      const std::optional<startup::WindowScopeAuthority>& capture_scope,
      base::OnceCallback<void(bool)> reply,
      base::RepeatingCallback<bool()> capture_current = {},
      bool floor_page_source = false,
      mojom::ComposerTabCapturePtr screen_capture = nullptr,
      std::optional<GURL> landing_url = std::nullopt);
#if BUILDFLAG(IS_MAC)
  bool BeginScreenAsk(helpers::ScreenAction action);
  bool ScreenAskIsCurrent(
      content::WeakDocumentPtr source,
      const base::UnguessableToken& revision,
      const FeedAuthority& authority,
      const scoped_refptr<menus::VisibleTabCaptureCancellation>& cancellation);
#endif
  void BeginMeetingQuickChat(content::RenderFrameHost& source,
                             const std::string& thread_id,
                             base::RepeatingCallback<bool()> capture_current,
                             base::OnceCallback<void(bool)> reply);
  void RevalidateNativeMeetingQuickChat();
  enum class FloorConversationCompletion {
    kConversation,
    kPrepareLink,
    kFinishLink,
    kCommitLink,
  };
  bool FinishFloorConversation(const std::string& request_id,
                               bool accepted,
                               FloorConversationCompletion completion);
  void PrepareFloorLinkDraft(const std::string& request_id,
                             PrepareFloorLinkDraftCallback reply) override;
  void FinishFloorLinkDraft(const std::string& request_id,
                            bool ready,
                            FinishFloorLinkDraftCallback reply) override;
  void CommitFloorLinkDraft(const std::string& request_id,
                            const std::string& delivery_token,
                            CommitFloorLinkDraftCallback reply) override;
  void FinishFeedConversation(const std::string& request_id,
                              bool accepted) override;
  void ValidateAskAcrossGroup(const std::string& request_id,
                              const std::string& group_token,
                              ValidateAskAcrossGroupCallback reply) override;
  void PrepareStudioDraft(const std::string& request_id,
                          PrepareStudioDraftCallback reply) override;
  void FinishStudioDraft(const std::string& request_id,
                         bool delivered,
                         FinishStudioDraftCallback reply) override;
  void ResolveFeedConversation(bool accepted);
  void SelectionFor(content::RenderFrameHost* frame, std::u16string_view text);
  bool HasUserAction();
  bool OpenMatch(const AutocompleteMatch& match,
                 bool switch_tabs,
                 bool split = false);
  bool OpenWebSearch(const std::string& text);

  void Probe(ProbeCallback reply) override;
  void SetClient(mojo::PendingRemote<mojom::ComposerClient> client) override;
  void GetState(GetStateCallback reply) override;
  void QueueStartupDev(const std::string& revision,
                       const std::string& principal,
                       const std::string& workspace,
                       const std::string& project_id,
                       const std::string& text,
                       QueueStartupDevCallback reply) override;
  void ReadRecovery(ReadRecoveryCallback reply) override;
  void RetryRecovery(const std::string& ticket,
                     RetryRecoveryCallback reply) override;
  void Navigate(const std::string& text) override;
  void NewTab() override;
  void Back() override;
  void Forward() override;
  void Reload() override;
  void Stop() override;
  void Suggest(const std::string& text, SuggestCallback reply) override;
  void ActivateSuggestion(const std::string& url) override;
  void EditGo(const std::string& text,
              uint32_t selection_start,
              uint32_t selection_end,
              bool composing,
              const std::string& keyword,
              EditGoCallback reply) override;
  void AcceptGoMatch(const std::string& edit_token,
                     AcceptGoMatchCallback reply) override;
  void EndGoEdit() override;
  void SubmitGo(const std::string& text, const std::string& keyword) override;
  void SearchWeb(const std::string& text, SearchWebCallback reply) override;
  void OpenDevStudio(const std::string& project,
                     const std::optional<std::string>& task,
                     OpenDevStudioCallback reply) override;
  void OpenDevStudioPreview(const std::string& project,
                            const std::string& task,
                            OpenDevStudioPreviewCallback reply) override;
  void OpenDevStudioDiff(const std::string& project,
                         const std::string& task,
                         const std::string& request_id,
                         OpenDevStudioDiffCallback reply) override;
  void OpenDevStudioTerminal(const std::string& project,
                             const std::string& task,
                             const std::string& thread,
                             const std::optional<std::string>& terminal_session,
                             OpenDevStudioTerminalCallback reply) override;
  void OpenDevStudioAt(const std::string& project,
                       const std::optional<std::string>& task,
                       bool show_preview,
                       const std::string& diff_request_id,
                       const DevStudioTerminalTarget& terminal,
                       OpenDevStudioCallback reply);
#if BUILDFLAG(IS_MAC)
  void OpenDevStudioWithoutWindow(PanelGrant panel_grant,
                                  std::string project,
                                  std::string task_id,
                                  bool show_preview,
                                  std::string diff_request_id,
                                  DevStudioTerminalTarget terminal,
                                  OpenDevStudioCallback reply);
#endif
#if BUILDFLAG(IS_LINUX)
  BrowserWindowInterface* CurrentLinuxStudioSource(
      const content::WeakDocumentPtr& source,
      base::UnguessableToken revision,
      uint64_t mode_revision,
      bool require_workspace = false);
  void OpenBoundLinuxStudio(BrowserWindowInterface& window,
                            content::WeakDocumentPtr source,
                            std::string project,
                            std::string task,
                            bool show_preview,
                            std::string diff_request,
                            DevStudioTerminalTarget terminal,
                            OpenDevStudioCallback reply);
  void OnLinuxStudioAdmission(content::WeakDocumentPtr source,
                              base::UnguessableToken revision,
                              uint64_t mode_revision,
                              std::string grant,
                              startup::Scope scope,
                              std::string project,
                              std::string task,
                              bool show_preview,
                              OpenDevStudioCallback reply,
                              std::optional<LinuxStudioAdmission> admission);
#endif
  void OpenDrawOverlay(OpenDrawOverlayCallback reply) override;
  void SetGoKeyword(const std::string& keyword) override;
  void OpenTypedInput(const std::string& text, const std::string& keyword);
  bool ShowGoEditMenu(const content::ContextMenuParams& params);
  bool IsCurrentGoEditor(base::UnguessableToken target);
  void PasteAndGo(base::UnguessableToken target, std::u16string text);
  void DragGoSite(const std::string& presentation) override;
  void SetDockAtTop(bool at_top) override;
  void SetMode(mojom::ComposerMode mode,
               mojom::ComposerMotion motion,
               const std::optional<std::string>& tab_revision) override;
  void ReportGoAnchors(
      const std::string& presentation,
      std::vector<mojom::ComposerGoAnchorPtr> anchors) override;
  void ActivateGoControl(const std::string& presentation,
                         uint32_t id,
                         mojom::ComposerGoTrigger trigger) override;
  void FocusPage() override;
  void FocusDock() override;
  void ShowPageInfo() override;
  void ReportHeight(uint32_t css_pixels) override;
  void ReportDockWidth(uint32_t css_pixels) override;
  void ReportAddressAnchor(mojom::ComposerDockRegionPtr anchor) override;
  void ReportStudioModeAnchor(const std::string& tab_revision,
                              mojom::ComposerDockRegionPtr anchor) override;
  void PublishToolbarMode();
  bool SendGlance(uint32_t idea);
  void ReportDockRegions(
      std::vector<mojom::ComposerDockRegionPtr> regions) override;
  void ReportPanelExpanded(bool expanded) override;
  void ReportPanelEnvelope(uint32_t height,
                           uint32_t above,
                           bool quick_chat_open) override;
  void GetPanelRoom(GetPanelRoomCallback reply) override;
  void AdjustPanelPosition(bool reset) override;
  void ReportPanelVoice(bool dictate,
                        bool active,
                        bool speaking,
                        mojom::ComposerPanelFace resting_face) override;
  void SendPanelRoom(mojom::ComposerPanelRoomPtr room);

  void FinishSuggestions();
  void QueryRecentPlaces();
  void FinishRecentPlaces(history::QueryResults results);
  void CancelSuggestions();
  void OnResultChanged(AutocompleteController* controller,
                       bool default_match_changed) override;
  void OnAutocompleteStopTimerTriggered(
      const AutocompleteInput& input) override;
  void OnTabStripModelChanged(
      TabStripModel* model,
      const TabStripModelChange& change,
      const TabStripSelectionChange& selection) override;
  void OnTabStripModelDestroyed(TabStripModel* model) override;
  void OnBrowserCreated(BrowserWindowInterface* browser) override;
  void OnBrowserClosed(BrowserWindowInterface* browser) override;
  void OnBrowserActivated(BrowserWindowInterface* browser) override;
  void OnBrowserDeactivated(BrowserWindowInterface* browser) override;
  void DidStartNavigation(content::NavigationHandle* navigation) override;
  void DidFinishNavigation(content::NavigationHandle* navigation) override;
  void DidStartLoading() override;
  void DidStopLoading() override;
  void TitleWasSet(content::NavigationEntry* entry) override;
  void DidChangeVisibleSecurityState() override;
  void OnTextSelectionChanged(content::RenderFrameHost* frame,
                              std::u16string_view text) override;
  void OnFocusChangedInPage(
      const content::FocusedNodeDetails& details) override;
  void DidGetUserInteraction(const blink::WebInputEvent& event) override;
  void OnNoAiChanged(base::WeakPtr<content::WebContents> contents);

  mojom::ComposerMode mode_ = mojom::ComposerMode::kGo;
  content::WeakDocumentPtr studio_mode_document_;
  std::optional<int64_t> pending_mode_navigation_;
  mojom::ComposerMotion motion_ = mojom::ComposerMotion::kStill;
  uint64_t generation_ = 0;
#if BUILDFLAG(IS_MAC)
  struct PreviewLookup {
    CommittedVibeDevPreviewProof proof;
    std::optional<startup::WorkspaceRoster> personal_roster;
  };
  struct CommittedPreview {
    content::WeakDocumentPtr document;
    FeedAuthority authority;
    PreviewLookup lookup;
    GURL origin;
    base::Time navigation_start;
    base::TimeTicks valid_until;
    bool renewal_pending = false;
    bool expiry_announced = false;
  };
  void ResolveCommittedPreview(content::NavigationHandle& navigation);
  bool IsCommittedPreviewCurrent(const CommittedPreview& preview);
  void RenewCommittedPreview();
  void FinishCommittedPreviewRenewal(
      base::UnguessableToken revision,
      std::optional<CommittedVibeDevPreviewProof> proof);
  void ClearCommittedPreview();
  std::optional<CommittedPreview> committed_preview_;
  base::RepeatingTimer preview_timer_;
  struct RecoveryTicket {
    std::string supervisor_generation;
    std::string token;
  };
  gfx::Rect studio_mode_anchor_;
  std::optional<base::UnguessableToken> picked_preview_revision_;
  uint64_t recovery_epoch_ = 0;
  std::optional<RecoveryTicket> recovery_ticket_;
#endif
  // One registration per navigation ID accepted by this document service.
  std::vector<int64_t> startup_dev_sources_;
  std::optional<base::UnguessableToken> startup_workspace_key_;
  base::UnguessableToken context_token_ = base::UnguessableToken::Create();
  base::UnguessableToken tab_revision_ = base::UnguessableToken::Create();
  // Cancels a running "+ Context" capture when the tab or context changes.
  scoped_refptr<menus::VisibleTabCaptureCancellation> tab_view_cancellation_;
  // The tab revision whose selection the person asked to share. Empty until
  // a gesture arms it; any context change clears it.
  std::string selection_armed_revision_;
  std::optional<FeedAuthority> selection_authority_;
  base::UnguessableToken go_edit_session_ = base::UnguessableToken::Create();
  mojo::Remote<mojom::ComposerClient> client_;
  raw_ptr<TabStripModel> tabs_ = nullptr;
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver>
      browsers_{this};
  base::CallbackListSubscription no_ai_subscription_;
  PrefChangeRegistrar dock_pref_;
  std::unique_ptr<AutocompleteController> autocomplete_;
  base::ScopedObservation<AutocompleteController,
                          AutocompleteController::Observer>
      suggestions_{this};
  SuggestCallback suggestion_reply_;
  base::CancelableTaskTracker recent_places_task_;
  bool recent_places_pending_ = false;
  std::vector<std::pair<std::string, AutocompleteMatch>> sent_matches_;
  std::u16string keyword_;
  bool composing_ = false;
  bool mode_seen_ = false;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  bool opening_dev_studio_ = false;
  uint64_t dev_studio_mode_revision_ = 0;
#endif
  uint32_t pending_height_ = 0;
  std::optional<uint32_t> pending_above_;
  bool pending_quick_chat_open_ = false;
  struct PendingFeedConversation {
    base::UnguessableToken id;
    base::UnguessableToken tab_revision;
    content::WeakDocumentPtr source;
    bool loom;
    FeedAuthority authority;
    base::Time deadline;
    bool is_starter;
    bool blank_starter;
    base::OnceCallback<void(bool)> reply;
    std::optional<uint64_t> ask_capture_request;
    // Ask-across only (AU1.shell.SC15): the exact admitted group that rode in
    // with the starter, copied here when the pending conversation is staged.
    std::optional<std::vector<AskAcrossDraftMember>> ask_across_members;
    tab_groups::TabGroupPurposeKind ask_across_kind =
        tab_groups::TabGroupPurposeKind::kLoose;
    std::string ask_across_purpose_id;
    std::optional<GURL> studio_draft_url = std::nullopt;
    bool studio_draft_reserved = false;
    bool from_browser_chrome = false;
    base::RepeatingCallback<bool()> capture_current;
    // AU1.shell.F7: the source page was admitted on the floor-focus paths.
    bool floor_page_source = false;
    std::optional<GURL> landing_url = std::nullopt;
    enum class LinkDraftState { kOffered, kReserved, kReadyToCommit };
    LinkDraftState link_draft_state = LinkDraftState::kOffered;
    std::string link_draft_delivery_token = {};
  };
  struct CapturedAsk {
    std::string id;
    std::string generation;
    FeedAuthority authority;
    base::WeakPtr<BrowserWindowInterface> browser;
    bool read = false;
  };
  std::optional<CapturedAsk> captured_ask_;
  std::optional<PendingFeedConversation> pending_feed_;
  std::optional<AskAcrossGroupLease> active_ask_across_group_;
  base::OneShotTimer feed_timer_;
  struct PendingRunBarRequest {
    base::UnguessableToken id;
    base::UnguessableToken tab_revision;
    content::WeakDocumentPtr source;
    GURL url;
    FeedAuthority authority;
    mojom::ComposerMode mode;
    base::Time deadline;
    base::OnceCallback<void(bool)> reply;
  };
  std::optional<PendingRunBarRequest> pending_run_bar_;
  base::OneShotTimer run_bar_timer_;
  FloorConversationSourceObserver floor_source_{
      base::BindRepeating(&ComposerDocument::ResolveFeedConversation,
                          base::Unretained(this),
                          false)};
  using TapeAuthority = std::variant<FeedAuthority, base::UnguessableToken>;
  struct TapeRun {
    automation::TabKey tab;
    base::UnguessableToken revision;
    TapeAuthority authority;
    std::string lane;
    std::string execution_id;
    bool ended = false;
  };
  std::optional<TapeRun> tape_run_;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  scoped_refptr<startup::CustodyLiveness> tape_branch_source_;
  bool tape_branch_pending_ = false;
#endif
#if BUILDFLAG(IS_LINUX)
  struct LinuxTapeSource {
    LinuxTapeSource(base::WeakPtr<BrowserWindowInterface> window,
                    std::string revision,
                    base::UnguessableToken key,
                    uint64_t route_revision,
                    std::string lane,
                    std::string task,
                    std::string execution)
        : window(std::move(window)),
          revision(std::move(revision)),
          key(key),
          route_revision(route_revision),
          lane(std::move(lane)),
          tape(std::move(task), std::move(execution)) {}
    ~LinuxTapeSource() { live->data.store(false); }

    const base::WeakPtr<BrowserWindowInterface> window;
    const std::string revision;
    const base::UnguessableToken key;
    const uint64_t route_revision;
    const std::string lane;
    startup::LinuxWorkspaceTape tape;
    const scoped_refptr<startup::CustodyLiveness> live =
        base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
  };
  using LinuxTapeReply = ReadLinuxWorkspaceTapePageCallback;
  using LinuxTapeProjection =
      base::OnceCallback<std::string(startup::LinuxWorkspaceTape&,
                                     const credential::InboundHttp&)>;
  LinuxTapeSource* CurrentLinuxTape(std::string_view revision,
                                    std::string_view execution);
  void RunLinuxTapeRequest(LinuxTapeSource& source,
                           std::string path,
                           std::string body,
                           LinuxTapeProjection project,
                           LinuxTapeReply reply);

  std::unique_ptr<LinuxTapeSource> linux_tape_;
  bool linux_tape_read_pending_ = false;
  bool linux_tape_keep_pending_ = false;
  size_t linux_tape_requests_pending_ = 0;
#endif
  bool observing_tape_runs_ = false;
  base::CallbackListSubscription tape_control_subscription_;
#if BUILDFLAG(IS_MAC)
  base::WeakPtr<drop_lite::DropLiteDocument> mounted_drop_mic_;
  base::CallbackListSubscription drop_mic_subscription_;
  uint64_t displayed_run_scope_listener_ = 0;
#endif
  std::optional<FeedAuthority> runs_attention_authority_;
  std::optional<shell::TutorPageCoach> tutor_page_coach_;
  content::WeakDocumentPtr tutor_page_coach_document_;
  std::optional<FeedAuthority> tutor_page_coach_authority_;
#if BUILDFLAG(IS_MAC)
  // A bound Workspace paints its own Stage cue. This session has no HUD or
  // Wheel callback and cannot publish the cue to another profile's Tape.
  std::unique_ptr<shell::TutorCoachOverlay> workspace_coach_overlay_;
  std::unique_ptr<shell::DecliningDrawTutorEngine> workspace_coach_engine_;
  std::unique_ptr<shell::DrawTutorSession> workspace_coach_session_;
#endif
  base::OneShotTimer tutor_page_coach_expiry_;
  base::RepeatingTimer tutor_page_coach_sampler_;
  uint64_t tutor_page_coach_generation_ = 0;
  bool tutor_page_coach_pending_ = false;
  bool tutor_page_coach_painted_ = false;
  base::WeakPtrFactory<ComposerDocument> weak_factory_{this};
};

ComposerDocument::ComposerDocument(
    content::RenderFrameHost& frame,
    mojo::PendingReceiver<mojom::ComposerHost> receiver,
    base::SelfDeletingPassKey key)
    : DocumentService(frame, std::move(receiver), key) {}

ComposerDocument::~ComposerDocument() {
  ResetTapeRun();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (tape_branch_source_) {
    tape_branch_source_->data.store(false);
  }
#endif
  StopTutorPageCoach();
  if (!startup_dev_sources_.empty()) {
    const auto profile_key = reinterpret_cast<uintptr_t>(GetProfile());
    for (const int64_t navigation : startup_dev_sources_) {
      if (startup_workspace_key_) {
        startup::GetStartupSession().RetireWorkspaceQueuedDevSource(
            *startup_workspace_key_, navigation);
      } else {
        startup::GetStartupSession().RetireQueuedDevSource(profile_key,
                                                           navigation);
      }
    }
  }
  tape_control_subscription_ = {};
  if (observing_tape_runs_) {
    if (auto* host = automation::GetBrowserAutomationHost()) {
      host->registry().observers().RemoveStatusObserver(this);
    }
  }
  ClearPageTextPermits();
  DisconnectClient();
}

ComposerSession* ComposerDocument::CurrentSession() {
  auto* session = AdmittedSession(render_frame_host());
  if (!session || !client_.is_bound() || session->generation != generation_) {
    return nullptr;
  }
  return session;
}

content::WebContents* ComposerDocument::ActiveTab() {
  auto* session = CurrentSession();
  return session && session->browser && tabs_ ? tabs_->GetActiveWebContents()
                                              : nullptr;
}

Profile* ComposerDocument::GetProfile() {
  return Profile::FromBrowserContext(render_frame_host().GetBrowserContext());
}

void ComposerDocument::Probe(ProbeCallback reply) {
  auto* session = AdmittedSession(render_frame_host());
  std::move(reply).Run(session != nullptr, session && session->IsPanel());
}

bool ComposerDocument::IsCurrentStartupFloor() {
  auto* session = CurrentSession();
  if (!session || session->IsPanel() || !session->browser ||
      !session->IsInteractive() || session->browser->IsDeleteScheduled()) {
    return false;
  }
  // A bound Workspace window uses the live per-window session for its queue.
#if BUILDFLAG(IS_MAC)
  if (startup::RequiresWorkspaceWindowSession(*session->browser) &&
      !startup::WorkspaceSessionForWindow(*session->browser)) {
    return false;
  }
#elif BUILDFLAG(IS_LINUX)
  const auto* init = BrowserInitState::From(session->browser.get());
  if (!init ||
      (init->RequiresMagicanWorkspaceSession() &&
       !startup::LinuxWorkspaceWindowSession::CurrentKey(*session->browser))) {
    return false;
  }
#endif
  const auto owner = FloorOwners().find(session->browser->GetSessionID().id());
  auto* contents =
      content::WebContents::FromRenderFrameHost(&render_frame_host());
  return owner != FloorOwners().end() && owner->second == session && contents &&
         !contents->GetController().GetPendingEntry();
}

std::optional<startup::Scope> ComposerDocument::StartupDevScope() {
  auto* contents =
      content::WebContents::FromRenderFrameHost(&render_frame_host());
  if (!IsCurrentStartupFloor() || !contents ||
      contents->GetVisibility() != content::Visibility::VISIBLE) {
    return std::nullopt;
  }
  const auto policy = ReadModePolicy(ActiveTab());
  if (!policy || !ModeAllowed(*policy, mojom::ComposerMode::kDev)) {
    return std::nullopt;
  }
  auto* session = CurrentSession();
#if BUILDFLAG(IS_MAC)
  if (session && session->browser &&
      startup::RequiresWorkspaceWindowSession(*session->browser)) {
    auto workspace = startup::WorkspaceSessionForWindow(*session->browser);
    return workspace ? std::optional(startup::Scope{
                           workspace->roster().login_scope.principal,
                           workspace->workspace().id})
                     : std::nullopt;
  }
#elif BUILDFLAG(IS_LINUX)
  if (session && session->browser) {
    const auto* init = BrowserInitState::From(session->browser.get());
    if (init && init->RequiresMagicanWorkspaceSession()) {
      if (!init->magican_workspace() ||
          !startup::LinuxWorkspaceWindowSession::CurrentKey(
              *session->browser)) {
        return std::nullopt;
      }
      return startup::Scope{init->magican_workspace()->principal,
                            init->magican_workspace()->workspace_id};
    }
  }
#endif
  return startup::GetStartupSession().VerifiedScope(
      reinterpret_cast<uintptr_t>(GetProfile()));
}

#if BUILDFLAG(IS_MAC)
void ComposerDocument::RevokeRecoveryTicket() {
  ++recovery_epoch_;
  recovery_ticket_.reset();
}

void ComposerDocument::OnRecoveryStatus(uint64_t document_generation,
                                        uint64_t recovery_epoch,
                                        ReadRecoveryCallback reply,
                                        std::string status) {
  if (generation_ != document_generation || recovery_epoch_ != recovery_epoch ||
      !IsCurrentStartupFloor()) {
    std::move(reply).Run(std::string());
    return;
  }
  auto parsed = base::JSONReader::ReadDict(status, base::JSON_PARSE_RFC);
  if (!parsed) {
    std::move(reply).Run(std::string());
    return;
  }
  const auto* state = parsed->FindString("state");
  const auto* supervisor_generation = parsed->FindString("generation");
  if (state && *state == "exhausted" && supervisor_generation) {
    if (!recovery_ticket_ ||
        recovery_ticket_->supervisor_generation != *supervisor_generation) {
      recovery_ticket_ = RecoveryTicket{
          *supervisor_generation, base::UnguessableToken::Create().ToString()};
    }
    parsed->Set("retryTicket", recovery_ticket_->token);
  } else {
    RevokeRecoveryTicket();
  }
  std::move(reply).Run(base::WriteJson(*parsed).value_or(std::string()));
}
#endif

void ComposerDocument::QueueStartupDev(const std::string& revision,
                                       const std::string& principal,
                                       const std::string& workspace,
                                       const std::string& project_id,
                                       const std::string& text,
                                       QueueStartupDevCallback reply) {
  auto& frame = render_frame_host();
  const auto scope = StartupDevScope();
  // Availability is published even before Dev is selected. A queued Dev
  // request belongs to the active Dev editor, not another mode that happens
  // to allow switching to Dev.
  if (mode_ == mojom::ComposerMode::kDev && scope &&
      scope->principal == principal && scope->workspace == workspace &&
      revision == tab_revision_.ToString() &&
      frame.ConsumeTransientUserActivation()) {
    startup::StartupDocument document;
    document.profile_key = reinterpret_cast<uintptr_t>(GetProfile());
    document.navigation_id = frame.GetNavigationId();
    document.primary_main_frame = frame.IsInPrimaryMainFrame();
    document.visible = true;
    document.origin = frame.GetLastCommittedOrigin().Serialize();
    document.path = std::string(frame.GetLastCommittedURL().path());
    if (auto* session = CurrentSession(); session && session->browser) {
#if BUILDFLAG(IS_MAC)
      if (startup::RequiresWorkspaceWindowSession(*session->browser)) {
        document.off_the_record = true;
      }
      auto workspace = startup::WorkspaceSessionForWindow(*session->browser);
      const auto* init = BrowserInitState::From(session->browser.get());
      if (workspace && init) {
        document.workspace_window_key = init->magican_workspace_session_key();
        document.workspace_scope =
            startup::Scope{workspace->roster().login_scope.principal,
                           workspace->workspace().id};
      }
#elif BUILDFLAG(IS_LINUX)
      const auto* init = BrowserInitState::From(session->browser.get());
      if (init && init->RequiresMagicanWorkspaceSession()) {
        document.off_the_record = true;
      }
      auto key =
          startup::LinuxWorkspaceWindowSession::CurrentKey(*session->browser);
      if (init && init->magican_workspace() && key) {
        document.workspace_window_key = *key;
        document.workspace_scope =
            startup::Scope{init->magican_workspace()->principal,
                           init->magican_workspace()->workspace_id};
      }
#endif
    }
    if (startup::GetStartupSession().EnqueueStartupFloorDev(document, *scope,
                                                            project_id, text)) {
      startup_workspace_key_ = document.workspace_window_key;
      if (!std::ranges::contains(startup_dev_sources_,
                                 document.navigation_id)) {
        startup_dev_sources_.push_back(document.navigation_id);
      }
      std::move(reply).Run(true);
      return;
    }
  }
  std::move(reply).Run(false);
}

void ComposerDocument::ReadRecovery(ReadRecoveryCallback reply) {
#if BUILDFLAG(IS_MAC)
  if (IsCurrentStartupFloor()) {
    runtime::RuntimeLifecycleService::GetInstance().ReadFeedRecovery(
        base::BindOnce(&ComposerDocument::OnRecoveryStatus,
                       weak_factory_.GetWeakPtr(), generation_, recovery_epoch_,
                       std::move(reply)));
    return;
  }
  RevokeRecoveryTicket();
#endif
  std::move(reply).Run(std::string());
}

void ComposerDocument::RetryRecovery(const std::string& ticket,
                                     RetryRecoveryCallback reply) {
#if BUILDFLAG(IS_MAC)
  if (!IsCurrentStartupFloor()) {
    RevokeRecoveryTicket();
  } else if (recovery_ticket_ && recovery_ticket_->token == ticket &&
             render_frame_host().ConsumeTransientUserActivation()) {
    // Consume before dispatch. This call conveys only one restart, with the
    // supervisor making the final exhausted-and-generation check.
    auto supervisor_generation =
        std::move(recovery_ticket_->supervisor_generation);
    RevokeRecoveryTicket();
    runtime::RuntimeLifecycleService::GetInstance().RetryFeedRecovery(
        std::move(supervisor_generation),
        base::BindOnce(
            [](base::WeakPtr<ComposerDocument> self,
               uint64_t document_generation, uint64_t recovery_epoch,
               RetryRecoveryCallback reply, bool accepted) {
              std::move(reply).Run(accepted && self &&
                                   self->generation_ == document_generation &&
                                   self->recovery_epoch_ == recovery_epoch &&
                                   self->IsCurrentStartupFloor());
            },
            weak_factory_.GetWeakPtr(), generation_, recovery_epoch_,
            std::move(reply)));
    return;
  }
#endif
  std::move(reply).Run(false);
}

void ComposerDocument::SetClient(
    mojo::PendingRemote<mojom::ComposerClient> client) {
  auto* session = AdmittedSession(render_frame_host());
  if (!session || !client.is_valid() || client_.is_bound()) {
    return;
  }
  client_.Bind(std::move(client));
  generation_ = ++session->generation;
#if BUILDFLAG(IS_MAC)
  session->live_ptt_hold.reset();
#endif
  client_.set_disconnect_handler(base::BindOnce(
      &ComposerDocument::DisconnectClient, weak_factory_.GetWeakPtr()));
  session->focus = base::BindRepeating(
      [](base::WeakPtr<ComposerDocument> document,
         mojom::ComposerFocusReason reason) {
        return document && document->SendFocus(reason);
      },
      weak_factory_.GetWeakPtr());
  if (!session->IsPanel()) {
    session->runs_attention = base::BindRepeating(
        &ComposerDocument::SetRunsAttention, weak_factory_.GetWeakPtr());
    session->glance = base::BindRepeating(
        [](base::WeakPtr<ComposerDocument> document, uint32_t idea) {
          return document && document->SendGlance(idea);
        },
        weak_factory_.GetWeakPtr());
    session->select_conversation = base::BindRepeating(
        [](base::WeakPtr<ComposerDocument> document,
           content::RenderFrameHost& source, const std::string& loom_kind,
           const std::string& id, std::optional<FeedStarter> starter,
           bool blank_starter, base::OnceCallback<void(bool)> reply) {
          if (!document) {
            std::move(reply).Run(false);
            return;
          }
          // Default arguments are unavailable through a bound member pointer,
          // so the floor draft is spelled out as a typed selection here.
          document->BeginFloorConversation(source, loom_kind, id,
                                           std::move(starter), blank_starter,
                                           std::move(reply),
                                           /*browser_chrome_draft=*/false);
        },
        weak_factory_.GetWeakPtr());
    session->offer_meeting_quick_chat = base::BindRepeating(
        &ComposerDocument::BeginMeetingQuickChat, weak_factory_.GetWeakPtr());
    session->revalidate_meeting_quick_chat =
        base::BindRepeating(&ComposerDocument::RevalidateNativeMeetingQuickChat,
                            weak_factory_.GetWeakPtr());
    session->offer_captured_ask = base::BindRepeating(
        &ComposerDocument::BeginCapturedAsk, weak_factory_.GetWeakPtr());
    session->offer_dictated_draft = base::BindRepeating(
        &ComposerDocument::BeginDictatedFloorDraft, weak_factory_.GetWeakPtr());
    session->offer_floor_page_draft = base::BindRepeating(
        &ComposerDocument::BeginFloorPageDraft, weak_factory_.GetWeakPtr());
    session->offer_omnibox_draft = base::BindRepeating(
        &ComposerDocument::BeginOmniboxDraft, weak_factory_.GetWeakPtr());
#if BUILDFLAG(IS_MAC)
    session->offer_screen_ask = base::BindRepeating(
        [](base::WeakPtr<ComposerDocument> document,
           helpers::ScreenAction action) {
          return document && document->BeginScreenAsk(action);
        },
        weak_factory_.GetWeakPtr());
#endif
    session->offer_ask_across_draft = base::BindRepeating(
        &ComposerDocument::BeginAskAcrossDraft, weak_factory_.GetWeakPtr());
    session->request_mode = base::BindRepeating(
        &ComposerDocument::BeginModeRequest, weak_factory_.GetWeakPtr());
    session->open_run_bar = base::BindRepeating(&ComposerDocument::OpenRunBar,
                                                weak_factory_.GetWeakPtr());
    session->focus_hosted_start = base::BindRepeating(
        [](base::WeakPtr<ComposerDocument> document,
           content::RenderFrameHost& source) {
          return document && document->FocusHostedStart(source);
        },
        weak_factory_.GetWeakPtr());
#if BUILDFLAG(IS_MAC)
    session->studio_reply_ready = base::BindRepeating(
        [](base::WeakPtr<ComposerDocument> document,
           content::RenderFrameHost& source) {
          return document && document->StudioReplyReady(source);
        },
        weak_factory_.GetWeakPtr());
    session->focus_studio_reply = base::BindRepeating(
        [](base::WeakPtr<ComposerDocument> document,
           content::RenderFrameHost& source) {
          return document && document->FocusStudioReply(source);
        },
        weak_factory_.GetWeakPtr());
    session->pick_studio_element = base::BindRepeating(
        [](base::WeakPtr<ComposerDocument> document,
           content::RenderFrameHost& source, double x, double y,
           base::OnceCallback<void(bool)> reply) {
          if (!document) {
            std::move(reply).Run(false);
            return;
          }
          document->PickStudioElement(source, x, y, std::move(reply));
        },
        weak_factory_.GetWeakPtr());
    session->offer_studio_draft = base::BindRepeating(
        [](base::WeakPtr<ComposerDocument> document,
           content::RenderFrameHost& source, const std::string& text,
           const std::string& context_json,
           base::OnceCallback<void(bool)> reply) {
          if (!document) {
            std::move(reply).Run(false);
            return;
          }
          document->BeginStudioDraft(source, text, context_json,
                                     std::move(reply));
        },
        weak_factory_.GetWeakPtr());
#endif
  }
  if (auto* collection = GlobalBrowserCollection::GetInstance()) {
    browsers_.Observe(collection);
  }
  session->go_edit_menu = base::BindRepeating(
      [](base::WeakPtr<ComposerDocument> document,
         const content::ContextMenuParams& params) {
        return document && document->ShowGoEditMenu(params);
      },
      weak_factory_.GetWeakPtr());
  if (session->IsPanel()) {
    session->publish_panel_room = base::BindRepeating(
        &ComposerDocument::SendPanelRoom, weak_factory_.GetWeakPtr());
    session->panel_visibility_changed =
        base::BindRepeating(&ComposerDocument::OnPanelVisibilityChanged,
                            weak_factory_.GetWeakPtr());
  }
  tabs_ = session->browser ? session->browser->GetTabStripModel() : nullptr;
  if (tabs_) {
    tabs_->AddObserver(this);
  }
  no_ai_subscription_ = ObserveNoAiTabChanges(base::BindRepeating(
      &ComposerDocument::OnNoAiChanged, weak_factory_.GetWeakPtr()));
#if BUILDFLAG(IS_MAC)
  if (!session->IsPanel()) {
    displayed_run_scope_listener_ =
        startup::GetStartupSession().AddListener(base::BindRepeating(
            [](base::WeakPtr<ComposerDocument> doc, uintptr_t profile_key,
               bool auth_lost) {
              if (doc && auth_lost &&
                  profile_key ==
                      reinterpret_cast<uintptr_t>(doc->GetProfile())) {
                doc->ReportDisplayedRun(doc->tab_revision_.ToString(), {});
              }
            },
            weak_factory_.GetWeakPtr()));
    drop_mic_subscription_ =
        drop_lite::DropLiteDocument::Observe(base::BindRepeating(
            [](base::WeakPtr<ComposerDocument> doc,
               content::WebContents* changed) {
              if (doc && doc->ActiveTab() == changed) {
                doc->PublishState();
              }
            },
            weak_factory_.GetWeakPtr()));
  }
#endif
  dock_pref_.Init(GetProfile()->GetPrefs());
  dock_pref_.Add(prefs::kMagicanComposerAtTop,
                 base::BindRepeating(&ComposerDocument::PublishState,
                                     weak_factory_.GetWeakPtr()));
#if BUILDFLAG(IS_MAC)
  dock_pref_.Add(prefs::kDisableScreenshots,
                 base::BindRepeating(
                     [](base::WeakPtr<ComposerDocument> document) {
                       if (document && document->tab_view_cancellation_) {
                         document->tab_view_cancellation_->data.Set();
                       }
                     },
                     weak_factory_.GetWeakPtr()));
#endif
  WatchActiveTab();
  if (session->IsPanel() && session->panel_visible) {
    OnPanelVisibilityChanged();
  }
  // A client from an older packaged UI can connect without implementing Go.
  // Keep the stock browser controls until this document reports its mode.
}

void ComposerDocument::DisconnectClient() {
  CancelRunBarRequest();
  StopTutorPageCoach();
#if BUILDFLAG(IS_MAC)
  if (tab_view_cancellation_) {
    tab_view_cancellation_->data.Set();
  }
  drop_mic_subscription_ = {};
  if (displayed_run_scope_listener_) {
    startup::GetStartupSession().RemoveListener(
        std::exchange(displayed_run_scope_listener_, 0));
  }
  ReleaseDropMic();
  RevokeRecoveryTicket();
  if (auto* session = CurrentSession()) {
    CancelComposerLivePtt(session->GetWebContents());
  }
#endif
  ResolveFeedConversation(false);
  ReleaseCapturedAsk();
  auto* contents =
      content::WebContents::FromRenderFrameHost(&render_frame_host());
  auto* session =
      contents ? ComposerSession::FromWebContents(contents) : nullptr;
  const bool active =
      client_.is_bound() && session && generation_ == session->generation;
  client_.reset();
  runs_attention_authority_.reset();
  browsers_.Reset();
  if (tabs_) {
    std::exchange(tabs_, nullptr)->RemoveObserver(this);
  }
  Observe(nullptr);
  no_ai_subscription_ = {};
  dock_pref_.Reset();
  EndGoEdit();
  suggestions_.Reset();
  autocomplete_.reset();
  if (active) {
    if (session->publish_displayed_run) {
      session->publish_displayed_run.Run({});
    }
    if (session->go_chrome) {
      session->go_chrome->SetTarget(nullptr, nullptr, true, {});
    }
    session->focus.Reset();
    session->glance.Reset();
    session->runs_attention.Reset();
    session->select_conversation.Reset();
    session->offer_meeting_quick_chat.Reset();
    session->offer_dictated_draft.Reset();
    session->offer_floor_page_draft.Reset();
    session->revalidate_meeting_quick_chat.Reset();
    session->offer_captured_ask.Reset();
    session->offer_omnibox_draft.Reset();
#if BUILDFLAG(IS_MAC)
    session->offer_screen_ask.Reset();
#endif
    session->offer_ask_across_draft.Reset();
    session->request_mode.Reset();
    session->open_run_bar.Reset();
    session->focus_hosted_start.Reset();
#if BUILDFLAG(IS_MAC)
    session->studio_reply_ready.Reset();
    session->focus_studio_reply.Reset();
    session->pick_studio_element.Reset();
    session->offer_studio_draft.Reset();
#endif
    session->go_edit_menu.Reset();
    session->panel_visibility_changed.Reset();
    session->publish_panel_room.Reset();
    if (session->IsPanel()) {
      session->browser.reset();
    }
    session->ready.Run(false);
  }
}

bool ComposerDocument::SendFocus(mojom::ComposerFocusReason reason) {
  auto* session = CurrentSession();
  if (!session) {
    return false;
  }
  const bool panel_only = reason == mojom::ComposerFocusReason::kPanelHidden ||
                          reason == mojom::ComposerFocusReason::kFoldQuickChat;
  if (panel_only && !session->IsPanel()) {
    return false;
  }
  if (reason == mojom::ComposerFocusReason::kBlur || panel_only ||
      reason == mojom::ComposerFocusReason::kLivePttPress ||
      reason == mojom::ComposerFocusReason::kLivePttRelease ||
      reason == mojom::ComposerFocusReason::kLivePttCancel) {
    client_->OnFocusRequest(reason);
    return true;
  }
  if (auto* tab = ActiveTab()) {
    auto* frame = tab->GetPrimaryMainFrame();
    auto* view =
        frame && tab->GetFocusedFrame() == frame ? frame->GetView() : nullptr;
    SelectionFor(frame, view ? view->GetSelectedText() : std::u16string());
  }
  client_->OnFocusRequest(reason);
  return true;
}

mojom::ComposerModePolicyPtr ComposerDocument::ReadModePolicy(
    content::WebContents* tab) {
  auto* session = CurrentSession();
  if (!session || !base::FeatureList::IsEnabled(
                      chrome::features::kMagicanVibeDevModePolicy)) {
    return nullptr;
  }
  using Mode = mojom::ComposerMode;
  if (session->IsPanel()) {
#if BUILDFLAG(IS_MAC)
    // The panel follows its profile grant even when there is no front tab.
    // A front Studio tab does not lock the floating Composer to Studio modes.
    std::vector allowed{Mode::kGo, Mode::kDo, Mode::kTeach};
    if (LivePanelGrant(*GetProfile())) {
      allowed.push_back(Mode::kDev);
    }
    return mojom::ComposerModePolicy::New(std::move(allowed), Mode::kGo, mode_,
                                          false);
#else
    return nullptr;
#endif
  }
  if (!tab) {
    return nullptr;
  }
  auto* frame = tab->GetPrimaryMainFrame();
  if (pending_mode_navigation_ || tab->GetController().GetPendingEntry() ||
      !frame || !frame->IsActive() || frame->IsErrorDocument()) {
    return mojom::ComposerModePolicy::New(std::vector{Mode::kGo}, Mode::kGo,
                                          mode_, false);
  }
  const auto& url = frame->GetLastCommittedURL();
  if (frame->GetWebUI() && chrome::IsPackagedMagicanUiUrl(url) &&
      url.path() == "/vibe") {
    return mojom::ComposerModePolicy::New(std::vector{Mode::kGo, Mode::kDev},
                                          Mode::kDev, mode_, true);
  }
  return mojom::ComposerModePolicy::New(
      std::vector{Mode::kGo, Mode::kDo, Mode::kTeach, Mode::kDev}, Mode::kGo,
      mode_, false);
}

void ComposerDocument::ApplyModePolicy() {
  auto* tab = ActiveTab();
  auto policy = ReadModePolicy(tab);
  if (!policy) {
    studio_mode_document_ = {};
    return;
  }
  bool entered_studio = false;
  if (policy->is_studio && tab) {
    auto* frame = tab->GetPrimaryMainFrame();
    entered_studio = studio_mode_document_.AsRenderFrameHostIfValid() != frame;
    studio_mode_document_ = frame->GetWeakDocumentPtr();
  } else {
    studio_mode_document_ = {};
  }
  if (entered_studio || !ModeAllowed(*policy, mode_)) {
    if (mode_ != policy->default_mode) {
      ReportDisplayedRun(tab_revision_.ToString(), {});
      EndGoEdit();
      mode_ = policy->default_mode;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
      ++dev_studio_mode_revision_;
#endif
    }
  }
}

mojom::ComposerTabStatePtr ComposerDocument::ReadState() {
  auto* session = CurrentSession();
  if (!session) {
    return nullptr;
  }
  auto* tab = ActiveTab();
  auto policy = ReadModePolicy(tab);
  const auto panel_room =
      session->panel_room ? session->panel_room.Run() : nullptr;
  if (!tab) {
    if (!session->IsPanel() || !policy) {
      return nullptr;
    }
    auto state = mojom::ComposerTabState::New();
    state->security = mojom::ComposerSecurity::kNeutral;
    state->tab_revision = tab_revision_.ToString();
    state->mode_policy = std::move(policy);
    if (panel_room) {
      state->dock_room =
          panel_room->opens_above ? panel_room->above : panel_room->below;
      state->panel_opens_above = panel_room->opens_above;
    }
    return state;
  }
  GURL displayed = chrome::PublicMagicanAppUrl(tab->GetVisibleURL());
  if (displayed.has_username() || displayed.has_password()) {
    GURL::Replacements replacements;
    replacements.ClearUsername();
    replacements.ClearPassword();
    displayed = displayed.ReplaceComponents(replacements);
  }
  std::optional<std::string> committed_app_url;
  if (const auto* frame = tab->GetPrimaryMainFrame();
      !session->IsPanel() && frame && frame->IsActive() &&
      !frame->IsErrorDocument() &&
      chrome::IsPackagedMagicanUiUrl(frame->GetLastCommittedURL())) {
    committed_app_url =
        chrome::PublicMagicanAppUrl(frame->GetLastCommittedURL()).spec();
  }
  bool drop_mic_available = false;
  bool drop_mic_recording = false;
#if BUILDFLAG(IS_MAC)
  if (auto* mic = ActiveDropMic()) {
    drop_mic_available = true;
    drop_mic_recording = mic->capturing();
  }
#endif
  std::optional<std::string> preview_project;
#if BUILDFLAG(IS_MAC)
  if (committed_preview_ &&
      base::TimeTicks::Now() < committed_preview_->valid_until &&
      IsCommittedPreviewCurrent(*committed_preview_)) {
    preview_project = committed_preview_->lookup.proof.project;
  }
#endif
  const bool runs_attention =
      runs_attention_authority_ && !session->IsPanel() && session->browser &&
      runs_attention_authority_ == LiveFeedAuthority(*session->browser);
  const bool foreground_runs_attention =
      runs_attention && session->IsInteractive() &&
      !GetProfile()->IsOffTheRecord() && !NoAiTab(tab) &&
      !pending_mode_navigation_ && !tab->GetController().GetPendingEntry();
  const bool can_bind_tab =
      CanSharePageContext(*tab) && CanCaptureThreadBinding(*tab) &&
      (!session->IsPanel() ||
       (session->IsInteractive() && PanelContextAuthority().has_value()));
  bool startup_dev_queue_available = false;
  std::string startup_dev_queue_json;
  if (const auto scope = StartupDevScope()) {
    startup_dev_queue_available = true;
    auto* current_session = CurrentSession();
    auto* browser = current_session ? current_session->browser.get() : nullptr;
#if BUILDFLAG(IS_MAC)
    if (browser && startup::RequiresWorkspaceWindowSession(*browser)) {
      const auto* init = BrowserInitState::From(browser);
      if (init && startup::WorkspaceSessionForWindow(*browser)) {
        startup_dev_queue_json =
            startup::GetStartupSession().ReadWorkspaceStartupFloorDevQueue(
                init->magican_workspace_session_key(), *scope);
      }
    } else
#elif BUILDFLAG(IS_LINUX)
    const auto* init = browser ? BrowserInitState::From(browser) : nullptr;
    if (init && init->RequiresMagicanWorkspaceSession()) {
      if (auto key =
              startup::LinuxWorkspaceWindowSession::CurrentKey(*browser)) {
        startup_dev_queue_json =
            startup::GetStartupSession().ReadWorkspaceStartupFloorDevQueue(
                *key, *scope);
      }
    } else
#endif
    {
      startup_dev_queue_json =
          startup::GetStartupSession().ReadStartupFloorDevQueue(
              reinterpret_cast<uintptr_t>(GetProfile()), *scope);
    }
  }
  return mojom::ComposerTabState::New(
      displayed.possibly_invalid_spec(), base::UTF16ToUTF8(tab->GetTitle()),
      SecurityFor(*tab),
      session->IsPanel()
          ? chrome::ShouldEnableBackButton(session->browser.get())
          : chrome::CanGoBack(tab),
      session->IsPanel()
          ? chrome::ShouldEnableForwardButton(session->browser.get())
          : tab->GetController().CanGoForward(),
      tab->IsLoading(),
      GetProfile()->GetPrefs()->GetBoolean(prefs::kMagicanComposerAtTop),
      panel_room
          ? (panel_room->opens_above ? panel_room->above : panel_room->below)
      : session->dock_room ? session->dock_room.Run()
                           : 0,
      tab_revision_.ToString(),
      web_contents() == tab &&
              (!CurrentSession()->IsPanel() ||
               CurrentSession()->IsInteractive()) &&
              CanSharePageContext(*tab)
          ? std::optional<std::string>(context_token_.ToString())
          : std::nullopt,
      chrome::CanReload(session->browser.get()),
      panel_room && panel_room->opens_above, std::move(committed_app_url),
      can_bind_tab, std::move(policy), drop_mic_available, drop_mic_recording,
      std::move(preview_project), runs_attention, startup_dev_queue_available,
      std::move(startup_dev_queue_json), foreground_runs_attention);
}

void ComposerDocument::SetRunsAttention(
    bool active,
    [[maybe_unused]] const startup::WorkspaceWindowSession* workspace_session) {
  auto* session = CurrentSession();
  if (!session || session->IsPanel() || !session->browser) {
    return;
  }
  auto authority = active ? LiveFeedAuthority(*session->browser) : std::nullopt;
#if BUILDFLAG(IS_MAC)
  // A profile publisher carries no workspace session. A bound publisher
  // carries the exact native session that authorized its Runs snapshot.
  if (authority && authority->workspace_session.get() != workspace_session) {
    authority.reset();
  }
#endif
  if (runs_attention_authority_ != authority) {
    runs_attention_authority_ = std::move(authority);
    client_->OnTabState(ReadState());
  }
}

void ComposerDocument::CaptureThreadTab(bool follow,
                                        CaptureThreadTabCallback reply) {
  RefreshPanelTarget();
  auto* session = CurrentSession();
  auto* tab = ActiveTab();
  auto authority = PanelContextAuthority();
  if (!session || !HasUserAction() || !tab ||
      !MatchesPanelContextAuthority(authority) || !CanSharePageContext(*tab) ||
      !CanCaptureThreadBinding(*tab) || bound_tabs_.size() >= 256) {
    std::move(reply).Run(nullptr);
    return;
  }
  CaptureBindingForKeptPage(
      *tab,
      base::BindOnce(&ComposerDocument::FinishThreadCapture,
                     weak_factory_.GetWeakPtr(),
                     base::UnguessableToken::Create().ToString(),
                     ++next_binding_revision_, follow, true, session->browser,
                     std::move(authority), std::move(reply)));
}

void ComposerDocument::ReadThreadTab(const std::string& id,
                                     bool for_send,
                                     ReadThreadTabCallback reply) {
  RefreshPanelTarget();
  auto* session = CurrentSession();
  auto pos = bound_tabs_.find(id);
  if (!session || pos == bound_tabs_.end() || !pos->second.window ||
      pos->second.window.get() != session->browser.get() ||
      !MatchesPanelContextAuthority(pos->second.authority) ||
      ((for_send || session->IsPanel()) && !session->IsInteractive())) {
    std::move(reply).Run(nullptr);
    return;
  }
  BoundTab& bound = pos->second;
  auto* tab = ActiveTab();
  auto* source = bound.capture->SourceIfCurrent();
  if (bound.follow && tab != source) {
    if (!tab || !CanSharePageContext(*tab) || !CanCaptureThreadBinding(*tab) ||
        !session->IsInteractive()) {
      std::move(reply).Run(nullptr);
      return;
    }
    CaptureBindingForKeptPage(
        *tab,
        base::BindOnce(&ComposerDocument::FinishThreadCapture,
                       weak_factory_.GetWeakPtr(), id, bound.revision, true,
                       false, bound.window, bound.authority, std::move(reply)));
    return;
  }
  if (!source || !CanSharePageContext(*source)) {
    std::move(reply).Run(nullptr);
    return;
  }
  std::move(reply).Run(mojom::ComposerThreadBinding::New(
      id, bound.capture->snapshot()->Clone()));
}

void ComposerDocument::FinishThreadCapture(
    std::string id,
    uint64_t revision,
    bool follow,
    bool create,
    base::WeakPtr<BrowserWindowInterface> window,
    std::optional<FeedAuthority> authority,
    CaptureThreadTabCallback reply,
    std::unique_ptr<ThreadBindingCapture> capture) {
  auto* session = CurrentSession();
  auto pos = bound_tabs_.find(id);
  if (!session || !window || window.get() != session->browser.get() ||
      !MatchesPanelContextAuthority(authority) || !session->IsInteractive() ||
      !capture || !capture->IsActive() ||
      (create ? bound_tabs_.size() >= 256
              : pos == bound_tabs_.end() || pos->second.revision != revision)) {
    std::move(reply).Run(nullptr);
    return;
  }
  auto snapshot = capture->snapshot()->Clone();
  bound_tabs_.insert_or_assign(
      id, BoundTab{std::move(capture), std::move(window), std::move(authority),
                   follow, revision});
  std::move(reply).Run(
      mojom::ComposerThreadBinding::New(id, std::move(snapshot)));
}

void ComposerDocument::SetThreadTabFollow(const std::string& id,
                                          bool follow,
                                          SetThreadTabFollowCallback reply) {
  RefreshPanelTarget();
  auto* session = CurrentSession();
  auto pos = bound_tabs_.find(id);
  const bool applied = session && HasUserAction() && pos != bound_tabs_.end() &&
                       pos->second.window &&
                       pos->second.window.get() == session->browser.get() &&
                       MatchesPanelContextAuthority(pos->second.authority);
  if (applied) {
    pos->second.follow = follow;
    pos->second.revision = ++next_binding_revision_;
  }
  std::move(reply).Run(applied);
}

void ComposerDocument::ReleaseThreadTab(const std::string& id) {
  if (CurrentSession()) {
    bound_tabs_.erase(id);
  }
}

void ComposerDocument::SubmitGoSplit(const std::string& text,
                                     SubmitGoSplitCallback reply) {
  auto* session = CurrentSession();
  auto* tab = ActiveTab();
  if (!session || session->IsPanel() || !tab || !tabs_ ||
      !session->browser->GetWindow() ||
      session->browser->GetWindow()->GetBounds().width() <
          chrome::features::kMagicanMinimumSplitWidth ||
      tabs_->GetSplitForTab(tabs_->active_index()) ||
      mode_ != mojom::ComposerMode::kGo || composing_ || !HasUserAction() ||
      text.empty() || text.size() > kMaxInputBytes) {
    std::move(reply).Run(false);
    return;
  }
  const AutocompleteInput input(
      base::UTF8ToUTF16(text), metrics::OmniboxEventProto::OTHER,
      ChromeAutocompleteSchemeClassifier(GetProfile()));
  const GURL url = input.canonicalized_url();
  if (input.type() != metrics::OmniboxInputType::URL ||
      !url.SchemeIsHTTPOrHTTPS() || !CanNavigate(url)) {
    std::move(reply).Run(false);
    return;
  }
  AutocompleteMatch match;
  match.destination_url = url;
  match.transition = ui::PAGE_TRANSITION_TYPED;
  std::move(reply).Run(OpenMatch(match, false, true));
}

std::optional<FeedAuthority> ComposerDocument::PanelContextAuthority() {
#if BUILDFLAG(IS_MAC)
  auto* session = CurrentSession();
  auto* browser =
      session && session->IsPanel() ? session->browser.get() : nullptr;
  if (!browser || browser->GetProfile() != GetProfile()) {
    return std::nullopt;
  }
  // The floating panel is signed in with the profile grant. A workspace
  // window can share context only if that grant addresses the same scope.
  const auto profile_key = reinterpret_cast<uintptr_t>(GetProfile());
  auto grant = startup::GetStartupSession().SessionAuthority(profile_key);
  auto scope = startup::GetStartupSession().VerifiedScope(profile_key);
  auto source = LiveFeedAuthority(*browser);
  if (grant && scope && source && source->principal == scope->principal &&
      source->workspace == scope->workspace) {
    source->grant = std::move(*grant);
    return source;
  }
#endif
  return std::nullopt;
}

bool ComposerDocument::MatchesPanelContextAuthority(
    const std::optional<FeedAuthority>& authority) {
  auto* session = CurrentSession();
  return session && (!BUILDFLAG(IS_MAC) || !session->IsPanel() ||
                     (authority && authority == PanelContextAuthority()));
}

#if BUILDFLAG(IS_MAC)
drop_lite::DropLiteDocument* ComposerDocument::ActiveDropMic() {
  auto* session = CurrentSession();
  auto* tab = ActiveTab();
  if (!session || session->IsPanel() || !tab || !mode_seen_ ||
      mode_ != mojom::ComposerMode::kGo || pending_mode_navigation_ ||
      tab->GetController().GetPendingEntry()) {
    return nullptr;
  }
  return drop_lite::DropLiteDocument::ActiveFor(tab);
}

void ComposerDocument::ReleaseDropMic() {
  if (auto mic = std::exchange(mounted_drop_mic_, {})) {
    mic->SetComposerMicMounted(render_frame_host(), false);
  }
}
#endif

void ComposerDocument::ReportDisplayedRun(const std::string& tab_revision,
                                          const std::string& run_id) {
#if BUILDFLAG(IS_MAC)
  auto* session = CurrentSession();
  if (!session || session->IsPanel() || !session->publish_displayed_run ||
      tab_revision != tab_revision_.ToString()) {
    return;
  }
  if (run_id.empty()) {
    session->publish_displayed_run.Run({});
    return;
  }
  if ((mode_ == mojom::ComposerMode::kDev ||
       mode_ == mojom::ComposerMode::kDo ||
       mode_ == mojom::ComposerMode::kTeach) &&
      run_id.size() <= 128 &&
      base::ContainsOnlyChars(run_id,
                              "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuv"
                              "wxyz0123456789-_.:") &&
      session->browser && ActiveTab() &&
      !startup::RequiresWorkspaceWindowSession(*session->browser) &&
      LiveFeedAuthority(*session->browser)) {
    session->publish_displayed_run.Run(run_id);
  }
#endif
}

void ComposerDocument::ReadTutorPageDigest(const std::string& tab_revision,
                                           ReadTutorPageDigestCallback reply) {
  auto* session = CurrentSession();
  auto* source = ActiveTab();
  if (!session || session->IsPanel() || !session->IsInteractive() ||
      mode_ != mojom::ComposerMode::kTeach ||
      tab_revision != tab_revision_.ToString() ||
      !shell::HasTutorPageCoachPublisher() || !source || !session->browser ||
      !shell::IsTutorCoachProducer(*source)) {
    std::move(reply).Run(std::string());
    return;
  }
  const GURL page = source->GetLastCommittedURL().GetWithoutRef();
  if (!LiveTutorPageAuthority(*session->browser) || page.has_username() ||
      page.has_password() || page.spec().size() > 4096) {
    std::move(reply).Run(std::string());
    return;
  }
  std::move(reply).Run(base::HexEncodeLower(crypto::hash::Sha256(page.spec())));
}

void ComposerDocument::SetTutorPageCoach(const std::string& tab_revision,
                                         const std::string& cue_json) {
  if (tab_revision != tab_revision_.ToString()) {
    return;
  }
  auto* session = CurrentSession();
  auto* source = ActiveTab();
  auto cue = cue_json.empty()
                 ? std::nullopt
                 : shell::ReadTutorPageCoach(cue_json, tab_revision);
  if (!cue || !session || session->IsPanel() || !session->browser ||
      !session->IsInteractive() || mode_ != mojom::ComposerMode::kTeach ||
      !source || !shell::TutorCoachMatchesPage(*source, *cue)) {
    StopTutorPageCoach();
    return;
  }
  auto authority = LiveTutorPageAuthority(*session->browser);
  if (!authority) {
    StopTutorPageCoach();
    return;
  }
  if (tutor_page_coach_ != cue || TutorPageCoachSource() != source) {
    StopTutorPageCoach();
    tutor_page_coach_ = std::move(cue);
    tutor_page_coach_authority_ = std::move(authority);
    tutor_page_coach_document_ =
        source->GetPrimaryMainFrame()->GetWeakDocumentPtr();
    LiveTutorCoachDocuments().insert(this);
    tutor_page_coach_sampler_.Start(FROM_HERE, base::Milliseconds(750), this,
                                    &ComposerDocument::SampleTutorPageCoach);
    SampleTutorPageCoach();
  }
  if (auto* host = automation::GetBrowserAutomationHost()) {
    host->SetOriginalLessonFrameLookup(
        base::BindRepeating(&FindOriginalLessonFrame));
  }
  // The scoped store normally refreshes within five seconds. Lost status
  // delivery or a suspended host never leaves a coach painted indefinitely.
  tutor_page_coach_expiry_.Start(FROM_HERE, base::Seconds(8), this,
                                 &ComposerDocument::StopTutorPageCoach);
}

void ComposerDocument::MintOriginalLessonGrant(
    const std::string& approval_json,
    MintOriginalLessonGrantCallback reply) {
  auto* source = TutorPageCoachSource(/*require_window_authority=*/true);
  auto* host = automation::GetBrowserAutomationHost();
  if (!source || !host || !tutor_page_coach_->authored_action ||
      tutor_page_coach_->presentation_generation == 0 ||
      tutor_page_coach_->lesson_revision == 0 || approval_json.size() > 4096 ||
      !HasUserAction()) {
    std::move(reply).Run(std::string());
    return;
  }

  const auto& coach = *tutor_page_coach_;
  const auto& action = *coach.authored_action;
  // Match the engine's integer encoding, including exact positive integers
  // above the base::Value int range.
  const auto pin = [](double number) {
    return number <= std::numeric_limits<int>::max()
               ? base::Value(static_cast<int>(number))
               : base::Value(number);
  };
  auto expected =
      base::DictValue()
          .Set("stageId", coach.step.stage_id)
          .Set("step", base::DictValue()
                           .Set("lesson_id", coach.step.lesson_id)
                           .Set("step_id", coach.step.step_id)
                           .Set("tab_revision", coach.step.tab_revision)
                           .Set("presentation_generation",
                                pin(coach.presentation_generation)))
          .Set("lessonRevision", pin(coach.lesson_revision))
          .Set("action", base::DictValue()
                             .Set("kind", "reveal_control")
                             .Set("role", action.role)
                             .Set("name", action.name));
  if (coach.execution) {
    expected.Set("lessonExecution",
                 base::DictValue()
                     .Set("executionId", coach.execution->execution_id)
                     .Set("lane", coach.execution->lane));
  }
  auto approval =
      base::JSONReader::ReadDict(approval_json, base::JSON_PARSE_RFC);
  if (!approval || *approval != expected ||
      !render_frame_host().ConsumeTransientUserActivation()) {
    std::move(reply).Run(std::string());
    return;
  }

  auto grant = host->MintOriginalLessonGrant(
      std::move(expected),
      base::BindOnce(
          [](base::WeakPtr<ComposerDocument> document, uint64_t generation,
             std::optional<automation::OriginalLessonExecution> execution,
             base::OnceCallback<void(bool)> performed) {
            if (!document ||
                document->tutor_page_coach_generation_ != generation) {
              std::move(performed).Run(false);
              return;
            }
            auto* current = document->TutorPageCoachSource(
                /*require_window_authority=*/true);
            if (!current) {
              std::move(performed).Run(false);
              return;
            }
            const auto& coach = *document->tutor_page_coach_;
            base::ScopedClosureRunner lease;
            if (execution) {
              auto* host = automation::GetBrowserAutomationHost();
              if (host) {
                lease = host->BindOriginalLessonExecution(
                    *current->GetPrimaryMainFrame(), *execution,
                    coach.step.lesson_id, coach.step.tab_revision);
              }
              if (!lease || !document ||
                  document->tutor_page_coach_generation_ != generation) {
                std::move(performed).Run(false);
                return;
              }
              // Publishing Wheel can notify UI observers. Re-read the exact
              // document instead of keeping the earlier WebContents pointer.
              current = document->TutorPageCoachSource(
                  /*require_window_authority=*/true);
              if (!current) {
                std::move(performed).Run(false);
                return;
              }
            }
            const auto& admitted = *document->tutor_page_coach_;
            shell::RevealTutorCoachControl(
                *current->GetPrimaryMainFrame(), *admitted.authored_action,
                admitted.page,
                base::BindOnce(
                    [](base::ScopedClosureRunner lease,
                       base::OnceCallback<void(bool)> done, bool success) {
                      lease.RunAndReset();
                      std::move(done).Run(success);
                    },
                    std::move(lease), std::move(performed)));
          },
          weak_factory_.GetWeakPtr(), tutor_page_coach_generation_));
  std::move(reply).Run(std::move(grant));
}

void ComposerDocument::RevealTutorControl(const std::string& tab_revision,
                                          const std::string& stage_id,
                                          const std::string& step_id,
                                          RevealTutorControlCallback reply) {
  auto* source = TutorPageCoachSource();
  if (!source || !tutor_page_coach_->authored_action ||
      tutor_page_coach_->lesson_revision != 0 ||
      tab_revision != tab_revision_.ToString() ||
      stage_id != tutor_page_coach_->step.stage_id ||
      step_id != tutor_page_coach_->step.step_id || !HasUserAction() ||
      !render_frame_host().ConsumeTransientUserActivation()) {
    std::move(reply).Run(false);
    return;
  }
  shell::RevealTutorCoachControl(*source->GetPrimaryMainFrame(),
                                 *tutor_page_coach_->authored_action,
                                 tutor_page_coach_->page, std::move(reply));
}

content::WebContents* ComposerDocument::TutorPageCoachSource(
    bool require_window_authority) {
  auto* session = CurrentSession();
  auto* source = ActiveTab();
  if (!tutor_page_coach_ || !session || session->IsPanel() ||
      !session->browser || !session->IsInteractive() ||
      mode_ != mojom::ComposerMode::kTeach ||
      tutor_page_coach_->step.tab_revision != tab_revision_.ToString() ||
      !source || !shell::TutorCoachMatchesPage(*source, *tutor_page_coach_) ||
      source->GetPrimaryMainFrame() !=
          tutor_page_coach_document_.AsRenderFrameHostIfValid()) {
    return nullptr;
  }
  const auto authority = require_window_authority
                             ? LiveFloorAskAuthority(*session->browser)
                             : LiveTutorPageAuthority(*session->browser);
  return authority && authority == tutor_page_coach_authority_ ? source
                                                               : nullptr;
}

content::RenderFrameHost* ComposerDocument::MatchOriginalLessonFrame(
    std::string_view stage_id,
    std::string_view lesson_id,
    std::string_view tab_revision,
    std::string_view scope_key) {
  auto* source = TutorPageCoachSource(/*require_window_authority=*/true);
  if (!source || !tutor_page_coach_->authored_action ||
      !tutor_page_coach_->presentation_generation ||
      !tutor_page_coach_->lesson_revision ||
      tutor_page_coach_->step.stage_id != stage_id ||
      tutor_page_coach_->step.lesson_id != lesson_id ||
      tutor_page_coach_->step.tab_revision != tab_revision ||
      TeachStageScopeKey(*tutor_page_coach_authority_) != scope_key) {
    return nullptr;
  }
  return source->GetPrimaryMainFrame();
}

content::RenderFrameHost* FindOriginalLessonFrame(std::string_view stage_id,
                                                  std::string_view lesson_id,
                                                  std::string_view tab_revision,
                                                  std::string_view scope_key) {
  content::RenderFrameHost* match = nullptr;
  for (auto* document : LiveTutorCoachDocuments()) {
    auto* frame = document->MatchOriginalLessonFrame(stage_id, lesson_id,
                                                     tab_revision, scope_key);
    if (!frame) {
      continue;
    }
    if (match) {
      return nullptr;
    }
    match = frame;
  }
  return match;
}

void ComposerDocument::SampleTutorPageCoach() {
  auto* source = TutorPageCoachSource();
  if (!source) {
    StopTutorPageCoach();
    return;
  }
  if (tutor_page_coach_pending_) {
    return;
  }
  tutor_page_coach_pending_ = true;
  shell::ResolveTutorCoachTarget(
      *source->GetPrimaryMainFrame(), tutor_page_coach_->target,
      base::BindOnce(&ComposerDocument::OnTutorPageCoachSample,
                     weak_factory_.GetWeakPtr(), tutor_page_coach_generation_));
}

void ComposerDocument::OnTutorPageCoachSample(
    uint64_t generation,
    std::optional<shell::DrawRect> rect) {
  if (generation != tutor_page_coach_generation_) {
    return;
  }
  tutor_page_coach_pending_ = false;
  auto* source = TutorPageCoachSource();
  if (!source) {
    StopTutorPageCoach();
    return;
  }
  if (!rect) {
    ClearTutorPageCoachMark();
    return;
  }
  auto step = tutor_page_coach_->step;
  step.element_rect = *rect;
  step.cursor_x = rect->x + rect->width / 2;
  step.cursor_y = rect->y + rect->height / 2;
#if BUILDFLAG(IS_MAC)
  if (tutor_page_coach_authority_->workspace_session) {
    auto* tab = tabs::TabInterface::MaybeGetFromContents(source);
    if (!tab || !step.execution_id.empty()) {
      ClearTutorPageCoachMark();
      return;
    }
    if (!workspace_coach_session_) {
      workspace_coach_overlay_ =
          std::make_unique<shell::TutorCoachOverlay>(base::BindRepeating(
              [](base::WeakPtr<ComposerDocument> self) {
                return self && self->TutorPageCoachSource()
                           ? self->tutor_page_coach_document_
                           : content::WeakDocumentPtr();
              },
              weak_factory_.GetWeakPtr()));
      workspace_coach_engine_ =
          std::make_unique<shell::DecliningDrawTutorEngine>();
      workspace_coach_session_ = std::make_unique<shell::DrawTutorSession>(
          workspace_coach_overlay_.get(), workspace_coach_engine_.get());
    }
    step.producer_tab = tab->GetHandle().raw_value();
    if (workspace_coach_session_->ShowLessonStep(std::move(step)) !=
        shell::DrawTutorResult::kOk) {
      ClearTutorPageCoachMark();
    }
    return;
  }
#endif
  if (shell::PublishTutorPageCoach(*source, std::move(step))) {
    tutor_page_coach_painted_ = true;
  } else {
    ClearTutorPageCoachMark();
  }
}

void ComposerDocument::ClearTutorPageCoachMark() {
#if BUILDFLAG(IS_MAC)
  workspace_coach_session_.reset();
  workspace_coach_engine_.reset();
  workspace_coach_overlay_.reset();
#endif
  if (tutor_page_coach_painted_) {
    shell::RetireTutorPageCoach(tutor_page_coach_->step);
    tutor_page_coach_painted_ = false;
  }
}

void ComposerDocument::StopTutorPageCoach() {
  LiveTutorCoachDocuments().erase(this);
  ++tutor_page_coach_generation_;
  tutor_page_coach_expiry_.Stop();
  tutor_page_coach_sampler_.Stop();
  ClearTutorPageCoachMark();
  tutor_page_coach_.reset();
  tutor_page_coach_document_ = {};
  tutor_page_coach_authority_.reset();
  tutor_page_coach_pending_ = false;
}

void ComposerDocument::ReportDropMicMounted(const std::string& tab_revision,
                                            bool mounted) {
#if BUILDFLAG(IS_MAC)
  if (tab_revision != tab_revision_.ToString()) {
    return;
  }
  auto* mic = mounted ? ActiveDropMic() : nullptr;
  if (mic == mounted_drop_mic_.get()) {
    return;
  }
  ReleaseDropMic();
  if (mic) {
    mounted_drop_mic_ = mic->GetWeakPtr();
    mic->SetComposerMicMounted(render_frame_host(), true);
  }
#endif
}

void ComposerDocument::ToggleDropMic(const std::string& tab_revision,
                                     ToggleDropMicCallback reply) {
#if BUILDFLAG(IS_MAC)
  if (tab_revision == tab_revision_.ToString() && HasUserAction()) {
    auto* mic = ActiveDropMic();
    if (mic && mic == mounted_drop_mic_.get() &&
        render_frame_host().ConsumeTransientUserActivation()) {
      mic->ToggleMicrophone();
      std::move(reply).Run(true);
      return;
    }
  }
#endif
  std::move(reply).Run(false);
}

void ComposerDocument::ReadPageContext(ReadPageContextCallback reply) {
  RefreshPanelTarget();
  auto* session = CurrentSession();
  auto* source = ActiveTab();
  auto authority = PanelContextAuthority();
#if BUILDFLAG(IS_MAC)
  if (auto* frame = source ? source->GetPrimaryMainFrame() : nullptr;
      frame && picked_preview_revision_ == tab_revision_ &&
      StudioReplyReady(*frame)) {
    auto pick = browser_ui::ReadVibeDevPickedElement(*frame);
    const int tab_id = sessions::SessionTabHelper::IdForTab(source).id();
    if (pick && tab_id > 0) {
      const std::string frame_url = pick->frame_url;
      auto snapshot = chrome::mojom::ThreadBindingSnapshot::New();
      snapshot->url = frame_url;
      snapshot->tab_id = tab_id;
      std::move(reply).Run(mojom::ComposerPageContext::New(
          tab_revision_.ToString(), std::move(snapshot), std::string(),
          std::string(), std::vector<mojom::ComposerContextTabPtr>(),
          mojom::ComposerPickedElement::New(frame_url, std::move(pick->tag),
                                            std::move(pick->selector),
                                            std::move(pick->text))));
      return;
    }
    // The child can retire within the same Studio document. Let the usual
    // page-context admission run when there is no longer an element to offer.
    picked_preview_revision_.reset();
  }
#endif
  if (!session || !session->IsInteractive() || !source ||
      !MatchesPanelContextAuthority(authority) ||
      !CanSharePageContext(*source) || !CanCaptureThreadBinding(*source)) {
    std::move(reply).Run(nullptr);
    return;
  }
  CaptureBindingForAction(
      *source, base::BindOnce(&ComposerDocument::SamplePageMetadata,
                              weak_factory_.GetWeakPtr(), std::move(reply),
                              tab_revision_.ToString(), std::move(authority)));
}

bool ComposerDocument::PageTextAdmitted(content::WebContents& tab) {
  auto* profile = GetProfile();
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord() &&
         profile->GetPrefs()->GetBoolean(prefs::kMagicanPageTextOptIn) &&
         CanSharePageContext(tab) && CanCaptureThreadBinding(tab);
}

void ComposerDocument::ReadPageTextOptIn(ReadPageTextOptInCallback reply) {
  auto* session = CurrentSession();
  std::move(reply).Run(
      session && session->IsInteractive() &&
      GetProfile()->GetPrefs()->GetBoolean(prefs::kMagicanPageTextOptIn));
}

void ComposerDocument::SetPageTextOptIn(bool enabled,
                                        SetPageTextOptInCallback reply) {
  auto* session = CurrentSession();
  if (session && HasUserAction()) {
    GetProfile()->GetPrefs()->SetBoolean(prefs::kMagicanPageTextOptIn, enabled);
  }
  std::move(reply).Run(
      session && session->IsInteractive() &&
      GetProfile()->GetPrefs()->GetBoolean(prefs::kMagicanPageTextOptIn));
}

namespace {

// Reads the engine Settings selected, and its route revision, off the UI
// thread: it is a blocking file read under the settings lock.
void ReadSelectedEngineRoute(
    base::OnceCallback<void(std::optional<edge::SelectedEngineRoute>)> done) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&edge::ReadSelectedSettingsEngineRoute), std::move(done));
}

}  // namespace

bool ComposerDocument::PageTextStillCurrent(
    const std::string& revision,
    const std::optional<FeedAuthority>& authority,
    const base::WeakPtr<content::WebContents>& tab) {
  auto* session = CurrentSession();
  return session && session->IsInteractive() && tab &&
         ActiveTab() == tab.get() && revision == tab_revision_.ToString() &&
         MatchesPanelContextAuthority(authority) && PageTextAdmitted(*tab);
}

void ComposerDocument::ReadPageText(const std::string& tab_revision,
                                    const std::string& engine_origin,
                                    ReadPageTextCallback reply) {
  RefreshPanelTarget();
  auto* session = CurrentSession();
  auto* source = ActiveTab();
  auto authority = PanelContextAuthority();
  // An empty answer means "no text": the opt-in is off, the page is not
  // shareable, the revision moved on, or the engine is not on this device.
  // Nothing here tells the page which.
  if (!session || !session->IsInteractive() || !source ||
      tab_revision != tab_revision_.ToString() ||
      !MatchesPanelContextAuthority(authority) || !PageTextAdmitted(*source) ||
      engine_origin.empty() || engine_origin.size() > 2048) {
    ClearPageTextPermits();
    std::move(reply).Run(std::string(), std::string());
    return;
  }
  ReadSelectedEngineRoute(base::BindOnce(
      &ComposerDocument::ReadPageTextOnRoute, weak_factory_.GetWeakPtr(),
      std::move(reply), tab_revision, engine_origin, std::move(authority),
      source->GetWeakPtr()));
}

void ComposerDocument::ReadPageTextOnRoute(
    ReadPageTextCallback reply,
    std::string revision,
    std::string engine_origin,
    std::optional<FeedAuthority> authority,
    base::WeakPtr<content::WebContents> tab,
    std::optional<edge::SelectedEngineRoute> route) {
  // The destination fence: raw page text is read only when the selected
  // engine is on this device and is the origin the composer page sends to.
  if (!route || !PageTextStillCurrent(revision, authority, tab)) {
    ClearPageTextPermits();
    std::move(reply).Run(std::string(), std::string());
    return;
  }
  std::string permit =
      page_text_route_.Admit(route->url, route->revision, engine_origin);
  if (permit.empty()) {
    ClearPageTextPermits();
    std::move(reply).Run(std::string(), std::string());
    return;
  }
  // The fence retired the permits of any other route; keep the pins in step
  // and pin this read's tab revision and panel authority.
  std::erase_if(page_text_pins_, [&](const auto& pin) {
    return !page_text_route_.Knows(pin.first);
  });
  page_text_pins_[permit] = PageTextPin{revision, authority};
  menus::RunAssistScriptInFrame(
      tab->GetPrimaryMainFrame(), menus::AssistScript::kPageText,
      menus::kPageTextTimeout,
      base::BindOnce(&ComposerDocument::FinishPageText,
                     weak_factory_.GetWeakPtr(), std::move(reply), permit,
                     revision, engine_origin, authority, tab),
      base::BindRepeating(
          [](base::WeakPtr<ComposerDocument> self,
             base::WeakPtr<content::WebContents> tab,
             const std::string& revision,
             const std::optional<FeedAuthority>& authority) {
            return self && self->PageTextStillCurrent(revision, authority, tab);
          },
          weak_factory_.GetWeakPtr(), tab, revision, authority));
}

void ComposerDocument::FinishPageText(ReadPageTextCallback reply,
                                      std::string permit,
                                      std::string revision,
                                      std::string engine_origin,
                                      std::optional<FeedAuthority> authority,
                                      base::WeakPtr<content::WebContents> tab,
                                      std::optional<base::DictValue> answer) {
  // Check again after the script ran: the tab, the revision, the opt-in and
  // the privacy state must all still hold before any text is released.
  if (!answer || !PageTextStillCurrent(revision, authority, tab)) {
    std::move(reply).Run(std::string(), std::string());
    return;
  }
  std::string text = menus::BoundedPageText(answer);
  if (text.empty()) {
    std::move(reply).Run(std::string(), std::string());
    return;
  }
  ReadSelectedEngineRoute(base::BindOnce(
      &ComposerDocument::ReleasePageText, weak_factory_.GetWeakPtr(),
      std::move(reply), std::move(text), std::move(permit), std::move(revision),
      std::move(engine_origin), std::move(authority), std::move(tab)));
}

void ComposerDocument::ReleasePageText(
    ReadPageTextCallback reply,
    std::string text,
    std::string permit,
    std::string revision,
    std::string engine_origin,
    std::optional<FeedAuthority> authority,
    base::WeakPtr<content::WebContents> tab,
    std::optional<edge::SelectedEngineRoute> route) {
  // A route switch while the script ran drops the text: this read's own
  // permit must still be held, the selected engine must still be the
  // on-device one it saw, at the same route revision, and the tab revision
  // and panel authority must be the ones it was admitted under. A newer read
  // on a newer route does not revive it.
  if (!route || !PageTextStillCurrent(revision, authority, tab) ||
      !PageTextPermitCurrent(permit, tab) ||
      !page_text_route_.Confirm(permit, route->url, route->revision,
                                engine_origin)) {
    std::move(reply).Run(std::string(), std::string());
    return;
  }
  std::move(reply).Run(std::move(text), std::move(permit));
}

void ComposerDocument::ClearPageTextPermits() {
  page_text_route_.Clear();
  page_text_pins_.clear();
}

bool ComposerDocument::PageTextPermitCurrent(
    const std::string& permit,
    const base::WeakPtr<content::WebContents>& tab) {
  auto pin = page_text_pins_.find(permit);
  return pin != page_text_pins_.end() && page_text_route_.Knows(permit) &&
         PageTextStillCurrent(pin->second.tab_revision, pin->second.authority,
                              tab);
}

void ComposerDocument::ConfirmPageTextRoute(
    const std::string& permit,
    const std::string& engine_origin,
    ConfirmPageTextRouteCallback reply) {
  auto* session = CurrentSession();
  auto* source = ActiveTab();
  if (!session || !session->IsInteractive() || !source ||
      !PageTextAdmitted(*source) || permit.empty() || permit.size() > 32 ||
      engine_origin.empty() || engine_origin.size() > 2048 ||
      !PageTextPermitCurrent(permit, source->GetWeakPtr())) {
    std::move(reply).Run(false);
    return;
  }
  ReadSelectedEngineRoute(base::BindOnce(
      &ComposerDocument::FinishConfirmPageTextRoute, weak_factory_.GetWeakPtr(),
      std::move(reply), permit, engine_origin));
}

void ComposerDocument::FinishConfirmPageTextRoute(
    ConfirmPageTextRouteCallback reply,
    std::string permit,
    std::string engine_origin,
    std::optional<edge::SelectedEngineRoute> route) {
  // The route was re-read off the thread, so the permit is checked again: a
  // route switch or a newer read can have retired it meanwhile.
  auto* source = ActiveTab();
  std::move(reply).Run(route && source &&
                       PageTextPermitCurrent(permit, source->GetWeakPtr()) &&
                       page_text_route_.Confirm(
                           permit, route->url, route->revision, engine_origin));
}

void ComposerDocument::ReadTapeExecution(const std::string& tab_revision,
                                         ReadTapeExecutionCallback reply) {
  std::move(reply).Run(CurrentTapeExecution(tab_revision));
}

std::string ComposerDocument::CurrentTapeExecution(
    const std::string& tab_revision,
    bool use_linux_workspace) {
  auto* session = CurrentSession();
  auto* source = ActiveTab();
  if (session && !session->IsPanel() && session->IsInteractive() &&
      session->browser && !session->browser->IsDeleteScheduled() &&
      session->browser->IsActive() && source &&
      !source->GetController().GetPendingEntry() &&
      tab_revision == tab_revision_.ToString() &&
      CanSharePageContext(*source)) {
    // The tape ID is exposed by this exact floor document, for the selected
    // tab in its own active browser window. Do not let a stale Composer
    // document or a different window's globally selected tab borrow it.
    const auto owner =
        FloorOwners().find(session->browser->GetSessionID().id());
    auto* window_tabs = session->browser->GetTabStripModel();
    if (owner == FloorOwners().end() || owner->second != session ||
        !window_tabs || window_tabs->GetActiveWebContents() != source) {
      ResetTapeRun();
      return {};
    }
    std::optional<TapeAuthority> authority;
    if (use_linux_workspace) {
#if BUILDFLAG(IS_LINUX)
      if (auto key = startup::LinuxWorkspaceWindowSession::CurrentKey(
              *session->browser)) {
        authority.emplace(*key);
      }
#endif
    } else if (auto live = LiveFeedAuthority(*session->browser,
                                             /*admit_linux_profile=*/true)) {
      authority.emplace(std::move(*live));
    }
    auto* tab = tabs::TabInterface::MaybeGetFromContents(source);
    auto* host = automation::GetBrowserAutomationHost();
    if (authority && tab && tab->IsVisible() && host &&
        (use_linux_workspace ? host->HasVerifiedControlConnection()
                             : host->HasControlConnection())) {
      ObserveTapeRuns(*host);
      auto& registry = host->registry();
      const auto tab_key = tab->GetHandle().raw_value();
      const auto lane = registry.LaneOf(tab_key);
      if (lane && registry.RunIsOpen(*lane)) {
        const auto* status = registry.observers().GetStatus(*lane);
        if (status && !status->execution_id.empty() &&
            status->execution_id.size() <= 256) {
          tape_run_ = TapeRun{tab_key, tab_revision_, std::move(*authority),
                              *lane, status->execution_id};
          return status->execution_id;
        }
      } else if (tape_run_ && tape_run_->ended && tape_run_->tab == tab_key &&
                 tape_run_->revision == tab_revision_ &&
                 tape_run_->authority == *authority &&
                 (!lane || *lane == tape_run_->lane)) {
        // closeLane removes a kept tab from the live lane registry. Preserve
        // the exact record the floor already admitted, so the scoped engine
        // reads its terminal state and offers that run's Branch and Keep.
        return tape_run_->execution_id;
      }
    }
  }
  ResetTapeRun();
  return {};
}

void ComposerDocument::BranchTapeFromWindow(
    const std::string& tab_revision,
    const std::string& execution_id,
    const std::string& observation_id,
    const std::string& body_json,
    BranchTapeFromWindowCallback reply) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  auto* session = CurrentSession();
  auto* window = session ? session->browser.get() : nullptr;
  auto* source = ActiveTab();
  auto* host = automation::GetBrowserAutomationHost();
  if (!window || !source || !host || tape_branch_pending_ || !HasUserAction() ||
      window->GetProfile() != host->GetAutomationProfile() ||
      !startup::IsTapeBranchId(execution_id) ||
      !startup::IsTapeBranchId(observation_id) || body_json.size() > 8192) {
    std::move(reply).Run(std::string());
    return;
  }
  bool linux_child = false;
#if BUILDFLAG(IS_LINUX)
  const auto* init = BrowserInitState::From(window);
  linux_child = init && init->RequiresMagicanWorkspaceSession();
#endif
  if (CurrentTapeExecution(tab_revision, linux_child) != execution_id ||
      !tape_run_) {
    std::move(reply).Run(std::string());
    return;
  }
  const auto* status = host->registry().observers().GetStatus(tape_run_->lane);
  if (!tape_run_->ended &&
      (!status || status->execution_id != execution_id ||
       (status->status != automation::LaneRunStatus::kSucceeded &&
        status->status != automation::LaneRunStatus::kFailed))) {
    std::move(reply).Run(std::string());
    return;
  }
  const auto authority = tape_run_->authority;
  startup::Scope scope;
  if (const auto* login = std::get_if<FeedAuthority>(&authority)) {
    scope = {.principal = login->principal, .workspace = login->workspace};
  }
#if BUILDFLAG(IS_LINUX)
  if (linux_child && init->magican_workspace()) {
    scope = {.principal = init->magican_workspace()->principal,
             .workspace = init->magican_workspace()->workspace_id};
  }
#endif
  auto body = base::JSONReader::ReadDict(body_json, base::JSON_PARSE_RFC);
  const auto* task = body ? body->FindString("task_id") : nullptr;
  const auto* instruction = body ? body->FindString("instruction") : nullptr;
  const auto* request = body ? body->FindString("request_id") : nullptr;
  const auto* frame_execution =
      body ? body->FindString("frame_execution_id") : nullptr;
  const auto request_id =
      request ? base::Uuid::ParseCaseInsensitive(*request) : base::Uuid();
  const int window_id = window->GetSessionID().id();
  const int tab_id = sessions::SessionTabHelper::IdForTab(source).id();
  if (scope.principal.empty() || scope.workspace.empty() || window_id <= 0 ||
      tab_id <= 0 || !body || body->size() != (frame_execution ? 4u : 3u) ||
      !task || !startup::IsTapeBranchId(*task) || !instruction ||
      instruction->empty() || instruction->size() > 4096 ||
      instruction->find('\0') != std::string::npos || !request_id.is_valid() ||
      (frame_execution && (!startup::IsTapeBranchId(*frame_execution) ||
                           *frame_execution == execution_id)) ||
      !render_frame_host().ConsumeTransientUserActivation()) {
    std::move(reply).Run(std::string());
    return;
  }
  if (tape_branch_source_) {
    tape_branch_source_->data.store(false);
  }
  auto live =
      base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
  const auto revision = settings::EngineRouteRevision();
  const auto owner = window->GetWeakPtr();
  auto context_current = base::BindRepeating(
      [](base::WeakPtr<ComposerDocument> self,
         base::WeakPtr<BrowserWindowInterface> owner,
         content::WeakDocumentPtr document, const std::string& tab_revision,
         const TapeAuthority& authority, uint64_t route_revision,
         scoped_refptr<startup::CustodyLiveness> live) {
        auto* frame = document.AsRenderFrameHostIfValid();
        auto* session = self ? self->CurrentSession() : nullptr;
        auto* source = self ? self->ActiveTab() : nullptr;
        if (!live->data.load() || !owner || owner->IsDeleteScheduled() ||
            !owner->IsActive() || !session || !session->IsInteractive() ||
            session->browser.get() != owner.get() || !frame || !source ||
            source->GetPrimaryMainFrame() != frame ||
            source->GetController().GetPendingEntry() ||
            !CanSharePageContext(*source) ||
            self->tab_revision_.ToString() != tab_revision ||
            settings::EngineRouteRevision() != route_revision) {
          return false;
        }
        if (const auto* login = std::get_if<FeedAuthority>(&authority)) {
          return LiveFeedAuthority(*owner, /*admit_linux_profile=*/true) ==
                 *login;
        }
#if BUILDFLAG(IS_LINUX)
        return startup::LinuxWorkspaceWindowSession::CurrentKey(*owner) ==
               std::get<base::UnguessableToken>(authority);
#else
        return false;
#endif
      },
      weak_factory_.GetWeakPtr(), owner,
      source->GetPrimaryMainFrame()->GetWeakDocumentPtr(), tab_revision,
      authority, revision, live);
  auto grant = base::DictValue()
                   .Set("windowId", window_id)
                   .Set("tabId", tab_id)
                   .Set("sourceExecutionId", execution_id)
                   .Set("observationId", observation_id)
                   .Set("requestId", request_id.AsLowercaseString())
                   .Set("principal", scope.principal)
                   .Set("workspace", scope.workspace);
  const auto delegated = frame_execution ? *frame_execution : std::string();
  if (frame_execution) {
    grant.Set("frameExecutionId", delegated);
  }
  const auto old_lane = tape_run_->lane;
  std::string ticket = host->MintTapeBranchGrant(
      std::move(grant),
      base::BindRepeating(
          [](base::WeakPtr<ComposerDocument> self,
             const base::RepeatingCallback<bool()>& context_current,
             const std::string& tab_revision, const std::string& execution,
             const std::string& lane, bool linux_child) {
            return self && context_current.Run() &&
                   self->CurrentTapeExecution(tab_revision, linux_child) ==
                       execution &&
                   self->tape_run_ && self->tape_run_->lane == lane;
          },
          weak_factory_.GetWeakPtr(), context_current, tab_revision,
          execution_id, old_lane, linux_child));
  if (ticket.empty()) {
    std::move(reply).Run(std::string());
    return;
  }
  body->Set("request_id", request_id.AsLowercaseString());
  body->Set("source_window", base::DictValue()
                                 .Set("window_id", window_id)
                                 .Set("tab_id", tab_id)
                                 .Set("ticket", std::move(ticket)));
  auto json = base::WriteJson(*body);
  if (!json) {
    live->data.store(false);
    std::move(reply).Run(std::string());
    return;
  }

  tape_branch_source_ = live;
  tape_branch_pending_ = true;
  auto finish = base::BindOnce(
      [](base::WeakPtr<ComposerDocument> self,
         base::RepeatingCallback<bool()> current,
         scoped_refptr<startup::CustodyLiveness> live, int window_id,
         std::string execution, std::string observation, std::string delegated,
         BranchTapeFromWindowCallback reply,
         std::optional<credential::InboundHttp> response) {
        if (!self) {
          return;
        }
        self->tape_branch_pending_ = false;
        if (!current.Run()) {
          live->data.store(false);
          std::move(reply).Run(std::string());
          return;
        }
        if (!response || response->body.size() > 8192) {
          std::move(reply).Run(
              base::WriteJson(base::DictValue().Set("status", 503))
                  .value_or(std::string()));
          return;
        }
        auto body =
            base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
        base::DictValue out;
        if (response->status == 202 && body &&
            body->FindInt("source_window_id") == window_id &&
            body->FindString("source_execution_id") &&
            *body->FindString("source_execution_id") == execution &&
            body->FindString("observation_id") &&
            *body->FindString("observation_id") == observation &&
            (delegated.empty()
                 ? !body->contains("frame_execution_id")
                 : body->FindString("frame_execution_id") &&
                       *body->FindString("frame_execution_id") == delegated)) {
          const auto* task = body->FindString("task_id");
          const auto* successor = body->FindString("execution_id");
          if (task && startup::IsTapeBranchId(*task) && successor &&
              startup::IsTapeBranchId(*successor) && *successor != execution) {
            out = base::DictValue()
                      .Set("task_id", *task)
                      .Set("execution_id", *successor)
                      .Set("source_execution_id", execution)
                      .Set("observation_id", observation);
            if (!delegated.empty()) {
              out.Set("frame_execution_id", delegated);
            }
          }
        }
        const auto* error = body ? body->FindString("error") : nullptr;
        if (response->status >= 400 && error &&
            startup::IsTapeBranchId(*error)) {
          out.Set("error", *error);
        }
        const int status =
            response->status == 202 && out.empty() ? 503 : response->status;
        if (status >= 400 && status < 500) {
          live->data.store(false);
        }
        std::move(reply).Run(base::WriteJson(base::DictValue()
                                                 .Set("status", status)
                                                 .Set("body", std::move(out)))
                                 .value_or(std::string()));
      },
      weak_factory_.GetWeakPtr(), context_current, live, window_id,
      execution_id, observation_id, delegated, std::move(reply));
  auto [complete, unavailable] = base::SplitOnceCallback(std::move(finish));
  bool posted = false;
#if BUILDFLAG(IS_LINUX)
  if (linux_child) {
    posted = startup::LinuxWorkspaceWindowSession::StartTapeBranch(
        *window, execution_id, observation_id, std::move(*json), live,
        std::move(complete));
  } else {
    posted = startup::StartLinuxPersonalTapeBranch(
        *window, revision, execution_id, observation_id, std::move(*json), live,
        std::move(complete));
  }
#elif BUILDFLAG(IS_MAC)
  const auto& login = std::get<FeedAuthority>(authority);
  if (login.workspace_session) {
    posted = base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(
            [](scoped_refptr<startup::WorkspaceWindowSession> session,
               uint64_t revision, std::string execution,
               std::string observation, std::string body,
               scoped_refptr<startup::CustodyLiveness> live) {
              return session->RequestTapeBranch(
                  revision, execution, observation, std::move(body), *live);
            },
            login.workspace_session, revision, execution_id, observation_id,
            std::move(*json), live),
        std::move(complete));
  } else {
    const auto tag = startup::GetStartupSession().VerifiedSessionBearerTag(
        reinterpret_cast<uintptr_t>(window->GetProfile()));
    if (tag) {
      auto owner = startup::MakeCustodyOwner(window->GetProfile()->GetPath());
      auto custody = startup::ObserveCustody(owner);
      custody.document = live;
      posted = base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&startup::RequestPersonalTapeBranch, std::move(owner),
                         std::move(custody), scope, *tag, revision,
                         execution_id, observation_id, std::move(*json)),
          std::move(complete));
    }
  }
#endif
  if (!posted) {
    live->data.store(false);
    std::move(unavailable).Run(std::nullopt);
  }
#else
  std::move(reply).Run(std::string());
#endif
}

void ComposerDocument::ReadLinuxWorkspaceTape(
    const std::string& tab_revision,
    ReadLinuxWorkspaceTapeCallback reply) {
#if BUILDFLAG(IS_LINUX)
  auto* session = CurrentSession();
  auto* browser = session ? session->browser.get() : nullptr;
  const auto* init = browser ? BrowserInitState::From(browser) : nullptr;
  if (!init || !init->RequiresMagicanWorkspaceSession()) {
    std::move(reply).Run(std::string());
    return;
  }
  const auto workspace_key =
      startup::LinuxWorkspaceWindowSession::CurrentKey(*browser);
  if (workspace_key && !linux_tape_read_pending_) {
    const auto execution =
        CurrentTapeExecution(tab_revision, /*use_linux_workspace=*/true);
    if (!execution.empty()) {
      linux_tape_read_pending_ = true;
      auto [complete, unavailable] = base::SplitOnceCallback(std::move(reply));
      if (!startup::LinuxWorkspaceWindowSession::ReadTapePanel(
              *browser, execution,
              base::BindOnce(&ComposerDocument::FinishLinuxWorkspaceTape,
                             weak_factory_.GetWeakPtr(), tab_revision,
                             execution, *workspace_key,
                             settings::EngineRouteRevision(),
                             std::move(complete)))) {
        linux_tape_read_pending_ = false;
        std::move(unavailable).Run("null");
      }
      return;
    }
  }
  // JSON null identifies a tagged window with no admitted Tape. The floor
  // must not fall through to the profile route in that case.
  std::move(reply).Run("null");
#else
  std::move(reply).Run(std::string());
#endif
}

#if BUILDFLAG(IS_LINUX)
void ComposerDocument::FinishLinuxWorkspaceTape(
    std::string tab_revision,
    std::string execution,
    base::UnguessableToken workspace_key,
    uint64_t route_revision,
    ReadLinuxWorkspaceTapeCallback reply,
    std::optional<credential::InboundHttp> response) {
  linux_tape_read_pending_ = false;
  auto* session = CurrentSession();
  auto* browser = session ? session->browser.get() : nullptr;
  const auto* init = browser ? BrowserInitState::From(browser) : nullptr;
  if (!response || response->status != 200 ||
      response->body.size() > credential::kMaxResponseBodyBytes ||
      settings::EngineRouteRevision() != route_revision || !init ||
      !init->magican_workspace() || !tape_run_ ||
      tape_run_->authority != TapeAuthority(workspace_key) ||
      tape_run_->execution_id != execution ||
      startup::LinuxWorkspaceWindowSession::CurrentKey(*browser) !=
          workspace_key ||
      CurrentTapeExecution(tab_revision, /*use_linux_workspace=*/true) !=
          execution) {
    std::move(reply).Run("null");
    return;
  }

  const auto panel =
      base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
  const auto* overview = panel ? panel->FindDict("overview") : nullptr;
  const auto* run = overview ? overview->FindString("execution_id") : nullptr;
  const auto* principal =
      overview ? overview->FindString("principal") : nullptr;
  const auto* workspace =
      overview ? overview->FindString("workspace") : nullptr;
  const auto& binding = *init->magican_workspace();
  if (!run || *run != execution || !principal ||
      *principal != binding.principal || !workspace ||
      *workspace != binding.workspace_id) {
    linux_tape_.reset();
    std::move(reply).Run("null");
    return;
  }
  const auto* task = overview->FindString("task_id");
  const auto* debug = panel->FindDict("debug");
  const auto* observations = debug ? debug->FindList("observations") : nullptr;
  if (!task || !startup::IsTapeBranchId(*task) || !observations) {
    linux_tape_.reset();
    std::move(reply).Run("null");
    return;
  }
  if (!linux_tape_ || linux_tape_->revision != tab_revision ||
      linux_tape_->key != workspace_key ||
      linux_tape_->window.get() != browser ||
      linux_tape_->route_revision != route_revision ||
      linux_tape_->lane != tape_run_->lane ||
      linux_tape_->tape.task() != *task ||
      linux_tape_->tape.execution() != execution) {
    linux_tape_ = std::make_unique<LinuxTapeSource>(
        browser->GetWeakPtr(), tab_revision, workspace_key, route_revision,
        tape_run_->lane, *task, execution);
  }
  std::string snapshot = linux_tape_->tape.Snapshot(*panel, *observations);
  if (snapshot == "null") {
    linux_tape_.reset();
  }
  std::move(reply).Run(std::move(snapshot));
}

ComposerDocument::LinuxTapeSource* ComposerDocument::CurrentLinuxTape(
    std::string_view revision,
    std::string_view execution) {
  const auto* session = CurrentSession();
  auto* window = session ? session->browser.get() : nullptr;
  if (!linux_tape_ || !window || linux_tape_->window.get() != window ||
      linux_tape_->revision != revision ||
      linux_tape_->tape.execution() != execution) {
    return nullptr;
  }
  if (settings::EngineRouteRevision() != linux_tape_->route_revision ||
      startup::LinuxWorkspaceWindowSession::CurrentKey(*window) !=
          linux_tape_->key ||
      CurrentTapeExecution(std::string(revision),
                           /*use_linux_workspace=*/true) != execution ||
      !linux_tape_ || !tape_run_ || tape_run_->lane != linux_tape_->lane) {
    linux_tape_.reset();
    return nullptr;
  }
  return linux_tape_.get();
}

void ComposerDocument::RunLinuxTapeRequest(LinuxTapeSource& source,
                                           std::string path,
                                           std::string body,
                                           LinuxTapeProjection project,
                                           LinuxTapeReply reply) {
  const bool keep = !body.empty();
  if (path.empty() || linux_tape_requests_pending_ >= 4 ||
      (keep && linux_tape_keep_pending_)) {
    std::move(reply).Run(std::string());
    return;
  }
  ++linux_tape_requests_pending_;
  if (keep) {
    linux_tape_keep_pending_ = true;
  }
  auto finish = base::BindOnce(
      [](base::WeakPtr<ComposerDocument> self,
         scoped_refptr<startup::CustodyLiveness> lease, std::string revision,
         std::string execution, bool keep, LinuxTapeProjection project,
         LinuxTapeReply reply,
         std::optional<credential::InboundHttp> response) {
        if (!self) {
          return;
        }
        --self->linux_tape_requests_pending_;
        if (keep) {
          self->linux_tape_keep_pending_ = false;
        }
        auto* current = self->CurrentLinuxTape(revision, execution);
        std::move(reply).Run(
            response && current && current->live == lease
                ? std::move(project).Run(current->tape, *response)
                : std::string());
      },
      weak_factory_.GetWeakPtr(), source.live, source.revision,
      source.tape.execution(), keep, std::move(project), std::move(reply));
  auto [complete, refused] = base::SplitOnceCallback(std::move(finish));
  if (!source.window ||
      !startup::LinuxWorkspaceWindowSession::StartTapeBrokerRequest(
          *source.window, source.key, std::move(path), std::move(body),
          source.live, std::move(complete))) {
    std::move(refused).Run(std::nullopt);
  }
}
#endif

void ComposerDocument::ReadLinuxWorkspaceTapePage(
    const std::string& tab_revision,
    const std::string& execution_id,
    const std::string& before_cursor_json,
    ReadLinuxWorkspaceTapePageCallback reply) {
#if BUILDFLAG(IS_LINUX)
  if (auto* source = CurrentLinuxTape(tab_revision, execution_id)) {
    RunLinuxTapeRequest(
        *source, source->tape.PagePath(before_cursor_json), {},
        base::BindOnce([](startup::LinuxWorkspaceTape& tape,
                          const credential::InboundHttp& response) {
          return tape.Page(response);
        }),
        std::move(reply));
    return;
  }
#endif
  std::move(reply).Run(std::string());
}

void ComposerDocument::ReadLinuxWorkspaceTapeFrame(
    const std::string& tab_revision,
    const std::string& execution_id,
    const std::string& observation_id,
    const std::string& frame_execution_id,
    ReadLinuxWorkspaceTapeFrameCallback reply) {
#if BUILDFLAG(IS_LINUX)
  if (auto* source = CurrentLinuxTape(tab_revision, execution_id)) {
    RunLinuxTapeRequest(
        *source, source->tape.FramePath(observation_id, frame_execution_id), {},
        base::BindOnce(
            [](std::string observation, std::string frame_execution,
               startup::LinuxWorkspaceTape& tape,
               const credential::InboundHttp& response) {
              // A later page may have withdrawn the frame during the read.
              if (response.status != 200 ||
                  tape.FramePath(observation, frame_execution).empty()) {
                return std::string();
              }
              return response.body;
            },
            observation_id, frame_execution_id),
        std::move(reply));
    return;
  }
#endif
  std::move(reply).Run(std::string());
}

void ComposerDocument::ActLinuxWorkspaceTapeEnding(
    const std::string& tab_revision,
    const std::string& execution_id,
    const std::string& action,
    const std::string& body_json,
    ActLinuxWorkspaceTapeEndingCallback reply) {
#if BUILDFLAG(IS_LINUX)
  auto* source = CurrentLinuxTape(tab_revision, execution_id);
  auto keep = source && action == "keep" ? source->tape.PrepareKeep(body_json)
                                         : std::nullopt;
  if (keep && HasUserAction() &&
      render_frame_host().ConsumeTransientUserActivation()) {
    RunLinuxTapeRequest(*source, std::move(keep->path), std::move(keep->body),
                        base::BindOnce(
                            [](bool exact, startup::LinuxWorkspaceTape& tape,
                               const credential::InboundHttp& response) {
                              return startup::LinuxWorkspaceTape::KeepReply(
                                  response, tape.execution(), exact);
                            },
                            keep->exact),
                        std::move(reply));
    return;
  }
  // A known refusal before dispatch. Missing or stale replies after a
  // dispatch stay empty so the caller keeps the exact idempotency identity.
  std::move(reply).Run(
      R"({"status":409,"body":{"error":"tape_source_unavailable"}})");
#else
  std::move(reply).Run(std::string());
#endif
}

void ComposerDocument::ResetTapeRun() {
  tape_run_.reset();
#if BUILDFLAG(IS_LINUX)
  linux_tape_.reset();
#endif
}

void ComposerDocument::ObserveTapeRuns(
    automation::BrowserAutomationHost& host) {
  if (observing_tape_runs_) {
    return;
  }
  host.registry().observers().AddStatusObserver(this);
  observing_tape_runs_ = true;
  tape_control_subscription_ =
      host.AddControlConnectionObserver(base::BindRepeating(
          [](base::WeakPtr<ComposerDocument> document, bool connected) {
            if (document && !connected) {
              document->ResetTapeRun();
            }
          },
          weak_factory_.GetWeakPtr()));
}

void ComposerDocument::OnLaneStatusChanged(
    const automation::LaneStatus& status) {
  if (tape_run_ && tape_run_->lane == status.lane &&
      tape_run_->execution_id != status.execution_id) {
    ResetTapeRun();
  }
}

void ComposerDocument::OnLaneRunOpened(const std::string& lane) {
  if (tape_run_ && tape_run_->lane == lane) {
    ResetTapeRun();
  }
}

void ComposerDocument::OnLaneRunEnded(const std::string& lane) {
  if (tape_run_ && tape_run_->lane == lane) {
    tape_run_->ended = true;
  }
}

void ComposerDocument::OnLaneRevoked(const std::string& lane) {
  if (tape_run_ && tape_run_->lane == lane && !tape_run_->ended) {
    ResetTapeRun();
  }
}

void ComposerDocument::ArmSelection(const std::string& tab_revision,
                                    ArmSelectionCallback reply) {
  RefreshPanelTarget();
  auto* tab = ActiveTab();
  auto authority = PanelContextAuthority();
  if (!CurrentSession() || !HasUserAction() || !tab ||
      !CanSharePageContext(*tab) || !MatchesPanelContextAuthority(authority) ||
      tab_revision != tab_revision_.ToString() ||
      !render_frame_host().ConsumeTransientUserActivation()) {
    std::move(reply).Run(false);
    return;
  }
  selection_armed_revision_ = tab_revision;
  selection_authority_ = std::move(authority);
  auto* frame = tab->GetPrimaryMainFrame();
  auto* view =
      frame && tab->GetFocusedFrame() == frame ? frame->GetView() : nullptr;
  SelectionFor(frame, view ? view->GetSelectedText() : std::u16string());
  std::move(reply).Run(true);
}

void ComposerDocument::CaptureTabView(const std::string& tab_revision,
                                      CaptureTabViewCallback reply) {
  RefreshPanelTarget();
  auto* session = CurrentSession();
  auto* source = ActiveTab();
  auto authority = PanelContextAuthority();
  // A screen capture needs a real gesture in the composer, spent here.
  if (!session || !HasUserAction() || !source ||
      !CanSharePageContext(*source) ||
      !MatchesPanelContextAuthority(authority) ||
      GetProfile()->GetPrefs()->GetBoolean(prefs::kDisableScreenshots) ||
      tab_revision != tab_revision_.ToString() ||
      !render_frame_host().ConsumeTransientUserActivation()) {
    std::move(reply).Run(nullptr);
    return;
  }
  if (tab_view_cancellation_) {
    tab_view_cancellation_->data.Set();
  }
  tab_view_cancellation_ =
      base::MakeRefCounted<menus::VisibleTabCaptureCancellation>();
#if BUILDFLAG(IS_MAC)
  if (session->IsPanel()) {
    session->region_preview = tab_view_cancellation_;
    auto [success_reply, refused_reply] =
        base::SplitOnceCallback(std::move(reply));
    auto on_preview = base::BindOnce(
        [](base::WeakPtr<ComposerDocument> document,
           CaptureTabViewCallback reply,
           base::WeakPtr<content::WebContents> tab,
           scoped_refptr<menus::VisibleTabCaptureCancellation> cancellation,
           std::string revision, std::optional<FeedAuthority> authority,
           helpers::DesktopRouteReply result) {
          base::ScopedClosureRunner settle(base::BindOnce(
              [](scoped_refptr<menus::VisibleTabCaptureCancellation> request) {
                request->data.Set();
              },
              cancellation));
          if (!document) {
            std::move(reply).Run(nullptr);
            return;
          }
          auto* data = result.body.FindString("data");
          const auto width = result.body.FindInt("width");
          const auto height = result.body.FindInt("height");
          if (result.status != 200 || !data || !width || !height) {
            std::move(reply).Run(nullptr);
            return;
          }
          document->FinishTabView(std::move(reply), std::move(tab),
                                  std::move(cancellation), std::move(revision),
                                  std::move(authority),
                                  base::ok(menus::VisibleTabJpeg{
                                      std::move(*data), *width, *height}));
        },
        weak_factory_.GetWeakPtr(), std::move(success_reply),
        source->GetWeakPtr(), tab_view_cancellation_, tab_revision, authority);
    auto is_current = base::BindRepeating(
        [](const scoped_refptr<menus::VisibleTabCaptureCancellation>& request) {
          return !request->data.IsSet();
        },
        tab_view_cancellation_);
    if (!helpers::RequestDesktopScreenPreview(
            helpers::ScreenPreview::kRegion, std::move(is_current),
            base::BindPostTaskToCurrentDefault(std::move(on_preview)))) {
      tab_view_cancellation_->data.Set();
      std::move(refused_reply).Run(nullptr);
    }
    return;
  }
#endif
  menus::CaptureVisibleTabJpeg(
      source,
      base::BindRepeating(
          [](base::WeakPtr<ComposerDocument> self,
             base::WeakPtr<content::WebContents> tab,
             const std::string& revision,
             const std::optional<FeedAuthority>& authority) {
            if (!self || !tab) {
              return false;
            }
            // A window can hide or minimize while the capture encodes,
            // without the floating panel itself losing focus.
            self->RefreshPanelTarget();
            return tab && self->ActiveTab() == tab.get() &&
                   revision == self->tab_revision_.ToString() &&
                   self->MatchesPanelContextAuthority(authority) &&
                   CanSharePageContext(*tab);
          },
          weak_factory_.GetWeakPtr(), source->GetWeakPtr(), tab_revision,
          authority),
      tab_view_cancellation_,
      base::BindOnce(&ComposerDocument::FinishTabView,
                     weak_factory_.GetWeakPtr(), std::move(reply),
                     source->GetWeakPtr(), tab_view_cancellation_, tab_revision,
                     authority));
}

void ComposerDocument::FinishTabView(
    CaptureTabViewCallback reply,
    base::WeakPtr<content::WebContents> source,
    scoped_refptr<menus::VisibleTabCaptureCancellation> cancellation,
    std::string revision,
    std::optional<FeedAuthority> authority,
    base::expected<menus::VisibleTabJpeg, std::string> jpeg) {
  RefreshPanelTarget();
  auto* session = CurrentSession();
  bool can_receive = session && session->IsInteractive();
#if BUILDFLAG(IS_MAC)
  // The signed screen picker borrows key status. Deliver only to the still
  // visible document that requested this exact region.
  can_receive = can_receive || (session && session->panel_visible &&
                                session->region_preview == cancellation);
#endif
  if (!jpeg.has_value() || !can_receive || !source ||
      source.get() != ActiveTab() || cancellation != tab_view_cancellation_ ||
      cancellation->data.IsSet() || revision != tab_revision_.ToString() ||
      !MatchesPanelContextAuthority(authority) ||
      GetProfile()->GetPrefs()->GetBoolean(prefs::kDisableScreenshots) ||
      !CanSharePageContext(*source)) {
    std::move(reply).Run(nullptr);
    return;
  }
  std::move(reply).Run(mojom::ComposerTabCapture::New(
      "image/jpeg", std::move(jpeg->base64), static_cast<uint32_t>(jpeg->width),
      static_cast<uint32_t>(jpeg->height), std::move(revision)));
}

void ComposerDocument::SamplePageMetadata(
    ReadPageContextCallback reply,
    std::string revision,
    std::optional<FeedAuthority> authority,
    std::unique_ptr<ThreadBindingCapture> capture) {
  if (!capture || !capture->IsActive() ||
      revision != tab_revision_.ToString() ||
      !MatchesPanelContextAuthority(authority)) {
    std::move(reply).Run(nullptr);
    return;
  }
  auto* source = capture->SourceIfCurrent();
  if (!source || !CanSharePageContext(*source)) {
    std::move(reply).Run(nullptr);
    return;
  }
  menus::RunAssistScriptInFrame(
      source->GetPrimaryMainFrame(), menus::AssistScript::kPageMetadata,
      menus::kFrameAnswerTimeout,
      base::BindOnce(&ComposerDocument::FinishPageContext,
                     weak_factory_.GetWeakPtr(), std::move(reply),
                     std::move(revision), std::move(authority),
                     std::move(capture)));
}

void ComposerDocument::FinishPageContext(
    ReadPageContextCallback reply,
    std::string revision,
    std::optional<FeedAuthority> authority,
    std::unique_ptr<ThreadBindingCapture> capture,
    std::optional<base::DictValue> metadata) {
  auto* active = ActiveTab();
  auto* session = CurrentSession();
  if (!session || !session->IsInteractive() || !active || !tabs_ ||
      !capture->IsActive() || revision != tab_revision_.ToString() ||
      !MatchesPanelContextAuthority(authority) ||
      !CanSharePageContext(*active)) {
    std::move(reply).Run(nullptr);
    return;
  }

  std::vector<mojom::ComposerContextTabPtr> other_tabs;
  std::map<int, OfferedContextTab> current_offers;
  auto add_tab = [&](int index) {
    auto* source = tabs_->GetWebContentsAt(index);
    if (source == active || !CanSharePageContext(*source) ||
        !CanCaptureThreadBinding(*source) || other_tabs.size() >= 64) {
      return;
    }
    const int id = sessions::SessionTabHelper::IdForTab(source).id();
    if (id <= 0) {
      return;
    }
    auto* frame = source->GetPrimaryMainFrame();
    const GURL& url = frame->GetLastCommittedURL();
    const auto found = offered_context_tabs_.find(id);
    std::string token;
    if (found != offered_context_tabs_.end() &&
        found->second.document.AsRenderFrameHostIfValid() == frame &&
        found->second.url == url) {
      token = found->second.token;
    } else {
      token = base::UnguessableToken::Create().ToString();
    }
    current_offers.emplace(
        id, OfferedContextTab{token, frame->GetWeakDocumentPtr(), url});
    other_tabs.push_back(mojom::ComposerContextTab::New(
        token, url.spec(), base::UTF16ToUTF8(source->GetTitle()), id));
  };

  // The floating panel has no browser tab strip. Its context menu offers the
  // front tab and selection without enumerating the rest of the window.
  if (!session->IsPanel()) {
    const auto split = tabs_->GetSplitForTab(tabs_->active_index());
    if (split) {
      for (int index = 0; index < tabs_->count(); ++index) {
        if (tabs_->GetSplitForTab(index) == split) {
          add_tab(index);
        }
      }
    }
    for (int index = 0; index < tabs_->count() && other_tabs.size() < 64;
         ++index) {
      if (!split || tabs_->GetSplitForTab(index) != split) {
        add_tab(index);
      }
    }
  }
  offered_context_tabs_ = std::move(current_offers);
  const auto* canonical =
      metadata ? metadata->FindString("canonicalUrl") : nullptr;
  const auto* og = metadata ? metadata->FindString("ogUrl") : nullptr;
  std::move(reply).Run(mojom::ComposerPageContext::New(
      std::move(revision), capture->snapshot()->Clone(),
      canonical ? *canonical : "", og ? *og : "", std::move(other_tabs),
      nullptr));
}

void ComposerDocument::GetState(GetStateCallback reply) {
  RefreshPanelTarget();
  if (auto* session = CurrentSession(); session && session->IsPanel()) {
    ApplyModePolicy();
  }
  std::move(reply).Run(ReadState());
}

void ComposerDocument::PublishState() {
  if (CurrentSession()) {
    ApplyModePolicy();
#if BUILDFLAG(IS_MAC)
    if (mounted_drop_mic_ && mounted_drop_mic_.get() != ActiveDropMic()) {
      ReleaseDropMic();
    }
#endif
    client_->OnTabState(ReadState());
    UpdateGoChrome();
    PublishToolbarMode();
  }
}

void ComposerDocument::WatchActiveTab() {
  auto* tab = ActiveTab();
  if (web_contents() != tab) {
    Observe(tab);
    pending_mode_navigation_.reset();
    studio_mode_document_ = {};
    InvalidateContext();
  }
  PublishState();
}

void ComposerDocument::OnPanelVisibilityChanged() {
  auto* session = CurrentSession();
  if (!session) {
    return;
  }
  if (!session->panel_visible) {
    browsers_.Reset();
  } else if (auto* collection = GlobalBrowserCollection::GetInstance();
             collection && !browsers_.IsObserving()) {
    browsers_.Observe(collection);
  }
  RefreshPanelTarget();
  if (session->panel_visible) {
    PublishState();
  }
}

void ComposerDocument::RefreshPanelTarget() {
  auto* session = CurrentSession();
  if (!session || !session->IsPanel()) {
    return;
  }

  BrowserWindowInterface* browser = nullptr;
  // The floating composer itself may be key. Browser activation order keeps
  // the front browser identifiable while the composer has keyboard focus.
  if (auto* collection = browsers_.GetSource()) {
    collection->ForEach(
        [&browser](BrowserWindowInterface* candidate) {
          const auto* window = candidate->GetWindow();
          if (candidate->IsDeleteScheduled() || !window ||
              !window->IsVisible() || window->IsMinimized()) {
            return true;
          }
          browser = candidate;
          return false;
        },
        BrowserCollection::Order::kActivation);
  }
  // A private window, another profile or an app window cannot expose its
  // state or cause a regular window behind it to receive the command.
  if (browser && (browser->GetProfile() != GetProfile() ||
                  browser->GetType() != BrowserWindowInterface::TYPE_NORMAL)) {
    browser = nullptr;
  }
  if (session->browser.get() == browser && (browser || !tabs_)) {
    return;
  }

  if (tabs_) {
    std::exchange(tabs_, nullptr)->RemoveObserver(this);
  }
  EndGoEdit();
  suggestions_.Reset();
  autocomplete_.reset();
  session->browser = browser ? browser->GetWeakPtr() : nullptr;
  tabs_ = browser ? browser->GetTabStripModel() : nullptr;
  if (tabs_) {
    tabs_->AddObserver(this);
  }
  WatchActiveTab();
}

void ComposerDocument::OnBrowserCreated(BrowserWindowInterface* browser) {
  RefreshPanelTarget();
}

void ComposerDocument::OnBrowserClosed(BrowserWindowInterface* browser) {
  RefreshPanelTarget();
}

void ComposerDocument::OnBrowserActivated(BrowserWindowInterface* browser) {
  RefreshPanelTarget();
  if (auto* session = CurrentSession();
      session && !session->IsPanel() && session->browser.get() == browser) {
    client_->OnTabState(ReadState());
  }
}

void ComposerDocument::OnBrowserDeactivated(BrowserWindowInterface* browser) {
  if (auto* session = CurrentSession();
      session && session->browser.get() == browser) {
    StopTutorPageCoach();
    ResetTapeRun();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    if (tape_branch_source_) {
      tape_branch_source_->data.store(false);
    }
#endif
#if BUILDFLAG(IS_MAC)
    RevokeRecoveryTicket();
    if (!session->IsPanel()) {
      CancelComposerLivePtt(session->GetWebContents());
    }
#endif
    ResolveFeedConversation(false);
    CancelRunBarRequest();
    if (!session->IsPanel()) {
      auto state = ReadState();
      if (state) {
        state->foreground_runs_attention = false;
      }
      client_->OnTabState(std::move(state));
    }
  }
  RefreshPanelTarget();
}

void ComposerDocument::InvalidateContext() {
  CancelRunBarRequest();
  StopTutorPageCoach();
  ResolveFeedConversation(false);
  ReleaseCapturedAsk();
  ReportDisplayedRun(tab_revision_.ToString(), {});
  context_token_ = base::UnguessableToken::Create();
  tab_revision_ = base::UnguessableToken::Create();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (tape_branch_source_) {
    tape_branch_source_->data.store(false);
  }
#endif
  ResetTapeRun();
#if BUILDFLAG(IS_MAC)
  if (auto* session = CurrentSession()) {
    CancelComposerLivePtt(session->GetWebContents());
  }
  studio_mode_anchor_ = gfx::Rect();
  picked_preview_revision_.reset();
  ClearCommittedPreview();
#endif
  selection_armed_revision_.clear();
  selection_authority_.reset();
  if (tab_view_cancellation_) {
    tab_view_cancellation_->data.Set();
    tab_view_cancellation_.reset();
  }
  EndGoEdit();
  UpdateGoChrome(true);
  if (client_.is_bound()) {
    client_->OnSelection(std::nullopt, false);
  }
}

void ComposerDocument::BeginModeRequest(content::RenderFrameHost& source,
                                        mojom::ComposerMode mode,
                                        base::OnceCallback<void(bool)> reply) {
  auto* session = CurrentSession();
  auto* window = ForegroundFeedWindow(source);
  auto* active_tab = ActiveTab();
  auto* source_contents = content::WebContents::FromRenderFrameHost(&source);
  // Only the window's own active feed page, on a user gesture, and only into a
  // mode the active tab's policy allows. Nothing but the mode is passed on.
  if (!session || session->IsPanel() || !window ||
      session->browser.get() != window || !active_tab || !source_contents ||
      active_tab != source_contents ||
      active_tab->GetController().GetPendingEntry() || !client_.is_bound() ||
      !session->go_chrome ||
      (mode != mojom::ComposerMode::kGo && mode != mojom::ComposerMode::kDo &&
       mode != mojom::ComposerMode::kTeach)) {
    std::move(reply).Run(false);
    return;
  }
  if (const auto policy = ReadModePolicy(active_tab);
      policy && !ModeAllowed(*policy, mode)) {
    std::move(reply).Run(false);
    return;
  }
  if (!source.ConsumeTransientUserActivation()) {
    std::move(reply).Run(false);
    return;
  }
  PublishState();
  client_->OnModeRequest(tab_revision_.ToString(), mode);
  std::move(reply).Run(true);
}

bool ComposerDocument::CanOpenRunBar(content::RenderFrameHost& source,
                                     mojom::ComposerMode mode) {
  auto* session = CurrentSession();
  auto* window = ForegroundRunBarWindow(source);
  auto* tab = ActiveTab();
  if (!session || !window || session->browser.get() != window ||
      session->IsPanel() || !session->IsInteractive() || !session->focus_dock ||
      !session->go_chrome || !client_.is_bound() || !client_.is_connected() ||
      !tab || tab->GetPrimaryMainFrame() != &source || NoAiTab(tab) ||
      (mode != mojom::ComposerMode::kDo && mode != mojom::ComposerMode::kDev)) {
    return false;
  }
  const auto policy = ReadModePolicy(tab);
  return policy && ModeAllowed(*policy, mode);
}

void ComposerDocument::OpenRunBar(content::RenderFrameHost& source,
                                  mojom::ComposerMode mode,
                                  base::OnceCallback<void(bool)> reply) {
  if (pending_run_bar_ || pending_feed_ || !CanOpenRunBar(source, mode)) {
    std::move(reply).Run(false);
    return;
  }
  auto authority = LiveFeedAuthority(*CurrentSession()->browser,
                                     /*admit_linux_profile=*/true);
  if (!authority || !source.ConsumeTransientUserActivation()) {
    std::move(reply).Run(false);
    return;
  }
  constexpr auto kReplyWindow = base::Seconds(2);
  pending_run_bar_.emplace(PendingRunBarRequest{
      base::UnguessableToken::Create(), tab_revision_,
      source.GetWeakDocumentPtr(), source.GetLastCommittedURL(),
      std::move(*authority), mode, base::Time::Now() + kReplyWindow,
      std::move(reply)});
  run_bar_timer_.Start(FROM_HERE, kReplyWindow,
                       base::BindOnce(&ComposerDocument::CancelRunBarRequest,
                                      weak_factory_.GetWeakPtr()));
  const auto current = weak_factory_.GetWeakPtr();
  PublishState();
  if (!current || !pending_run_bar_) {
    return;
  }
  const auto& pending = *pending_run_bar_;
  client_->OnRunBarRequest(pending.id.ToString(),
                           pending.tab_revision.ToString(), pending.mode,
                           pending.deadline.InMillisecondsSinceUnixEpoch());
}

void ComposerDocument::FinishRunBarRequest(const std::string& request_id,
                                           bool opened) {
  if (!pending_run_bar_ || request_id != pending_run_bar_->id.ToString()) {
    return;
  }
  auto& pending = *pending_run_bar_;
  auto* source = pending.source.AsRenderFrameHostIfValid();
  if (!opened || !source || pending.deadline <= base::Time::Now() ||
      pending.tab_revision != tab_revision_ ||
      pending.url != source->GetLastCommittedURL() ||
      !CanOpenRunBar(*source, pending.mode) || !mode_seen_ ||
      mode_ != pending.mode ||
      LiveFeedAuthority(*CurrentSession()->browser,
                        /*admit_linux_profile=*/true) != pending.authority) {
    CancelRunBarRequest();
    return;
  }
  auto request = std::move(pending);
  pending_run_bar_.reset();
  run_bar_timer_.Stop();
  auto focus = CurrentSession()->focus_dock;
  auto current = weak_factory_.GetWeakPtr();
  const bool focused = focus.Run();
  source = request.source.AsRenderFrameHostIfValid();
  const bool accepted =
      focused && current && source && request.tab_revision == tab_revision_ &&
      request.url == source->GetLastCommittedURL() && mode_ == request.mode &&
      CanOpenRunBar(*source, request.mode) &&
      LiveFeedAuthority(*CurrentSession()->browser,
                        /*admit_linux_profile=*/true) == request.authority;
  std::move(request.reply).Run(accepted);
}

void ComposerDocument::CancelRunBarRequest() {
  if (!pending_run_bar_) {
    return;
  }
  auto request = std::move(*pending_run_bar_);
  pending_run_bar_.reset();
  run_bar_timer_.Stop();
  if (client_.is_bound() && client_.is_connected()) {
    client_->OnRunBarRequestCancelled(request.id.ToString());
  }
  std::move(request.reply).Run(false);
}

bool ComposerDocument::FocusHostedStart(content::RenderFrameHost& source) {
  auto* session = CurrentSession();
  auto* tab = ActiveTab();
  if (!session || session->IsPanel() || !session->IsInteractive() ||
      !session->focus_dock || !tab || tab->GetController().GetPendingEntry() ||
      NoAiTab(tab)) {
    return false;
  }
  if (const auto policy = ReadModePolicy(tab);
      policy && !ModeAllowed(*policy, mojom::ComposerMode::kDo)) {
    return false;
  }
  if (!source.ConsumeTransientUserActivation()) {
    return false;
  }
  const auto current = weak_factory_.GetWeakPtr();
  auto focus = session->focus_dock;
  if (!focus.Run() || !current || current->CurrentSession() != session) {
    return false;
  }
  // Focus the editor without sampling the active tab's selection or
  // supplying a draft.
  client_->OnFocusRequest(mojom::ComposerFocusReason::kSummon);
  return true;
}

#if BUILDFLAG(IS_MAC)
namespace {

bool BoundedStudioDraftText(const std::string* text, size_t max_bytes) {
  return text && !text->empty() && text->size() <= max_bytes &&
         text->find('\0') == std::string::npos;
}

bool ValidStudioDraftAttachment(const base::Value& attachment) {
  const auto* item = attachment.GetIfDict();
  if (!item) {
    return false;
  }
  const int size = item->FindInt("size").value_or(-1);
  const bool has_label = item->contains("label");
  return item->size() == (has_label ? 5u : 4u) && size >= 0 &&
         BoundedStudioDraftText(item->FindString("attachment_id"), 512) &&
         BoundedStudioDraftText(item->FindString("filename"), 1024) &&
         BoundedStudioDraftText(item->FindString("mime_type"), 256) &&
         (!has_label ||
          BoundedStudioDraftText(item->FindString("label"), 1024));
}

bool ValidStudioDraftContext(const std::string& json) {
  if (json.size() > 256 * 1024) {
    return false;
  }
  auto context = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!context || context->empty()) {
    return false;
  }
  size_t known_fields = 0;
  if (context->contains("seedContent")) {
    if (!BoundedStudioDraftText(context->FindString("seedContent"),
                                100 * 1024)) {
      return false;
    }
    ++known_fields;
    if (context->contains("seedLabel")) {
      if (!BoundedStudioDraftText(context->FindString("seedLabel"), 1024)) {
        return false;
      }
      ++known_fields;
    }
  }
  if (context->contains("attachments")) {
    const auto* items = context->FindList("attachments");
    if (!items || items->empty() || items->size() > 32 ||
        !BoundedStudioDraftText(context->FindString("attachmentSessionId"),
                                512) ||
        !std::ranges::all_of(*items, ValidStudioDraftAttachment)) {
      return false;
    }
    known_fields += 2;
  }
  if (context->contains("referenceTaskIds")) {
    const auto* references = context->FindList("referenceTaskIds");
    if (!references || references->empty() || references->size() > 32 ||
        !std::ranges::all_of(*references, [](const base::Value& value) {
          const auto* id = value.GetIfString();
          return BoundedStudioDraftText(id, 512) &&
                 std::ranges::all_of(*id,
                                     [](char c) { return c > ' ' && c < 127; });
        })) {
      return false;
    }
    ++known_fields;
  }
  return known_fields == context->size();
}

}  // namespace

bool ComposerDocument::StudioReplyReady(content::RenderFrameHost& source) {
  auto* session = CurrentSession();
  auto* tab = ActiveTab();
  if (!session || session->IsPanel() || !session->IsInteractive() ||
      !session->browser || session->browser->IsDeleteScheduled() ||
      !client_.is_bound() || !session->focus_dock || !tab ||
      tab->GetPrimaryMainFrame() != &source ||
      mode_ != mojom::ComposerMode::kDev || NoAiTab(tab) ||
      !FeedComposerIsVisible(*tab)) {
    return false;
  }
  const auto policy = ReadModePolicy(tab);
  // Studio keeps its editor until the floor can accept the same reply.
  return policy && policy->is_studio &&
         ModeAllowed(*policy, mojom::ComposerMode::kDev) &&
         LiveFeedAuthority(*session->browser).has_value();
}

bool ComposerDocument::StudioDraftOfferIsCurrent() {
  if (!pending_feed_ || !pending_feed_->studio_draft_url ||
      !client_.is_bound()) {
    return false;
  }
  auto* source = pending_feed_->source.AsRenderFrameHostIfValid();
  return source && StudioReplyReady(*source) &&
         source->GetLastCommittedURL() == *pending_feed_->studio_draft_url &&
         pending_feed_->tab_revision == tab_revision_ &&
         base::Time::Now() < pending_feed_->deadline &&
         LiveFeedAuthority(*CurrentSession()->browser) ==
             pending_feed_->authority;
}

bool ComposerDocument::FocusStudioReply(content::RenderFrameHost& source) {
  if (!StudioReplyReady(source) || !source.ConsumeTransientUserActivation()) {
    return false;
  }
  const auto current = weak_factory_.GetWeakPtr();
  const auto tab_document = source.GetWeakDocumentPtr();
  auto focus = CurrentSession()->focus_dock;
  if (!focus.Run() || !current) {
    return false;
  }
  auto* frame = tab_document.AsRenderFrameHostIfValid();
  if (!frame || !current->StudioReplyReady(*frame)) {
    return false;
  }
  client_->OnFocusRequest(mojom::ComposerFocusReason::kSummon);
  return true;
}

void ComposerDocument::PickStudioElement(content::RenderFrameHost& source,
                                         double x,
                                         double y,
                                         base::OnceCallback<void(bool)> reply) {
  if (!client_.is_bound() || !StudioReplyReady(source) ||
      !source.ConsumeTransientUserActivation()) {
    std::move(reply).Run(false);
    return;
  }
  picked_preview_revision_.reset();
  browser_ui::PickVibeDevPreviewElement(
      source, x, y,
      base::BindOnce(
          [](base::WeakPtr<ComposerDocument> self,
             content::WeakDocumentPtr studio, base::UnguessableToken revision,
             base::OnceCallback<void(bool)> reply, bool picked) {
            auto* source = studio.AsRenderFrameHostIfValid();
            if (!picked || !self || !source || !self->client_.is_bound() ||
                self->tab_revision_ != revision ||
                !self->StudioReplyReady(*source) ||
                !browser_ui::ReadVibeDevPickedElement(*source)) {
              std::move(reply).Run(false);
              return;
            }
            self->picked_preview_revision_ = revision;
            self->client_->OnPreviewElementPicked(revision.ToString());
            std::move(reply).Run(true);
          },
          weak_factory_.GetWeakPtr(), source.GetWeakDocumentPtr(),
          tab_revision_, std::move(reply)));
}

void ComposerDocument::BeginStudioDraft(content::RenderFrameHost& source,
                                        const std::string& text,
                                        const std::string& context_json,
                                        base::OnceCallback<void(bool)> reply) {
  if (pending_feed_ || !client_.is_bound() || !StudioReplyReady(source) ||
      text.size() > kMaxInputBytes || text.find('\0') != std::string::npos ||
      !base::IsStringUTF8(text) ||
      (context_json.empty()
           ? base::TrimWhitespaceASCII(text, base::TRIM_ALL).empty()
           : !ValidStudioDraftContext(context_json))) {
    std::move(reply).Run(false);
    return;
  }
  auto authority = LiveFeedAuthority(*CurrentSession()->browser);
  if (!authority || !source.ConsumeTransientUserActivation()) {
    std::move(reply).Run(false);
    return;
  }

  constexpr auto kReplyWindow = base::Seconds(5);
  const auto& studio_url = source.GetLastCommittedURL();
  PublishState();
  pending_feed_.emplace(
      PendingFeedConversation{.id = base::UnguessableToken::Create(),
                              .tab_revision = tab_revision_,
                              .source = source.GetWeakDocumentPtr(),
                              .loom = false,
                              .authority = std::move(*authority),
                              .deadline = base::Time::Now() + kReplyWindow,
                              .is_starter = true,
                              .blank_starter = false,
                              .reply = std::move(reply),
                              .ask_capture_request = std::nullopt,
                              .studio_draft_url = studio_url});
  feed_timer_.Start(FROM_HERE, kReplyWindow,
                    base::BindOnce(&ComposerDocument::ResolveFeedConversation,
                                   weak_factory_.GetWeakPtr(), false));
  const auto& pending = *pending_feed_;
  client_->OnStudioDraft(
      pending.id.ToString(), text,
      chrome::PublicMagicanAppUrl(studio_url).spec(),
      pending.tab_revision.ToString(), pending.authority.principal,
      pending.authority.workspace,
      pending.deadline.InMillisecondsSinceUnixEpoch(), context_json);
}
#endif

void ComposerDocument::BeginFloorConversation(
    content::RenderFrameHost& source,
    const std::string& loom_kind,
    const std::string& id,
    std::optional<FeedStarter> starter,
    bool blank_starter,
    base::OnceCallback<void(bool)> reply,
    bool browser_chrome_draft) {
  BeginFloorConversationInternal(
      source, loom_kind, id, std::move(starter), blank_starter,
      /*consume_activation=*/true, browser_chrome_draft,
      /*capture_scope=*/std::nullopt, std::move(reply));
}

void ComposerDocument::BeginDictatedFloorDraft(
    content::RenderFrameHost& source,
    const std::optional<startup::WindowScopeAuthority>& capture_scope,
    FeedStarter starter,
    base::OnceCallback<void(bool)> reply) {
  // A dictated ask is always a draft (never a blank quick start) and never
  // names a Loom conversation.
  BeginFloorConversationInternal(source, std::string(), std::string(),
                                 std::move(starter), /*blank_starter=*/false,
                                 /*consume_activation=*/false,
                                 /*browser_chrome_draft=*/false, capture_scope,
                                 std::move(reply));
}

void ComposerDocument::BeginFloorPageDraft(
    content::RenderFrameHost& source,
    FeedStarter starter,
    std::optional<GURL> landing_url,
    base::OnceCallback<void(bool)> reply) {
  // A typed page draft still needs activation. A link offer has no renderer
  // payload and is fenced to the link read by the browser. Both stay under
  // the same signed-in floor authority.
  static_assert(!chrome::MagicanFloorLeaseAdmitsPageSource(
                    chrome::MagicanFloorPlatform::kLinux) &&
                !chrome::MagicanFloorDraftAdvertised(
                    chrome::MagicanFloorPlatform::kLinux));
  const bool blank = landing_url && !starter.draft;
  const bool consume_activation = !landing_url;
  BeginFloorConversationInternal(
      source, std::string(), std::string(), std::move(starter), blank,
      consume_activation, /*browser_chrome_draft=*/false,
      /*capture_scope=*/std::nullopt, std::move(reply), /*capture_current=*/{},
      /*floor_page_source=*/true, /*screen_capture=*/nullptr,
      std::move(landing_url));
}

void ComposerDocument::BeginFloorConversationInternal(
    content::RenderFrameHost& source,
    const std::string& loom_kind,
    const std::string& id,
    std::optional<FeedStarter> starter,
    bool blank_starter,
    bool consume_activation,
    bool browser_chrome_draft,
    const std::optional<startup::WindowScopeAuthority>& capture_scope,
    base::OnceCallback<void(bool)> reply,
    base::RepeatingCallback<bool()> capture_current,
    bool floor_page_source,
    mojom::ComposerTabCapturePtr screen_capture,
    std::optional<GURL> landing_url) {
  const bool from_browser_chrome = !capture_current.is_null();
  const bool native_browser_source =
      browser_chrome_draft || from_browser_chrome;
  const bool loom = !loom_kind.empty();
  auto* session = CurrentSession();
  BrowserWindowInterface* window = nullptr;
  if (native_browser_source) {
    window = session ? session->browser.get() : nullptr;
  } else if (loom) {
    window = ForegroundConversationWindow(source);
  } else if (floor_page_source) {
    window = ForegroundFloorWindow(source);
  } else {
    window = ForegroundFeedWindow(source);
  }
  auto* active_tab = ActiveTab();
  auto* source_contents = content::WebContents::FromRenderFrameHost(&source);
  const bool admitted_source =
      native_browser_source
          ? (source.IsInPrimaryMainFrame() && active_tab == source_contents)
          : (!loom && active_tab == source_contents);
  if (!session || session->IsPanel() || !window || !admitted_source ||
      session->browser.get() != window || !active_tab || !source_contents ||
      active_tab->GetController().GetPendingEntry() || pending_feed_ ||
      !client_.is_bound() || (capture_current && !capture_current.Run()) ||
      (landing_url && (source.GetLastCommittedURL() != *landing_url ||
                       active_tab->GetVisibleURL() != *landing_url)) ||
      (blank_starter && !FeedComposerIsVisible(*active_tab))) {
    std::move(reply).Run(false);
    return;
  }
  if (starter && starter->draft) {
    const auto policy = ReadModePolicy(active_tab);
    if (policy && !ModeAllowed(*policy, starter->mode)) {
      std::move(reply).Run(false);
      return;
    }
  }
  auto authority = LiveFeedAuthority(
      *window, from_browser_chrome || landing_url.has_value());
  if (!authority ||
      // A dictated starter is admitted only under the scope authority the
      // capture froze: a credential-grant or workspace-session change
      // between the offer and this admission retires the draft. The typed
      // and omnibox starters pass no capture scope and skip the comparison.
      (capture_scope &&
       !MatchesDraftCaptureScope(*capture_scope, *authority)) ||
      (consume_activation && !browser_chrome_draft &&
       !source.ConsumeTransientUserActivation())) {
    std::move(reply).Run(false);
    return;
  }
  constexpr auto kReplyWindow = base::Seconds(5);
  PublishState();
  active_ask_across_group_.reset();
  pending_feed_.emplace(PendingFeedConversation{
      base::UnguessableToken::Create(), tab_revision_,
      source.GetWeakDocumentPtr(), loom, std::move(*authority),
      base::Time::Now() + kReplyWindow, starter.has_value(), blank_starter,
      std::move(reply), std::nullopt});
  pending_feed_->from_browser_chrome = from_browser_chrome;
  pending_feed_->capture_current = std::move(capture_current);
  pending_feed_->floor_page_source = floor_page_source;
  pending_feed_->landing_url = std::move(landing_url);
  if (starter) {
    pending_feed_->ask_across_members = std::move(starter->ask_across_members);
    pending_feed_->ask_across_kind = starter->ask_across_kind;
    pending_feed_->ask_across_purpose_id = starter->ask_across_purpose_id;
  }
  feed_timer_.Start(FROM_HERE, kReplyWindow,
                    base::BindOnce(&ComposerDocument::ResolveFeedConversation,
                                   weak_factory_.GetWeakPtr(), false));
  if (loom || pending_feed_->landing_url) {
    floor_source_.Watch(source_contents);
  }
  const auto& pending = *pending_feed_;
  const int64_t expiry = pending.deadline.InMillisecondsSinceUnixEpoch();
  if (loom) {
    client_->OnLoomConversation(
        pending.id.ToString(), loom_kind, id, tab_revision_.ToString(),
        pending.authority.principal, pending.authority.workspace, expiry);
  } else if (pending.landing_url && starter) {
    client_->OnFloorLinkDraft(
        pending.id.ToString(), starter->draft.value_or(std::string()),
        tab_revision_.ToString(), pending.authority.principal,
        pending.authority.workspace, expiry);
  } else if (screen_capture && starter && starter->draft) {
    client_->OnScreenAskDraft(
        pending.id.ToString(), *starter->draft, tab_revision_.ToString(),
        pending.authority.principal, pending.authority.workspace, expiry,
        std::move(screen_capture));
  } else if (starter && starter->draft) {
    std::string group_context_json;
    if (pending.ask_across_members) {
      const auto lease = BuildAskAcrossGroupLease(
          pending.id, pending.authority, pending.ask_across_kind,
          pending.ask_across_purpose_id, *pending.ask_across_members,
          session->browser.get());
      if (!lease) {
        ResolveFeedConversation(false);
        return;
      }
      group_context_json = SerializeAskAcrossGroupContext(*lease);
      if (group_context_json.empty()) {
        ResolveFeedConversation(false);
        return;
      }
      active_ask_across_group_ = *lease;
    }
    client_->OnFeedDraft(
        pending.id.ToString(), starter->mode, *starter->draft,
        tab_revision_.ToString(), pending.authority.principal,
        pending.authority.workspace, expiry, group_context_json);
  } else if (starter) {
    client_->OnFeedQuickStart(
        pending.id.ToString(), starter->mode, tab_revision_.ToString(),
        pending.authority.principal, pending.authority.workspace, expiry,
        pending.blank_starter);
  } else {
    client_->OnFeedConversation(
        pending.id.ToString(), id, tab_revision_.ToString(),
        pending.authority.principal, pending.authority.workspace, expiry);
  }
}

#if BUILDFLAG(IS_MAC)
bool CanReceiveScreenAsk(content::WebContents& tab) {
  if (CanSharePageContext(tab)) {
    return true;
  }
  auto* frame = tab.GetPrimaryMainFrame();
  if (!frame || !frame->IsActive() || frame->IsErrorDocument() ||
      !frame->GetWebUI() || tab.GetController().GetPendingEntry() ||
      NoAiTab(&tab)) {
    return false;
  }
  const auto& url = frame->GetLastCommittedURL();
  return chrome::IsPackagedMagicanUiUrl(url) &&
         chrome::IsMagicanFeedPath(url) &&
         frame->GetLastCommittedOrigin().IsSameOriginWith(url) &&
         tab.GetVisibleURL() == url;
}

bool ComposerDocument::ScreenAskIsCurrent(
    content::WeakDocumentPtr source,
    const base::UnguessableToken& revision,
    const FeedAuthority& authority,
    const scoped_refptr<menus::VisibleTabCaptureCancellation>& cancellation) {
  auto* session = CurrentSession();
  auto* tab = ActiveTab();
  auto* collection = GlobalBrowserCollection::GetInstance();
  return session && session->browser && !session->IsPanel() && collection &&
         session->browser.get() == collection->GetLastActiveBrowser() &&
         !session->browser->IsDeleteScheduled() && tab &&
         source.AsRenderFrameHostIfValid() == tab->GetPrimaryMainFrame() &&
         CanReceiveScreenAsk(*tab) && revision == tab_revision_ &&
         cancellation == tab_view_cancellation_ &&
         !cancellation->data.IsSet() &&
         !GetProfile()->GetPrefs()->GetBoolean(prefs::kDisableScreenshots) &&
         LiveFloorAskAuthority(*session->browser) == authority;
}

bool ComposerDocument::BeginScreenAsk(helpers::ScreenAction action) {
  auto* session = CurrentSession();
  auto* tab = ActiveTab();
  if (!session || !session->browser || session->IsPanel() ||
      !session->focus_dock || !tab || !CanReceiveScreenAsk(*tab) ||
      captured_ask_ || pending_feed_ ||
      GetProfile()->GetPrefs()->GetBoolean(prefs::kDisableScreenshots)) {
    return false;
  }
  const auto policy = ReadModePolicy(tab);
  if (policy && !ModeAllowed(*policy, mojom::ComposerMode::kDo)) {
    return false;
  }
  auto authority = LiveFloorAskAuthority(*session->browser);
  if (!authority) {
    return false;
  }
  if (tab_view_cancellation_) {
    tab_view_cancellation_->data.Set();
  }
  auto cancellation =
      base::MakeRefCounted<menus::VisibleTabCaptureCancellation>();
  tab_view_cancellation_ = cancellation;
  const auto source = tab->GetPrimaryMainFrame()->GetWeakDocumentPtr();
  auto current = base::BindRepeating(
      [](base::WeakPtr<ComposerDocument> document,
         content::WeakDocumentPtr source,
         const base::UnguessableToken& revision, const FeedAuthority& authority,
         const scoped_refptr<menus::VisibleTabCaptureCancellation>&
             cancellation) {
        return document && document->ScreenAskIsCurrent(
                               source, revision, authority, cancellation);
      },
      weak_factory_.GetWeakPtr(), source, tab_revision_, std::move(*authority),
      cancellation);
  auto on_preview = base::BindOnce(
      [](base::WeakPtr<ComposerDocument> document,
         content::WeakDocumentPtr source,
         base::RepeatingCallback<bool()> current,
         helpers::DesktopRouteReply result) {
        auto* image = result.body.FindString("data");
        const auto width = result.body.FindInt("width");
        const auto height = result.body.FindInt("height");
        if (!document || result.status != 200 || !image || !width || !height ||
            *width < 1 || *height < 1 || !current.Run()) {
          return;
        }
        // Capture the previous screen first, then deliver only to the frozen
        // floor. The renderer holds the JPEG as an unsent attachment.
        if (auto* window = document->CurrentSession()->browser->GetWindow()) {
          window->Activate();
        }
        if (!current.Run()) {
          return;
        }
        auto capture = mojom::ComposerTabCapture::New(
            "image/jpeg", std::move(*image), static_cast<uint32_t>(*width),
            static_cast<uint32_t>(*height), document->tab_revision_.ToString());
        document->BeginFloorConversationInternal(
            *source.AsRenderFrameHostIfValid(), {}, {},
            FeedStarter{mojom::ComposerMode::kDo, "Ask about this screen"},
            /*blank_starter=*/false, /*consume_activation=*/false,
            /*browser_chrome_draft=*/true, /*capture_scope=*/std::nullopt,
            base::BindOnce([](bool) {}), std::move(current),
            /*floor_page_source=*/false, std::move(capture));
      },
      weak_factory_.GetWeakPtr(), source, current);
  auto capture_authorized = base::BindRepeating(
      [](const scoped_refptr<menus::VisibleTabCaptureCancellation>&
             cancellation) { return !cancellation->data.IsSet(); },
      cancellation);
  const auto preview = action == helpers::ScreenAction::kRegion
                           ? helpers::ScreenPreview::kRegion
                           : helpers::ScreenPreview::kFullDisplay;
  return current.Run() &&
         helpers::RequestDesktopScreenPreview(
             preview, std::move(capture_authorized),
             base::BindPostTaskToCurrentDefault(std::move(on_preview)));
}
#endif

void ComposerDocument::BeginMeetingQuickChat(
    content::RenderFrameHost& source,
    const std::string& thread_id,
    base::RepeatingCallback<bool()> capture_current,
    base::OnceCallback<void(bool)> reply) {
  BeginFloorConversationInternal(
      source, "thread", thread_id, std::nullopt, /*blank_starter=*/false,
      /*consume_activation=*/false, /*browser_chrome_draft=*/false,
      /*capture_scope=*/std::nullopt, std::move(reply),
      std::move(capture_current));
}

void ComposerDocument::BeginOmniboxDraft(content::WebContents& source,
                                         std::string text,
                                         mojom::ComposerMode mode,
                                         base::OnceCallback<void(bool)> reply) {
  if (!chrome::PackagedMagicanFloorOwnsChat(chrome::GetMagicanUiOrigin()) ||
      &source != ActiveTab() || !source.GetPrimaryMainFrame()) {
    std::move(reply).Run(false);
    return;
  }
  BeginFloorConversation(*source.GetPrimaryMainFrame(), std::string(),
                         std::string(), FeedStarter{mode, std::move(text)},
                         /*blank_starter=*/false, std::move(reply),
                         /*browser_chrome_draft=*/true);
}

void ComposerDocument::BeginAskAcrossDraft(
    std::string text,
    mojom::ComposerMode mode,
    tab_groups::TabGroupPurposeKind kind,
    const std::string& purpose_id,
    std::vector<AskAcrossDraftMember> members,
    base::OnceCallback<void(bool)> reply) {
  // The group-wide Ask (AU1.shell.SC15) stages a reviewed draft like the
  // omnibox lane (DL34), but its source is a validated purpose group, not one
  // tab: the window's active tab is only the admission anchor, never claimed
  // as context. The validated group rides with the starter so the pending
  // draft keeps the exact admitted members as typed context.
  content::WebContents* active_tab = ActiveTab();
  content::RenderFrameHost* frame =
      active_tab ? active_tab->GetPrimaryMainFrame() : nullptr;
  if (!chrome::PackagedMagicanFloorOwnsChat(chrome::GetMagicanUiOrigin()) ||
      !frame || (mode != mojom::ComposerMode::kGo &&
                 mode != mojom::ComposerMode::kDo &&
                 mode != mojom::ComposerMode::kTeach)) {
    std::move(reply).Run(false);
    return;
  }
  BeginFloorConversation(
      *frame, std::string(), std::string(),
      FeedStarter{mode, std::move(text), std::move(members), kind, purpose_id},
      /*blank_starter=*/false, std::move(reply),
      /*browser_chrome_draft=*/true);
}

void ComposerDocument::BeginCapturedAsk(
    content::WebContents& source,
    uint64_t capture_request,
    const std::string& draft_prompt,
    base::OnceCallback<void(bool)> reply) {
  auto* session = CurrentSession();
  if (!session || session->IsPanel() || !session->IsInteractive() ||
      &source != ActiveTab() || pending_feed_ || captured_ask_ ||
      !CanSharePageContext(source) ||
      source.GetController().GetPendingEntry()) {
    std::move(reply).Run(false);
    return;
  }
  auto authority = LiveFloorAskAuthority(*session->browser);
  if (!authority) {
    std::move(reply).Run(false);
    return;
  }
  constexpr auto kReplyWindow = base::Seconds(5);
  PublishState();
  pending_feed_.emplace(PendingFeedConversation{
      base::UnguessableToken::Create(), tab_revision_,
      source.GetPrimaryMainFrame()->GetWeakDocumentPtr(), false,
      std::move(*authority), base::Time::Now() + kReplyWindow,
      /*is_starter=*/false, /*blank_starter=*/false, std::move(reply),
      capture_request});
  feed_timer_.Start(FROM_HERE, kReplyWindow,
                    base::BindOnce(&ComposerDocument::ResolveFeedConversation,
                                   weak_factory_.GetWeakPtr(), false));
  const auto& pending = *pending_feed_;
  client_->OnCapturedAsk(
      pending.id.ToString(), tab_revision_.ToString(),
      pending.authority.principal, pending.authority.workspace,
      pending.deadline.InMillisecondsSinceUnixEpoch(), draft_prompt);
}

void ComposerDocument::ClaimCapturedAsk(const std::string& id,
                                        ClaimCapturedAskCallback reply) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  auto eligible_session = [&]() -> ComposerSession* {
    if (!pending_feed_ || !pending_feed_->ask_capture_request ||
        pending_feed_->id.ToString() != id) {
      return nullptr;
    }
    auto* session = CurrentSession();
    auto* tab = ActiveTab();
    return session && session->browser && !session->IsPanel() &&
                   session->IsInteractive() && session->focus_dock && tab &&
                   tab->GetPrimaryMainFrame() ==
                       pending_feed_->source.AsRenderFrameHostIfValid() &&
                   !tab->GetController().GetPendingEntry() &&
                   CanSharePageContext(*tab) &&
                   pending_feed_->tab_revision == tab_revision_ &&
                   base::Time::Now() < pending_feed_->deadline &&
                   LiveFloorAskAuthority(*session->browser) ==
                       pending_feed_->authority
               ? session
               : nullptr;
  };
  if (auto* session = eligible_session()) {
    // Keep the capture in the coordinator until the actual native focus
    // succeeds. Focus may run UI callbacks, so revalidate before claiming.
    auto focus = session->focus_dock;
    auto current = weak_factory_.GetWeakPtr();
    const bool focused = focus.Run();
    if (!current) {
      std::move(reply).Run(nullptr);
      return;
    }
    if (focused && eligible_session() == session) {
      auto* coordinator =
          MagicanSidePanelCoordinator::From(session->browser.get());
      auto claim = coordinator ? coordinator->ClaimFloorAsk(
                                     render_frame_host(),
                                     *pending_feed_->ask_capture_request)
                               : nullptr;
      if (claim) {
        captured_ask_.emplace(CapturedAsk{id, std::move(claim->generation),
                                          pending_feed_->authority,
                                          session->browser});
        constexpr size_t kSelectionPreviewBytes = 96;
        std::optional<std::string> selection;
        if (claim->binding->context_text) {
          const std::string text = base::CollapseWhitespaceASCII(
              *claim->binding->context_text, false);
          selection = std::string(
              base::TruncateUTF8ToByteSize(text, kSelectionPreviewBytes));
        }
        auto preview = mojom::ComposerCapturedAskPreview::New(
            std::move(selection), claim->binding->selected_text_length);
        ResolveFeedConversation(true);
        std::move(reply).Run(std::move(preview));
        return;
      }
    }
  }
  if (pending_feed_ && pending_feed_->ask_capture_request &&
      pending_feed_->id.ToString() == id) {
    ResolveFeedConversation(false);
  }
#endif
  std::move(reply).Run(nullptr);
}

void ComposerDocument::ReadCapturedAsk(const std::string& id,
                                       ReadCapturedAskCallback reply) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  auto* session = CurrentSession();
  auto* tab = ActiveTab();
  if (captured_ask_ && !captured_ask_->read && captured_ask_->id == id &&
      session && tab && session->IsInteractive() && !session->IsPanel() &&
      mode_ == mojom::ComposerMode::kDo && CanSharePageContext(*tab) &&
      !tab->GetController().GetPendingEntry() &&
      session->browser.get() == captured_ask_->browser.get() &&
      LiveFloorAskAuthority(*session->browser) == captured_ask_->authority) {
    auto* coordinator =
        MagicanSidePanelCoordinator::From(session->browser.get());
    auto snapshot = coordinator
                        ? coordinator->ReadFloorAsk(render_frame_host(),
                                                    captured_ask_->generation)
                        : nullptr;
    if (snapshot) {
      captured_ask_->read = true;
      std::move(reply).Run(
          mojom::ComposerThreadBinding::New(id, std::move(snapshot)));
      return;
    }
    // The original capture has been invalidated or its source is no longer
    // the active page. It cannot be read under this action again: release its
    // retained lease so a fresh Ask can be offered. Never substitute the new
    // page or clear the user's draft.
    ReleaseCapturedAsk();
  }
#endif
  std::move(reply).Run(nullptr);
}

void ComposerDocument::ReportCapturedAsk(const std::string& id,
                                         const std::string& session_id,
                                         bool live) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (!captured_ask_ || captured_ask_->id != id) {
    return;
  }
  auto* session = CurrentSession();
  if (session_id.empty() || !session || !session->browser ||
      session->browser.get() != captured_ask_->browser.get() ||
      LiveFloorAskAuthority(*session->browser) != captured_ask_->authority) {
    ReleaseCapturedAsk();
    return;
  }
  if (!captured_ask_->read) {
    return;
  }
  if (auto* coordinator =
          MagicanSidePanelCoordinator::From(session->browser.get())) {
    const auto& authority = captured_ask_->authority;
    coordinator->ReportFloorAskPurpose(
        render_frame_host(), captured_ask_->generation, session_id,
        authority.principal, authority.workspace, live);
  }
#endif
}

void ComposerDocument::ReleaseCapturedAsk() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  auto ask = std::exchange(captured_ask_, std::nullopt);
  if (ask && ask->browser) {
    if (auto* coordinator =
            MagicanSidePanelCoordinator::From(ask->browser.get())) {
      coordinator->ReportFloorAskPurpose(render_frame_host(), ask->generation,
                                         std::string(), std::string(),
                                         std::string(), false);
    }
  }
#endif
}

void ComposerDocument::FinishFeedConversation(const std::string& request_id,
                                              bool accepted) {
  FinishFloorConversation(request_id, accepted,
                          FloorConversationCompletion::kConversation);
}

void ComposerDocument::PrepareFloorLinkDraft(
    const std::string& request_id,
    PrepareFloorLinkDraftCallback reply) {
  std::move(reply).Run(
      FinishFloorConversation(request_id, /*accepted=*/true,
                              FloorConversationCompletion::kPrepareLink));
}

void ComposerDocument::FinishFloorLinkDraft(
    const std::string& request_id,
    bool ready,
    FinishFloorLinkDraftCallback reply) {
  if (!FinishFloorConversation(request_id, ready,
                               FloorConversationCompletion::kFinishLink)) {
    std::move(reply).Run(std::string());
    return;
  }
  pending_feed_->link_draft_delivery_token =
      base::UnguessableToken::Create().ToString();
  std::move(reply).Run(pending_feed_->link_draft_delivery_token);
}

void ComposerDocument::CommitFloorLinkDraft(
    const std::string& request_id,
    const std::string& delivery_token,
    CommitFloorLinkDraftCallback reply) {
  if (!pending_feed_ || delivery_token.empty() ||
      delivery_token != pending_feed_->link_draft_delivery_token) {
    std::move(reply).Run(false);
    return;
  }
  std::move(reply).Run(FinishFloorConversation(
      request_id, /*accepted=*/true, FloorConversationCompletion::kCommitLink));
}

bool ComposerDocument::FinishFloorConversation(
    const std::string& request_id,
    bool accepted,
    FloorConversationCompletion completion) {
  const bool link_draft =
      completion != FloorConversationCompletion::kConversation;
  const bool preparing =
      completion == FloorConversationCompletion::kPrepareLink;
  const bool finishing = completion == FloorConversationCompletion::kFinishLink;
  if (!pending_feed_ || pending_feed_->studio_draft_url ||
      request_id != pending_feed_->id.ToString() ||
      link_draft != pending_feed_->landing_url.has_value()) {
    return false;
  }
  if (pending_feed_->ask_capture_request) {
    if (!accepted) {
      ResolveFeedConversation(false);
    }
    return false;
  }
  using LinkDraftState = PendingFeedConversation::LinkDraftState;
  if (link_draft && accepted) {
    const auto required = preparing   ? LinkDraftState::kOffered
                          : finishing ? LinkDraftState::kReserved
                                      : LinkDraftState::kReadyToCommit;
    if (pending_feed_->link_draft_state != required) {
      return false;
    }
  }
  auto* session = CurrentSession();
  auto* source = pending_feed_->source.AsRenderFrameHostIfValid();
  auto* active_tab = ActiveTab();
  BrowserWindowInterface* window = nullptr;
  if (source && pending_feed_->from_browser_chrome) {
    if (session && active_tab && active_tab->GetPrimaryMainFrame() == source &&
        !active_tab->GetController().GetPendingEntry()) {
      window = session->browser.get();
    }
  } else if (source) {
    if (pending_feed_->loom) {
      window = ForegroundConversationWindow(*source);
    } else if (pending_feed_->floor_page_source) {
      window = ForegroundFloorWindow(*source);
    } else {
      window = ForegroundFeedWindow(*source);
    }
  }
  const bool landing_current =
      !pending_feed_->landing_url ||
      (source && active_tab &&
       source->GetLastCommittedURL() == *pending_feed_->landing_url &&
       active_tab->GetVisibleURL() == *pending_feed_->landing_url);
  const bool current =
      accepted && session && !session->IsPanel() && window &&
      session->browser.get() == window && landing_current &&
      pending_feed_->tab_revision == tab_revision_ &&
      base::Time::Now() < pending_feed_->deadline &&
      LiveFeedAuthority(*window, !pending_feed_->capture_current.is_null() ||
                                     pending_feed_->landing_url.has_value()) ==
          pending_feed_->authority &&
      (!pending_feed_->capture_current ||
       pending_feed_->capture_current.Run()) &&
      (!pending_feed_->blank_starter ||
       (active_tab && FeedComposerIsVisible(*active_tab)));
  if (current && (preparing || finishing)) {
    pending_feed_->link_draft_state =
        preparing ? LinkDraftState::kReserved : LinkDraftState::kReadyToCommit;
    // Finish authorizes the floor but keeps the source URL intact. The floor
    // can commit only after its renderer receives this reply and takes the
    // draft.
    return true;
  }
  base::RepeatingCallback<bool()> focus;
  if (current && !link_draft &&
      (pending_feed_->is_starter || pending_feed_->capture_current ||
       IsPanelSearchConversationHost(*source))) {
    focus = session->focus_dock;
  }
  if (!current || !pending_feed_->ask_across_members ||
      !active_ask_across_group_ ||
      active_ask_across_group_->request_id != pending_feed_->id ||
      !AskAcrossGroupLeaseIsCurrent(*active_ask_across_group_, window,
                                    window->GetTabStripModel())) {
    active_ask_across_group_.reset();
  }
  ResolveFeedConversation(current);
  if (focus) {
    focus.Run();
  }
  return current;
}

void ComposerDocument::ValidateAskAcrossGroup(
    const std::string& request_id,
    const std::string& group_token,
    ValidateAskAcrossGroupCallback reply) {
  const base::UnguessableToken parsed =
      base::UnguessableToken::FromString(request_id);
  auto* session = CurrentSession();
  auto* window = session && !session->IsPanel() ? session->browser.get() : nullptr;
  std::move(reply).Run(
      parsed && active_ask_across_group_ &&
      active_ask_across_group_->request_id == parsed &&
      active_ask_across_group_->group_token == group_token &&
      window && tabs_ == window->GetTabStripModel() &&
      AskAcrossGroupLeaseIsCurrent(*active_ask_across_group_, window, tabs_));
}

void ComposerDocument::RevalidateNativeMeetingQuickChat() {
  if (pending_feed_ && pending_feed_->capture_current &&
      !pending_feed_->capture_current.Run()) {
    ResolveFeedConversation(false);
  }
}

void ComposerDocument::PrepareStudioDraft(const std::string& request_id,
                                          PrepareStudioDraftCallback reply) {
#if BUILDFLAG(IS_MAC)
  if (pending_feed_ && pending_feed_->studio_draft_url &&
      request_id == pending_feed_->id.ToString() &&
      !pending_feed_->studio_draft_reserved) {
    if (StudioDraftOfferIsCurrent()) {
      pending_feed_->studio_draft_reserved = true;
      std::move(reply).Run(true);
      return;
    }
    ResolveFeedConversation(false);
  }
#endif
  std::move(reply).Run(false);
}

void ComposerDocument::FinishStudioDraft(const std::string& request_id,
                                         bool delivered,
                                         FinishStudioDraftCallback reply) {
#if BUILDFLAG(IS_MAC)
  if (pending_feed_ && pending_feed_->studio_draft_url &&
      request_id == pending_feed_->id.ToString()) {
    const bool current = delivered && pending_feed_->studio_draft_reserved &&
                         StudioDraftOfferIsCurrent();
    auto focus = current ? CurrentSession()->focus_dock
                         : base::RepeatingCallback<bool()>();
    ResolveFeedConversation(current);
    std::move(reply).Run(current);
    if (focus) {
      focus.Run();
    }
    return;
  }
#endif
  std::move(reply).Run(false);
}

void ComposerDocument::ResolveFeedConversation(bool accepted) {
  if (!accepted) {
    active_ask_across_group_.reset();
  }
  if (!pending_feed_) {
    return;
  }
  if (!accepted && client_.is_bound()) {
    client_->OnFeedConversationCancelled(pending_feed_->id.ToString());
  }
  auto reply = std::move(pending_feed_->reply);
  pending_feed_.reset();
  feed_timer_.Stop();
  floor_source_.Watch(nullptr);
  std::move(reply).Run(accepted);
}

bool ComposerDocument::HasUserAction() {
  auto* session = CurrentSession();
  return session && session->IsInteractive() &&
         render_frame_host().HasTransientUserActivation();
}

void ComposerDocument::Navigate(const std::string& text) {
  if (HasUserAction()) {
    OpenTypedInput(text, std::string());
  }
}

void ComposerDocument::SubmitGo(const std::string& text,
                                const std::string& keyword) {
  if (mode_ != mojom::ComposerMode::kGo || composing_ || !HasUserAction() ||
      text.empty() || text.size() > kMaxInputBytes || keyword.size() > 512) {
    return;
  }
  const AutocompleteInput input(
      base::UTF8ToUTF16(text), metrics::OmniboxEventProto::OTHER,
      ChromeAutocompleteSchemeClassifier(GetProfile()));
  if (!keyword.empty() ||
      IsGoAddress(input, chrome::PublicMagicanAppUrl(GURL(text)))) {
    OpenTypedInput(text, keyword);
  } else {
    OpenWebSearch(text);
  }
}

void ComposerDocument::SearchWeb(const std::string& text,
                                 SearchWebCallback reply) {
  auto* session = CurrentSession();
  if (!session || mode_ != mojom::ComposerMode::kGo || composing_ ||
      !keyword_.empty() || !HasUserAction() || text.empty() ||
      text.size() > kMaxInputBytes) {
    std::move(reply).Run(false);
    return;
  }
  std::move(reply).Run(OpenWebSearch(text));
}

void ComposerDocument::OpenDevStudio(const std::string& project,
                                     const std::optional<std::string>& task,
                                     OpenDevStudioCallback reply) {
  OpenDevStudioAt(project, task, /*show_preview=*/false,
                  /*diff_request_id=*/{}, /*terminal=*/{}, std::move(reply));
}

void ComposerDocument::OpenDevStudioPreview(
    const std::string& project,
    const std::string& task,
    OpenDevStudioPreviewCallback reply) {
  if (task.empty()) {
    std::move(reply).Run(false);
    return;
  }
  OpenDevStudioAt(project, std::make_optional(task), /*show_preview=*/true,
                  /*diff_request_id=*/{}, /*terminal=*/{}, std::move(reply));
}

void ComposerDocument::OpenDevStudioDiff(const std::string& project,
                                         const std::string& task,
                                         const std::string& request_id,
                                         OpenDevStudioDiffCallback reply) {
#if BUILDFLAG(IS_MAC)
  const bool valid_request = IsVibeDevDiffRequestId(request_id);
#elif BUILDFLAG(IS_LINUX)
  const bool valid_request = IsLinuxStudioDiffSelector(request_id);
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (!task.empty() && valid_request) {
    OpenDevStudioAt(project, std::make_optional(task), /*show_preview=*/false,
                    request_id, /*terminal=*/{}, std::move(reply));
    return;
  }
#endif
  std::move(reply).Run(false);
}

void ComposerDocument::OpenDevStudioTerminal(
    const std::string& project,
    const std::string& task,
    const std::string& thread,
    const std::optional<std::string>& terminal_session,
    OpenDevStudioTerminalCallback reply) {
#if BUILDFLAG(IS_MAC)
  const bool valid_session =
      terminal_session && IsVibeDevSelector(*terminal_session);
#elif BUILDFLAG(IS_LINUX)
  const bool valid_session =
      terminal_session && IsLinuxStudioSelector(*terminal_session);
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (!task.empty() && thread == "vibedev" && valid_session) {
    OpenDevStudioAt(project, std::make_optional(task), /*show_preview=*/false,
                    /*diff_request_id=*/{},
                    DevStudioTerminalTarget{thread, *terminal_session},
                    std::move(reply));
    return;
  }
#endif
  std::move(reply).Run(false);
}

void ComposerDocument::OpenDrawOverlay(OpenDrawOverlayCallback reply) {
#if BUILDFLAG(IS_MAC)
  // The helper post is best effort; true means the request was queued.
  menus::PostDrawOverlayOpen();
  std::move(reply).Run(true);
#else
  std::move(reply).Run(false);
#endif
}

void ComposerDocument::OpenDevStudioAt(const std::string& project,
                                       const std::optional<std::string>& task,
                                       bool show_preview,
                                       const std::string& diff_request_id,
                                       const DevStudioTerminalTarget& terminal,
                                       OpenDevStudioCallback reply) {
#if BUILDFLAG(IS_MAC)
  RefreshPanelTarget();
  auto* session = CurrentSession();
  const bool panel = session && session->IsPanel();
  // The Mac panel has no tab of its own. Its scope is its profile grant's
  // verified principal and workspace, bound here before any window is
  // ranked. The studio owner is a window of exactly that scope: the one
  // already holding the project, else the front one, else a minimized one,
  // which the handoff shows and activates again. A detached panel can open a
  // new window only after it verifies the project's exact workspace.
  std::optional<PanelGrant> panel_grant;
  if (panel) {
    panel_grant = LivePanelGrant(*GetProfile());
  }
  auto* window = !session      ? nullptr
                 : !panel      ? session->browser.get()
                 : panel_grant ? FindVibeDevStudioWindow(
                                     *GetProfile(), panel_grant->scope, project)
                               : nullptr;
  auto* tab = panel ? nullptr : ActiveTab();
  auto workspace =
      window ? startup::WorkspaceSessionForWindow(*window) : nullptr;
  const bool detached = panel && panel_grant && !window;
  if ((!workspace && !detached) ||
      (panel && workspace &&
       (!panel_grant ||
        !IsInVibeDevStudioScope(*workspace, panel_grant->scope))) ||
      (!panel && (!tab || tab->GetController().GetPendingEntry())) ||
      mode_ != mojom::ComposerMode::kDev || opening_dev_studio_ ||
      !IsVibeDevSelector(project) || (task && !IsVibeDevSelector(*task)) ||
      !HasUserAction() ||
      !render_frame_host().ConsumeTransientUserActivation()) {
    std::move(reply).Run(false);
    return;
  }

  opening_dev_studio_ = true;
  const std::string task_id = task.value_or(std::string());
  if (detached) {
    OpenDevStudioWithoutWindow(std::move(*panel_grant), project, task_id,
                               show_preview, diff_request_id, terminal,
                               std::move(reply));
    return;
  }
  auto replies = base::SplitOnceCallback(std::move(reply));
  if (base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(
              [](scoped_refptr<startup::WorkspaceWindowSession> workspace,
                 const std::string& project, const std::string& task_id,
                 const DevStudioTerminalTarget& terminal) {
                return CanOpenDevStudioTarget(*workspace, project, task_id,
                                              terminal);
              },
              workspace, project, task_id, terminal),
          base::BindOnce(
              [](base::WeakPtr<ComposerDocument> document,
                 base::WeakPtr<BrowserWindowInterface> owner,
                 scoped_refptr<startup::WorkspaceWindowSession> workspace,
                 std::optional<PanelGrant> panel_grant,
                 base::UnguessableToken revision, uint64_t mode_revision,
                 const std::string& project, const std::string& task_id,
                 bool show_preview, const std::string& diff_request_id,
                 const DevStudioTerminalTarget& terminal,
                 OpenDevStudioCallback reply, bool verified) {
                if (!document) {
                  std::move(reply).Run(false);
                  return;
                }
                document->opening_dev_studio_ = false;
                document->RefreshPanelTarget();
                auto* session = document->CurrentSession();
                auto* window = owner.get();
                auto* tab = document->ActiveTab();
                // The panel's owner need not be the front browser, and
                // the front tab is not the panel's identity.
                const bool panel = session && session->IsPanel();
                if (!verified || !window || !session ||
                    !session->IsInteractive() ||
                    (!panel && (session->browser.get() != window || !tab ||
                                tab->GetController().GetPendingEntry() ||
                                document->tab_revision_ != revision)) ||
                    document->dev_studio_mode_revision_ != mode_revision ||
                    document->mode_ != mojom::ComposerMode::kDev ||
                    startup::WorkspaceSessionForWindow(*window) != workspace ||
                    panel != panel_grant.has_value()) {
                  std::move(reply).Run(false);
                  return;
                }
                // Re-verify the panel's scope immediately before opening:
                // the same live grant, and the verified owner still in it.
                if (panel &&
                    (LivePanelGrant(*document->GetProfile()) != panel_grant ||
                     !IsInVibeDevStudioScope(*workspace, panel_grant->scope))) {
                  std::move(reply).Run(false);
                  return;
                }
                auto dismiss = session->panel_dismiss;
                const bool opened = OpenVibeDevProjectTab(
                    *window, *workspace, project, task_id, show_preview,
                    diff_request_id, terminal.thread, terminal.session);
                if (opened && dismiss) {
                  dismiss.Run();
                }
                std::move(reply).Run(opened);
              },
              weak_factory_.GetWeakPtr(), window->GetWeakPtr(), workspace,
              panel_grant, tab_revision_, dev_studio_mode_revision_, project,
              task_id, show_preview, diff_request_id, terminal,
              std::move(replies.first)))) {
    return;
  }
  opening_dev_studio_ = false;
  std::move(replies.second).Run(false);
#elif BUILDFLAG(IS_LINUX)
  auto* tab = ActiveTab();
  auto* frame = tab ? tab->GetPrimaryMainFrame() : nullptr;
  auto source =
      frame ? frame->GetWeakDocumentPtr() : content::WeakDocumentPtr();
  auto* window =
      CurrentLinuxStudioSource(source, tab_revision_, dev_studio_mode_revision_,
                               /*require_workspace=*/true);
  if (window) {
    OpenBoundLinuxStudio(*window, std::move(source), project,
                         task.value_or(std::string()), show_preview,
                         diff_request_id, terminal, std::move(reply));
    return;
  }
  auto& startup_session = startup::GetStartupSession();
  const auto key = reinterpret_cast<uintptr_t>(GetProfile());
  auto grant = startup_session.SessionAuthority(key);
  auto scope = startup_session.VerifiedScope(key);
  if (!grant || !scope || opening_dev_studio_ || !diff_request_id.empty() ||
      !terminal.thread.empty() || !IsLinuxStudioSelector(project) ||
      (task && !IsLinuxStudioSelector(*task)) ||
      !CurrentLinuxStudioSource(source, tab_revision_,
                                dev_studio_mode_revision_) ||
      !HasUserAction() ||
      !render_frame_host().ConsumeTransientUserActivation()) {
    std::move(reply).Run(false);
    return;
  }

  opening_dev_studio_ = true;
  auto [ready, unavailable] = base::SplitOnceCallback(std::move(reply));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&ReadLinuxStudioAdmission),
          base::BindOnce(&ComposerDocument::OnLinuxStudioAdmission,
                         weak_factory_.GetWeakPtr(), std::move(source),
                         tab_revision_, dev_studio_mode_revision_,
                         std::move(*grant), std::move(*scope), project,
                         task.value_or(std::string()), show_preview,
                         std::move(ready)))) {
    opening_dev_studio_ = false;
    std::move(unavailable).Run(false);
  }
#else
  std::move(reply).Run(false);
#endif
}

#if BUILDFLAG(IS_LINUX)
BrowserWindowInterface* ComposerDocument::CurrentLinuxStudioSource(
    const content::WeakDocumentPtr& source,
    base::UnguessableToken revision,
    uint64_t mode_revision,
    bool require_workspace) {
  auto* session = CurrentSession();
  auto* window = session ? session->browser.get() : nullptr;
  auto* tab = ActiveTab();
  auto* frame = source.AsRenderFrameHostIfValid();
  const auto* init = window ? BrowserInitState::From(window) : nullptr;
  return window && init && frame &&
                 init->RequiresMagicanWorkspaceSession() == require_workspace &&
                 (!require_workspace || window->IsActive()) &&
                 !window->IsDeleteScheduled() &&
                 window->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
                 window->GetProfile() == GetProfile() &&
                 GetProfile()->IsRegularProfile() &&
                 !GetProfile()->IsOffTheRecord() && session->IsInteractive() &&
                 mode_ == mojom::ComposerMode::kDev &&
                 revision == tab_revision_ &&
                 mode_revision == dev_studio_mode_revision_ && tab &&
                 tab->GetPrimaryMainFrame() == frame && !NoAiTab(tab) &&
                 !tab->GetController().GetPendingEntry()
             ? window
             : nullptr;
}

void ComposerDocument::OpenBoundLinuxStudio(BrowserWindowInterface& window,
                                            content::WeakDocumentPtr source,
                                            std::string project,
                                            std::string task,
                                            bool show_preview,
                                            std::string diff_request,
                                            DevStudioTerminalTarget terminal,
                                            OpenDevStudioCallback reply) {
  const auto workspace_key =
      startup::LinuxWorkspaceWindowSession::CurrentKey(window);
  if (!workspace_key || opening_dev_studio_ ||
      !IsLinuxStudioSelector(project) ||
      (!task.empty() && !IsLinuxStudioSelector(task)) || !HasUserAction() ||
      !render_frame_host().ConsumeTransientUserActivation()) {
    std::move(reply).Run(false);
    return;
  }
  const std::string path =
      !terminal.session.empty()
          ? StudioRunTerminalPath(project, task, terminal.session)
      : task.empty() ? base::StrCat({"/api/magician/v2/vibedev/projects/",
                                     project, "/info"})
                     : base::StrCat({"/api/magician/v2/vibedev/projects/",
                                     project, "/continuation/", task});
  opening_dev_studio_ = true;
  auto [ready, unavailable] = base::SplitOnceCallback(std::move(reply));
  if (!startup::LinuxWorkspaceWindowSession::StartRead(
          window, path,
          base::BindOnce(
              [](base::WeakPtr<ComposerDocument> self,
                 content::WeakDocumentPtr source,
                 base::UnguessableToken revision, uint64_t mode_revision,
                 base::UnguessableToken workspace_key, std::string project,
                 std::string task, bool show_preview, std::string diff_request,
                 DevStudioTerminalTarget terminal, OpenDevStudioCallback reply,
                 std::optional<credential::InboundHttp> response) {
                if (!self) {
                  std::move(reply).Run(false);
                  return;
                }
                self->opening_dev_studio_ = false;
                auto* window = self->CurrentLinuxStudioSource(
                    source, revision, mode_revision,
                    /*require_workspace=*/true);
                if (!window || !response || response->status != 200 ||
                    response->body.size() > 128 * 1024 ||
                    startup::LinuxWorkspaceWindowSession::CurrentKey(*window) !=
                        workspace_key) {
                  std::move(reply).Run(false);
                  return;
                }
                if (!terminal.session.empty()) {
                  std::move(reply).Run(MatchesStudioRunTerminal(
                                           response, project, task, terminal) &&
                                       OpenLinuxWorkspaceStudioPin(
                                           *window, workspace_key, project,
                                           task, show_preview, diff_request,
                                           terminal.thread, terminal.session));
                  return;
                }
                const auto packet = base::JSONReader::ReadDict(
                    response->body, base::JSON_PARSE_RFC);
                const auto* verified_project =
                    packet ? packet->FindString("project_id") : nullptr;
                const auto* verified_task =
                    packet ? packet->FindString("task_id") : nullptr;
                std::move(reply).Run(
                    verified_project && *verified_project == project &&
                    (task.empty() ||
                     (verified_task && *verified_task == task)) &&
                    OpenLinuxWorkspaceStudioPin(
                        *window, workspace_key, project, task, show_preview,
                        diff_request, terminal.thread, terminal.session));
              },
              weak_factory_.GetWeakPtr(), std::move(source), tab_revision_,
              dev_studio_mode_revision_, *workspace_key, std::move(project),
              std::move(task), show_preview, std::move(diff_request),
              std::move(terminal), std::move(ready)))) {
    opening_dev_studio_ = false;
    std::move(unavailable).Run(false);
  }
}

void ComposerDocument::OnLinuxStudioAdmission(
    content::WeakDocumentPtr source,
    base::UnguessableToken revision,
    uint64_t mode_revision,
    std::string grant,
    startup::Scope scope,
    std::string project,
    std::string task,
    bool show_preview,
    OpenDevStudioCallback reply,
    std::optional<LinuxStudioAdmission> admission) {
  auto& startup_session = startup::GetStartupSession();
  const auto key = reinterpret_cast<uintptr_t>(GetProfile());
  if (!admission ||
      !CurrentLinuxStudioSource(source, revision, mode_revision) ||
      startup_session.SessionAuthority(key) != grant ||
      startup_session.VerifiedScope(key) != scope ||
      !startup_session.MatchesSessionBearerTag(key, admission->bearer_tag)) {
    opening_dev_studio_ = false;
    std::move(reply).Run(false);
    return;
  }

  auto [ready, unavailable] = base::SplitOnceCallback(std::move(reply));
  auto verify = base::BindOnce(&VerifyLinuxStudioProject, *admission, scope,
                               project, task, show_preview);
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          std::move(verify),
          base::BindOnce(
              [](base::WeakPtr<ComposerDocument> self,
                 content::WeakDocumentPtr source,
                 base::UnguessableToken revision, uint64_t mode_revision,
                 LinuxStudioAdmission admission, std::string grant,
                 startup::Scope scope, std::string project, std::string task,
                 bool show_preview, OpenDevStudioCallback reply,
                 bool verified) {
                if (!self) {
                  std::move(reply).Run(false);
                  return;
                }
                self->opening_dev_studio_ = false;
                auto* window = self->CurrentLinuxStudioSource(source, revision,
                                                              mode_revision);
                auto& startup_session = startup::GetStartupSession();
                const auto key =
                    reinterpret_cast<uintptr_t>(self->GetProfile());
                const bool opened =
                    verified && window &&
                    startup_session.SessionAuthority(key) == grant &&
                    OpenLinuxStudioPin(*window, admission, scope, project, task,
                                       show_preview);
                std::move(reply).Run(opened);
              },
              weak_factory_.GetWeakPtr(), std::move(source), revision,
              mode_revision, *admission, std::move(grant), std::move(scope),
              std::move(project), std::move(task), show_preview,
              std::move(ready)))) {
    opening_dev_studio_ = false;
    std::move(unavailable).Run(false);
  }
}
#endif

#if BUILDFLAG(IS_MAC)
void ComposerDocument::OpenDevStudioWithoutWindow(
    PanelGrant panel_grant,
    std::string project,
    std::string task_id,
    bool show_preview,
    std::string diff_request_id,
    DevStudioTerminalTarget terminal,
    OpenDevStudioCallback reply) {
  auto owner = startup::MakeCustodyOwner(GetProfile()->GetPath());
  auto ticket = startup::ObserveCustody(owner);
  auto issue = base::BindOnce(
      [](startup::CustodyOwner owner, startup::CustodyTicket ticket,
         startup::Scope scope, std::string project, std::string task_id,
         DevStudioTerminalTarget terminal)
          -> scoped_refptr<startup::WorkspaceWindowSession> {
        auto roster =
            startup::ReadWorkspaceRoster(std::move(owner), std::move(ticket));
        if (!roster || roster->login_scope != scope) {
          return nullptr;
        }
        auto workspace = startup::MintWorkspaceWindowSession(std::move(*roster),
                                                             scope.workspace);
        if (!workspace ||
            !CanOpenDevStudioTarget(*workspace, project, task_id, terminal)) {
          return nullptr;
        }
        return workspace;
      },
      std::move(owner), std::move(ticket), panel_grant.scope, project, task_id,
      terminal);
  auto replies = base::SplitOnceCallback(std::move(reply));
  auto finish = base::BindOnce(
      [](base::WeakPtr<ComposerDocument> document, PanelGrant grant,
         uint64_t mode_revision, std::string project, std::string task_id,
         bool show_preview, std::string diff_request_id,
         DevStudioTerminalTarget terminal, OpenDevStudioCallback reply,
         scoped_refptr<startup::WorkspaceWindowSession> workspace) {
        if (!document) {
          std::move(reply).Run(false);
          return;
        }
        auto* session = document->CurrentSession();
        if (!workspace || !workspace->current() || !session ||
            !session->IsPanel() || !session->IsInteractive() ||
            document->dev_studio_mode_revision_ != mode_revision ||
            document->mode_ != mojom::ComposerMode::kDev ||
            LivePanelGrant(*document->GetProfile()) != grant) {
          document->opening_dev_studio_ = false;
          std::move(reply).Run(false);
          return;
        }
        auto open = base::BindOnce(
            [](base::WeakPtr<ComposerDocument> document, PanelGrant grant,
               uint64_t mode_revision,
               scoped_refptr<startup::WorkspaceWindowSession> workspace,
               std::string project, std::string task_id, bool show_preview,
               std::string diff_request_id, DevStudioTerminalTarget terminal,
               OpenDevStudioCallback reply, BrowserWindowInterface* browser) {
              if (!document) {
                std::move(reply).Run(false);
                return false;
              }
              document->opening_dev_studio_ = false;
              auto* session = document->CurrentSession();
              const auto target =
                  browser ? startup::WorkspaceSessionForWindow(*browser)
                          : nullptr;
              if (!target || !target->current() || !session ||
                  !session->IsPanel() || !session->IsInteractive() ||
                  document->dev_studio_mode_revision_ != mode_revision ||
                  document->mode_ != mojom::ComposerMode::kDev ||
                  LivePanelGrant(*document->GetProfile()) != grant ||
                  !IsInVibeDevStudioScope(*target, grant.scope) ||
                  target->workspace().generation !=
                      workspace->workspace().generation ||
                  target->workspace().sign_in_set !=
                      workspace->workspace().sign_in_set ||
                  target->roster().engine != workspace->roster().engine ||
                  target->roster().route_revision !=
                      workspace->roster().route_revision) {
                std::move(reply).Run(false);
                return false;
              }
              auto dismiss = session->panel_dismiss;
              const bool opened = OpenVibeDevProjectTab(
                  *browser, *target, project, task_id, show_preview,
                  diff_request_id, terminal.thread, terminal.session);
              if (opened && dismiss) {
                dismiss.Run();
              }
              std::move(reply).Run(opened);
              return opened;
            },
            document, grant, mode_revision, workspace, project,
            std::move(task_id), show_preview, std::move(diff_request_id),
            std::move(terminal), std::move(reply));
        auto* existing = FindVibeDevStudioWindow(*document->GetProfile(),
                                                 grant.scope, project);
        if (existing) {
          std::move(open).Run(existing);
        } else {
          OpenDetachedWorkspaceWindow(*document->GetProfile(),
                                      std::move(workspace), std::move(open));
        }
      },
      weak_factory_.GetWeakPtr(), std::move(panel_grant),
      dev_studio_mode_revision_, std::move(project), std::move(task_id),
      show_preview, std::move(diff_request_id), std::move(terminal),
      std::move(replies.first));
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          std::move(issue), std::move(finish))) {
    opening_dev_studio_ = false;
    std::move(replies.second).Run(false);
  }
}
#endif

bool ComposerDocument::OpenWebSearch(const std::string& text) {
  auto* session = CurrentSession();
  if (!session || (!session->IsPanel() && !ActiveTab())) {
    return false;
  }
  auto* service = TemplateURLServiceFactory::GetForProfile(GetProfile());
  const auto* provider =
      service ? service->GetDefaultSearchProvider() : nullptr;
  if (!provider ||
      !provider->url_ref().SupportsReplacement(service->search_terms_data())) {
    return false;
  }
  auto post_content = std::make_unique<TemplateURLRef::PostContent>();
  AutocompleteMatch match;
  match.transition = ui::PAGE_TRANSITION_GENERATED;
  match.destination_url = GURL(provider->url_ref().ReplaceSearchTerms(
      TemplateURLRef::SearchTermsArgs(base::UTF8ToUTF16(text)),
      service->search_terms_data(), post_content.get()));
  if (!post_content->first.empty()) {
    match.post_content = std::move(post_content);
  }
  return OpenMatch(match, /*switch_tabs=*/false);
}

void ComposerDocument::OpenTypedInput(const std::string& text,
                                      const std::string& keyword) {
  auto* session = CurrentSession();
  if (!session || text.empty() || keyword.size() > 512 ||
      text.size() > kMaxInputBytes || (!session->IsPanel() && !ActiveTab())) {
    return;
  }
  auto* profile = GetProfile();
  auto* classifier = AutocompleteClassifierFactory::GetForProfile(profile);
  if (!classifier) {
    return;
  }
  AutocompleteMatch match;
  const GURL explicit_url(text);
  if (keyword.empty() && explicit_url.SchemeIs(chrome::kMagicanScheme) &&
      !chrome::MagicanAppPathForAlias(explicit_url).empty()) {
    match.destination_url = explicit_url;
    OpenMatch(match, /*switch_tabs=*/false);
    return;
  }
  const auto keyword_text = base::UTF8ToUTF16(keyword);
  auto* service = TemplateURLServiceFactory::GetForProfile(profile);
  const bool keyword_active = !keyword_text.empty() && service &&
                              service->GetTemplateURLForKeyword(keyword_text);
  const auto query =
      keyword_active
          ? base::StrCat({keyword_text, u" ", base::UTF8ToUTF16(text)})
          : base::UTF8ToUTF16(text);
  classifier->Classify(query, /*in_keyword_mode=*/keyword_active,
                       /*allow_exact_keyword_match=*/true,
                       metrics::OmniboxEventProto::OTHER, &match, nullptr);
  OpenMatch(match, /*switch_tabs=*/false);
}

bool ComposerDocument::OpenMatch(const AutocompleteMatch& match,
                                 bool switch_tabs,
                                 bool split) {
  auto* session = CurrentSession();
  if (!session) {
    return false;
  }
  const GURL url = chrome::PublicMagicanAppUrl(match.destination_url);
  if (!CanNavigate(url)) {
    return false;
  }
  auto* browser = session->browser.get();
  NavigateParams params =
      browser ? NavigateParams(browser, url, match.transition)
              : NavigateParams(GetProfile(), url, match.transition);
  params.user_gesture = true;
  if (split) {
    params.source_contents = ActiveTab();
    params.disposition = WindowOpenDisposition::kNewSplitView;
  } else if (switch_tabs) {
    params.disposition = WindowOpenDisposition::kSwitchToTab;
  } else if (chrome::IsPlainMagicanFeedTabUrl(url)) {
    params.disposition = WindowOpenDisposition::kSingletonTab;
  } else if (session->IsPanel() &&
             (!browser || url.SchemeIs(chrome::kMagicanScheme))) {
    params.disposition = WindowOpenDisposition::kNewForegroundTab;
  } else {
    params.disposition = WindowOpenDisposition::kCurrentTab;
  }
  for (const auto& [name, value] : match.extra_headers) {
    base::StrAppend(&params.extra_headers, {name, ": ", value, "\r\n"});
  }
  if (match.post_content && !match.post_content->first.empty()) {
    base::StrAppend(&params.extra_headers,
                    {"Content-Type: ", match.post_content->first, "\r\n"});
    params.post_data = network::ResourceRequestBody::CreateFromCopyOfBytes(
        base::as_byte_span(match.post_content->second));
  }
  // The floating window returns focus to the browser for a completed Go.
  auto dismiss = session->panel_dismiss;
  if (session->IsPanel()) {
    params.window_action = NavigateParams::WindowAction::kShowWindow;
  }
#if BUILDFLAG(IS_MAC)
  auto* studio_source =
      !session->IsPanel() && browser && mode_ == mojom::ComposerMode::kGo &&
              params.disposition == WindowOpenDisposition::kCurrentTab
          ? ActiveTab()
          : nullptr;
  auto studio_window = studio_source ? browser->GetWeakPtr() : nullptr;
  std::optional<gfx::Point> mode_pill;
  if (studio_source && motion_ == mojom::ComposerMotion::kFull &&
      !studio_mode_anchor_.IsEmpty()) {
    if (auto* view = render_frame_host().GetView()) {
      const gfx::Rect screen_bounds = view->GetViewBounds();
      gfx::Rect anchor = studio_mode_anchor_;
      anchor.Intersect(gfx::Rect(screen_bounds.size()));
      if (!anchor.IsEmpty()) {
        mode_pill = anchor.CenterPoint() + screen_bounds.OffsetFromOrigin();
      }
    }
  }
  auto navigation = ::Navigate(&params);
  if (studio_window && navigation &&
      navigation->GetWebContents() == studio_source) {
    if (auto workspace = startup::WorkspaceSessionForWindow(*studio_window)) {
      startup::TrackVibeDevGo(*navigation, *workspace, mode_pill);
    }
  }
#else
  ::Navigate(&params);
#endif
  if (dismiss) {
    dismiss.Run();
  }
  return true;
}

content::WebContents* ComposerDocument::NavigationTarget() {
  auto* session = CurrentSession();
  if (!session || !HasUserAction()) {
    return nullptr;
  }
  if (session->IsPanel()) {
    if (mode_ != mojom::ComposerMode::kGo) {
      return nullptr;
    }
    RefreshPanelTarget();
  }
  return ActiveTab();
}

void ComposerDocument::NewTab() {
  auto* session = CurrentSession();
  if (!session || session->IsPanel() || mode_ != mojom::ComposerMode::kGo ||
      !HasUserAction()) {
    return;
  }
  chrome::NewTab(session->browser.get(), NewTabTypes::kNewTabButton);
}

void ComposerDocument::Back() {
  auto* tab = NavigationTarget();
  if (!tab) {
    return;
  }
  auto* session = CurrentSession();
  if (!session->IsPanel() ||
      chrome::ShouldEnableBackButton(session->browser.get())) {
    chrome::GoBack(tab);
  }
}

void ComposerDocument::Forward() {
  auto* tab = NavigationTarget();
  if (!tab) {
    return;
  }
  auto* session = CurrentSession();
  if (session->IsPanel()
          ? chrome::ShouldEnableForwardButton(session->browser.get())
          : tab->GetController().CanGoForward()) {
    chrome::GoForward(tab);
  }
}

void ComposerDocument::Reload() {
  auto* tab = NavigationTarget();
  if (!tab) {
    return;
  }
  auto* session = CurrentSession();
  if (!session->IsPanel()) {
    tab->GetController().Reload(content::ReloadType::NORMAL,
                                /*check_for_repost=*/true);
  } else if (chrome::CanReload(session->browser.get())) {
    chrome::Reload(session->browser.get(), WindowOpenDisposition::kCurrentTab);
  }
}

void ComposerDocument::Stop() {
  if (auto* tab = NavigationTarget()) {
    tab->Stop();
  }
}

void ComposerDocument::ActivateSuggestion(const std::string& url) {
  auto* session = CurrentSession();
  if (!session || !HasUserAction() || !autocomplete_ ||
      (!session->IsPanel() && !ActiveTab()) || url.size() > kMaxInputBytes) {
    return;
  }
  for (const auto& match : autocomplete_->result()) {
    if (chrome::PublicMagicanAppUrl(match.destination_url).spec() == url) {
      OpenMatch(match, match.has_tab_match.value_or(false));
      return;
    }
  }
}

void ComposerDocument::SetDockAtTop(bool at_top) {
  if (auto* session = CurrentSession();
      session && !session->IsPanel() && HasUserAction()) {
    GetProfile()->GetPrefs()->SetBoolean(prefs::kMagicanComposerAtTop, at_top);
  }
}

void ComposerDocument::SetMode(mojom::ComposerMode mode,
                               mojom::ComposerMotion motion,
                               const std::optional<std::string>& tab_revision) {
  auto* session = CurrentSession();
  if (!session) {
    return;
  }
  if (!session->go_chrome) {
    return;
  }
  if (const auto policy = ReadModePolicy(ActiveTab())) {
    // Older panel pages can still report their original three modes without a
    // revision. Dev always needs the revision of a published mode policy.
    const bool legacy_panel_mode = session->IsPanel() && !tab_revision &&
                                   mode != mojom::ComposerMode::kDev;
    if (!ModeAllowed(*policy, mode) ||
        (!legacy_panel_mode &&
         (!tab_revision || *tab_revision != tab_revision_.ToString()))) {
      return;
    }
  } else if (mode == mojom::ComposerMode::kDev) {
    return;
  }
  const bool first_mode = !std::exchange(mode_seen_, true);
  if (first_mode) {
    session->ready.Run(true);
  }
  const bool changed_mode = mode_ != mode;
  if (changed_mode) {
    StopTutorPageCoach();
    ReportDisplayedRun(tab_revision_.ToString(), {});
    EndGoEdit();
    mode_ = mode;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    ++dev_studio_mode_revision_;
#endif
#if BUILDFLAG(IS_MAC)
    if (mode_ != mojom::ComposerMode::kGo) {
      ReleaseDropMic();
    }
#endif
    UpdateGoChrome(true);
  }
  motion_ = motion;
#if BUILDFLAG(IS_MAC)
  if ((first_mode || changed_mode) && ActiveDropMic()) {
    client_->OnTabState(ReadState());
  }
#endif
  if (session->panel_mode) {
    session->panel_mode.Run(mode, motion);
  }
  if (first_mode && pending_height_) {
    const uint32_t height = std::exchange(pending_height_, 0);
    if (pending_above_ && session->panel_envelope) {
      session->panel_envelope.Run(height, *pending_above_,
                                  pending_quick_chat_open_);
      pending_above_.reset();
    } else {
      session->height.Run(height);
    }
  }
  PublishToolbarMode();
}

void ComposerDocument::PublishToolbarMode() {
  if (auto* session = CurrentSession();
      session && mode_seen_ && session->toolbar_mode) {
    auto* tab = ActiveTab();
    session->toolbar_mode.Run(mode_, motion_, tab && CanSharePageContext(*tab));
  }
}

void ComposerDocument::ReportStudioModeAnchor(
    const std::string& tab_revision,
    mojom::ComposerDockRegionPtr anchor) {
#if BUILDFLAG(IS_MAC)
  if (tab_revision != tab_revision_.ToString()) {
    return;
  }
  const auto policy = ReadModePolicy(ActiveTab());
  if (!policy || !policy->is_studio) {
    return;
  }
  studio_mode_anchor_ = gfx::Rect();
  // These values describe a dock-local DIP rectangle. Intersect it with the
  // current dock bounds again immediately before the Go navigation.
  if (anchor && anchor->x <= 32768 && anchor->y <= 32768 &&
      anchor->width <= 32768 && anchor->height <= 32768) {
    studio_mode_anchor_ =
        gfx::Rect(anchor->x, anchor->y, anchor->width, anchor->height);
  }
#endif
}

void ComposerDocument::ReportAddressAnchor(
    mojom::ComposerDockRegionPtr anchor) {
  if (auto* session = CurrentSession();
      session && session->address_anchor && mode_ == mojom::ComposerMode::kGo) {
    session->address_anchor.Run(std::move(anchor));
  }
}

bool ComposerDocument::SendGlance(uint32_t idea) {
  auto* session = CurrentSession();
  auto* tab = ActiveTab();
  if (!session || session->IsPanel() || !tab || !client_.is_bound() ||
      mode_ != mojom::ComposerMode::kGo || !CanSharePageContext(*tab) ||
      idea > 3) {
    return false;
  }
  client_->OnGlance(tab_revision_.ToString(), idea);
  return true;
}

void ComposerDocument::UpdateGoChrome(bool new_document) {
  auto* session = CurrentSession();
  if (!session || !session->go_chrome) {
    return;
  }
  auto* tab = mode_ == mojom::ComposerMode::kGo ? ActiveTab() : nullptr;
  session->go_chrome->SetTarget(
      tab ? session->browser.get() : nullptr, tab, new_document,
      base::BindRepeating(&ComposerDocument::PublishGoChrome,
                          weak_factory_.GetWeakPtr()));
}

void ComposerDocument::PublishGoChrome(mojom::ComposerGoChromePtr chrome) {
  if (CurrentSession()) {
    client_->OnGoChrome(std::move(chrome));
  }
}

void ComposerDocument::ReportGoAnchors(
    const std::string& presentation,
    std::vector<mojom::ComposerGoAnchorPtr> anchors) {
  auto* session = CurrentSession();
  if (session && session->go_chrome && mode_ == mojom::ComposerMode::kGo &&
      anchors.size() <= 96 && presentation.size() == 32) {
    session->go_chrome->SetAnchors(presentation, anchors);
  }
}

void ComposerDocument::ActivateGoControl(const std::string& presentation,
                                         uint32_t id,
                                         mojom::ComposerGoTrigger trigger) {
  auto* session = CurrentSession();
  if (session && session->go_chrome && mode_ == mojom::ComposerMode::kGo &&
      presentation.size() == 32 && web_contents() &&
      ActiveTab() == web_contents() && HasUserAction()) {
    session->go_chrome->Activate(presentation, id, trigger);
  }
}

void ComposerDocument::FocusPage() {
  auto* session = CurrentSession();
  if (!session || !session->IsInteractive()) {
    return;
  }
  if (session->IsPanel()) {
    session->panel_dismiss.Run();
  } else if (auto* tab = ActiveTab()) {
    tab->Focus();
  }
}

void ComposerDocument::FocusDock() {
  if (auto* session = CurrentSession();
      session && session->focus_dock && HasUserAction()) {
    session->focus_dock.Run();
  }
}

void ComposerDocument::ShowPageInfo() {
  if (auto* session = CurrentSession(); session && HasUserAction()) {
    if (session->IsPanel()) {
      if (auto* tab = ActiveTab()) {
        session->panel_page_info.Run(*tab);
      }
    } else {
      session->show_page_info.Run();
    }
  }
}

void ComposerDocument::ReportHeight(uint32_t css_pixels) {
  if (auto* session = CurrentSession()) {
    if (mode_seen_) {
      session->height.Run(css_pixels);
    } else if (!pending_above_) {
      pending_height_ = css_pixels;
    }
  }
}

void ComposerDocument::ReportDockWidth(uint32_t css_pixels) {
  if (auto* session = CurrentSession(); session && session->dock_width) {
    session->dock_width.Run(css_pixels);
  }
}

void ComposerDocument::ReportDockRegions(
    std::vector<mojom::ComposerDockRegionPtr> regions) {
  if (auto* session = CurrentSession();
      session && session->dock_regions &&
      regions.size() <=
          (session->IsPanel() ? 2u : mojom::kMaxComposerFloorDockRegions)) {
    session->dock_regions.Run(std::move(regions));
  }
}

void ComposerDocument::ReportPanelExpanded(bool expanded) {
  if (auto* session = CurrentSession(); session && session->IsPanel()) {
    session->panel_expanded.Run(expanded);
  }
}

void ComposerDocument::ReportPanelEnvelope(uint32_t height,
                                           uint32_t above,
                                           bool quick_chat_open) {
  auto* session = CurrentSession();
  if (!session || !session->panel_envelope || !height || above >= height) {
    return;
  }
  if (!mode_seen_) {
    pending_height_ = height;
    pending_above_ = above;
    pending_quick_chat_open_ = quick_chat_open;
    return;
  }
  session->panel_envelope.Run(height, above, quick_chat_open);
}

void ComposerDocument::GetPanelRoom(GetPanelRoomCallback reply) {
  auto* session = CurrentSession();
  std::move(reply).Run(
      session && session->panel_room ? session->panel_room.Run() : nullptr);
}

void ComposerDocument::AdjustPanelPosition(bool reset) {
  if (auto* session = CurrentSession();
      session && session->adjust_panel_position && HasUserAction()) {
    session->adjust_panel_position.Run(reset);
  }
}

void ComposerDocument::ReportPanelVoice(bool dictate,
                                        bool active,
                                        bool speaking,
                                        mojom::ComposerPanelFace resting_face) {
  if (auto* session = CurrentSession(); session && session->panel_voice) {
    session->panel_voice.Run(dictate, active && session->panel_visible,
                             speaking && active && session->panel_visible,
                             resting_face);
  }
}

void ComposerDocument::SendPanelRoom(mojom::ComposerPanelRoomPtr room) {
  if (CurrentSession()) {
    client_->OnPanelRoom(std::move(room));
  }
}

bool ComposerDocument::ShowGoEditMenu(
    const content::ContextMenuParams& params) {
  auto* session = CurrentSession();
  if (!session || !session->go_chrome || !session->IsInteractive() ||
      !params.is_editable ||
      params.form_control_type != blink::mojom::FormControlType::kInputText ||
      !IsCurrentGoEditor(go_edit_session_)) {
    return false;
  }
  session->go_chrome->ShowEditMenu(
      params,
      base::BindRepeating(
          [](base::WeakPtr<ComposerDocument> document,
             base::UnguessableToken target) {
            return document && document->IsCurrentGoEditor(target);
          },
          weak_factory_.GetWeakPtr(), go_edit_session_),
      base::BindRepeating(&ComposerDocument::PasteAndGo,
                          weak_factory_.GetWeakPtr(), go_edit_session_));
  return true;
}

bool ComposerDocument::IsCurrentGoEditor(base::UnguessableToken target) {
  auto& frame = render_frame_host();
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  return CurrentSession() && mode_ == mojom::ComposerMode::kGo && !composing_ &&
         target == go_edit_session_ && contents &&
         contents->GetFocusedFrame() == &frame &&
         !render_frame_host().IsFocusedElementPasswordLike();
}

void ComposerDocument::PasteAndGo(base::UnguessableToken target,
                                  std::u16string text) {
  auto* session = CurrentSession();
  auto typed = base::UTF16ToUTF8(text);
  if (!session || !IsCurrentGoEditor(target) || typed.empty() ||
      typed.size() > kMaxInputBytes) {
    return;
  }
  const auto keyword = base::UTF16ToUTF8(keyword_);
  EndGoEdit();
  if (!session->IsPanel()) {
    client_->OnFocusRequest(mojom::ComposerFocusReason::kDismiss);
  }
  OpenTypedInput(typed, keyword);
}

void ComposerDocument::DragGoSite(const std::string& presentation) {
  auto* session = CurrentSession();
  if (session && session->go_chrome && HasUserAction() &&
      mode_ == mojom::ComposerMode::kGo && presentation.size() == 32) {
    session->go_chrome->DragSite(presentation);
  }
}

void ComposerDocument::EndGoEdit() {
  go_edit_session_ = base::UnguessableToken::Create();
  sent_matches_.clear();
  keyword_.clear();
  composing_ = false;
  CancelSuggestions();
}

void ComposerDocument::AcceptGoMatch(const std::string& edit_token,
                                     AcceptGoMatchCallback reply) {
  if (mode_ != mojom::ComposerMode::kGo || composing_ || !HasUserAction() ||
      edit_token.size() != 32 || ActiveTab() != web_contents()) {
    std::move(reply).Run(false);
    return;
  }
  for (const auto& [token, match] : sent_matches_) {
    if (edit_token == token) {
      const AutocompleteMatch accepted = match;
      EndGoEdit();
      std::move(reply).Run(true);
      OpenMatch(accepted, accepted.has_tab_match.value_or(false));
      return;
    }
  }
  std::move(reply).Run(false);
}

void ComposerDocument::Suggest(const std::string& text, SuggestCallback reply) {
  EditGo(text, 0, 0, false, std::string(), std::move(reply));
}

void ComposerDocument::EditGo(const std::string& text,
                              uint32_t selection_start,
                              uint32_t selection_end,
                              bool composing,
                              const std::string& keyword,
                              EditGoCallback reply) {
  auto* session = CurrentSession();
  if (!session || mode_ != mojom::ComposerMode::kGo ||
      !session->IsInteractive() || text.size() > kMaxInputBytes ||
      keyword.size() > 512) {
    std::move(reply).Run(mojom::ComposerGoSuggestions::New());
    return;
  }
  sent_matches_.clear();
  CancelSuggestions();
  composing_ = composing;
  if (composing) {
    std::move(reply).Run(mojom::ComposerGoSuggestions::New());
    return;
  }

  auto* profile = GetProfile();
  const auto edit_text = base::UTF8ToUTF16(text);
  SetGoKeyword(keyword);
  suggestion_reply_ = std::move(reply);
  if (edit_text.empty() && keyword_.empty()) {
    QueryRecentPlaces();
    return;
  }
  if (!autocomplete_) {
    AutocompleteControllerConfig config;
    config.provider_types =
        AutocompleteClassifier::DefaultOmniboxProviders() &
        ~static_cast<int>(AutocompleteProvider::Type::kContextualSearch);
    config.unscoped_open_tab_suggestions = true;
    autocomplete_ = std::make_unique<AutocompleteController>(
        std::make_unique<ChromeAutocompleteProviderClient>(profile), config);
    suggestions_.Observe(autocomplete_.get());
  }
  const auto input_text =
      keyword_.empty() ? edit_text : base::StrCat({keyword_, u" ", edit_text});
  auto input = AutocompleteInput(input_text, metrics::OmniboxEventProto::OTHER,
                                 ChromeAutocompleteSchemeClassifier(profile));
  input.set_allow_exact_keyword_match(true);
  input.set_in_keyword_mode(!keyword_.empty());
  input.set_prevent_inline_autocomplete(selection_start != edit_text.size() ||
                                        selection_end != edit_text.size());
  autocomplete_->Start(input);
  if (autocomplete_->done()) {
    FinishSuggestions();
  }
}

void ComposerDocument::CancelSuggestions() {
  recent_places_task_.TryCancelAll();
  recent_places_pending_ = false;
  if (suggestion_reply_) {
    std::move(suggestion_reply_).Run(mojom::ComposerGoSuggestions::New());
  }
}

void ComposerDocument::QueryRecentPlaces() {
  auto* profile = GetProfile();
  auto* service =
      profile->IsRegularProfile() && !profile->IsOffTheRecord()
          ? HistoryServiceFactory::GetForProfileWithoutCreating(profile)
          : nullptr;
  if (!service) {
    std::move(suggestion_reply_).Run(mojom::ComposerGoSuggestions::New());
    return;
  }
  history::QueryOptions options;
  options.max_count = kMaxSuggestions;
  options.duplicate_policy = history::QueryOptions::REMOVE_ALL_DUPLICATES;
  options.policy_for_404_visits = history::VisitQuery404sPolicy::kExclude404s;
  recent_places_pending_ = true;
  service->QueryHistory(std::u16string(), options,
                        base::BindOnce(&ComposerDocument::FinishRecentPlaces,
                                       weak_factory_.GetWeakPtr()),
                        &recent_places_task_);
}

void ComposerDocument::FinishRecentPlaces(history::QueryResults results) {
  if (!recent_places_pending_ || !suggestion_reply_) {
    return;
  }
  recent_places_pending_ = false;
  auto response = mojom::ComposerGoSuggestions::New();
  if (auto* session = CurrentSession(); session && session->IsInteractive()) {
    for (const auto& result : results) {
      const auto& url = result.url();
      if (!url.SchemeIsHTTPOrHTTPS() || url.has_username() ||
          url.has_password() || !CanNavigate(url)) {
        continue;
      }
      AutocompleteMatch match;
      match.destination_url = url;
      match.transition = ui::PAGE_TRANSITION_TYPED;
      auto token = base::UnguessableToken::Create().ToString();
      sent_matches_.emplace_back(token, std::move(match));
      auto suggestion = mojom::ComposerSuggestion::New();
      suggestion->kind = "history-url";
      suggestion->title = base::UTF16ToUTF8(result.title());
      suggestion->url = url.spec();
      suggestion->hint = std::string(url.host());
      suggestion->edit_token = std::move(token);
      response->matches.push_back(std::move(suggestion));
      if (response->matches.size() == kMaxRecentPlaces) {
        break;
      }
    }
  }
  std::move(suggestion_reply_).Run(std::move(response));
}

void ComposerDocument::SetGoKeyword(const std::string& keyword) {
  if (!CurrentSession() || mode_ != mojom::ComposerMode::kGo ||
      keyword.size() > 512) {
    return;
  }
  auto* service = TemplateURLServiceFactory::GetForProfile(GetProfile());
  keyword_ = base::UTF8ToUTF16(keyword);
  if (!service || !service->GetTemplateURLForKeyword(keyword_)) {
    keyword_.clear();
  }
}

void ComposerDocument::FinishSuggestions() {
  if (!suggestion_reply_ || recent_places_pending_) {
    return;
  }
  auto response = mojom::ComposerGoSuggestions::New();
  if (CurrentSession()) {
    std::vector<std::pair<const AutocompleteMatch*, GURL>> candidates;
    for (const auto& match : autocomplete_->result()) {
      GURL url = chrome::PublicMagicanAppUrl(match.destination_url);
      if (CanNavigate(url)) {
        candidates.emplace_back(&match, std::move(url));
        if (candidates.size() == kMaxSuggestions) {
          break;
        }
      }
    }

    // The provider's search destination has a different URL from the
    // navigation it duplicates on screen. Compare the literal input to the
    // canonical address of an eligible navigation row.
    const auto& input = autocomplete_->input().text();
    const auto input_utf8 = base::UTF16ToUTF8(input);
    const auto address = chrome::PublicMagicanAppUrl(GURL(input_utf8));
    response->is_address =
        keyword_.empty() && IsGoAddress(autocomplete_->input(), address);
    const bool has_address_match =
        keyword_.empty() && input_utf8.find("://") != std::string::npos &&
        CanNavigate(address) &&
        std::ranges::any_of(candidates, [&](const auto& candidate) {
          return !AutocompleteMatch::IsSearchType(candidate.first->type) &&
                 candidate.second == address;
        });
    auto* service = TemplateURLServiceFactory::GetForProfile(GetProfile());
    for (const auto& [candidate, url] : candidates) {
      const auto& match = *candidate;
      if (has_address_match && AutocompleteMatch::IsSearchType(match.type) &&
          match.contents == input) {
        continue;
      }
      auto token = base::UnguessableToken::Create().ToString();
      std::u16string hint;
      std::u16string placeholder;
      if (keyword_.empty() && service) {
        KeywordState state;
        match.GetKeywordUiState(service, false, &state, &hint, &placeholder);
        if (state != KeywordState::kHint) {
          hint.clear();
        }
      }
      sent_matches_.emplace_back(token, match);
      response->matches.push_back(mojom::ComposerSuggestion::New(
          AutocompleteMatchTypeToString(match.type),
          base::UTF16ToUTF8(match.contents), url.spec(),
          base::UTF16ToUTF8(match.description),
          base::UTF16ToUTF8(match.fill_into_edit),
          base::UTF16ToUTF8(match.inline_autocompletion), std::move(token),
          base::UTF16ToUTF8(hint),
          AutocompleteMatch::IsSearchType(match.type)));
    }
  }
  std::move(suggestion_reply_).Run(std::move(response));
}

void ComposerDocument::OnResultChanged(AutocompleteController* controller,
                                       bool default_match_changed) {
  if (controller->done()) {
    FinishSuggestions();
  }
}

void ComposerDocument::OnAutocompleteStopTimerTriggered(
    const AutocompleteInput& input) {
  FinishSuggestions();
}

void ComposerDocument::OnTabStripModelChanged(
    TabStripModel* model,
    const TabStripModelChange& change,
    const TabStripSelectionChange& selection) {
  WatchActiveTab();
}

void ComposerDocument::OnTabStripModelDestroyed(TabStripModel* model) {
  tabs_ = nullptr;
  Observe(nullptr);
  InvalidateContext();
  if (client_.is_bound()) {
    client_->OnTabState(ReadState());
  }
}

void ComposerDocument::DidStartNavigation(
    content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame()) {
    if (!navigation->IsSameDocument()) {
      pending_mode_navigation_ = navigation->GetNavigationId();
    }
    InvalidateContext();
    PublishState();
  }
}

void ComposerDocument::DidFinishNavigation(
    content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame()) {
    if (pending_mode_navigation_ == navigation->GetNavigationId()) {
      pending_mode_navigation_.reset();
    }
    if (navigation->HasCommitted()) {
      InvalidateContext();
#if BUILDFLAG(IS_MAC)
      ResolveCommittedPreview(*navigation);
#endif
    }
    PublishState();
  }
}

#if BUILDFLAG(IS_MAC)
namespace {

constexpr base::TimeDelta kPreviewRenewalPeriod = base::Seconds(2);
constexpr base::TimeDelta kPreviewProofLifetime = base::Seconds(6);

auto BindCommittedPreviewRenewal(
    scoped_refptr<startup::WorkspaceWindowSession> workspace,
    std::optional<startup::WorkspaceRoster> personal_roster,
    GURL origin,
    base::Time started) {
  return base::BindOnce(
      [](scoped_refptr<startup::WorkspaceWindowSession> workspace,
         std::optional<startup::WorkspaceRoster> personal_roster, GURL origin,
         base::Time started) -> std::optional<CommittedVibeDevPreviewProof> {
        if (!workspace && !personal_roster) {
          return std::nullopt;
        }
        const auto& roster = workspace ? workspace->roster() : *personal_roster;
        return LookupCommittedVibeDevPreview(roster, workspace.get(), origin,
                                             started);
      },
      std::move(workspace), std::move(personal_roster), std::move(origin),
      started);
}

}  // namespace

bool ComposerDocument::IsCommittedPreviewCurrent(
    const CommittedPreview& preview) {
  auto* session = CurrentSession();
  auto* tab = ActiveTab();
  auto* frame = preview.document.AsRenderFrameHostIfValid();
  if (!session || session->IsPanel() || !session->browser || !tab || !frame ||
      frame != tab->GetPrimaryMainFrame() || !frame->IsActive() ||
      pending_mode_navigation_ || !CanSharePageContext(*tab) ||
      LiveFeedAuthority(*session->browser) != preview.authority) {
    return false;
  }
  if (preview.authority.workspace_session) {
    return preview.authority.workspace_session->current();
  }
  const auto& roster = preview.lookup.personal_roster;
  return roster && startup::IsWorkspaceRosterEpochCurrent(*roster) &&
         roster->login_expiry > base::Time::Now();
}

void ComposerDocument::ClearCommittedPreview() {
  preview_timer_.Stop();
  committed_preview_.reset();
}

void ComposerDocument::RenewCommittedPreview() {
  if (!committed_preview_ || !IsCommittedPreviewCurrent(*committed_preview_)) {
    ClearCommittedPreview();
    PublishState();
    return;
  }
  auto& preview = *committed_preview_;
  if (!CurrentSession()->browser->IsActive()) {
    return;
  }
  const bool announce_expiry = base::TimeTicks::Now() >= preview.valid_until &&
                               !preview.expiry_announced;
  preview.expiry_announced |= announce_expiry;
  if (preview.renewal_pending) {
    if (announce_expiry) {
      PublishState();
    }
    return;
  }
  preview.renewal_pending = true;
  if (!base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE,
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_VISIBLE},
          BindCommittedPreviewRenewal(preview.authority.workspace_session,
                                      preview.lookup.personal_roster,
                                      preview.origin, preview.navigation_start),
          base::BindOnce(&ComposerDocument::FinishCommittedPreviewRenewal,
                         weak_factory_.GetWeakPtr(), tab_revision_))) {
    ClearCommittedPreview();
    PublishState();
    return;
  }
  if (announce_expiry) {
    PublishState();
  }
}

void ComposerDocument::FinishCommittedPreviewRenewal(
    base::UnguessableToken revision,
    std::optional<CommittedVibeDevPreviewProof> proof) {
  if (revision != tab_revision_ || !committed_preview_) {
    return;
  }
  auto& preview = *committed_preview_;
  if (!proof || !proof->MatchesListener(preview.lookup.proof) ||
      base::TimeTicks::Now() >= proof->checked_at + kPreviewProofLifetime ||
      !IsCommittedPreviewCurrent(preview)) {
    // A different listener cannot acquire an existing document.
    ClearCommittedPreview();
    PublishState();
    return;
  }
  const bool expired = preview.expiry_announced;
  preview.renewal_pending = false;
  preview.expiry_announced = false;
  preview.valid_until = proof->checked_at + kPreviewProofLifetime;
  if (expired) {
    PublishState();
  }
}

void ComposerDocument::ResolveCommittedPreview(
    content::NavigationHandle& navigation) {
  auto* session = CurrentSession();
  if (!session || session->IsPanel() || !session->browser ||
      navigation.IsSameDocument() || navigation.IsErrorPage() ||
      navigation.WasResponseCached() || !navigation.NetworkAccessed() ||
      pending_mode_navigation_) {
    return;
  }
  const GURL& preview_url = navigation.GetURL();
  if (!preview_url.SchemeIsHTTPOrHTTPS() || preview_url.host() != "localhost" ||
      preview_url.has_username() || preview_url.has_password()) {
    return;
  }
  const auto proxy = navigation.GetProxyChain();
  const auto peer = navigation.GetSocketAddress();
  if (!proxy.IsValid() || !proxy.is_direct() || !peer.address().IsLoopback() ||
      peer.port() != preview_url.EffectiveIntPort()) {
    return;
  }
  auto authority = LiveFeedAuthority(*session->browser);
  auto* frame = navigation.GetRenderFrameHost();
  auto* tab = ActiveTab();
  if (!authority ||
      (!authority->workspace_session && authority->workspace != "default") ||
      !frame || !tab || frame != tab->GetPrimaryMainFrame() ||
      !CanSharePageContext(*tab)) {
    return;
  }
  const auto origin = url::Origin::Create(preview_url).GetURL();
  const auto started = base::Time::Now() -
                       (base::TimeTicks::Now() - navigation.NavigationStart());
  auto owner = startup::MakeCustodyOwner(GetProfile()->GetPath());
  auto ticket = startup::ObserveCustody(owner);
  auto lookup = base::BindOnce(
      [](FeedAuthority authority, startup::CustodyOwner owner,
         startup::CustodyTicket ticket, GURL origin,
         base::Time started) -> std::optional<PreviewLookup> {
        auto* workspace = authority.workspace_session.get();
        std::optional<startup::WorkspaceRoster> personal_roster;
        if (!workspace) {
          personal_roster =
              startup::ReadWorkspaceRoster(std::move(owner), std::move(ticket));
          if (!personal_roster ||
              personal_roster->login_scope.principal != authority.principal ||
              personal_roster->login_scope.workspace != authority.workspace) {
            return std::nullopt;
          }
        }
        const auto& roster = workspace ? workspace->roster() : *personal_roster;
        auto proof =
            LookupCommittedVibeDevPreview(roster, workspace, origin, started);
        if (!proof) {
          return std::nullopt;
        }
        return PreviewLookup{std::move(*proof), std::move(personal_roster)};
      },
      *authority, std::move(owner), std::move(ticket), origin, started);
  auto apply = base::BindOnce(
      [](base::WeakPtr<ComposerDocument> self, FeedAuthority authority,
         content::WeakDocumentPtr document, base::UnguessableToken revision,
         GURL origin, base::Time started, std::optional<PreviewLookup> lookup) {
        if (!self || !lookup ||
            base::TimeTicks::Now() >=
                lookup->proof.checked_at + kPreviewProofLifetime ||
            self->tab_revision_ != revision) {
          return;
        }
        const auto valid_until =
            lookup->proof.checked_at + kPreviewProofLifetime;
        CommittedPreview preview{std::move(document),
                                 std::move(authority),
                                 std::move(*lookup),
                                 std::move(origin),
                                 started,
                                 valid_until};
        if (!self->IsCommittedPreviewCurrent(preview)) {
          return;
        }
        self->committed_preview_ = std::move(preview);
        self->preview_timer_.Start(
            FROM_HERE, kPreviewRenewalPeriod,
            base::BindRepeating(&ComposerDocument::RenewCommittedPreview,
                                self));
        self->PublishState();
      },
      weak_factory_.GetWeakPtr(), std::move(*authority),
      frame->GetWeakDocumentPtr(), tab_revision_, origin, started);
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      std::move(lookup), std::move(apply));
}
#endif

void ComposerDocument::DidStartLoading() {
  PublishState();
}

void ComposerDocument::DidStopLoading() {
  PublishState();
}

void ComposerDocument::TitleWasSet(content::NavigationEntry* entry) {
  PublishState();
}

void ComposerDocument::DidChangeVisibleSecurityState() {
  PublishState();
}

void ComposerDocument::OnTextSelectionChanged(content::RenderFrameHost* frame,
                                              std::u16string_view text) {
  SelectionFor(frame, text);
}

void ComposerDocument::DidGetUserInteraction(
    const blink::WebInputEvent& event) {
  auto* session = CurrentSession();
  if (!session || session->IsPanel() || !client_.is_bound() ||
      web_contents() != ActiveTab() ||
      (event.GetModifiers() & (blink::WebInputEvent::kFromDebugger |
                               blink::WebInputEvent::kFromMagican))) {
    return;
  }
  using Type = blink::WebInputEvent::Type;
  switch (event.GetType()) {
    case Type::kMouseDown:
    case Type::kTouchStart:
    case Type::kGestureScrollBegin:
      client_->OnPageInteraction(tab_revision_.ToString(),
                                 event.GetType() == Type::kGestureScrollBegin);
      break;
    default:
      break;
  }
}

void ComposerDocument::OnFocusChangedInPage(
    const content::FocusedNodeDetails& details) {
  auto* tab = ActiveTab();
  if (tab && tab->IsFocusedElementEditable()) {
    client_->OnSelection(std::nullopt, false);
  }
}

void ComposerDocument::SelectionFor(content::RenderFrameHost* frame,
                                    std::u16string_view text) {
  if (!CurrentSession()) {
    return;
  }
  auto* tab = ActiveTab();
  std::optional<std::string> result;
  bool trimmed = false;
  if (tab && frame && frame == tab->GetPrimaryMainFrame() && !text.empty() &&
      selection_armed_revision_ == tab_revision_.ToString() &&
      MatchesPanelContextAuthority(selection_authority_) &&
      (!CurrentSession()->IsPanel() || CurrentSession()->IsInteractive()) &&
      CanSharePageContext(*tab) && !tab->IsFocusedElementEditable() &&
      !frame->IsFocusedElementPasswordLike()) {
    // TruncateUTF8ToByteSize returns a view into its argument; copy it out
    // before the converted temporary is destroyed.
    const std::string full =
        base::UTF16ToUTF8(text.substr(0, kMaxSelectionBytes));
    std::string capped(base::TruncateUTF8ToByteSize(full, kMaxSelectionBytes));
    trimmed = text.size() > kMaxSelectionBytes || capped.size() < full.size();
    if (!capped.empty()) {
      result = std::move(capped);
    }
  }
  client_->OnSelection(result, result.has_value() && trimmed);
}

void ComposerDocument::OnNoAiChanged(
    base::WeakPtr<content::WebContents> contents) {
  if (CurrentSession() && contents && contents.get() == ActiveTab()) {
    InvalidateContext();
    PublishState();
  }
}

}  // namespace

void RegisterLoomConversationHost(content::WebContents& contents,
                                  BrowserWindowInterface& browser,
                                  base::RepeatingCallback<bool()> is_drawn) {
  FloorConversationHost::CreateForWebContents(
      &contents, &browser, std::move(is_drawn), ConversationSource::kLoom);
}

void RegisterPanelSearchConversationHost(
    content::WebContents& contents,
    BrowserWindowInterface& browser,
    base::RepeatingCallback<bool()> is_drawn) {
  FloorConversationHost::CreateForWebContents(&contents, &browser,
                                              std::move(is_drawn),
                                              ConversationSource::kPanelSearch);
}

bool IsLoomConversationHost(content::RenderFrameHost& source) {
  auto* host = GetFloorConversationHost(source);
  return host && host->source == ConversationSource::kLoom;
}

bool IsPanelSearchConversationHost(content::RenderFrameHost& source) {
  auto* host = GetFloorConversationHost(source);
  return host && host->source == ConversationSource::kPanelSearch;
}

BrowserWindowInterface* HostedConversationWindow(
    content::RenderFrameHost& source) {
  const auto* host = GetFloorConversationHost(source);
  return host ? host->browser.get() : nullptr;
}

BrowserWindowInterface* HostedComposerWindow(content::RenderFrameHost& source) {
  const auto* session = AdmittedSession(source);
  return session && !session->IsPanel() ? session->browser.get() : nullptr;
}

bool IsProfileComposerPanel(content::RenderFrameHost& source) {
  const auto* session = AdmittedSession(source);
  return session && session->IsPanel();
}

#if BUILDFLAG(IS_MAC)
bool CapturePanelWorkspaceOwner(content::WebContents& contents) {
  auto* session = ComposerSession::FromWebContents(&contents);
  if (!session || !session->IsPanel()) {
    return false;
  }

  BrowserWindowInterface* front = nullptr;
  if (auto* collection = GlobalBrowserCollection::GetInstance()) {
    collection->ForEach(
        [&front](BrowserWindowInterface* candidate) {
          const auto* window = candidate->GetWindow();
          if (candidate->IsDeleteScheduled() || !window ||
              !window->IsVisible() || window->IsMinimized()) {
            return true;
          }
          front = candidate;
          return false;
        },
        BrowserCollection::Order::kActivation);
  }
  const bool requires_workspace =
      front && startup::RequiresWorkspaceWindowSession(*front);
  auto* owner = requires_workspace &&
                        front->GetProfile() == contents.GetBrowserContext() &&
                        front->GetType() == BrowserWindowInterface::TYPE_NORMAL
                    ? front
                    : nullptr;
  // An incompatible foreground Workspace must not yield Personal authority
  // for a retained panel from another profile.
  std::optional<base::UnguessableToken> key;
  if (requires_workspace) {
    const auto* init = BrowserInitState::From(front);
    key = init->magican_paired_product_key().is_empty()
              ? init->magican_workspace_session_key()
              : init->magican_paired_product_key();
  }
  if (session->panel_workspace_owner.get() == owner &&
      session->panel_workspace_key == key) {
    return false;
  }
  session->panel_workspace_owner = owner ? owner->GetWeakPtr() : nullptr;
  session->panel_workspace_key = key;
  return true;
}

BrowserWindowInterface* PanelWorkspaceOwner(content::RenderFrameHost& source) {
  const auto* session = AdmittedSession(source);
  return session && session->IsPanel() ? session->panel_workspace_owner.get()
                                       : nullptr;
}

bool PanelRequiresWorkspace(content::RenderFrameHost& source) {
  const auto* session = AdmittedSession(source);
  return session && session->IsPanel() &&
         session->panel_workspace_key.has_value();
}
#endif

namespace {

void SelectFloorConversation(content::RenderFrameHost& source,
                             BrowserWindowInterface* window,
                             const std::string& loom_kind,
                             const std::string& id,
                             base::OnceCallback<void(bool)> reply) {
  if (!window || id.empty() || id.size() > 512 ||
      !std::ranges::all_of(id, [](char c) { return c > ' ' && c < 127; })) {
    std::move(reply).Run(false);
    return;
  }
  const auto owner = FloorOwners().find(window->GetSessionID().id());
  if (owner == FloorOwners().end() || !owner->second->select_conversation) {
    std::move(reply).Run(false);
    return;
  }
  owner->second->select_conversation.Run(source, loom_kind, id, std::nullopt,
                                         /*blank_starter=*/false,
                                         std::move(reply));
}

void RequestFeedStarter(content::RenderFrameHost& source,
                        FeedStarter starter,
                        bool blank,
                        base::OnceCallback<void(bool)> reply) {
  auto* window = ForegroundFeedWindow(source);
  const auto owner = window ? FloorOwners().find(window->GetSessionID().id())
                            : FloorOwners().end();
  if (owner == FloorOwners().end() || !owner->second->select_conversation) {
    std::move(reply).Run(false);
    return;
  }
  owner->second->select_conversation.Run(source, std::string(), std::string(),
                                         std::move(starter), blank,
                                         std::move(reply));
}

}  // namespace

void RequestComposerMode(content::RenderFrameHost& source,
                         mojom::ComposerMode mode,
                         base::OnceCallback<void(bool)> reply) {
  auto* window = ForegroundFeedWindow(source);
  const auto owner = window ? FloorOwners().find(window->GetSessionID().id())
                            : FloorOwners().end();
  if (owner == FloorOwners().end() || !owner->second->request_mode) {
    std::move(reply).Run(false);
    return;
  }
  owner->second->request_mode.Run(source, mode, std::move(reply));
}

bool FocusComposerBarFromHost(content::RenderFrameHost& source) {
  auto* window = IsLoomConversationHost(source)
                     ? ForegroundConversationWindow(source)
                     : ForegroundFeedWindow(source);
  const auto owner = window ? FloorOwners().find(window->GetSessionID().id())
                            : FloorOwners().end();
  if (owner == FloorOwners().end() || !owner->second->focus_hosted_start) {
    return false;
  }
  auto focus = owner->second->focus_hosted_start;
  return focus.Run(source);
}

bool FocusComposerBarFromPage(content::RenderFrameHost& source) {
  auto* window = ForegroundFloorWindow(source);
  const auto owner = window ? FloorOwners().find(window->GetSessionID().id())
                            : FloorOwners().end();
  if (owner == FloorOwners().end() || !owner->second->focus_hosted_start) {
    return false;
  }
  auto focus = owner->second->focus_hosted_start;
  return focus.Run(source);
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
// The feed-first document owns the packaged page's focusBar request
// (AU1.shell.F7). Composer already depends on startup and startup must not
// depend back, so the page-admitted focus entry is handed over at load and
// the feed-first document calls through the resolver.
[[maybe_unused]] const bool kFloorFocusResolverForStartup = [] {
  startup::SetFloorBarFocusResolver(
      base::BindRepeating(&FocusComposerBarFromPage));
  // The page draft runs BeginFloorPageDraft, which passes no capture, so
  // LiveFeedAuthority never admits the Linux profile grant for it. Register
  // it only where that lease can be granted (Mac).
  if constexpr (chrome::MagicanFloorDraftAdvertised()) {
    startup::SetFloorDraftResolver(base::BindRepeating(&OpenFloorDraft));
  }
  startup::SetFloorLinkDraftResolver(base::BindRepeating(&OpenFloorLinkDraft));
  startup::SetRunBarFocusResolver(base::BindRepeating(
      [](content::RenderFrameHost& source, chrome::mojom::RunBarMode mode,
         base::OnceCallback<void(bool)> reply) {
        auto* window = ForegroundRunBarWindow(source);
        const auto owner = window
                               ? FloorOwners().find(window->GetSessionID().id())
                               : FloorOwners().end();
        if (owner == FloorOwners().end() || !owner->second->open_run_bar) {
          std::move(reply).Run(false);
          return;
        }
        const auto composer_mode = mode == chrome::mojom::RunBarMode::kDo
                                       ? mojom::ComposerMode::kDo
                                       : mojom::ComposerMode::kDev;
        owner->second->open_run_bar.Run(source, composer_mode,
                                        std::move(reply));
      }));
  return true;
}();
#endif

void ReplyToFeedConversation(content::RenderFrameHost& source,
                             const std::string& session_id,
                             base::OnceCallback<void(bool)> reply) {
  SelectFloorConversation(source, ForegroundFeedWindow(source), std::string(),
                          session_id, std::move(reply));
}

namespace {

void OpenKeptDropInFeed(content::RenderFrameHost& source,
                        const std::string& drop_id,
                        base::OnceCallback<void(bool)> reply) {
  auto* window = ForegroundConversationWindow(source);
  const GURL url = chrome::MagicanFeedDropUrl(drop_id);
  if (!window || drop_id.size() > 512 || !url.is_valid() ||
      !std::ranges::all_of(drop_id,
                           [](char c) { return c > ' ' && c < 127; }) ||
      !source.ConsumeTransientUserActivation()) {
    std::move(reply).Run(false);
    return;
  }
  NavigateParams params(window, url, ui::PAGE_TRANSITION_LINK);
  params.user_gesture = true;
  params.disposition = WindowOpenDisposition::kCurrentTab;
  std::move(reply).Run(static_cast<bool>(::Navigate(&params)));
}

}  // namespace

void SelectHostedConversation(content::RenderFrameHost& source,
                              const std::string& kind,
                              const std::string& id,
                              base::OnceCallback<void(bool)> reply) {
  if (kind != "session" && kind != "thread") {
    std::move(reply).Run(false);
    return;
  }
  // A kept-Drop row's id is "drop:<Drop id>", not a chat session id. It opens
  // the Drop in the Feed, as the web Back-to-the-Drop link does, and is never
  // handed to the Composer as a conversation.
  const std::string drop_id = chrome::KeptDropIdFromConversationId(id);
  if (!drop_id.empty()) {
    OpenKeptDropInFeed(source, drop_id, std::move(reply));
    return;
  }
  SelectFloorConversation(source, ForegroundConversationWindow(source), kind,
                          id, std::move(reply));
}

base::RepeatingCallback<bool()> PinFloorAskAuthority(
    BrowserWindowInterface& window) {
  auto authority = LiveFloorAskAuthority(window);
  if (!authority) {
    return {};
  }
  return base::BindRepeating(
      [](base::WeakPtr<BrowserWindowInterface> window,
         const FeedAuthority& expected) {
        return window && !window->IsDeleteScheduled() &&
               LiveFloorAskAuthority(*window) == expected;
      },
      window.GetWeakPtr(), std::move(*authority));
}

void OfferCapturedAsk(BrowserWindowInterface& window,
                      content::WebContents& source,
                      uint64_t capture_request,
                      const std::string& draft_prompt,
                      base::OnceCallback<void(bool)> reply) {
  const auto owner = FloorOwners().find(window.GetSessionID().id());
  if (owner == FloorOwners().end() || !owner->second->offer_captured_ask) {
    std::move(reply).Run(false);
    return;
  }
  owner->second->offer_captured_ask.Run(source, capture_request, draft_prompt,
                                        std::move(reply));
}

void OpenOmniboxFloorDraft(BrowserWindowInterface& window,
                           content::WebContents& source,
                           const std::string& text,
                           mojom::ComposerMode mode,
                           base::OnceCallback<void(bool)> reply) {
  constexpr size_t kMaxDraftBytes = 8 * 1024;
  if (!chrome::PackagedMagicanFloorOwnsChat(chrome::GetMagicanUiOrigin()) ||
      (mode != mojom::ComposerMode::kDo &&
       mode != mojom::ComposerMode::kTeach) ||
      text.empty() || text.size() > kMaxDraftBytes ||
      text.find('\0') != std::string::npos || !base::IsStringUTF8(text) ||
      base::TrimWhitespace(base::UTF8ToUTF16(text), base::TRIM_ALL).empty()) {
    std::move(reply).Run(false);
    return;
  }
  const auto owner = FloorOwners().find(window.GetSessionID().id());
  if (owner == FloorOwners().end() || !owner->second->offer_omnibox_draft) {
    std::move(reply).Run(false);
    return;
  }
  owner->second->offer_omnibox_draft.Run(source, text, mode, std::move(reply));
}

void OpenAskAcrossFloorDraft(
    BrowserWindowInterface& window,
    const std::string& text,
    mojom::ComposerMode mode,
    tab_groups::TabGroupPurposeKind kind,
    const std::string& purpose_id,
    std::vector<AskAcrossDraftMember> members,
    base::OnceCallback<void(bool)> reply) {
  constexpr size_t kMaxDraftBytes = 8 * 1024;
  if (!chrome::PackagedMagicanFloorOwnsChat(chrome::GetMagicanUiOrigin()) ||
      (mode != mojom::ComposerMode::kGo && mode != mojom::ComposerMode::kDo &&
       mode != mojom::ComposerMode::kTeach) ||
      text.empty() || text.size() > kMaxDraftBytes ||
      text.find('\0') != std::string::npos || !base::IsStringUTF8(text) ||
      // The exact admitted group is bounded: an oversized list is a refusal,
      // matching the ticket store's mint-time cap, so the staged draft can
      // never carry an unbounded context claim.
      members.size() > kMaxAskAcrossDraftMembers) {
    std::move(reply).Run(false);
    return;
  }
  const auto owner = FloorOwners().find(window.GetSessionID().id());
  if (owner == FloorOwners().end() || !owner->second->offer_ask_across_draft) {
    std::move(reply).Run(false);
    return;
  }
  owner->second->offer_ask_across_draft.Run(text, mode, kind, purpose_id,
                                            std::move(members),
                                            std::move(reply));
}

void OpenNativeMeetingQuickChat(BrowserWindowInterface& window,
                                content::RenderFrameHost& source,
                                const std::string& thread_id,
                                base::RepeatingCallback<bool()> capture_current,
                                base::OnceCallback<void(bool)> reply) {
  if (!chrome::PackagedMagicanFloorOwnsChat(chrome::GetMagicanUiOrigin()) ||
      !capture_current || !capture_current.Run() ||
      !thread_id.starts_with("meeting-") || thread_id.size() > 512 ||
      !std::ranges::all_of(thread_id,
                           [](char ch) { return ch > ' ' && ch < 127; })) {
    std::move(reply).Run(false);
    return;
  }
  const auto owner = FloorOwners().find(window.GetSessionID().id());
  if (owner == FloorOwners().end() ||
      !owner->second->offer_meeting_quick_chat) {
    std::move(reply).Run(false);
    return;
  }
  owner->second->offer_meeting_quick_chat.Run(
      source, thread_id, std::move(capture_current), std::move(reply));
}

void RevalidateNativeMeetingQuickChat(BrowserWindowInterface& window) {
  const auto owner = FloorOwners().find(window.GetSessionID().id());
  if (owner != FloorOwners().end() &&
      owner->second->revalidate_meeting_quick_chat) {
    owner->second->revalidate_meeting_quick_chat.Run();
  }
}

void OpenFeedQuickStart(content::RenderFrameHost& source,
                        const std::string& mode,
                        bool blank,
                        base::OnceCallback<void(bool)> reply) {
  std::optional<mojom::ComposerMode> starter;
  if (mode == "do") {
    starter = mojom::ComposerMode::kDo;
  } else if (mode == "teach") {
    starter = mojom::ComposerMode::kTeach;
  }
  if (!starter) {
    std::move(reply).Run(false);
    return;
  }
  RequestFeedStarter(source, {*starter, std::nullopt}, blank, std::move(reply));
}

void OpenFeedDraft(content::RenderFrameHost& source,
                   const std::string& text,
                   const std::string& mode,
                   base::OnceCallback<void(bool)> reply) {
  constexpr size_t kMaxDraftBytes = 8 * 1024;
  std::optional<mojom::ComposerMode> starter;
  if (mode == "do") {
    starter = mojom::ComposerMode::kDo;
  } else if (mode == "teach") {
    starter = mojom::ComposerMode::kTeach;
  }
  if (!starter || text.empty() || text.size() > kMaxDraftBytes ||
      text.find('\0') != std::string::npos || !base::IsStringUTF8(text) ||
      base::TrimWhitespace(base::UTF8ToUTF16(text), base::TRIM_ALL).empty()) {
    std::move(reply).Run(false);
    return;
  }
  RequestFeedStarter(source, {*starter, text}, /*blank=*/false,
                     std::move(reply));
}

void OpenFloorDraft(content::RenderFrameHost& source,
                    const std::string& text,
                    base::OnceCallback<void(bool)> reply) {
  // AU1.shell.F7: the words only, as a Do draft (the same mode as a dictated
  // or captured Ask). The page names no mode, session or destination.
  auto* window =
      chrome::PackagedMagicanFloorOwnsChat(chrome::GetMagicanUiOrigin()) &&
              chrome::IsMagicanFloorDraftText(text)
          ? ForegroundFloorWindow(source)
          : nullptr;
  const auto owner = window ? FloorOwners().find(window->GetSessionID().id())
                            : FloorOwners().end();
  if (owner == FloorOwners().end() || !owner->second->offer_floor_page_draft) {
    std::move(reply).Run(false);
    return;
  }
  owner->second->offer_floor_page_draft.Run(
      source, FeedStarter{mojom::ComposerMode::kDo, text},
      /*landing_url=*/std::nullopt, std::move(reply));
}

namespace {

void OpenFloorLinkDraft(content::RenderFrameHost& source,
                        const GURL& landing,
                        base::OnceCallback<void(bool)> reply) {
  auto* window = ForegroundFloorWindow(source);
  if (!window || chrome::IsMagicanFeedPath(landing) ||
      !chrome::PackagedMagicanFloorOwnsChat(chrome::GetMagicanUiOrigin()) ||
      landing.query_piece().size() > 4 * chrome::kMaxMagicanFloorDraftBytes) {
    std::move(reply).Run(false);
    return;
  }
  std::optional<std::string> words;
  std::optional<std::string> new_chat;
  std::optional<std::string> session;
  for (net::QueryIterator query(landing); !query.IsAtEnd(); query.Advance()) {
    const auto key =
        base::UnescapeURLComponent(query.GetKey(), base::UnescapeRule::NORMAL);
    if (key == "draft") {
      std::move(reply).Run(false);
      return;
    }
    auto* parameter = key == "q"         ? &words
                      : key == "new"     ? &new_chat
                      : key == "session" ? &session
                                         : nullptr;
    if (!parameter) {
      continue;
    }
    if (*parameter) {
      std::move(reply).Run(false);
      return;
    }
    *parameter = base::UnescapeBinaryURLComponent(
        query.GetValue(), base::UnescapeRule::REPLACE_PLUS_WITH_SPACE);
  }
  if (words && words->empty()) {
    words.reset();
  }
  if (words && !chrome::IsMagicanFloorDraftText(*words)) {
    std::move(reply).Run(false);
    return;
  }
  if (!words && (new_chat != "1" || (session && !session->empty()))) {
    std::move(reply).Run(false);
    return;
  }
  const auto owner = FloorOwners().find(window->GetSessionID().id());
  if (owner == FloorOwners().end() || !owner->second->offer_floor_page_draft) {
    std::move(reply).Run(false);
    return;
  }
  owner->second->offer_floor_page_draft.Run(
      source, FeedStarter{mojom::ComposerMode::kDo, std::move(words)}, landing,
      std::move(reply));
}

}  // namespace

void OpenDictatedFeedDraft(
    content::RenderFrameHost& source,
    const std::optional<startup::WindowScopeAuthority>& capture_scope,
    const std::string& text,
    base::OnceCallback<void(bool)> reply) {
  constexpr size_t kMaxDraftBytes = 8 * 1024;
  if (text.empty() || text.size() > kMaxDraftBytes ||
      text.find('\0') != std::string::npos || !base::IsStringUTF8(text) ||
      base::TrimWhitespace(base::UTF8ToUTF16(text), base::TRIM_ALL).empty()) {
    std::move(reply).Run(false);
    return;
  }
  auto* window = ForegroundFeedWindow(source);
  const auto owner = window ? FloorOwners().find(window->GetSessionID().id())
                            : FloorOwners().end();
  if (owner == FloorOwners().end() || !owner->second->offer_dictated_draft) {
    std::move(reply).Run(false);
    return;
  }
  // The capture froze the window's scope authority — the scope and the
  // credential behind it — when the hold began. An account, credential, or
  // workspace-session change during the hold retires the offer: the draft
  // may only enter the custody it was spoken under. A refused offer keeps
  // the transcript with the caller's existing release path.
  const auto live = LiveFeedAuthority(*window);
  if (!live || !capture_scope ||
      !MatchesDraftCaptureScope(*capture_scope, *live)) {
    std::move(reply).Run(false);
    return;
  }
  owner->second->offer_dictated_draft.Run(
      source, capture_scope, FeedStarter{mojom::ComposerMode::kDo, text},
      std::move(reply));
}

#if BUILDFLAG(IS_MAC)
[[maybe_unused]] const bool kGlobalScreenAskOffer = [] {
  helpers::RegisterFloorScreenAsk(base::BindRepeating(
      [](helpers::ScreenAction action) -> std::optional<bool> {
        if (!chrome::PackagedMagicanFloorOwnsChat(
                chrome::GetMagicanUiOrigin())) {
          return std::nullopt;
        }
        auto* collection = GlobalBrowserCollection::GetInstance();
        auto* window =
            collection ? collection->GetLastActiveBrowser() : nullptr;
        if (!window ||
            window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
            !window->GetProfile()->IsRegularProfile()) {
          return false;
        }
        const auto owner = FloorOwners().find(window->GetSessionID().id());
        return owner != FloorOwners().end() &&
               owner->second->offer_screen_ask &&
               owner->second->offer_screen_ask.Run(action);
      }));
  return true;
}();

// AU3.first-days.8: Drop Lite cannot depend on the composer (the composer
// depends on Drop Lite for the panel mic), so the dictated-draft offer is
// registered here next to the floor-focus resolver.
[[maybe_unused]] const bool kDictatedDraftOfferForDropLite = [] {
  drop_lite::SetDictatedDraftOffer(base::BindRepeating(&OpenDictatedFeedDraft));
  return true;
}();
#endif

void RegisterComposerContents(
    content::WebContents& contents,
    BrowserWindowInterface& browser,
    base::RepeatingCallback<void(bool)> ready,
    base::RepeatingCallback<void(uint32_t)> height,
    base::RepeatingCallback<void(uint32_t)> dock_width,
    base::RepeatingCallback<void(std::vector<mojom::ComposerDockRegionPtr>)>
        dock_regions,
    base::RepeatingCallback<uint32_t()> dock_room,
    base::RepeatingCallback<bool()> focus_dock,
    base::RepeatingClosure show_page_info) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  theme::AssociateComposerTheme(contents, &browser);
#endif
  ComposerSession::CreateForWebContents(&contents, &browser, std::move(ready),
                                        std::move(height),
                                        std::move(show_page_info));
  auto* session = ComposerSession::FromWebContents(&contents);
  session->dock_width = std::move(dock_width);
  session->dock_regions = std::move(dock_regions);
  session->dock_room = std::move(dock_room);
  session->focus_dock = std::move(focus_dock);
}

void RegisterPanelComposerContents(
    content::WebContents& contents,
    base::RepeatingCallback<void(bool)> ready,
    base::RepeatingCallback<void(uint32_t)> height,
    base::RepeatingCallback<void(bool)> expanded,
    base::RepeatingCallback<void(uint32_t, uint32_t, bool)> envelope,
    base::RepeatingCallback<mojom::ComposerPanelRoomPtr()> room,
    base::RepeatingCallback<void(bool)> adjust_position,
    base::RepeatingCallback<void(bool, bool, bool, mojom::ComposerPanelFace)>
        voice,
    base::RepeatingCallback<void(std::vector<mojom::ComposerDockRegionPtr>)>
        regions,
    base::RepeatingCallback<void(mojom::ComposerMode, mojom::ComposerMotion)>
        mode,
    base::RepeatingCallback<bool()> interactive,
    base::RepeatingClosure dismiss,
    base::RepeatingCallback<void(content::WebContents&)> show_page_info) {
#if BUILDFLAG(IS_MAC)
  theme::AssociateComposerTheme(contents, nullptr);
#endif
  ComposerSession::CreateForWebContents(&contents, nullptr, std::move(ready),
                                        std::move(height),
                                        base::RepeatingClosure());
  auto* session = ComposerSession::FromWebContents(&contents);
  session->panel_interactive = std::move(interactive);
  session->panel_dismiss = std::move(dismiss);
  session->panel_expanded = std::move(expanded);
  session->panel_envelope = std::move(envelope);
  session->panel_room = std::move(room);
  session->adjust_panel_position = std::move(adjust_position);
  session->panel_voice = std::move(voice);
  session->dock_regions = std::move(regions);
  session->panel_mode = std::move(mode);
  session->panel_page_info = std::move(show_page_info);
}

void SetGoChrome(content::WebContents& contents,
                 std::unique_ptr<GoChrome> chrome) {
  if (auto* session = ComposerSession::FromWebContents(&contents)) {
    session->go_chrome = std::move(chrome);
  }
}

bool HandleGoContextMenu(content::RenderFrameHost& frame,
                         const content::ContextMenuParams& params) {
  auto* session = AdmittedSession(frame);
  return session && session->go_edit_menu && session->go_edit_menu.Run(params);
}

bool IsComposerMenuShowing(content::WebContents& contents) {
  auto* session = ComposerSession::FromWebContents(&contents);
  return session && session->go_chrome && session->go_chrome->IsMenuShowing();
}

#if BUILDFLAG(IS_MAC)
bool IsComposerRegionPreviewPending(content::WebContents& contents) {
  const auto* session = ComposerSession::FromWebContents(&contents);
  return session && session->panel_visible && session->region_preview &&
         !session->region_preview->data.IsSet();
}
#endif

void SetPanelComposerVisible(content::WebContents& contents, bool visible) {
  auto* session = ComposerSession::FromWebContents(&contents);
  if (!session || !session->IsPanel()) {
    return;
  }
  session->panel_visible = visible;
#if BUILDFLAG(IS_MAC)
  if (!visible) {
    CancelComposerLivePtt(contents);
    if (session->region_preview) {
      session->region_preview->data.Set();
      session->region_preview.reset();
    }
  }
#endif
  if (session->panel_visibility_changed) {
    session->panel_visibility_changed.Run();
  }
}

void SetFloorRunsAttention(
    content::WebContents& contents,
    bool active,
    const startup::WorkspaceWindowSession* workspace_session) {
  auto* session = ComposerSession::FromWebContents(&contents);
  if (session && !session->IsPanel() && session->runs_attention) {
    session->runs_attention.Run(active, workspace_session);
  }
}

void PublishPanelRoom(content::WebContents& contents,
                      mojom::ComposerPanelRoomPtr room) {
  if (auto* session = ComposerSession::FromWebContents(&contents);
      session && session->publish_panel_room) {
    session->publish_panel_room.Run(std::move(room));
  }
}

void MaybeAddComposerNavigationThrottle(
    content::NavigationThrottleRegistry& registry) {
  if (ComposerSession::FromWebContents(
          registry.GetNavigationHandle().GetWebContents())) {
    registry.AddThrottle(
        std::make_unique<ComposerNavigationThrottle>(registry));
  }
}

void SetComposerToolbarCallbacks(
    content::WebContents& contents,
    ToolbarModeCallback mode,
    base::RepeatingCallback<void(mojom::ComposerDockRegionPtr)>
        address_anchor) {
  if (auto* session = ComposerSession::FromWebContents(&contents)) {
    session->toolbar_mode = std::move(mode);
    session->address_anchor = std::move(address_anchor);
  }
}

void SetComposerDisplayedRunPublisher(
    content::WebContents& contents,
    base::RepeatingCallback<void(const std::string&)> publish) {
  if (auto* session = ComposerSession::FromWebContents(&contents);
      session && !session->IsPanel()) {
    session->publish_displayed_run = std::move(publish);
  }
}

bool RequestComposerGlance(content::WebContents& contents, uint32_t idea) {
  auto* session = ComposerSession::FromWebContents(&contents);
  return session && session->glance && session->glance.Run(idea);
}

bool RequestComposerFocus(content::WebContents& contents,
                          mojom::ComposerFocusReason reason) {
  auto* session = ComposerSession::FromWebContents(&contents);
  return session && session->focus && session->focus.Run(reason);
}

#if BUILDFLAG(IS_MAC)
void CancelComposerLivePtt(content::WebContents& contents) {
  auto* session = ComposerSession::FromWebContents(&contents);
  if (!session || !session->live_ptt_hold) {
    return;
  }
  session->live_ptt_hold.reset();
  RequestComposerFocus(contents, mojom::ComposerFocusReason::kLivePttCancel);
}

base::OnceCallback<void(bool)> BeginComposerLivePtt(
    Profile& profile,
    content::WebContents* interactive_panel) {
  content::WebContents* target = interactive_panel;
  if (!target) {
    for (const auto& [id, owner] : FloorOwners()) {
      if (owner->browser && owner->browser->GetProfile() == &profile &&
          owner->IsInteractive()) {
        if (target) {
          return {};
        }
        target = &owner->GetWebContents();
      }
    }
  }
  auto* frame = target ? target->GetPrimaryMainFrame() : nullptr;
  auto* session = frame ? AdmittedSession(*frame) : nullptr;
  if (!session || !session->IsInteractive() || session->live_ptt_hold ||
      target->GetBrowserContext() != &profile) {
    return {};
  }
  content::WeakDocumentPtr tab_document;
  if (!session->IsPanel()) {
    auto* tab = session->browser->GetTabStripModel()->GetActiveWebContents();
    auto* active_frame = tab ? tab->GetPrimaryMainFrame() : nullptr;
    if (!active_frame || NoAiTab(tab)) {
      return {};
    }
    tab_document = active_frame->GetWeakDocumentPtr();
  }
  if (!RequestComposerFocus(*target,
                            mojom::ComposerFocusReason::kLivePttPress)) {
    return {};
  }
  const auto hold = base::UnguessableToken::Create();
  session->live_ptt_hold = hold;
  return base::BindOnce(
      [](content::WeakDocumentPtr composer, uint64_t generation,
         content::WeakDocumentPtr expected_tab, base::UnguessableToken hold,
         bool released) {
        auto* frame = composer.AsRenderFrameHostIfValid();
        auto* session = frame ? AdmittedSession(*frame) : nullptr;
        if (!session || session->generation != generation ||
            session->live_ptt_hold != hold) {
          return;
        }
        session->live_ptt_hold.reset();
        bool current = released && session->IsInteractive();
        if (current && !session->IsPanel()) {
          auto* tab =
              session->browser->GetTabStripModel()->GetActiveWebContents();
          auto* pinned = expected_tab.AsRenderFrameHostIfValid();
          current = tab && pinned && tab->GetPrimaryMainFrame() == pinned &&
                    !NoAiTab(tab);
        }
        RequestComposerFocus(session->GetWebContents(),
                             current
                                 ? mojom::ComposerFocusReason::kLivePttRelease
                                 : mojom::ComposerFocusReason::kLivePttCancel);
      },
      frame->GetWeakDocumentPtr(), session->generation, std::move(tab_document),
      hold);
}

namespace {

bool IsStudioReplySource(content::RenderFrameHost& frame) {
  const auto& url = frame.GetLastCommittedURL();
  const auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord() &&
         frame.IsActive() && frame.IsInPrimaryMainFrame() &&
         !frame.GetParentOrOuterDocument() && !frame.IsErrorDocument() &&
         frame.GetWebUI() && chrome::IsPackagedMagicanUiUrl(url) &&
         url.path() == "/vibe" &&
         frame.GetLastCommittedOrigin().IsSameOriginWith(url);
}

ComposerSession* StudioReplyOwner(content::RenderFrameHost& frame) {
  if (!IsStudioReplySource(frame)) {
    return nullptr;
  }
  auto* tab = content::WebContents::FromRenderFrameHost(&frame);
  auto* collection = GlobalBrowserCollection::GetInstance();
  auto* window =
      tab && collection ? collection->FindBrowserWithTab(tab) : nullptr;
  if (!window || window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      window->IsDeleteScheduled() ||
      tab->GetVisibility() != content::Visibility::VISIBLE) {
    return nullptr;
  }
  const auto owner = FloorOwners().find(window->GetSessionID().id());
  return owner != FloorOwners().end() ? owner->second.get() : nullptr;
}

class StudioReplyDocument final
    : public content::DocumentService<mojom::StudioReplyHost> {
 public:
  StudioReplyDocument(content::RenderFrameHost& frame,
                      mojo::PendingReceiver<mojom::StudioReplyHost> receiver,
                      base::SelfDeletingPassKey key)
      : DocumentService(frame, std::move(receiver), key) {}

 private:
  void PickPreviewElement(double x,
                          double y,
                          PickPreviewElementCallback reply) override {
    auto& source = render_frame_host();
    auto* owner = StudioReplyOwner(source);
    if (!owner || !owner->pick_studio_element) {
      std::move(reply).Run(false);
      return;
    }
    auto pick = owner->pick_studio_element;
    pick.Run(source, x, y, std::move(reply));
  }

  void Read(ReadCallback reply) override {
    auto& source = render_frame_host();
    auto* owner = StudioReplyOwner(source);
    std::move(reply).Run(owner && owner->studio_reply_ready &&
                         owner->studio_reply_ready.Run(source));
  }

  void Focus(FocusCallback reply) override {
    auto& source = render_frame_host();
    auto* owner = StudioReplyOwner(source);
    if (!owner || !owner->focus_studio_reply) {
      std::move(reply).Run(false);
      return;
    }
    auto focus = owner->focus_studio_reply;
    std::move(reply).Run(focus.Run(source));
  }

  void TransferDraft(const std::string& text,
                     const std::string& context_json,
                     TransferDraftCallback reply) override {
    auto& source = render_frame_host();
    auto* owner = StudioReplyOwner(source);
    if (!owner || !owner->offer_studio_draft) {
      std::move(reply).Run(false);
      return;
    }
    auto offer = owner->offer_studio_draft;
    offer.Run(source, text, context_json, std::move(reply));
  }
};

}  // namespace

void BindStudioReply(content::RenderFrameHost* frame,
                     mojo::PendingReceiver<mojom::StudioReplyHost> receiver) {
  if (frame && IsStudioReplySource(*frame)) {
    base::MakeSelfDeleting<StudioReplyDocument>(*frame, std::move(receiver));
  }
}
#endif

void BindComposer(content::RenderFrameHost* frame,
                  mojo::PendingReceiver<mojom::ComposerHost> receiver) {
  if (frame && AdmittedSession(*frame)) {
    base::MakeSelfDeleting<ComposerDocument>(*frame, std::move(receiver));
  }
}

}  // namespace magican::composer
