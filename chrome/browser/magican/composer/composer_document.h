// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMPOSER_COMPOSER_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_COMPOSER_COMPOSER_DOCUMENT_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "build/build_config.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/common/magican/composer.mojom-forward.h"
#include "components/saved_tab_groups/public/saved_tab_group.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"

class BrowserWindowInterface;
class Profile;

namespace content {
struct ContextMenuParams;
class NavigationThrottleRegistry;
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace magican::startup {
class WorkspaceWindowSession;
}  // namespace magican::startup

namespace magican::composer {

inline constexpr char kComposerUrl[] =
    "chrome-untrusted://magican-app/composer";

// Implemented by the native Views hosts. Controls are scoped to one active
// page and one admitted Composer document.
class GoChrome {
 public:
  using Publish = base::RepeatingCallback<void(mojom::ComposerGoChromePtr)>;
  virtual ~GoChrome() = default;
  virtual void SetTarget(BrowserWindowInterface* browser,
                         content::WebContents* tab,
                         bool new_document,
                         Publish publish) = 0;
  virtual void SetAnchors(
      const std::string& presentation,
      const std::vector<mojom::ComposerGoAnchorPtr>& anchors) = 0;
  virtual void ShowEditMenu(
      const content::ContextMenuParams& params,
      base::RepeatingCallback<bool()> is_current,
      base::RepeatingCallback<void(std::u16string)> paste_and_go) = 0;
  virtual bool IsMenuShowing() const = 0;
  virtual void DragSite(const std::string& presentation) = 0;
  virtual void Activate(const std::string& presentation,
                        uint32_t id,
                        mojom::ComposerGoTrigger trigger) = 0;
};

void SetGoChrome(content::WebContents& contents,
                 std::unique_ptr<GoChrome> chrome);
bool HandleGoContextMenu(content::RenderFrameHost& frame,
                         const content::ContextMenuParams& params);
bool IsComposerMenuShowing(content::WebContents& contents);
#if BUILDFLAG(IS_MAC)
bool IsComposerRegionPreviewPending(content::WebContents& contents);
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
    base::RepeatingClosure show_page_info);
// The browser-owned quick box can run with no regular tab target. It still
// uses its regular profile for typed navigation and the existing engine UI.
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
    base::RepeatingCallback<void(content::WebContents&)> show_page_info);
// A visible panel follows the front browser in its own profile.
void SetPanelComposerVisible(content::WebContents& contents, bool visible);
// Publishes a cue to the current authenticated floor, never to the Mac panel.
void SetFloorRunsAttention(
    content::WebContents& contents,
    bool active,
    const startup::WorkspaceWindowSession* workspace_session);
void PublishPanelRoom(content::WebContents& contents,
                      mojom::ComposerPanelRoomPtr room);
using ToolbarModeCallback = base::RepeatingCallback<
    void(mojom::ComposerMode, mojom::ComposerMotion, bool)>;
void SetComposerToolbarCallbacks(
    content::WebContents& contents,
    ToolbarModeCallback mode,
    base::RepeatingCallback<void(mojom::ComposerDockRegionPtr)> address_anchor);
void SetComposerDisplayedRunPublisher(
    content::WebContents& contents,
    base::RepeatingCallback<void(const std::string&)> publish);
bool RequestComposerGlance(content::WebContents& contents, uint32_t idea);
bool RequestComposerFocus(content::WebContents& contents,
                          mojom::ComposerFocusReason reason);
#if BUILDFLAG(IS_MAC)
// A physical shortcut may hold the current interactive Composer's existing
// Live call. The returned completion can release only that same document.
base::OnceCallback<void(bool)> BeginComposerLivePtt(
    Profile& profile,
    content::WebContents* interactive_panel);
void CancelComposerLivePtt(content::WebContents& contents);
#endif
// Only the companion rail owned by the browser registers this host.
void RegisterLoomConversationHost(content::WebContents& contents,
                                  BrowserWindowInterface& browser,
                                  base::RepeatingCallback<bool()> is_drawn);
bool IsLoomConversationHost(content::RenderFrameHost& source);
void RegisterPanelSearchConversationHost(
    content::WebContents& contents,
    BrowserWindowInterface& browser,
    base::RepeatingCallback<bool()> is_drawn);
bool IsPanelSearchConversationHost(content::RenderFrameHost& source);
// The exact window that created this Loom or Search host. A normal tab with
// the same address cannot claim the native registration.
BrowserWindowInterface* HostedConversationWindow(
    content::RenderFrameHost& source);
BrowserWindowInterface* HostedComposerWindow(content::RenderFrameHost& source);
bool IsProfileComposerPanel(content::RenderFrameHost& source);
#if BUILDFLAG(IS_MAC)
// Capture the native Workspace at summon. A change requires a new document.
bool CapturePanelWorkspaceOwner(content::WebContents& contents);
BrowserWindowInterface* PanelWorkspaceOwner(content::RenderFrameHost& source);
bool PanelRequiresWorkspace(content::RenderFrameHost& source);
#endif
void SelectHostedConversation(content::RenderFrameHost& source,
                              const std::string& kind,
                              const std::string& id,
                              base::OnceCallback<void(bool)> reply);
// An admitted feed page asks its window's floor bar to open in `mode` (Go, Do
// or Teach). `reply` is true when the request was handed to the Composer.
void RequestComposerMode(content::RenderFrameHost& source,
                         mojom::ComposerMode mode,
                         base::OnceCallback<void(bool)> reply);
// Focus the matched window's floor bar from a current Feed or Loom click.
bool FocusComposerBarFromHost(content::RenderFrameHost& source);
// AU1.shell.F7 (focusBar): the same floor focus as FocusComposerBarFromHost,
// but admitted for the packaged chat family (/chat, /t/<name>/chat) as well
// as the feed paths. Only focus admission widens; the claim paths do not.
bool FocusComposerBarFromPage(content::RenderFrameHost& source);
void ReplyToFeedConversation(content::RenderFrameHost& source,
                             const std::string& session_id,
                             base::OnceCallback<void(bool)> reply);
// A native Ask must keep the same window credential from capture to claim.
base::RepeatingCallback<bool()> PinFloorAskAuthority(
    BrowserWindowInterface& window);
void OfferCapturedAsk(BrowserWindowInterface& window,
                      content::WebContents& source,
                      uint64_t capture_request,
                      const std::string& draft_prompt,
                      base::OnceCallback<void(bool)> reply);
// AU1.language.DL34: hand a typed omnibox Do or Teach prompt to this
// window's Composer floor as a reviewed draft. Never submits a run.
void OpenOmniboxFloorDraft(BrowserWindowInterface& window,
                           content::WebContents& source,
                           const std::string& text,
                           mojom::ComposerMode mode,
                           base::OnceCallback<void(bool)> reply);
// AU1.shell.SC15: one member of the exact group admitted with an Ask-across
// draft: the tab's session id and the navigation that committed the document
// it showed. The same pair the rail recorded at mint time and revalidated
// before staging, so the staged draft names its admitted context precisely.
struct AskAcrossDraftMember {
  int32_t session_id = 0;
  int64_t navigation_id = 0;
};

// One live member of an accepted Ask-across draft held for Send: an opaque
// document token bound to the tab's session/navigation pair and its clean
// committed HTTP(S) address (AU1.shell.SC15).
struct AskAcrossGroupMember {
  int32_t session_id = 0;
  int64_t navigation_id = 0;
  std::string document_token;
  std::string url;

  bool operator==(const AskAcrossGroupMember&) const = default;
};

// The accepted Ask-across lease held by the floor Composer until Send or a
// membership/document/window change invalidates it (AU1.shell.SC15).
struct AskAcrossGroupLease {
  base::UnguessableToken request_id;
  std::string group_token;
  std::string principal;
  std::string workspace;
  std::vector<AskAcrossGroupMember> members;
  base::WeakPtr<BrowserWindowInterface> browser;
  tab_groups::TabGroupPurposeKind kind = tab_groups::TabGroupPurposeKind::kLoose;
  std::string purpose_id;
};

// At most this many members ride with one Ask-across draft. The rail's
// ticket store applies the same cap at mint time; the floor entry refuses
// anything larger so an oversized list can never reach the pending starter.
inline constexpr size_t kMaxAskAcrossDraftMembers = 16;

// Stage the validated group's Ask in this window without submitting it.
void OpenAskAcrossFloorDraft(BrowserWindowInterface& window,
                             const std::string& text,
                             mojom::ComposerMode mode,
                             tab_groups::TabGroupPurposeKind kind,
                             const std::string& purpose_id,
                             std::vector<AskAcrossDraftMember> members,
                             base::OnceCallback<void(bool)> reply);
// Native capture strip only: offer the verified meeting thread to Quick Chat.
void OpenNativeMeetingQuickChat(BrowserWindowInterface& window,
                                content::RenderFrameHost& source,
                                const std::string& thread_id,
                                base::RepeatingCallback<bool()> capture_current,
                                base::OnceCallback<void(bool)> reply);
void RevalidateNativeMeetingQuickChat(BrowserWindowInterface& window);

void OpenFeedQuickStart(content::RenderFrameHost& source,
                        const std::string& mode,
                        bool blank,
                        base::OnceCallback<void(bool)> reply);
// Hand an exact typed Do or Teach draft to the active Feed window's floor
// composer. This only fills the draft, and shares the lease and consumed
// acknowledgement.
void OpenFeedDraft(content::RenderFrameHost& source,
                   const std::string& text,
                   const std::string& mode,
                   base::OnceCallback<void(bool)> reply);
// AU1.shell.F7 (openFloorDraft): hand a draft-bearing /chat link's words to
// the window's floor composer as a Do draft. Admitted on the floor-focus
// pages (feed and chat family, ForegroundFloorWindow) while the floor owns
// chat. Words only (chrome::IsMagicanFloorDraftText); consumes the page's
// gesture; fills the draft under the OpenFeedDraft lease and never sends.
// A false reply means the page keeps the words.
void OpenFloorDraft(content::RenderFrameHost& source,
                    const std::string& text,
                    base::OnceCallback<void(bool)> reply);
// AU3.first-days.8: hand a finished dictated ask from the active Drop Lite
// capture to the window's floor composer as a Do draft. This shares the
// OpenFeedDraft custody — the floor applies the draft and acknowledges
// under the same lease, and a false reply means the caller keeps the
// transcript. The native hold-to-talk gesture is the user action, so no
// renderer transient activation is consumed; the caller owns the fallback
// landing and never drops the transcript on refusal.
void OpenDictatedFeedDraft(content::RenderFrameHost& source,
                           const std::optional<startup::WindowScopeAuthority>&
                               capture_scope,
                           const std::string& text,
                           base::OnceCallback<void(bool)> reply);
void MaybeAddComposerNavigationThrottle(
    content::NavigationThrottleRegistry& registry);
#if BUILDFLAG(IS_MAC)
void BindStudioReply(content::RenderFrameHost* frame,
                     mojo::PendingReceiver<mojom::StudioReplyHost> receiver);
#endif
void BindComposer(content::RenderFrameHost* frame,
                  mojo::PendingReceiver<mojom::ComposerHost> receiver);

}  // namespace magican::composer

#endif  // CHROME_BROWSER_MAGICAN_COMPOSER_COMPOSER_DOCUMENT_H_
