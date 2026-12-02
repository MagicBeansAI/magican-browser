// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_RUNNER_INTERNAL_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_RUNNER_INTERNAL_H_

#include <memory>
#include <string>

#include "base/files/file_path.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/runtime/container_create.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/host_prerequisites.h"
#include "chrome/browser/magican/runtime/port_check.h"
#include "chrome/browser/magican/runtime/runtime_facts.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "chrome/browser/magican/runtime/setup_runner.h"

// The managed container's approval with its system parts given, so a test
// can drive an install or a replace through approval without Homebrew, a
// container CLI, the keyring or the real port probes. A private header of
// :core: BUILD.gn's `public` list for :core leaves it out, and only
// :unit_tests is a friend. The service calls StartApproveSetup
// (setup_runner.h), which runs this with the system's parts and the
// service's credential broker.
namespace magican::runtime {

// What the managed container's approval runs on besides magician.toml,
// onboarding.json and the data folders under the home. Blocking.
class ContainerSetupHost {
 public:
  virtual ~ContainerSetupHost() = default;
  // install_host_prerequisites' tools, and the runtime install's.
  virtual HostTools& host_tools() = 0;
  // Every port probe of the approval: before anything runs, before and
  // after the key read, before a replace's removal, and the pre-flights.
  virtual PortOps& ports() = 0;
  // DetectContainerTool.
  virtual ContainerTool DetectTool() = 0;
  // ResolveToolProgram.
  virtual base::FilePath ToolProgram(ContainerTool tool) = 0;
  // A CLI of `tool` that runs `program`.
  virtual std::unique_ptr<ContainerCli> MakeCli(
      ContainerTool tool,
      const base::FilePath& program) = 0;
  // ReadManagedContainerKeys.
  virtual base::expected<ManagedContainerKeys, std::string> ReadKeys(
      const base::FilePath& home) = 0;
  // StageManagedContainerCreate.
  virtual base::expected<std::unique_ptr<ContainerCreateStage>, std::string>
  Stage(ContainerCli& cli,
        const base::FilePath& program,
        const RuntimeConfig& config,
        const base::FilePath& home,
        const ManagedContainerKeys& keys) = 0;
  // The wait after the old container's removal.
  virtual void Pause(base::TimeDelta delay) = 0;
  // The credential broker of the LAN opt-in's owner read (LanOwnerRefusal,
  // setup_plan.h). Runs only for a selection with expose_lan.
  virtual const CredentialBroker& broker() = 0;
};

// StartApproveSetup with `facts` in place of ReadRuntimeFacts() and
// `system` for the managed container's system parts. The native install
// still runs on the system's. Blocking.
ApproveStart StartApproveSetupWith(const ApproveSetupArgs& args,
                                   const SetupEmitter& emit,
                                   const RuntimeFacts& facts,
                                   ContainerSetupHost& system);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_SETUP_RUNNER_INTERNAL_H_
