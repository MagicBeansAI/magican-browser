// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/thread_binding/page_context_lease.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/menus/contextual_assist_dom.h"
#include "chrome/browser/magican/thread_binding/binding_capture.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"

namespace magican {
namespace {

// Match the Composer's admission check before and after metadata sampling.
bool CanShare(content::WebContents& source) {
  auto* frame = source.GetPrimaryMainFrame();
  return frame && frame->IsActive() && !frame->IsErrorDocument() &&
         frame->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() &&
         source.GetVisibleURL() == frame->GetLastCommittedURL() &&
         !source.GetController().GetPendingEntry() && !NoAiTab(&source) &&
         CanCaptureThreadBinding(source);
}

}  // namespace

PageContextLease::PageContextLease(
    std::unique_ptr<ThreadBindingCapture> capture,
    Address address)
    : capture_(std::move(capture)), address_(std::move(address)) {}

PageContextLease::~PageContextLease() = default;

void PageContextLease::Capture(content::WebContents& source,
                               CaptureCallback callback) {
  if (!CanShare(source)) {
    std::move(callback).Run(nullptr);
    return;
  }
  // Null selection frame prevents this page-identity operation from reading
  // selected text; the metadata script below reads canonical and Open Graph.
  CaptureThreadBinding(
      source, nullptr, false,
      base::BindOnce(&PageContextLease::OnCaptured, std::move(callback)));
}

void PageContextLease::OnCaptured(
    CaptureCallback callback,
    std::unique_ptr<ThreadBindingCapture> capture) {
  auto* source =
      capture && capture->IsActive() ? capture->SourceIfCurrent() : nullptr;
  if (!source || !CanShare(*source)) {
    std::move(callback).Run(nullptr);
    return;
  }
  auto* tab = tabs::TabInterface::MaybeGetFromContents(source);
  if (!tab || !capture->snapshot()) {
    std::move(callback).Run(nullptr);
    return;
  }
  auto lease = std::unique_ptr<PageContextLease>(new PageContextLease(
      std::move(capture),
      Address{source->GetLastCommittedURL().spec(), "", ""}));
  auto retire = base::BindRepeating(&PageContextLease::Retire,
                                    base::Unretained(lease.get()));
  lease->capture_->SetInvalidatedCallback(retire);
  lease->deactivation_ = tab->RegisterWillDeactivate(
      base::IgnoreArgs<tabs::TabInterface*>(retire));
  lease->detachment_ = tab->RegisterWillDetach(
      base::IgnoreArgs<tabs::TabInterface*, tabs::TabInterface::DetachReason>(
          std::move(retire)));
  auto current = base::BindRepeating(
      [](base::WeakPtr<PageContextLease> current_lease) {
        return current_lease && current_lease->ReadCurrent().has_value();
      },
      lease->weak_factory_.GetWeakPtr());
  menus::RunAssistScriptInFrame(
      source->GetPrimaryMainFrame(), menus::AssistScript::kPageMetadata,
      menus::kFrameAnswerTimeout,
      base::BindOnce(&PageContextLease::OnMetadata, std::move(callback),
                     std::move(lease)),
      std::move(current));
}

void PageContextLease::OnMetadata(CaptureCallback callback,
                                  std::unique_ptr<PageContextLease> lease,
                                  std::optional<base::DictValue> metadata) {
  if (!lease || !lease->ReadCurrent()) {
    std::move(callback).Run(nullptr);
    return;
  }
  const auto* canonical =
      metadata ? metadata->FindString("canonicalUrl") : nullptr;
  const auto* og = metadata ? metadata->FindString("ogUrl") : nullptr;
  lease->address_.canonical_url = canonical ? *canonical : "";
  lease->address_.og_url = og ? *og : "";
  std::move(callback).Run(std::move(lease));
}

std::optional<PageContextLease::Address> PageContextLease::ReadCurrent() const {
  if (retired_) {
    return std::nullopt;
  }
  auto* source =
      capture_ && capture_->IsActive() ? capture_->SourceIfCurrent() : nullptr;
  if (!source || !CanShare(*source)) {
    return std::nullopt;
  }
  return address_;
}

void PageContextLease::Retire() {
  if (retired_) {
    return;
  }
  retired_ = true;
  address_ = {};
  if (retired_callback_) {
    retired_callback_.Run();
  }
}

void PageContextLease::SetRetiredCallback(base::RepeatingClosure callback) {
  retired_callback_ = std::move(callback);
}

}  // namespace magican
