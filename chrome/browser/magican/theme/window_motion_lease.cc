// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/theme/window_motion_lease.h"

#include <algorithm>
#include <map>
#include <memory>

#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/time/time.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "components/sessions/core/session_id.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/browser_thread.h"
#include "content/public/browser/global_routing_id.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/weak_document_ptr.h"

namespace magican::motion {
namespace {

constexpr base::TimeDelta kReportLifetime = base::Seconds(3);
constexpr size_t kMaximumReports = 128;

struct WebMotionReport {
  content::WeakDocumentPtr document;
  base::TimeTicks updated;
  int moments;
};

class WindowLease {
 public:
  explicit WindowLease(BrowserWindowInterface& window)
      : window_(window.GetWeakPtr()) {}

  bool current_for(const BrowserWindowInterface& window) const {
    return window_ && window_.get() == &window;
  }

  bool current() const { return !!window_; }

  base::ScopedClosureRunner Acquire() {
    PruneReports();
    int web_moments = 0;
    for (const auto& entry : web_reports_) {
      web_moments += entry.second.moments;
    }
    if (web_moments + native_.moments() >= kMaxMoments ||
        !native_.TryAcquireMoment(Level::kFull)) {
      return {};
    }
    return base::ScopedClosureRunner(base::BindOnce(
        [](base::WeakPtr<WindowLease> lease) {
          if (lease) {
            lease->native_.ReleaseMoment();
          }
        },
        weak_factory_.GetWeakPtr()));
  }

  int Report(content::RenderFrameHost& frame, std::optional<int> moments) {
    PruneReports();
    if (!moments) {
      return native_.moments();
    }
    const auto key = frame.GetGlobalId();
    if (!*moments) {
      web_reports_.erase(key);
    } else if (web_reports_.size() < kMaximumReports ||
               web_reports_.contains(key)) {
      web_reports_.insert_or_assign(
          key, WebMotionReport{frame.GetWeakDocumentPtr(),
                               base::TimeTicks::Now(),
                               std::clamp(*moments, 0, kMaxMoments)});
    }
    return native_.moments();
  }

 private:
  void PruneReports() {
    const auto now = base::TimeTicks::Now();
    std::erase_if(web_reports_, [this, now](const auto& entry) {
      auto* frame = entry.second.document.AsRenderFrameHostIfValid();
      auto* contents =
          frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
      auto* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents)
                           : nullptr;
      return !contents || !frame->IsActive() ||
             (tab && tab->GetBrowserWindowInterface() != window_.get()) ||
             contents->GetVisibility() != content::Visibility::VISIBLE ||
             now - entry.second.updated >= kReportLifetime;
    });
  }

  const base::WeakPtr<BrowserWindowInterface> window_;
  MotionBudget native_;
  std::map<content::GlobalRenderFrameHostId, WebMotionReport> web_reports_;
  base::WeakPtrFactory<WindowLease> weak_factory_{this};
};

WindowLease& LeaseFor(BrowserWindowInterface& window) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  static base::NoDestructor<std::map<int, std::unique_ptr<WindowLease>>> leases;
  std::erase_if(*leases, [](const auto& entry) {
    return !entry.second->current();
  });
  auto& lease = (*leases)[window.GetSessionID().id()];
  if (!lease || !lease->current_for(window)) {
    lease = std::make_unique<WindowLease>(window);
  }
  return *lease;
}

}  // namespace

base::ScopedClosureRunner AcquireWindowMoment(BrowserWindowInterface& window) {
  return LeaseFor(window).Acquire();
}

WindowMotionSnapshot ReportWindowMotion(BrowserWindowInterface& window,
                                        content::RenderFrameHost& frame,
                                        std::optional<int> moments) {
  return {window.GetSessionID().id(), LeaseFor(window).Report(frame, moments)};
}

}  // namespace magican::motion
