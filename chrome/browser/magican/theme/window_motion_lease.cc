// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/theme/window_motion_lease.h"

#include <algorithm>
#include <map>
#include <memory>
#include <utility>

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
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"

namespace magican::motion {
namespace {

constexpr base::TimeDelta kReportLifetime = base::Seconds(3);
constexpr size_t kMaximumReports = 128;

struct WebMotionReport {
  content::WeakDocumentPtr document;
  base::TimeTicks updated;
  int moments;
};

struct WebMotionReservation {
  content::WeakDocumentPtr document;
  WindowMotionKind kind;
};

using ReservationKey = std::pair<content::GlobalRenderFrameHostId, uint64_t>;

int LimitFor(WindowMotionKind kind) {
  switch (kind) {
    case WindowMotionKind::kFlourish:
      return kMaxFlourishes;
    case WindowMotionKind::kAmbient:
      return kMaxAmbientLayers;
    case WindowMotionKind::kMoment:
      return kMaxMoments;
  }
}

class WindowLease {
 public:
  explicit WindowLease(BrowserWindowInterface& window)
      : window_(window.GetWeakPtr()) {}

  bool current_for(const BrowserWindowInterface& window) const {
    return window_ && window_.get() == &window;
  }

  bool current() const { return !!window_; }

  base::ScopedClosureRunner Acquire() {
    Prune();
    if (Used(WindowMotionKind::kMoment) >= kMaxMoments ||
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
    Prune();
    if (!moments) {
      return native_.moments();
    }
    const auto key = frame.GetGlobalId();
    if (!*moments) {
      web_reports_.erase(key);
    } else if (web_reports_.size() < kMaximumReports ||
               web_reports_.contains(key)) {
      web_reports_.insert_or_assign(
          key,
          WebMotionReport{frame.GetWeakDocumentPtr(), base::TimeTicks::Now(),
                          std::clamp(*moments, 0, kMaxMoments)});
    }
    return native_.moments();
  }

  bool Reserve(content::RenderFrameHost& frame,
               WindowMotionKind kind,
               uint64_t request_id) {
    Prune();
    if (!IsVisibleHere(frame.GetWeakDocumentPtr())) {
      return false;
    }
    const ReservationKey key{frame.GetGlobalId(), request_id};
    auto existing = reservations_.find(key);
    if (existing != reservations_.end()) {
      return existing->second.kind == kind;
    }
    if (Used(kind) >= LimitFor(kind)) {
      return false;
    }
    reservations_.emplace(
        key, WebMotionReservation{frame.GetWeakDocumentPtr(), kind});
    return true;
  }

  void Release(content::RenderFrameHost& frame, uint64_t request_id) {
    Prune();
    reservations_.erase(ReservationKey{frame.GetGlobalId(), request_id});
  }

 private:
  int Used(WindowMotionKind kind) const {
    int count = 0;
    if (kind == WindowMotionKind::kMoment) {
      count = native_.moments();
      for (const auto& entry : web_reports_) {
        count += entry.second.moments;
      }
    }
    for (const auto& entry : reservations_) {
      count += entry.second.kind == kind;
    }
    return count;
  }

  bool IsVisibleHere(const content::WeakDocumentPtr& document) const {
    auto* frame = document.AsRenderFrameHostIfValid();
    auto* contents =
        frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
    auto* tab =
        contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
    return contents && frame->IsActive() &&
           (!tab || tab->GetBrowserWindowInterface() == window_.get()) &&
           contents->GetVisibility() == content::Visibility::VISIBLE;
  }

  void Prune() {
    const auto now = base::TimeTicks::Now();
    std::erase_if(web_reports_, [this, now](const auto& entry) {
      return !IsVisibleHere(entry.second.document) ||
             now - entry.second.updated >= kReportLifetime;
    });
    // A live one-shot keeps its slot until its renderer releases it. A
    // delayed browser or renderer reply cannot age out a running effect.
    std::erase_if(reservations_, [this](const auto& entry) {
      return !IsVisibleHere(entry.second.document);
    });
  }

  const base::WeakPtr<BrowserWindowInterface> window_;
  MotionBudget native_;
  std::map<content::GlobalRenderFrameHostId, WebMotionReport> web_reports_;
  std::map<ReservationKey, WebMotionReservation> reservations_;
  base::WeakPtrFactory<WindowLease> weak_factory_{this};
};

WindowLease& LeaseFor(BrowserWindowInterface& window) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  static base::NoDestructor<std::map<int, std::unique_ptr<WindowLease>>> leases;
  std::erase_if(*leases,
                [](const auto& entry) { return !entry.second->current(); });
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

bool ReserveWindowMotion(BrowserWindowInterface& window,
                         content::RenderFrameHost& frame,
                         WindowMotionKind kind,
                         uint64_t request_id) {
  return LeaseFor(window).Reserve(frame, kind, request_id);
}

void ReleaseWindowMotion(BrowserWindowInterface& window,
                         content::RenderFrameHost& frame,
                         uint64_t request_id) {
  LeaseFor(window).Release(frame, request_id);
}

}  // namespace magican::motion
