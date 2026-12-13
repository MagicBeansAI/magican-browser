// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_THREAD_BINDING_PAGE_CONTEXT_LEASE_H_
#define CHROME_BROWSER_MAGICAN_THREAD_BINDING_PAGE_CONTEXT_LEASE_H_

#include <memory>
#include <optional>
#include <string>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/values.h"

namespace content {
class WebContents;
}

namespace magican {

class ThreadBindingCapture;

// Browser-owned capture of the active page. The caller must separately fence
// the requesting document, user activation, active window, workspace, revision
// and expiry.
// Values returned by ReadCurrent are transient and must not be logged or
// published through passive window geometry.
class PageContextLease {
 public:
  struct Address {
    std::string url;
    std::string canonical_url;
    std::string og_url;
  };
  using CaptureCallback =
      base::OnceCallback<void(std::unique_ptr<PageContextLease>)>;

  static void Capture(content::WebContents& source, CaptureCallback callback);
  PageContextLease(const PageContextLease&) = delete;
  PageContextLease& operator=(const PageContextLease&) = delete;
  ~PageContextLease();

  // Empty after navigation, deactivation or a No AI change. Callers must
  // additionally recheck their own document, scope, revision and lease expiry.
  std::optional<Address> ReadCurrent() const;
  void SetRetiredCallback(base::RepeatingClosure callback);

 private:
  PageContextLease(std::unique_ptr<ThreadBindingCapture> capture,
                   Address address);
  static void OnCaptured(CaptureCallback callback,
                         std::unique_ptr<ThreadBindingCapture> capture);
  static void OnMetadata(CaptureCallback callback,
                         std::unique_ptr<PageContextLease> lease,
                         std::optional<base::DictValue> metadata);
  void Retire();

  std::unique_ptr<ThreadBindingCapture> capture_;
  Address address_;
  bool retired_ = false;
  base::RepeatingClosure retired_callback_;
  base::CallbackListSubscription deactivation_;
  base::CallbackListSubscription detachment_;
  base::WeakPtrFactory<PageContextLease> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_THREAD_BINDING_PAGE_CONTEXT_LEASE_H_
