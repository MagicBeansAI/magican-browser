// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_LINUX_WORKSPACE_TAPE_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_LINUX_WORKSPACE_TAPE_H_

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/values.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::startup {

// The display and request state for one admitted Workspace task and run.
// Frame and paging selectors are issued by scoped engine projections.
class LinuxWorkspaceTape {
 public:
  LinuxWorkspaceTape(std::string task, std::string execution);
  ~LinuxWorkspaceTape();
  LinuxWorkspaceTape(const LinuxWorkspaceTape&) = delete;
  LinuxWorkspaceTape& operator=(const LinuxWorkspaceTape&) = delete;

  const std::string& task() const { return task_; }
  const std::string& execution() const { return execution_; }

  std::string Snapshot(const base::DictValue& panel,
                       const base::ListValue& observations);
  std::string PagePath(std::string_view before_json) const;
  std::string Page(const credential::InboundHttp& response);
  std::string FramePath(std::string_view observation,
                        std::string_view frame_execution) const;
  static std::string Frame(const credential::InboundHttp& response);

  struct KeepRequest {
    std::string path;
    std::string body;
    bool exact;
  };
  std::optional<KeepRequest> PrepareKeep(std::string_view json) const;
  static std::string KeepReply(const credential::InboundHttp& response,
                               std::string_view execution,
                               bool exact);

 private:
  using FrameKey = std::pair<std::string, std::string>;
  base::ListValue ProjectObservations(const base::ListValue& observations);

  const std::string task_;
  const std::string execution_;
  // A redaction is sticky for the life of this Tape, including across pages.
  std::map<FrameKey, bool> previews_;
  std::optional<FrameKey> next_before_;
  bool finished_ = false;
  bool exact_available_ = false;
};

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_LINUX_WORKSPACE_TAPE_H_
