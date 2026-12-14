// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_SIDE_PANEL_COORDINATOR_H_
#define CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_SIDE_PANEL_COORDINATOR_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/magican/bind_ticket/bind_ticket_store.h"
#include "chrome/browser/ui/side_panel/side_panel_entry_observer.h"
#include "chrome/browser/ui/tabs/tab_change_type.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/base/unowned_user_data/scoped_unowned_user_data.h"
#include "ui/base/window_open_disposition.h"
#include "ui/views/view_tracker.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "base/memory/ref_counted.h"
#include "base/timer/timer.h"
#include "chrome/common/magican_thread_binding.mojom-forward.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"

namespace magican {
class ThreadBindingCapture;
namespace menus {
class ThreadAskHandler;
}
}
#endif

class BrowserWindowInterface;
class Profile;
class SidePanelEntry;
class SidePanelEntryScope;
class TabStripModel;
struct TabStripSelectionChange;

namespace blink {
class WebInputEvent;
}  // namespace blink

namespace blink::mojom {
class WindowFeatures;
}  // namespace blink::mojom

namespace content {
class NavigationHandle;
class NavigationThrottleRegistry;
class RenderFrameHost;
struct OpenURLParams;
class WebContents;
}  // namespace content

namespace views {
class View;
}  // namespace views

// Registers and manages the Magican SidePanelEntry when
// --magican-native-automation is enabled. Hosts the UI-origin /side-panel page
// inside an unprivileged views::WebView confined to the UI origin, and syncs
// the active eligible tab id into the URL fragment (#tab=<int> or #tab=).
class MagicanSidePanelCoordinator : public TabStripModelObserver,
                                    public SidePanelEntryObserver,
                                    public content::WebContentsObserver {
 public:
  explicit MagicanSidePanelCoordinator(BrowserWindowInterface* browser);
  MagicanSidePanelCoordinator(const MagicanSidePanelCoordinator&) = delete;
  MagicanSidePanelCoordinator& operator=(const MagicanSidePanelCoordinator&) =
      delete;
  ~MagicanSidePanelCoordinator() override;

  DECLARE_USER_DATA(MagicanSidePanelCoordinator);
  static MagicanSidePanelCoordinator* From(BrowserWindowInterface* browser);

  static bool IsSupported(Profile* profile);

  // Attaches the panel throttle to main-frame navigations and to child
  // navigations while the panel is showing the Everyday Magic Ear.
  static void MaybeAddNavigationThrottle(
      content::NavigationThrottleRegistry& registry);

  // Resolves one raw override string. Official builds ignore it. Other
  // builds keep a valid HTTP(S) loopback origin (127.0.0.1 or localhost,
  // no userinfo, path, query, or ref). The fallback is the packaged
  // chrome-untrusted://magican-app origin on Mac and Linux, and
  // http://127.0.0.1:3002 elsewhere.
  static GURL ResolveUiOrigin(std::string_view raw_origin);

  // The origin the panel actually loads. This is chrome::GetMagicanUiOrigin():
  // `--magican-ui-dev-url` wins, then the `--magican-ui-origin` alias.
  // Official builds ignore both switches.
  static GURL GetUiOrigin();
  // The Composer floor owns chat wherever the bar reaches: the packaged app
  // and the development origin.
  static bool UsesFloorChat();

  // On a floor host no Magican surface opens in the right panel, so the entry
  // is not registered and a restored session never allocates panel width.
  // Bar-off and non-floor hosts keep the tools entry.
  static constexpr bool ShouldRegisterPanelEntry(bool floor_chat) {
    return !floor_chat;
  }

  // The retired host column drops only when floor chat is on and the visible
  // entry is the Magican host. Bookmarks and the other tools keep a column.
  static constexpr bool RetiredHostDropsColumn(bool floor_chat,
                                               bool magican_host_showing) {
    return floor_chat && magican_host_showing;
  }

  // True iff `url` stays on `ui_origin` without userinfo. An HTTP(S) origin
  // accepts only HTTP(S). The packaged chrome-untrusted://magican-app origin
  // accepts only that packaged origin.
  static bool IsAllowedNavigationUrl(const GURL& ui_origin, const GURL& url);

  // True iff `IsAllowedNavigationUrl(ui_origin, url)` holds, or
  // `allow_offline_ui` is true and `url` is chrome://magican-offline/.
  // The packaged floor owns Thread and excludes it from the side panel.
  static bool IsAllowedPanelNavigationUrl(const GURL& ui_origin,
                                          const GURL& url,
                                          bool allow_offline_ui);

  // The exact tab destination for a refused packaged chat navigation, or an
  // invalid URL when no handoff applies: `ui_origin` is not the packaged
  // origin, the floor owns chat there, `refused` is not a verified packaged
  // URL on `ui_origin`, or it is not a refused chat route. The chat family
  // (/chat, /t/<name>/chat) keeps its address, query and fragment; retired
  // thread addresses forward to /chat with the query and fragment preserved,
  // the same rewrite the app applies (RetiredPackagedThreadDestination,
  // magican_url.cc). AllowNavigation and HandleOpenURLFromTab hand a valid
  // result to a normal tab instead of canceling with no destination.
  static GURL PackagedChatTabDestination(const GURL& ui_origin,
                                         const GURL& refused);

  enum class RetiredPanelSurface {
    kNone,
    kLoom,
    kEar,
    kRuns,
    kFullPage,
  };

  // On any floor host (packaged or development), classifies the Loom, Ear,
  // Runs/Ambient and other full-page surfaces whose home is outside the right
  // panel. Non-floor hosts return kNone.
  static RetiredPanelSurface RetiredPanelSurfaceForUrl(const GURL& ui_origin,
                                                       const GURL& url);

  // On a floor host, Ear, Runs and other full-page surfaces live outside the
  // right panel (in a notifier or a tab), including after a session restore.
  // A pending Ask or Thread action keeps the panel open.
  static bool ShouldSteerRetiredPanelSurface(RetiredPanelSurface surface,
                                             bool has_pending_action);

  // A posted steering task acts only when the panel still shows the exact
  // committed document, navigation entry and URL that scheduled it.
  static bool IsCurrentPanelCommit(bool same_document,
                                   bool same_entry,
                                   bool same_url);

  // Full-page Ear fallback when the floating Ear notifier is not showing:
  // native Magican Settings on Mac, the frameless Everyday Magic page on Linux.
  static GURL EarSettingsUrlForOrigin(const GURL& ui_origin);

  // A bind request names the tab and the document generation the page
  // displayed, and a non-secret correlation nonce the reply echoes:
  // "bind=<tab>&gen=<generation>&nonce=<nonce>" (contract v1 §4.6,
  // amendment 7; A's request, 2 Dec 02:20).
  struct BindTicketRequest {
    int tab_id = 0;
    uint64_t generation = 0;
    std::string nonce;
  };
  // The request in `committed` when it is the panel page on the UI origin
  // with a well-formed "bind=<positive int>&gen=<int>&nonce=<8-64 of
  // [0-9A-Za-z_-]>" ref, in that order and nothing else; nullopt otherwise.
  static std::optional<BindTicketRequest> ParseBindTicketRequest(
      const GURL& ui_origin,
      const GURL& committed);

  // `tab_fragment` with "&gen=<generation>" appended when it names a tab
  // ("tab=<int>"); "tab=" unchanged. The generation changes whenever the
  // window's active tab or that tab's document changes, so a request can
  // only name the document the page displayed at the click
  // (swap-X3-C2-bindticket-r1 re-check, Critical).
  static std::string WithDocumentGeneration(std::string_view tab_fragment,
                                            uint64_t generation);

  // The message the panel page receives for its bind request (contract v1
  // §4.6, amendment 7): {"type":"magican.bindTicket","tabId":<int>,
  // "ticket":"<32 hex>","nonce":"<request's nonce>"}, or "tabId":0,
  // "ticket":null when no ticket was issued. "nonce" is present whenever
  // the request carried a valid one. Delivered only by postMessage to the
  // panel's own document, never in a URL (swap-X3-C2-bindticket-r1,
  // Critical 2).
  static std::string BindTicketMessage(int tab_id,
                                       std::string_view ticket,
                                       std::string_view nonce);

  // The URL to load so the panel's committed `/side-panel` page carries
  // `#<fragment>`, or nullopt when nothing should be pushed: the committed
  // page is not the panel page on the UI origin, or the ref the page will
  // end up with already equals `fragment`. That ref is `pending_ref`, the
  // coordinator's own push still in flight (it lands after what is
  // committed now), or else the committed ref. So a hash the page lost (a
  // login round trip) is restored, a stale in-flight push is overtaken at
  // once, and an identical push is never restarted while one is loading
  // (contract v1 §4.6, amendment 6; swap-X3-p1panel-fixes I2).
  static std::optional<GURL> FragmentPushTarget(
      const GURL& ui_origin,
      const GURL& committed,
      std::optional<std::string_view> pending_ref,
      std::string_view fragment);

  // Computes the fragment ref without leading '#' ("tab=<int>" or "tab=").
  // Ineligible tabs (non-HTTP(S), incognito, UI origin, or other Magician
  // loopback URLs) produce "tab=".
  static std::string FormatTabFragment(const GURL& ui_origin,
                                       const GURL& committed_url,
                                       const GURL& visible_url,
                                       bool is_off_the_record,
                                       int tab_id);

  // Navigation confinement hooks invoked by MagicanSidePanelWebView and the
  // navigation throttle.
  bool AllowNavigation(content::NavigationHandle& handle, bool is_start);
  content::WebContents* HandleOpenURLFromTab(
      content::WebContents* source,
      const content::OpenURLParams& params);
  content::WebContents* HandleAddNewContents(
      std::unique_ptr<content::WebContents> new_contents,
      const GURL& target_url,
      bool user_gesture);
  void HandleIsolatedPopup(const GURL& target_url);
  void HandleCloseContents();

  // TabStripModelObserver:
  void OnTabStripModelChanged(TabStripModel* tab_strip_model,
                              const TabStripModelChange& change,
                              const TabStripSelectionChange& selection) override;
  void OnTabChangedAt(tabs::TabInterface* tab,
                      TabChangeType change_type) override;

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  static void BindThreadBinding(
      content::RenderFrameHost* frame,
      mojo::PendingReceiver<chrome::mojom::MagicanThreadBinding> receiver);

  // Read by the document service, with the same gate at bind and delivery.
  chrome::mojom::ThreadBindingUpdatePtr ReadThreadBinding(
      content::RenderFrameHost& frame, bool notify) const;

  void BeginOmniboxThreadAction(content::WebContents* source,
                                chrome::mojom::ThreadActionKind kind);
  void CancelOmniboxThreadEdit();
  bool SubmitOmniboxThreadAction(std::string prompt);

  // Called only by the registered Composer document service after its
  // browser-issued floor offer has been acknowledged.
  chrome::mojom::ThreadActionPtr ClaimFloorAsk(
      content::RenderFrameHost& frame,
      uint64_t capture_request);
  // Native action on the original window's transient Retry toast.
  void RetryCapturedAsk(const std::string& request);
  void ReportFloorAskPurpose(content::RenderFrameHost& frame,
                             const std::string& generation,
                             const std::string& purpose_id,
                             const std::string& principal,
                             const std::string& workspace,
                             bool live);
  chrome::mojom::ThreadBindingSnapshotPtr ReadFloorAsk(
      content::RenderFrameHost& frame,
      const std::string& generation);

  void OnEntryShown(SidePanelEntry* entry) override;
  void OnEntryWillHide(SidePanelEntry* entry,
                       SidePanelEntryHideReason reason) override;
  void OnEntryHideCancelled(SidePanelEntry* entry) override;
  void DidStartNavigation(content::NavigationHandle* navigation) override;
#endif

  // content::WebContentsObserver:
  void DidFinishNavigation(
      content::NavigationHandle* navigation_handle) override;
  void DidGetUserInteraction(const blink::WebInputEvent& event) override;
  void RenderFrameCreated(content::RenderFrameHost* render_frame_host) override;
  void RenderFrameDeleted(content::RenderFrameHost* render_frame_host) override;
  void WebContentsDestroyed() override;

  // Focus the shared Loom destination list. When this window's Left Loom can
  // show, expands that rail and does not load /loom here. Otherwise shows this
  // panel on /loom, including when the old toolbar fallback calls it. Returns
  // false when no target can handle it or an existing non-Loom panel owns state.
  bool FocusLoom();
  // Close only a visible packaged /loom fallback and restore its prior focus.
  bool CloseLoom();

  // The Left Loom's "Search conversation history" opens this panel on
  // /search. Posted from that document; never called inside its navigation.
  void ShowConversationSearch();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  bool ShowEverydayMagicEar();
#endif

  GURL CommittedPanelUrlForTesting() const;

 private:
  std::unique_ptr<views::View> CreateMagicanWebView(
      SidePanelEntryScope& scope);
  // MarkAsSidePanel CHECKs a primary frame node. The page node exists as
  // soon as the WebContents does; the frame node arrives in
  // RenderFrameCreated.
  void MaybeMarkSidePanel(content::WebContents* contents);

  GURL BuildSidePanelUrl(std::string_view fragment) const;
  GURL LoomUrl() const;
  GURL SearchUrl() const;
  void LoadLoom();
  bool HandleRetiredPanelSearch(content::WebContents* source,
                                const GURL& target,
                                bool user_gesture);
  void OpenSearchFromCurrentPanel(content::WeakDocumentPtr document);
  void LoadSearch();
  // A committed /loom, or a #focus-left-loom request, opens the Left Loom
  // when that rail is reserved. Posted, never called from inside
  // DidFinishNavigation.
  void SteerPanelLoomToLeftRail();
  // Closes a committed Ear, Runs/Ambient or other full-page document out of
  // the floor right panel and, for an explicit gesture, hands it to its
  // notifier or tab home.
  void SteerRetiredPanelSurface(content::WeakDocumentPtr document,
                                int entry_unique_id,
                                const GURL& committed_url,
                                bool user_initiated);
  std::string CurrentTabFragment() const;
  void UpdateTabFragment();
  void ClearPendingPush();
  // The active tab and its document when the user clicked in the panel
  // (swap-X3-C2-bindticket-r1, Critical 1): a ticket is issued only for
  // this, and only if the tab still shows it when the request arrives.
  struct ClickSnapshot {
    base::TimeTicks time;
    int tab_id = 0;
    uint64_t generation = 0;
    magican::BindTicketDocument document;
  };
  // The generation of the active tab's current document (see
  // WithDocumentGeneration); bumps it when that changed.
  uint64_t DocumentGeneration(int tab_id, int64_t navigation_id) const;
  // True when the panel's document has any subframe.
  bool PanelHasSubframe() const;
  // The eligible active tab now, with its profile in `profile`; nullopt if
  // none or not eligible.
  std::optional<ClickSnapshot> SnapshotActiveTab(Profile** profile) const;
  // Answers the panel page's #bind request in `navigation_handle`.
  void HandleBindTicketRequest(content::NavigationHandle* navigation_handle);
  void OpenInBrowserTab(const GURL& url, bool user_gesture);
  // The packaged-chat handoff seam: same tab shape as OpenInBrowserTab, but
  // the destination is the verified packaged Chat page URL, which is never
  // HTTP(S). OpenInBrowserTab's HTTP(S)-only contract stays unchanged.
  void OpenChatTab(const GURL& url, bool user_gesture);
  void DetachObservedWebContents();

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  struct PendingThreadAction;
  struct DeliveredThreadAction;
  using RetainedThreadCapture =
      base::RefCountedData<std::unique_ptr<magican::ThreadBindingCapture>>;
  void RememberDeliveredThreadAction(
      content::RenderFrameHost& panel_frame,
      uint64_t generation,
      chrome::mojom::ThreadActionKind kind,
      scoped_refptr<RetainedThreadCapture> capture,
      bool floor = false);
  chrome::mojom::ThreadActionPtr ClaimAskPurpose(
      content::RenderFrameHost& panel_frame,
      bool floor = false);
  void OfferPendingCapturedAsk(uint64_t capture_request);
  void ShowCapturedAskFallback(uint64_t capture_request, bool accepted);
  void ExpireCapturedAskRetry(uint64_t capture_request);
  void ClearPendingCapturedAsk();
  bool MatchesFloorAskSource() const;
  void ApplyThreadPurpose(content::RenderFrameHost& frame,
                          const std::string& generation,
                          const std::string& purpose_id,
                          const std::string& principal,
                          const std::string& workspace,
                          bool live);
  void RemoveDeliveredThreadAction(uint64_t generation);
  bool MaybeOpenThreadFromAsk(content::WebContents& source,
                              content::RenderFrameHost* selection_frame,
                              bool require_selection,
                              const std::string& draft_prompt,
                              bool report_refusal);
  void AcceptThreadCapture(
      uint64_t action,
      std::unique_ptr<magican::ThreadBindingCapture> capture);
  void NotifyThreadBindingChanged();
  void ClearThreadBindings();
#endif

  const raw_ptr<BrowserWindowInterface> browser_;
  // The coordinator's fragment push still in flight: its navigation id and
  // ref. Cleared when that navigation finishes (committed or not), when the
  // panel's WebContents is detached or goes away.
  std::optional<int64_t> pending_push_id_;
  std::string pending_push_ref_;
  // The armed approval: the active tab and document at the user's input in
  // the panel. A later input on the same document refreshes its time; one
  // that sees another tab or document cancels it and arms nothing (C1, 2 Dec
  // 01:50). Taken by the next bind request.
  std::optional<ClickSnapshot> click_;
  // DocumentGeneration's state: the last (tab, document) seen and its count.
  mutable int generation_tab_ = 0;
  mutable int64_t generation_navigation_ = 0;
  mutable uint64_t generation_ = 0;
  ui::ScopedUnownedUserData<MagicanSidePanelCoordinator>
      scoped_unowned_user_data_;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  base::ScopedObservation<SidePanelEntry, SidePanelEntryObserver>
      entry_observation_{this};
  std::unique_ptr<magican::menus::ThreadAskHandler> thread_ask_handler_;
  std::unique_ptr<PendingThreadAction> omnibox_thread_draft_;
  std::unique_ptr<PendingThreadAction> pending_thread_action_;
  std::map<uint64_t, std::unique_ptr<DeliveredThreadAction>>
      delivered_thread_actions_;
  // The one-shot Ask belongs to its captured document, independently of the
  // binding currently shown for that tab.
  scoped_refptr<RetainedThreadCapture> pending_ask_capture_;
  std::string pending_ask_draft_prompt_;
  std::optional<uint64_t> pending_ask_request_;
  std::optional<uint64_t> offered_floor_ask_;
  base::RepeatingCallback<bool()> pending_ask_authority_;
  base::OneShotTimer retry_ask_timer_;
  bool retried_ask_ = false;
  uint64_t thread_action_ = 0;
  uint64_t thread_capture_request_ = 0;
  uint64_t thread_revision_ = 0;
#endif
  bool side_panel_marked_ = false;
  // Set by FocusLoom until the panel document is /loom. CreateMagicanWebView
  // reads it when the panel is not up yet.
  bool focus_loom_ = false;
  views::ViewTracker loom_fallback_focus_;
  // Set by ShowConversationSearch until the panel document is /search.
  bool focus_search_ = false;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  void PublishPackagedPanelState();
  base::CallbackListSubscription ear_status_subscription_;
  bool explicit_ear_open_ = false;
#endif
  base::WeakPtrFactory<MagicanSidePanelCoordinator> weak_factory_{this};
};

#endif  // CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_SIDE_PANEL_COORDINATOR_H_
