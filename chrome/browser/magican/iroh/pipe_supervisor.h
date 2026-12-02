// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_IROH_PIPE_SUPERVISOR_H_
#define CHROME_BROWSER_MAGICAN_IROH_PIPE_SUPERVISOR_H_

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "base/files/scoped_file.h"
#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "url/gurl.h"

namespace magican::edge {
class EdgePipeBrowserTest;
}

namespace magican::iroh {

// A trusted native selection from an authenticated reach and its paired key.
struct PipeTarget {
  std::string server_id;
  std::string peer_node_id;
  std::string paired_local_key;
  std::vector<std::string> direct;
  std::vector<std::string> relays;

  bool operator==(const PipeTarget&) const = default;
};

// Native authority for exactly one connected helper generation. Consumers
// keep this handle until their requests and callbacks have drained.
class VerifiedPipeLease : public base::RefCountedThreadSafe<VerifiedPipeLease> {
 public:
  const GURL& effective_origin() const { return effective_origin_; }
  const std::string& server_id() const { return server_id_; }
  const std::string& peer_node_id() const { return peer_node_id_; }
  uint64_t generation() const { return generation_; }
  bool IsLive() const { return live_.load(); }

 private:
  friend class base::RefCountedThreadSafe<VerifiedPipeLease>;
  friend class PipeSupervisor;
  friend class edge::EdgePipeBrowserTest;

  VerifiedPipeLease(base::ScopedFD reservation,
                    GURL effective_origin,
                    std::string server_id,
                    std::string peer_node_id,
                    uint64_t generation);
  ~VerifiedPipeLease();

  std::atomic_bool live_{true};
  const base::ScopedFD reservation_;
  const GURL effective_origin_;
  const std::string server_id_;
  const std::string peer_node_id_;
  const uint64_t generation_;
};

// Owns the selected native route. The caller destroys or stops it when its
// profile, pairing, or selected route changes. All public calls are on UI.
class PipeSupervisor {
 public:
  using IdentityReply =
      base::OnceCallback<void(std::string peer_key, std::string error)>;
  using RouteObserver =
      base::RepeatingCallback<void(scoped_refptr<VerifiedPipeLease> lease,
                                   std::string error)>;

  PipeSupervisor();
  PipeSupervisor(const PipeSupervisor&) = delete;
  PipeSupervisor& operator=(const PipeSupervisor&) = delete;
  ~PipeSupervisor();

  // Setup alone may provision. A missing key on a paired open is an error.
  void GetIdentity(bool provision, IdentityReply reply);
  // Stop the current selection before opening a different route.
  void Open(PipeTarget target, RouteObserver observer);
  // Invalidate before notifying the consumer, then release the supervisor's
  // reservation. Outstanding network work holds its own lease reference.
  void Stop();

 private:
  bool StartControl(base::ScopedFD& worker);
  void OnIdentity(std::string peer_key, std::string error);
  void OnRouteEvent(base::ScopedFD reservation,
                    uint16_t port,
                    std::string error);
  void ResetRoute();

  const scoped_refptr<base::SequencedTaskRunner> worker_tasks_;
  uint64_t generation_ = 0;
  PipeTarget target_;
  base::ScopedFD control_;
  scoped_refptr<VerifiedPipeLease> lease_;
  RouteObserver observer_;
  IdentityReply pending_identity_;
  base::WeakPtrFactory<PipeSupervisor> weak_factory_{this};
};

}  // namespace magican::iroh

#endif  // CHROME_BROWSER_MAGICAN_IROH_PIPE_SUPERVISOR_H_
