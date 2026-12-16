// Copyright 2016 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CONTENT_PUBLIC_BROWSER_NAVIGATION_UI_DATA_H_
#define CONTENT_PUBLIC_BROWSER_NAVIGATION_UI_DATA_H_

#include <memory>
#include <utility>

#include "base/memory/ref_counted.h"
#include "content/common/content_export.h"
#include "mojo/public/cpp/bindings/pending_remote.h"
#include "services/network/public/mojom/url_request.mojom-forward.h"

namespace content {

// Copyable interface for embedders to pass opaque data to content/. It is
// expected to be created on the UI thread at the start of the navigation.
class CONTENT_EXPORT NavigationUIData {
 public:
  NavigationUIData();
  virtual ~NavigationUIData();

  // Creates a new NavigationData that is a deep copy of the original.
  virtual std::unique_ptr<NavigationUIData> Clone() = 0;
  // Browser-initiated navigation only. A clone shares the one-use attachment
  // and still requires physical dispatch admission after the remote is taken.
  using ExactDispatchRemote =
      mojo::PendingRemote<network::mojom::ExactNavigationDispatchObserver>;
  void SetExactNavigationDispatch(ExactDispatchRemote observer) {
    exact_dispatch_ =
        base::MakeRefCounted<base::RefCountedData<ExactDispatchRemote>>(
            std::move(observer));
  }

  bool RequiresExactNavigationDispatch() const { return !!exact_dispatch_; }
  ExactDispatchRemote TakeExactNavigationDispatch() {
    return exact_dispatch_ ? std::move(exact_dispatch_->data)
                           : ExactDispatchRemote();
  }

 protected:
  void CopyExactNavigationDispatchTo(NavigationUIData& copy) const {
    copy.exact_dispatch_ = exact_dispatch_;
  }

 private:
  scoped_refptr<base::RefCountedData<ExactDispatchRemote>> exact_dispatch_;
};

}  // namespace content

#endif  // CONTENT_PUBLIC_BROWSER_NAVIGATION_UI_DATA_H_
