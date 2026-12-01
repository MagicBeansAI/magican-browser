// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_LIFECYCLE_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_LIFECYCLE_SERVICE_H_

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "base/task/sequenced_task_runner.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/launch_agent_mac.h"
#include "chrome/browser/magican/runtime/lifecycle_commands.h"
#include "chrome/browser/magican/runtime/runtime_status.h"

namespace network {
class SharedURLLoaderFactory;
}  // namespace network

namespace magican::runtime {

// The browser's port of Tauri's get_status and the native start, stop and
// restart commands. UI thread. Every file read and every launchctl run is on
// one sequence. One state-changing command at a time: another answers
// "busy". get_status is never refused as busy, and it queues behind a
// running command on the same sequence.
class RuntimeLifecycleService {
 public:
  // A Tauri command's Ok value (null for Ok(())) or its error string.
  using Result = base::expected<base::Value, std::string>;
  using ResultCallback = base::OnceCallback<void(Result)>;

  static RuntimeLifecycleService& GetInstance();

  RuntimeLifecycleService(const RuntimeLifecycleService&) = delete;
  RuntimeLifecycleService& operator=(const RuntimeLifecycleService&) = delete;

  // The caller has already applied DecideInvoke. `url_loader_factory` runs
  // get_status's health checks. A state-changing command also needs the
  // runtime-lifecycle owner marker to name the browser.
  void Run(LifecycleCommand command,
           scoped_refptr<network::SharedURLLoaderFactory> url_loader_factory,
           ResultCallback callback);

 private:
  friend class base::NoDestructor<RuntimeLifecycleService>;

  // What get_status reads from disk and the environment.
  struct Facts {
    RuntimeConfig config;
    bool installed_by_desktop = false;
    std::optional<bool> env_manage;
  };

  RuntimeLifecycleService();
  ~RuntimeLifecycleService();

  static Facts ReadFacts();
  static LaunchAgentResult RunNativeCommand(LifecycleCommand command);

  void OnFacts(scoped_refptr<network::SharedURLLoaderFactory> factory,
               ResultCallback callback,
               Facts facts);
  void OnHealth(Placement placement,
                RuntimeConfig config,
                ResultCallback callback,
                std::vector<std::pair<int, bool>> results);
  void OnCommandDone(ResultCallback callback, LaunchAgentResult result);

  SEQUENCE_CHECKER(sequence_checker_);
  const scoped_refptr<base::SequencedTaskRunner> task_runner_;
  bool busy_ = false;
  base::WeakPtrFactory<RuntimeLifecycleService> weak_factory_{this};
};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_LIFECYCLE_SERVICE_H_
