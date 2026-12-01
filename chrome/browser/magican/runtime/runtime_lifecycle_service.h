// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_LIFECYCLE_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_LIFECYCLE_SERVICE_H_

#include <optional>
#include <string>

#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "base/task/sequenced_task_runner.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/lifecycle_commands.h"
#include "chrome/browser/magican/runtime/port_check.h"
#include "chrome/browser/magican/runtime/read_coalescer.h"

namespace network {
class SharedURLLoaderFactory;
}  // namespace network

namespace magican::runtime {

// The browser's port of Tauri's get_status, start/stop/restart_container
// (native and container placements), check_ports and free_ports. UI thread.
//
// Commands that change state run on one sequence, one at a time: another
// answers "busy". get_status and check_ports only read, and run as their own
// pool tasks, so a slow launchctl or container CLI never holds them up.
// Every child process runs under a watchdog (tool_runner.h).
//
// At most one get_status and one check_ports are in flight, for every page
// together: a request that comes while one runs gets that one's answer
// (self r1 m4), so no page can start lsof, ps or a container CLI without
// bound. A get_status that joins another uses the first caller's URL loader
// factory for its health checks.
class RuntimeLifecycleService {
 public:
  // A Tauri command's Ok value (null for Ok(())) or its error string.
  using Result = base::expected<base::Value, std::string>;

  // What a command answers, and what the page learns about ports.
  struct Reply {
    Reply();
    explicit Reply(Result result);
    Reply(Reply&&);
    Reply& operator=(Reply&&);
    ~Reply();

    // A copy, for a read answered to more than one caller.
    Reply Clone() const;

    Result result;
    // A port check the page has now seen: check_ports' answer, or a
    // start's pre-check that Tauri emits as `port-conflict`. Its pids are
    // the only ones a later free_ports from the page may signal (D6 = B).
    std::optional<PortConflicts> port_check;
    // Tell the page `port-conflict` with `port_check`, as Tauri's
    // app.emit("port-conflict") (commands.rs:1778,1792).
    bool emit_port_conflict = false;
  };
  using ReplyCallback = base::OnceCallback<void(Reply)>;

  static RuntimeLifecycleService& GetInstance();

  RuntimeLifecycleService(const RuntimeLifecycleService&) = delete;
  RuntimeLifecycleService& operator=(const RuntimeLifecycleService&) = delete;

  // The caller has already applied DecideInvoke. `url_loader_factory` runs
  // get_status's health checks. `to_free` is free_ports' list, already cut
  // down to the page's last port check. A state-changing command also needs
  // the runtime-lifecycle owner marker to name the browser.
  void Run(LifecycleCommand command,
           scoped_refptr<network::SharedURLLoaderFactory> url_loader_factory,
           PortConflicts to_free,
           ReplyCallback callback);

 private:
  friend class base::NoDestructor<RuntimeLifecycleService>;

  RuntimeLifecycleService();
  ~RuntimeLifecycleService();

  void OnCommandDone(ReplyCallback callback, Reply reply);
  void OnStatusRead(Reply reply);
  void OnPortCheckRead(Reply reply);

  SEQUENCE_CHECKER(sequence_checker_);
  const scoped_refptr<base::SequencedTaskRunner> task_runner_;
  bool busy_ = false;
  ReadCoalescer<Reply> status_reads_;
  ReadCoalescer<Reply> port_check_reads_;
  base::WeakPtrFactory<RuntimeLifecycleService> weak_factory_{this};
};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_LIFECYCLE_SERVICE_H_
