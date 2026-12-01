// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/lifecycle_message_handler.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/memory/scoped_refptr.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "url/gurl.h"

namespace magican::runtime {

LifecycleMessageHandler::LifecycleMessageHandler(
    const GURL& page_url,
    base::span<const LifecycleCommand> allowed)
    : page_origin_(url::Origin::Create(page_url)),
      allowed_(allowed.begin(), allowed.end()) {}

LifecycleMessageHandler::~LifecycleMessageHandler() = default;

void LifecycleMessageHandler::RegisterMessages() {
  web_ui()->RegisterMessageCallback(
      kInvokeMessage,
      base::BindRepeating(&LifecycleMessageHandler::HandleInvoke,
                          base::Unretained(this)));
}

void LifecycleMessageHandler::OnJavascriptDisallowed() {
  // A reload or navigation drops the replies still in flight.
  weak_factory_.InvalidateWeakPtrs();
}

content::RenderFrameHost* LifecycleMessageHandler::PageFrame() {
  content::RenderFrameHost* frame = web_ui()->GetRenderFrameHost();
  if (!frame || frame != web_ui()->GetWebContents()->GetPrimaryMainFrame() ||
      !frame->GetLastCommittedOrigin().IsSameOriginWith(page_origin_)) {
    return nullptr;
  }
  return frame;
}

void LifecycleMessageHandler::HandleInvoke(const base::ListValue& args) {
  content::RenderFrameHost* frame = PageFrame();
  // Without the page's frame or a callback id there is no one to answer.
  if (!frame || args.empty() || !args[0].is_string()) {
    return;
  }
  AllowJavascript();
  base::Value callback_id = args[0].Clone();
  if (args.size() < 2 || args.size() > 3 || !args[1].is_string()) {
    RejectJavascriptCallback(
        callback_id,
        base::Value(InvokeRefusalText(InvokeRefusal::kNotAvailable)));
    return;
  }
  const auto command = DecideInvoke(
      args[1].GetString(), args.size() == 3 ? &args[2] : nullptr, allowed_,
      [frame] { return frame->ConsumeTransientUserActivation(); });
  if (!command.has_value()) {
    RejectJavascriptCallback(callback_id,
                             base::Value(InvokeRefusalText(command.error())));
    return;
  }
  RuntimeLifecycleService::GetInstance().Run(
      *command,
      web_ui()
          ->GetWebContents()
          ->GetBrowserContext()
          ->GetDefaultStoragePartition()
          ->GetURLLoaderFactoryForBrowserProcess(),
      base::BindOnce(&LifecycleMessageHandler::OnResult,
                     weak_factory_.GetWeakPtr(), std::move(callback_id)));
}

void LifecycleMessageHandler::OnResult(base::Value callback_id,
                                       RuntimeLifecycleService::Result result) {
  if (!IsJavascriptAllowed() || !PageFrame()) {
    return;
  }
  if (result.has_value()) {
    ResolveJavascriptCallback(callback_id, *result);
  } else {
    RejectJavascriptCallback(callback_id, base::Value(result.error()));
  }
}

}  // namespace magican::runtime
