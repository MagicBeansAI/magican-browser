// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_TAB_HELPER_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_TAB_HELPER_H_

#include <stdint.h>

#include <optional>
#include <string>

#include "base/callback_list.h"
#include "base/process/kill.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/everyday_magic/em_detectors.h"
#include "chrome/browser/magican/everyday_magic/em_moment.h"
#include "chrome/common/magican/em_page.mojom.h"
#include "content/public/browser/web_contents_observer.h"
#include "mojo/public/cpp/bindings/associated_receiver.h"
#include "mojo/public/cpp/bindings/associated_remote.h"

class Profile;

namespace tabs {
class TabInterface;
}  // namespace tabs

namespace magican::em {

class EmProfileService;

// One regular tab's select, linger and finish detectors. Created only for a
// non-incognito, non-guest, non-automation profile. The renderer is armed
// only while capture is on and the page passes the browser denylist.
// Unsent text stays in memory. UI thread.
class EmTabHelper : public content::WebContentsObserver,
                    public mojom::EmPageHost {
 public:
  explicit EmTabHelper(tabs::TabInterface& tab);
  EmTabHelper(const EmTabHelper&) = delete;
  EmTabHelper& operator=(const EmTabHelper&) = delete;
  ~EmTabHelper() override;

 private:
  void WillDiscardContents(tabs::TabInterface* tab,
                           content::WebContents* old_contents,
                           content::WebContents* new_contents);
  void OnNoAiTabChanged(base::WeakPtr<content::WebContents> contents);
  void Recheck();
  void OnTick();
  void Arm();
  void Disarm();
  void OnAgentDisconnected();
  void ClearIdentity();
  void ResetDetectors();
  void Revoke(const char* reason);
  bool AcceptingReports() const;
  std::optional<std::string> CurrentSanitized() const;
  std::string PageTitle() const;
  void Send(MomentDraft draft);
  void BeginExcerpt(MomentKind kind, int dwell_ms);
  void OnExcerpt(uint64_t epoch,
                 MomentKind kind,
                 int dwell_ms,
                 std::string tab_id,
                 int generation,
                 const std::string& text);

  // content::WebContentsObserver:
  void DidFinishNavigation(
      content::NavigationHandle* navigation_handle) override;
  void RenderFrameHostStateChanged(
      content::RenderFrameHost* host,
      content::RenderFrameHost::LifecycleState old_state,
      content::RenderFrameHost::LifecycleState new_state) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;
  void WebContentsDestroyed() override;
  void DidGetUserInteraction(const blink::WebInputEvent& event) override;
  void OnVisibilityChanged(content::Visibility visibility) override;

  // mojom::EmPageHost:
  void Select(const std::string& text, bool editable) override;
  void Reading(int32_t scroll_y,
               int32_t doc_h,
               int32_t view_h,
               bool user_scroll,
               bool article) override;

  raw_ptr<Profile> profile_ = nullptr;
  raw_ptr<EmProfileService> service_ = nullptr;
  base::CallbackListSubscription discard_subscription_;
  base::CallbackListSubscription no_ai_subscription_;
  base::CallbackListSubscription capture_subscription_;

  std::string tab_id_;
  int generation_ = 0;
  bool has_identity_ = false;
  bool armed_ = false;
  bool gesture_since_nav_ = false;
  bool was_counting_ = false;
  bool have_sample_ = false;

  DwellDetector dwell_;
  FinishDetector finish_;
  FinishSample last_sample_;
  base::TimeTicks last_input_;
  base::TimeTicks last_user_scroll_;
  base::TimeTicks last_select_;
  base::TimeTicks last_tick_;
  std::string last_prefix_;
  uint64_t excerpt_epoch_ = 0;

  mojo::AssociatedRemote<mojom::EmPageAgent> agent_;
  mojo::AssociatedReceiver<mojom::EmPageHost> receiver_{this};
  base::RepeatingTimer tick_;
  base::WeakPtrFactory<EmTabHelper> weak_factory_{this};
};

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_TAB_HELPER_H_
