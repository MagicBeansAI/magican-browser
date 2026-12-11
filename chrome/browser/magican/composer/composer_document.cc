// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/composer/composer_document.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/self_deleting.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/unguessable_token.h"
#include "chrome/browser/autocomplete/autocomplete_classifier_factory.h"
#include "chrome/browser/autocomplete/chrome_autocomplete_provider_client.h"
#include "chrome/browser/autocomplete/chrome_autocomplete_scheme_classifier.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican_url.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ssl/chrome_security_state_util.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/common/magican/composer.mojom.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/pref_names.h"
#include "chrome/common/url_constants.h"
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
#include "components/security_state/core/security_state.h"
#include "content/public/browser/document_service.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "third_party/blink/public/common/chrome_debug_urls.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "url/gurl.h"
#include "url/url_constants.h"

namespace magican::composer {
namespace {

constexpr size_t kMaxSelectionBytes = 2048;
constexpr size_t kMaxInputBytes = 16384;
constexpr size_t kMaxSuggestions = 12;

class ComposerSession : public content::WebContentsUserData<ComposerSession> {
 public:
  ~ComposerSession() override;

  base::WeakPtr<BrowserWindowInterface> browser;
  base::RepeatingCallback<void(bool)> ready;
  base::RepeatingCallback<void(uint32_t)> height;
  base::RepeatingClosure show_page_info;
  base::RepeatingCallback<bool(mojom::ComposerFocusReason)> focus;
  uint64_t generation = 0;

 private:
  friend class content::WebContentsUserData<ComposerSession>;
  ComposerSession(content::WebContents* contents,
                  BrowserWindowInterface& window,
                  base::RepeatingCallback<void(bool)> ready_callback,
                  base::RepeatingCallback<void(uint32_t)> height_callback,
                  base::RepeatingClosure page_info_callback);
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

ComposerSession::ComposerSession(
    content::WebContents* contents,
    BrowserWindowInterface& window,
    base::RepeatingCallback<void(bool)> ready_callback,
    base::RepeatingCallback<void(uint32_t)> height_callback,
    base::RepeatingClosure page_info_callback)
    : content::WebContentsUserData<ComposerSession>(*contents),
      browser(window.GetWeakPtr()),
      ready(std::move(ready_callback)),
      height(std::move(height_callback)),
      show_page_info(std::move(page_info_callback)) {}

ComposerSession::~ComposerSession() = default;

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
  if (!base::FeatureList::IsEnabled(chrome::features::kMagicanComposerBar) ||
      !frame.IsActive() || !frame.IsInPrimaryMainFrame() ||
      frame.IsErrorDocument() || frame.GetParentOrOuterDocument() ||
      frame.GetLastCommittedURL().GetWithoutRef() != GURL(kComposerUrl)) {
    return nullptr;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* session =
      contents ? ComposerSession::FromWebContents(contents) : nullptr;
  if (!session || !session->browser ||
      contents->GetPrimaryMainFrame() != &frame) {
    return nullptr;
  }
  auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  if (!profile || !profile->IsRegularProfile() || profile->IsOffTheRecord() ||
      profile != session->browser->GetProfile()) {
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

class ComposerDocument final
    : public content::DocumentService<mojom::ComposerHost>,
      public content::WebContentsObserver,
      public TabStripModelObserver,
      public AutocompleteController::Observer {
 public:
  ComposerDocument(content::RenderFrameHost& frame,
                   mojo::PendingReceiver<mojom::ComposerHost> receiver,
                   base::SelfDeletingPassKey key);

 private:
  ~ComposerDocument() override;

  ComposerSession* CurrentSession();
  content::WebContents* ActiveTab();
  mojom::ComposerTabStatePtr ReadState();
  void WatchActiveTab();
  void PublishState();
  void InvalidateContext();
  bool SendFocus(mojom::ComposerFocusReason reason);
  void DisconnectClient();
  void SelectionFor(content::RenderFrameHost* frame, std::u16string_view text);
  bool HasUserAction();
  void OpenMatch(const AutocompleteMatch& match, bool switch_tabs);

  void Probe(ProbeCallback reply) override;
  void SetClient(mojo::PendingRemote<mojom::ComposerClient> client) override;
  void GetState(GetStateCallback reply) override;
  void Navigate(const std::string& text) override;
  void Back() override;
  void Forward() override;
  void Reload() override;
  void Stop() override;
  void Suggest(const std::string& text, SuggestCallback reply) override;
  void ActivateSuggestion(const std::string& url) override;
  void SetDockAtTop(bool at_top) override;
  void FocusPage() override;
  void ShowPageInfo() override;
  void ReportHeight(uint32_t css_pixels) override;

  void FinishSuggestions();
  void OnResultChanged(AutocompleteController* controller,
                       bool default_match_changed) override;
  void OnAutocompleteStopTimerTriggered(
      const AutocompleteInput& input) override;
  void OnTabStripModelChanged(
      TabStripModel* model,
      const TabStripModelChange& change,
      const TabStripSelectionChange& selection) override;
  void OnTabStripModelDestroyed(TabStripModel* model) override;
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
  void OnNoAiChanged(base::WeakPtr<content::WebContents> contents);

  uint64_t generation_ = 0;
  base::UnguessableToken context_token_ = base::UnguessableToken::Create();
  mojo::Remote<mojom::ComposerClient> client_;
  raw_ptr<TabStripModel> tabs_ = nullptr;
  base::CallbackListSubscription no_ai_subscription_;
  PrefChangeRegistrar dock_pref_;
  std::unique_ptr<AutocompleteController> autocomplete_;
  base::ScopedObservation<AutocompleteController,
                          AutocompleteController::Observer>
      suggestions_{this};
  SuggestCallback suggestion_reply_;
  base::WeakPtrFactory<ComposerDocument> weak_factory_{this};
};

ComposerDocument::ComposerDocument(
    content::RenderFrameHost& frame,
    mojo::PendingReceiver<mojom::ComposerHost> receiver,
    base::SelfDeletingPassKey key)
    : DocumentService(frame, std::move(receiver), key) {}

ComposerDocument::~ComposerDocument() {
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
  auto* tabs = session ? session->browser->GetTabStripModel() : nullptr;
  return tabs ? tabs->GetActiveWebContents() : nullptr;
}

void ComposerDocument::Probe(ProbeCallback reply) {
  std::move(reply).Run(AdmittedSession(render_frame_host()) != nullptr);
}

void ComposerDocument::SetClient(
    mojo::PendingRemote<mojom::ComposerClient> client) {
  auto* session = AdmittedSession(render_frame_host());
  if (!session || !client.is_valid() || client_.is_bound()) {
    return;
  }
  client_.Bind(std::move(client));
  generation_ = ++session->generation;
  client_.set_disconnect_handler(base::BindOnce(
      &ComposerDocument::DisconnectClient, weak_factory_.GetWeakPtr()));
  session->focus = base::BindRepeating(
      [](base::WeakPtr<ComposerDocument> document,
         mojom::ComposerFocusReason reason) {
        return document && document->SendFocus(reason);
      },
      weak_factory_.GetWeakPtr());
  tabs_ = session->browser->GetTabStripModel();
  if (tabs_) {
    tabs_->AddObserver(this);
  }
  no_ai_subscription_ = ObserveNoAiTabChanges(base::BindRepeating(
      &ComposerDocument::OnNoAiChanged, weak_factory_.GetWeakPtr()));
  dock_pref_.Init(session->browser->GetProfile()->GetPrefs());
  dock_pref_.Add(prefs::kMagicanComposerAtTop,
                 base::BindRepeating(&ComposerDocument::PublishState,
                                     weak_factory_.GetWeakPtr()));
  WatchActiveTab();
  session->ready.Run(true);
}

void ComposerDocument::DisconnectClient() {
  auto* contents =
      content::WebContents::FromRenderFrameHost(&render_frame_host());
  auto* session =
      contents ? ComposerSession::FromWebContents(contents) : nullptr;
  const bool active =
      client_.is_bound() && session && generation_ == session->generation;
  client_.reset();
  if (tabs_) {
    std::exchange(tabs_, nullptr)->RemoveObserver(this);
  }
  Observe(nullptr);
  no_ai_subscription_ = {};
  dock_pref_.Reset();
  if (suggestion_reply_) {
    std::move(suggestion_reply_).Run({});
  }
  suggestions_.Reset();
  autocomplete_.reset();
  if (active) {
    session->focus.Reset();
    session->ready.Run(false);
  }
}

bool ComposerDocument::SendFocus(mojom::ComposerFocusReason reason) {
  if (!CurrentSession()) {
    return false;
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

mojom::ComposerTabStatePtr ComposerDocument::ReadState() {
  auto* tab = ActiveTab();
  if (!tab) {
    return nullptr;
  }
  GURL displayed = chrome::PublicMagicanAppUrl(tab->GetVisibleURL());
  if (displayed.has_username() || displayed.has_password()) {
    GURL::Replacements replacements;
    replacements.ClearUsername();
    replacements.ClearPassword();
    displayed = displayed.ReplaceComponents(replacements);
  }
  return mojom::ComposerTabState::New(
      displayed.possibly_invalid_spec(), base::UTF16ToUTF8(tab->GetTitle()),
      SecurityFor(*tab), chrome::CanGoBack(tab),
      tab->GetController().CanGoForward(), tab->IsLoading(),
      CurrentSession()->browser->GetProfile()->GetPrefs()->GetBoolean(
          prefs::kMagicanComposerAtTop),
      web_contents() == tab && CanSharePageContext(*tab)
          ? std::optional<std::string>(context_token_.ToString())
          : std::nullopt);
}

void ComposerDocument::GetState(GetStateCallback reply) {
  std::move(reply).Run(ReadState());
}

void ComposerDocument::PublishState() {
  if (CurrentSession()) {
    client_->OnTabState(ReadState());
  }
}

void ComposerDocument::WatchActiveTab() {
  auto* tab = ActiveTab();
  if (web_contents() != tab) {
    Observe(tab);
    InvalidateContext();
  }
  PublishState();
}

void ComposerDocument::InvalidateContext() {
  context_token_ = base::UnguessableToken::Create();
  if (client_.is_bound()) {
    client_->OnSelection(std::nullopt);
  }
}

bool ComposerDocument::HasUserAction() {
  auto* session = CurrentSession();
  return session && session->browser->IsActive() &&
         render_frame_host().HasTransientUserActivation();
}

void ComposerDocument::Navigate(const std::string& text) {
  auto* session = CurrentSession();
  if (!session || !HasUserAction() || text.empty() ||
      text.size() > kMaxInputBytes || !ActiveTab()) {
    return;
  }
  auto* profile = session->browser->GetProfile();
  auto* classifier = AutocompleteClassifierFactory::GetForProfile(profile);
  if (!classifier) {
    return;
  }
  AutocompleteMatch match;
  const GURL explicit_url(text);
  if (explicit_url.SchemeIs(chrome::kMagicanScheme) &&
      !chrome::MagicanAppPathForAlias(explicit_url).empty()) {
    match.destination_url = explicit_url;
    OpenMatch(match, /*switch_tabs=*/false);
    return;
  }
  classifier->Classify(base::UTF8ToUTF16(text), /*in_keyword_mode=*/false,
                       /*allow_exact_keyword_match=*/true,
                       metrics::OmniboxEventProto::OTHER, &match, nullptr);
  OpenMatch(match, /*switch_tabs=*/false);
}

void ComposerDocument::OpenMatch(const AutocompleteMatch& match,
                                 bool switch_tabs) {
  auto* session = CurrentSession();
  if (!session) {
    return;
  }
  const GURL url = chrome::PublicMagicanAppUrl(match.destination_url);
  if (!CanNavigate(url)) {
    return;
  }
  NavigateParams params(session->browser.get(), url, match.transition);
  params.user_gesture = true;
  if (switch_tabs) {
    params.disposition = WindowOpenDisposition::kSwitchToTab;
  } else if (chrome::IsPlainMagicanFeedTabUrl(url)) {
    params.disposition = WindowOpenDisposition::kSingletonTab;
  } else {
    params.disposition = WindowOpenDisposition::kCurrentTab;
  }
  for (const auto& [name, value] : match.extra_headers) {
    base::StrAppend(&params.extra_headers, {name, ": ", value, "\r\n"});
  }
  ::Navigate(&params);
}

void ComposerDocument::Back() {
  if (auto* tab = ActiveTab(); tab && HasUserAction()) {
    chrome::GoBack(tab);
  }
}

void ComposerDocument::Forward() {
  if (auto* tab = ActiveTab();
      tab && HasUserAction() && tab->GetController().CanGoForward()) {
    tab->GetController().GoForward();
  }
}

void ComposerDocument::Reload() {
  if (auto* tab = ActiveTab(); tab && HasUserAction()) {
    tab->GetController().Reload(content::ReloadType::NORMAL,
                                /*check_for_repost=*/true);
  }
}

void ComposerDocument::Stop() {
  if (auto* tab = ActiveTab(); tab && HasUserAction()) {
    tab->Stop();
  }
}

void ComposerDocument::ActivateSuggestion(const std::string& url) {
  if (!HasUserAction() || !autocomplete_ || !ActiveTab() ||
      url.size() > kMaxInputBytes) {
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
  if (auto* session = CurrentSession(); session && HasUserAction()) {
    session->browser->GetProfile()->GetPrefs()->SetBoolean(
        prefs::kMagicanComposerAtTop, at_top);
  }
}

void ComposerDocument::FocusPage() {
  auto* session = CurrentSession();
  if (auto* tab = ActiveTab(); tab && session && session->browser->IsActive()) {
    tab->Focus();
  }
}

void ComposerDocument::ShowPageInfo() {
  if (auto* session = CurrentSession(); session && HasUserAction()) {
    session->show_page_info.Run();
  }
}

void ComposerDocument::ReportHeight(uint32_t css_pixels) {
  if (auto* session = CurrentSession()) {
    session->height.Run(css_pixels);
  }
}

void ComposerDocument::Suggest(const std::string& text, SuggestCallback reply) {
  auto* session = CurrentSession();
  if (!session || text.empty() || text.size() > kMaxInputBytes ||
      !session->browser->IsActive()) {
    std::move(reply).Run({});
    return;
  }
  if (suggestion_reply_) {
    std::move(suggestion_reply_).Run({});
  }
  auto* profile = session->browser->GetProfile();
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
  suggestion_reply_ = std::move(reply);
  auto input = AutocompleteInput(base::UTF8ToUTF16(text),
                                 metrics::OmniboxEventProto::OTHER,
                                 ChromeAutocompleteSchemeClassifier(profile));
  input.set_allow_exact_keyword_match(true);
  autocomplete_->Start(input);
  if (autocomplete_->done()) {
    FinishSuggestions();
  }
}

void ComposerDocument::FinishSuggestions() {
  if (!suggestion_reply_) {
    return;
  }
  std::vector<mojom::ComposerSuggestionPtr> matches;
  if (CurrentSession()) {
    for (const auto& match : autocomplete_->result()) {
      const GURL url = chrome::PublicMagicanAppUrl(match.destination_url);
      if (!CanNavigate(url)) {
        continue;
      }
      matches.push_back(mojom::ComposerSuggestion::New(
          AutocompleteMatchTypeToString(match.type),
          base::UTF16ToUTF8(match.contents), url.spec(),
          base::UTF16ToUTF8(match.description),
          base::UTF16ToUTF8(match.fill_into_edit),
          base::UTF16ToUTF8(match.inline_autocompletion)));
      if (matches.size() == kMaxSuggestions) {
        break;
      }
    }
  }
  std::move(suggestion_reply_).Run(std::move(matches));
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
    client_->OnTabState(nullptr);
  }
}

void ComposerDocument::DidStartNavigation(
    content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame()) {
    InvalidateContext();
    PublishState();
  }
}

void ComposerDocument::DidFinishNavigation(
    content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame()) {
    if (navigation->HasCommitted()) {
      InvalidateContext();
    }
    PublishState();
  }
}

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

void ComposerDocument::OnFocusChangedInPage(
    const content::FocusedNodeDetails& details) {
  auto* tab = ActiveTab();
  if (tab && tab->IsFocusedElementEditable()) {
    client_->OnSelection(std::nullopt);
  }
}

void ComposerDocument::SelectionFor(content::RenderFrameHost* frame,
                                    std::u16string_view text) {
  if (!CurrentSession()) {
    return;
  }
  auto* tab = ActiveTab();
  std::optional<std::string> result;
  if (tab && frame && frame == tab->GetPrimaryMainFrame() && !text.empty() &&
      CanSharePageContext(*tab) &&
      !tab->IsFocusedElementEditable() &&
      !frame->IsFocusedElementPasswordLike()) {
    // TruncateUTF8ToByteSize returns a view into its argument; copy it out
    // before the converted temporary is destroyed.
    std::string capped(base::TruncateUTF8ToByteSize(
        base::UTF16ToUTF8(text.substr(0, kMaxSelectionBytes)),
        kMaxSelectionBytes));
    if (!capped.empty()) {
      result = std::move(capped);
    }
  }
  client_->OnSelection(result);
}

void ComposerDocument::OnNoAiChanged(
    base::WeakPtr<content::WebContents> contents) {
  if (CurrentSession() && contents && contents.get() == ActiveTab()) {
    InvalidateContext();
    PublishState();
  }
}

}  // namespace

void RegisterComposerContents(content::WebContents& contents,
                              BrowserWindowInterface& browser,
                              base::RepeatingCallback<void(bool)> ready,
                              base::RepeatingCallback<void(uint32_t)> height,
                              base::RepeatingClosure show_page_info) {
  ComposerSession::CreateForWebContents(&contents, browser, std::move(ready),
                                        std::move(height),
                                        std::move(show_page_info));
}

void MaybeAddComposerNavigationThrottle(
    content::NavigationThrottleRegistry& registry) {
  if (ComposerSession::FromWebContents(
          registry.GetNavigationHandle().GetWebContents())) {
    registry.AddThrottle(
        std::make_unique<ComposerNavigationThrottle>(registry));
  }
}

bool RequestComposerFocus(content::WebContents& contents,
                          mojom::ComposerFocusReason reason) {
  auto* session = ComposerSession::FromWebContents(&contents);
  return session && session->focus && session->focus.Run(reason);
}

void BindComposer(content::RenderFrameHost* frame,
                  mojo::PendingReceiver<mojom::ComposerHost> receiver) {
  if (frame && AdmittedSession(*frame)) {
    base::MakeSelfDeleting<ComposerDocument>(*frame, std::move(receiver));
  }
}

}  // namespace magican::composer
