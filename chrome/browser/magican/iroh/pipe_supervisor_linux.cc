// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <utility>

#include "base/task/thread_pool.h"
#include "chrome/browser/magican/iroh/pipe_supervisor.h"

// The Linux PipeSupervisor (P7-linux L12). The macOS one runs the signed
// "Magican Iroh Helper.app" over a SecCode-checked socket. Linux has no
// helper app and no iroh helper binary yet (design-C1impl-p7-linux.md §2: no
// Magican Helper on Linux), so every request reports the same
// "helper_unavailable" a macOS browser reports when its helper cannot start,
// and the Edge peer route is simply not offered. Edge's HTTPS route works.
namespace magican::iroh {

VerifiedPipeLease::VerifiedPipeLease(base::ScopedFD reservation,
                                     GURL effective_origin,
                                     std::string server_id,
                                     std::string peer_node_id,
                                     uint64_t generation)
    : reservation_(std::move(reservation)),
      effective_origin_(std::move(effective_origin)),
      server_id_(std::move(server_id)),
      peer_node_id_(std::move(peer_node_id)),
      generation_(generation) {}

VerifiedPipeLease::~VerifiedPipeLease() = default;

PipeSupervisor::PipeSupervisor()
    : worker_tasks_(base::ThreadPool::CreateSequencedTaskRunner({})) {}

PipeSupervisor::~PipeSupervisor() = default;

void PipeSupervisor::GetIdentity(bool, IdentityReply reply) {
  std::move(reply).Run({}, "helper_unavailable");
}

void PipeSupervisor::Open(PipeTarget, RouteObserver observer) {
  observer.Run(nullptr, "helper_unavailable");
}

void PipeSupervisor::Stop() {}

}  // namespace magican::iroh
