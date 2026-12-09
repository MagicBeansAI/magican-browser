// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/apps_owner_dispatcher.h"

#include <stdint.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <string_view>
#include <utility>

#include "base/containers/flat_map.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted.h"
#include "base/no_destructor.h"
#include "base/synchronization/lock.h"
#include "base/thread_annotations.h"
#include "base/time/time.h"
#include "chrome/browser/magican/apps_owner/android_owner_status.h"
#include "chrome/browser/magican/apps_owner/macos_action_execute.h"
#include "chrome/browser/magican/apps_owner/macos_action_request.h"
#include "chrome/browser/magican/apps_owner/macos_pairing_dispatch.h"
#include "chrome/browser/magican/apps_owner/macos_private_io.h"
#include "chrome/browser/magican/apps_owner/macos_replay.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::apps_owner {
namespace {

using credential::AppsOwnerOperation;
using credential::AppsOwnerReply;

constexpr std::string_view kRevocationFence = "macos-revocation-fence";

AppsOwnerReply Unavailable() {
  return {503, R"({"error":"Browser Apps owner unavailable"})"};
}

AppsOwnerReply Json(base::DictValue object) {
  auto json = base::WriteJson(object);
  return json ? AppsOwnerReply{200, std::move(*json)} : Unavailable();
}

bool EmptyObject(std::string_view body) {
  if (body.empty()) {
    return true;
  }
  const auto object = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  return object && object->empty();
}

int64_t NowMs() {
  return base::Time::Now().InMillisecondsSinceUnixEpoch();
}

class Dispatcher : public base::RefCountedThreadSafe<Dispatcher> {
 public:
  AppsOwnerReply Dispatch(AppsOwnerOperation operation,
                          std::string_view body,
                          int wake_fd) {
    switch (operation) {
      case AppsOwnerOperation::kMacosCancel:
        return Cancel(body);
      case AppsOwnerOperation::kMacosStop:
        return EmptyObject(body) ? Stop() : Unavailable();
      case AppsOwnerOperation::kMacosStatus:
        return EmptyObject(body) ? Status() : Unavailable();
      case AppsOwnerOperation::kAndroidOwnerStatus: {
        const auto owner = OwnerStore::OpenForBrowser();
        if (!owner) {
          return Unavailable();
        }
        auto reply = ReadAndroidOwnerStatus(*owner, body);
        return reply
                   ? AppsOwnerReply{200, std::move(*reply)}
                   : AppsOwnerReply{409, R"({"error":"Android authority status unavailable"})"};
      }
      case AppsOwnerOperation::kMacosAction:
        return Action(body, wake_fd);
      case AppsOwnerOperation::kMacosPairingPropose:
      case AppsOwnerOperation::kMacosPairingAttest:
      case AppsOwnerOperation::kMacosPairingStatus:
      case AppsOwnerOperation::kMacosPairingRevoke:
      case AppsOwnerOperation::kMacosPairingFinalize:
        break;
    }
    const auto owner = OwnerStore::OpenForBrowser();
    if (!owner ||
        (operation != AppsOwnerOperation::kMacosPairingStatus &&
         operation != AppsOwnerOperation::kMacosPairingRevoke &&
         (RevocationPending() ||
          MacosRevocationPending(owner->coordination())))) {
      return Unavailable();
    }
    // The signed peer cannot mint owner consent. Identity approval is
    // supplied only by the local Settings ceremony.
    auto reply = DispatchMacosPairing(*owner, operation, body, NowMs());
    if (reply.status == 200 &&
        (operation == AppsOwnerOperation::kMacosPairingFinalize ||
         operation == AppsOwnerOperation::kMacosPairingRevoke)) {
      paired_.store(operation == AppsOwnerOperation::kMacosPairingFinalize,
                    std::memory_order_relaxed);
    }
    return reply;
  }

  std::optional<base::ScopedClosureRunner> BeginRevocation() {
    base::AutoLock guard(lock_);
    if (revocation_running_) {
      return std::nullopt;
    }
    revocation_running_ = true;
    revocation_pending_ = true;
    return base::ScopedClosureRunner(base::BindOnce(
        &Dispatcher::ReleaseRevocation, base::WrapRefCounted(this)));
  }

  void CompleteRevocation() {
    base::AutoLock guard(lock_);
    paired_.store(false, std::memory_order_relaxed);
    revocation_pending_ = false;
  }

  bool RevocationPending() {
    base::AutoLock guard(lock_);
    return revocation_pending_;
  }

  int ActiveActions() {
    base::AutoLock guard(lock_);
    return static_cast<int>(tasks_.size());
  }

 private:
  friend class base::RefCountedThreadSafe<Dispatcher>;
  ~Dispatcher() = default;

  AppsOwnerReply Action(std::string_view body, int wake_fd) {
    const auto dispatch_generation =
        stop_generation_.load(std::memory_order_relaxed);
    const std::string digest = credential::Blake3DocumentHex(body);
    base::ScopedFD cancel_read;
    base::ScopedFD cancel_write;
    if (!base::CreatePipe(&cancel_read, &cancel_write, /*non_blocking=*/true)) {
      return Unavailable();
    }
    {
      base::AutoLock guard(lock_);
      if (revocation_pending_ ||
          dispatch_generation != stop_generation_.load(std::memory_order_relaxed) ||
          CanceledBeforeAdmission(digest, base::TimeTicks::Now()) ||
          !tasks_.try_emplace(digest, std::move(cancel_write)).second) {
        return Unavailable();
      }
    }
    base::ScopedClosureRunner finish(base::BindOnce(
        &Dispatcher::Finish, base::WrapRefCounted(this), digest));
    const auto owner = OwnerStore::OpenForBrowser();
    if (!owner || MacosRevocationPending(owner->coordination())) {
      return Unavailable();
    }
    const auto authority = ReadMacosActionAuthority(*owner);
    paired_.store(authority.has_value(), std::memory_order_relaxed);
    if (!authority) {
      return Unavailable();
    }
    const auto started_at = base::TimeTicks::Now();
    const auto now = NowMs();
    auto request = VerifyMacosActionRequest(body, *authority, now);
    if (!request) {
      return {403, R"({"error":"Mac Apps permit refused"})"};
    }
    if (!ConsumeMacosNonce(*owner,
                           {authority->tcc_epoch, request->nonce,
                            request->expires_at_ms},
                           NowMs())) {
      return {409, R"({"error":"Mac Apps permit already used or unavailable"})"};
    }
    const auto deadline =
        started_at + base::Milliseconds(request->expires_at_ms - now);
    auto io = MacosPrivateIo::Start(*owner, *authority, deadline, wake_fd,
                                    cancel_read.get(), std::move(finish));
    return io ? ExecuteMacosAction(*io, *authority, std::move(*request))
              : Unavailable();
  }

  void DropExpiredCancels(base::TimeTicks now) EXCLUSIVE_LOCKS_REQUIRED(lock_) {
    for (auto it = early_cancel_.begin(); it != early_cancel_.end();) {
      if (it->second <= now) {
        it = early_cancel_.erase(it);
      } else {
        ++it;
      }
    }
  }

  bool CanceledBeforeAdmission(std::string_view digest, base::TimeTicks now)
      EXCLUSIVE_LOCKS_REQUIRED(lock_) {
    DropExpiredCancels(now);
    return now < cancel_saturated_until_ || early_cancel_.contains(digest);
  }

  AppsOwnerReply Cancel(std::string_view body) {
    // The signed peer supplies the very same body for the action and its
    // cancellation. Cover a cancellation that reaches a worker first.
    const auto digest = credential::Blake3DocumentHex(body);
    base::AutoLock guard(lock_);
    const auto task = tasks_.find(digest);
    if (task != tasks_.end()) {
      task->second.reset();
    } else {
      const auto now = base::TimeTicks::Now();
      DropExpiredCancels(now);
      // Retain early cancellation beyond the signed permit's maximum
      // 30-second lifetime and 5-second clock skew.
      const auto expires = now + base::Seconds(36);
      if (early_cancel_.size() < 64) {
        early_cancel_.insert_or_assign(digest, expires);
      } else {
        cancel_saturated_until_ = expires;
      }
    }
    return {200, R"({"ok":true,"stopped":true})"};
  }

  AppsOwnerReply Stop() {
    base::AutoLock guard(lock_);
    stop_generation_.fetch_add(1, std::memory_order_relaxed);
    for (auto& [digest, fd] : tasks_) {
      fd.reset();
    }
    return Json(base::DictValue()
                    .Set("ok", true)
                    .Set("stopRequestedActions", static_cast<int>(tasks_.size())));
  }

  AppsOwnerReply Status() {
    if (const auto owner = OwnerStore::OpenForBrowser(); owner) {
      paired_.store(!MacosRevocationPending(owner->coordination()) &&
                        ReadMacosActionAuthority(*owner).has_value(),
                    std::memory_order_relaxed);
    }
    base::AutoLock guard(lock_);
    const bool stopped = std::ranges::any_of(tasks_, [](const auto& entry) {
      return !entry.second.is_valid();
    });
    return Json(base::DictValue()
                    .Set("paired", paired_.load(std::memory_order_relaxed))
                    .Set("activeActions", static_cast<int>(tasks_.size()))
                    .Set("stopRequested", stopped));
  }

  void ReleaseRevocation() {
    base::AutoLock guard(lock_);
    revocation_running_ = false;
  }

  void Finish(const std::string& digest) {
    base::AutoLock guard(lock_);
    tasks_.erase(digest);
  }

  std::atomic<bool> paired_{false};
  std::atomic<uint64_t> stop_generation_{0};
  base::Lock lock_;
  bool revocation_pending_ GUARDED_BY(lock_) = false;
  bool revocation_running_ GUARDED_BY(lock_) = false;
  base::flat_map<std::string, base::ScopedFD> tasks_ GUARDED_BY(lock_);
  base::flat_map<std::string, base::TimeTicks> early_cancel_ GUARDED_BY(lock_);
  base::TimeTicks cancel_saturated_until_ GUARDED_BY(lock_);
};

const scoped_refptr<Dispatcher>& BrowserDispatcher() {
  static const base::NoDestructor<scoped_refptr<Dispatcher>> dispatcher(
      base::MakeRefCounted<Dispatcher>());
  return *dispatcher;
}

}  // namespace

credential::AppsOwnerHandler CreateAppsOwnerHandler() {
  return base::BindRepeating(&Dispatcher::Dispatch,
                             BrowserDispatcher());
}

std::optional<base::ScopedClosureRunner> BeginBrowserMacosRevocation() {
  return BrowserDispatcher()->BeginRevocation();
}

bool MacosRevocationPending(const StateDirectory& coordination) {
  const auto fence = coordination.Read(kRevocationFence, 8);
  return !fence.has_value() || (*fence && **fence != "clear");
}

bool SetMacosRevocationPending(const StateDirectory& coordination,
                              bool pending) {
  return coordination.Replace(kRevocationFence,
                              pending ? "pending" : "clear", 8).has_value();
}

void CompleteBrowserMacosRevocation() {
  BrowserDispatcher()->CompleteRevocation();
}

bool BrowserMacosRevocationPending() {
  return BrowserDispatcher()->RevocationPending();
}

int BrowserMacosActiveActions() {
  return BrowserDispatcher()->ActiveActions();
}

void RequestBrowserAppsStop() {
  BrowserDispatcher()->Dispatch(credential::AppsOwnerOperation::kMacosStop,
                                {}, -1);
}

}  // namespace magican::apps_owner
