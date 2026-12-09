// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_private_io.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/location.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/magican/apps_owner/cua_daemon_channel.h"
#include "chrome/browser/magican/apps_owner/desktop_cua_fence.h"
#include "chrome/browser/magican/apps_owner/macos_action_request.h"
#include "chrome/browser/magican/apps_owner/private_cua_daemon.h"

namespace magican::apps_owner {

struct MacosPrivateIo::Settlement {
  base::ScopedClosureRunner on_settled;
  base::ScopedFD lease;
  StateDirectory coordination;
  std::unique_ptr<PrivateCuaDaemon> daemon;
};

std::unique_ptr<MacosPrivateIo> MacosPrivateIo::Start(
    const OwnerStore& owner,
    const MacosActionAuthority& authority,
    base::TimeTicks deadline,
    int wake_fd,
    int cancel_fd,
    base::ScopedClosureRunner on_settled) {
  auto lease = owner.AcquireCuaIoLease(deadline, wake_fd, cancel_fd);
  if (!lease) {
    return nullptr;
  }
  auto coordination = owner.coordination().Duplicate();
  if (!coordination) {
    return nullptr;
  }
  auto daemon = PrivateCuaDaemon::Start(owner, authority.cua_binary,
                                        authority.cua_binary_digest, deadline,
                                        wake_fd, cancel_fd);
  if (!daemon.has_value()) {
    return nullptr;
  }
  auto socket = (*daemon)->ConnectVerified();
  const auto generation =
      socket.is_valid()
          ? IdentifyCuaDaemon(socket.get(), (*daemon)->socket_path())
          : std::nullopt;
  if (!generation || !RecordCuaFence(*coordination, *generation)) {
    // No request has been sent on this socket.
    return nullptr;
  }
  auto settlement = std::make_unique<Settlement>(Settlement{
      std::move(on_settled), std::move(*lease), std::move(*coordination),
      std::move(*daemon)});
  return std::unique_ptr<MacosPrivateIo>(new MacosPrivateIo(
      std::move(settlement), std::move(socket), deadline, wake_fd, cancel_fd));
}

MacosPrivateIo::MacosPrivateIo(std::unique_ptr<Settlement> settlement,
                               base::ScopedFD socket,
                               base::TimeTicks deadline,
                               int wake_fd,
                               int cancel_fd)
    : settlement_(std::move(settlement)),
      socket_(std::move(socket)),
      deadline_(deadline),
      wake_fd_(wake_fd),
      cancel_fd_(cancel_fd) {}

MacosPrivateIo::~MacosPrivateIo() {
  socket_.reset();
  Settle(std::move(settlement_));
}

void MacosPrivateIo::Settle(std::unique_ptr<Settlement> state) {
  if (state->daemon->StopAndWait(base::TimeTicks::Now() + base::Seconds(2))) {
    ClearCuaFence(state->coordination);
    return;
  }
  // Retain both leases and the actual child handle. If the browser exits
  // before this task runs, the durable process-generation fence remains.
  base::ThreadPool::PostDelayedTask(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce(&MacosPrivateIo::Settle, std::move(state)),
      base::Milliseconds(100));
}

std::optional<base::DictValue> MacosPrivateIo::Call(std::string_view verb,
                                                   base::DictValue args,
                                                   size_t byte_limit) {
  base::DictValue request;
  request.Set("method", "call");
  request.Set("name", verb);
  request.Set("args", std::move(args));
  request.Set("session_id", "magican-private-apps");
  // The wire may include both content and its structured projection. Apply
  // the exact reviewed payload budget to the projection in the caller.
  const auto reply = ExchangeCuaRequest(socket_.get(), request, 2 * byte_limit,
                                         deadline_, wake_fd_, cancel_fd_);
  const auto* result = reply && reply->FindBool("ok").value_or(false)
                           ? reply->FindDict("result")
                           : nullptr;
  if (!result || result->FindBool("isError").value_or(false)) {
    return std::nullopt;
  }
  const auto* structured = result->Find("structuredContent");
  const auto* content = result->FindList("content");
  base::DictValue output;
  if (const auto* dict = structured ? structured->GetIfDict() : nullptr) {
    output = dict->Clone();
  } else if (const auto* list = structured ? structured->GetIfList() : nullptr) {
    output.Set("items", list->Clone());
  } else if (content) {
    bool decoded = false;
    for (const auto& item : *content) {
      const auto* entry = item.GetIfDict();
      const auto* type = entry ? entry->FindString("type") : nullptr;
      const auto* text = entry ? entry->FindString("text") : nullptr;
      if (type && *type == "text" && text) {
        auto value = base::JSONReader::Read(*text, base::JSON_PARSE_RFC);
        if (!value || decoded) {
          return std::nullopt;
        }
        if (value->is_dict()) {
          output = std::move(*value).TakeDict();
        } else if (value->is_list()) {
          output.Set("items", std::move(*value).TakeList());
        } else {
          return std::nullopt;
        }
        decoded = true;
      }
    }
    if (!decoded) {
      return std::nullopt;
    }
  } else {
    return std::nullopt;
  }
  // The legacy Cua CLI included the window image in its structured JSON.
  if (content) {
    for (const auto& item : *content) {
      const auto* entry = item.GetIfDict();
      const auto* type = entry ? entry->FindString("type") : nullptr;
      const auto* data = entry ? entry->FindString("data") : nullptr;
      if (type && *type == "image" && data) {
        const auto* mime = entry->FindString("mimeType");
        output.Set("screenshot_png_b64", *data);
        output.Set("screenshot_mime_type", mime ? *mime : "image/png");
      }
    }
  }
  return output;
}

}  // namespace magican::apps_owner
