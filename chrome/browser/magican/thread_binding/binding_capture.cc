// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/thread_binding/binding_capture.h"

#include <optional>
#include <string>
#include <utility>

#include "base/command_line.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/menus/contextual_assist_dom.h"
#include "chrome/browser/magican/purposes/tab_purposes.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "url/origin.h"
#include "url/scheme_host_port.h"

namespace magican {
namespace {

constexpr size_t kMaxSelectionUnits = 50000;

BrowserWindowInterface* WindowFor(content::WebContents& contents) {
  auto* tab = tabs::TabInterface::MaybeGetFromContents(&contents);
  return tab ? tab->GetBrowserWindowInterface() : nullptr;
}

bool IsActiveIn(content::WebContents& contents,
                BrowserWindowInterface& window) {
  auto* strip = window.GetTabStripModel();
  return strip && strip->GetActiveWebContents() == &contents;
}

chrome::mojom::ThreadTabPurposePtr SnapshotPurpose(tabs::TabInterface& tab) {
  const auto purpose = purposes::PurposeForTab(tab);
  if (!purpose) {
    return nullptr;
  }
  using Kind = tab_groups::TabGroupPurposeKind;
  using MojoKind = chrome::mojom::ThreadTabPurposeKind;
  switch (purpose->kind) {
    case Kind::kThread:
      return chrome::mojom::ThreadTabPurpose::New(MojoKind::kThread,
                                                  purpose->id);
    case Kind::kTask:
      return chrome::mojom::ThreadTabPurpose::New(MojoKind::kTask, purpose->id);
    case Kind::kLesson:
      return chrome::mojom::ThreadTabPurpose::New(MojoKind::kLesson,
                                                  purpose->id);
    case Kind::kLoose:
      return chrome::mojom::ThreadTabPurpose::New(MojoKind::kLoose,
                                                  purpose->id);
  }
  return nullptr;
}

GURL ResolvedUiOrigin() {
  return chrome::GetMagicanUiOrigin();
}

}  // namespace

ThreadBindingCapture::ThreadBindingCapture(
    content::RenderFrameHost& main_frame,
    BrowserWindowInterface& window,
    chrome::mojom::ThreadBindingSnapshotPtr snapshot)
    : WebContentsObserver(
          content::WebContents::FromRenderFrameHost(&main_frame)),
      document_(main_frame.GetWeakDocumentPtr()),
      navigation_id_(main_frame.GetNavigationId()),
      window_(window.GetWeakPtr()),
      snapshot_(std::move(snapshot)) {
  no_ai_tab_subscription_ = ObserveNoAiTabChanges(base::BindRepeating(
      [](ThreadBindingCapture* capture,
         base::WeakPtr<content::WebContents> contents) {
        if (contents && contents.get() == capture->web_contents() &&
            NoAiTab(contents.get())) {
          capture->Invalidate();
        }
      },
      base::Unretained(this)));
}

ThreadBindingCapture::~ThreadBindingCapture() = default;

content::WebContents* ThreadBindingCapture::SourceIfCurrent() const {
  auto* frame = document_.AsRenderFrameHostIfValid();
  if (!snapshot_ || !window_ || !frame || !frame->IsInPrimaryMainFrame() ||
      !frame->IsRenderFrameLive() ||
      frame->GetNavigationId() != navigation_id_ ||
      frame->GetLastCommittedURL().spec() != snapshot_->url) {
    return nullptr;
  }
  if (snapshot_->context_text) {
    auto* selection = selection_document_.AsRenderFrameHostIfValid();
    if (!selection || !selection->IsActive() ||
        !selection->IsRenderFrameLive() ||
        selection->GetNavigationId() != selection_navigation_id_ ||
        selection->GetLastCommittedURL() != selection_url_) {
      return nullptr;
    }
  }
  auto* contents = content::WebContents::FromRenderFrameHost(frame);
  return contents && WindowFor(*contents) == window_.get() &&
                 CanCaptureThreadBinding(*contents)
             ? contents
             : nullptr;
}

bool ThreadBindingCapture::IsActive() const {
  auto* contents = SourceIfCurrent();
  return contents && IsActiveIn(*contents, *window_);
}

void ThreadBindingCapture::FinishSelection(
    std::unique_ptr<ThreadBindingCapture> capture,
    content::WeakDocumentPtr document,
    int64_t frame_navigation_id,
    GURL frame_url,
    bool require_selection,
    bool keep_on_tab_switch,
    ThreadBindingCallback callback,
    std::optional<base::DictValue> result) {
  capture->pending_deactivation_ = {};
  capture->pending_detach_ = {};
  auto* frame = document.AsRenderFrameHostIfValid();
  const bool source_current = keep_on_tab_switch
                                  ? capture->SourceIfCurrent() != nullptr
                                  : capture->IsActive();
  if (!source_current || !frame || !frame->IsActive() ||
      frame->GetNavigationId() != frame_navigation_id ||
      frame->GetLastCommittedURL() != frame_url) {
    std::move(callback).Run(nullptr);
    return;
  }
  if (result && result->FindBool("secure") == false) {
    const std::string* text = result->FindString("contextText");
    if (text && !text->empty() && text->size() <= kMaxSelectionUnits * 3) {
      const size_t units = base::UTF8ToUTF16(*text).size();
      if (units <= kMaxSelectionUnits) {
        capture->snapshot_->context_text = *text;
        capture->snapshot_->selected_text_length = static_cast<uint32_t>(units);
        if (frame_url.SchemeIsHTTPOrHTTPS() && !frame_url.has_username() &&
            !frame_url.has_password()) {
          capture->snapshot_->frame_url = frame_url.spec();
        }
        capture->selection_url_ = std::move(frame_url);
        capture->selection_document_ = std::move(document);
        capture->selection_navigation_id_ = frame_navigation_id;
      }
    }
  }
  if (require_selection && !capture->snapshot_->context_text) {
    std::move(callback).Run(nullptr);
    return;
  }
  std::move(callback).Run(std::move(capture));
}

void ThreadBindingCapture::SetInvalidatedCallback(
    base::RepeatingClosure callback) {
  invalidated_callback_ = std::move(callback);
}

void ThreadBindingCapture::DidFinishNavigation(
    content::NavigationHandle* navigation) {
  if (navigation->HasCommitted() && !SourceIfCurrent()) {
    Invalidate();
  }
}

void ThreadBindingCapture::RenderFrameDeleted(content::RenderFrameHost* frame) {
  if (frame == document_.AsRenderFrameHostIfValid() ||
      frame == selection_document_.AsRenderFrameHostIfValid() ||
      !SourceIfCurrent()) {
    Invalidate();
  }
}

void ThreadBindingCapture::PrimaryMainFrameRenderProcessGone(
    base::TerminationStatus status) {
  Invalidate();
}

void ThreadBindingCapture::WebContentsDestroyed() {
  Invalidate();
}

void ThreadBindingCapture::Invalidate() {
  if (snapshot_) {
    snapshot_.reset();
    if (invalidated_callback_) {
      invalidated_callback_.Run();
    }
  }
}

bool IsThreadBindingEnabled() {
  return base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3);
}

bool CanCaptureThreadBinding(content::WebContents& source) {
  auto* frame = source.GetPrimaryMainFrame();
  Profile* profile = Profile::FromBrowserContext(source.GetBrowserContext());
  if (NoAiTab(&source) || !IsThreadBindingEnabled() || !frame ||
      !frame->IsActive() || !frame->IsRenderFrameLive() || !profile ||
      !profile->IsRegularProfile() || profile->IsOffTheRecord()) {
    return false;
  }
  const GURL& url = frame->GetLastCommittedURL();
  if (IsTrustedMagicanTopLevel(url)) {
    return true;
  }
  const GURL ui_origin = ResolvedUiOrigin();
  return url.is_valid() && url.SchemeIsHTTPOrHTTPS() && !url.has_username() &&
         !url.has_password() && !menus::IsWebstorePage(url) &&
         !automation::IsMagicianUiUrl(url, ui_origin) &&
         !automation::IsMagicianUiUrl(source.GetVisibleURL(), ui_origin);
}

void CaptureBindingForAction(content::WebContents& source,
                             ThreadBindingCallback callback) {
  auto* frame = source.GetFocusedFrame();
  CaptureThreadBinding(source, frame ? frame : source.GetPrimaryMainFrame(),
                       /*require_selection=*/false, /*keep_on_tab_switch=*/false,
                       std::move(callback));
}

void CaptureBindingForKeptPage(content::WebContents& source,
                               ThreadBindingCallback callback) {
  CaptureThreadBinding(source, /*selection_frame=*/nullptr,
                       /*require_selection=*/false,
                       /*keep_on_tab_switch=*/false, std::move(callback));
}

void CaptureThreadBinding(content::WebContents& source,
                          content::RenderFrameHost* selection_frame,
                          bool require_selection,
                          bool keep_on_tab_switch,
                          ThreadBindingCallback callback) {
  auto* tab = tabs::TabInterface::MaybeGetFromContents(&source);
  auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  const auto tab_id = sessions::SessionTabHelper::IdForTab(&source);
  if (!window || !IsActiveIn(source, *window) || !tab_id.is_valid() ||
      !CanCaptureThreadBinding(source)) {
    std::move(callback).Run(nullptr);
    return;
  }
  auto* main_frame = source.GetPrimaryMainFrame();
  if (!main_frame) {
    std::move(callback).Run(nullptr);
    return;
  }
  // The primary frame's committed URL is the document. WebContents'
  // GetLastCommittedURL is the virtual URL and can differ. A focused child
  // does not choose this, and a trusted document does not run the assist
  // script even when a selection is required.
  const bool trusted_top_level =
      IsTrustedMagicanTopLevel(main_frame->GetLastCommittedURL());
  auto snapshot = chrome::mojom::ThreadBindingSnapshot::New();
  snapshot->url = (trusted_top_level ? main_frame->GetLastCommittedURL()
                                     : source.GetLastCommittedURL())
                      .spec();
  snapshot->window_title = base::UTF16ToUTF8(source.GetTitle());
  snapshot->tab_id = tab_id.id();
  snapshot->purpose = SnapshotPurpose(*tab);
  auto capture = std::unique_ptr<ThreadBindingCapture>(new ThreadBindingCapture(
      *main_frame, *window, std::move(snapshot)));
  if (trusted_top_level) {
    std::move(callback).Run(std::move(capture));
    return;
  }
  if (!selection_frame || !selection_frame->IsActive() ||
      content::WebContents::FromRenderFrameHost(selection_frame) != &source ||
      !menus::IsScriptableFrame(*selection_frame) ||
      automation::IsMagicianUiUrl(selection_frame->GetLastCommittedOrigin()
                                      .GetTupleOrPrecursorTupleIfOpaque()
                                      .GetURL(),
                                  ResolvedUiOrigin())) {
    std::move(callback).Run(require_selection ? nullptr : std::move(capture));
    return;
  }
  auto invalidate = base::BindRepeating(&ThreadBindingCapture::Invalidate,
                                       base::Unretained(capture.get()));
  if (!keep_on_tab_switch) {
    capture->pending_deactivation_ = tab->RegisterWillDeactivate(
        base::IgnoreArgs<tabs::TabInterface*>(invalidate));
  }
  capture->pending_detach_ = tab->RegisterWillDetach(
      base::IgnoreArgs<tabs::TabInterface*, tabs::TabInterface::DetachReason>(
          std::move(invalidate)));
  menus::RunAssistScriptInFrame(
      selection_frame, menus::AssistScript::kSelection,
      menus::kFrameAnswerTimeout,
      base::BindOnce(&ThreadBindingCapture::FinishSelection, std::move(capture),
                     selection_frame->GetWeakDocumentPtr(),
                     selection_frame->GetNavigationId(),
                     selection_frame->GetLastCommittedURL(), require_selection,
                     keep_on_tab_switch, std::move(callback)));
}

}  // namespace magican
