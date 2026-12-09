// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/lifecycle_message_handler.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/scoped_refptr.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "chrome/browser/magican/runtime/desktop_config.h"
#include "chrome/browser/magican/runtime/env_file.h"
#include "chrome/browser/magican/runtime/runtime_facts.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "chrome/browser/magican/runtime/setup_runner.h"
#include "chrome/browser/magican/runtime/uninstall_plan.h"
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
    base::span<const LifecycleCommand> allowed,
    base::span<const SetupPlacement> placements,
    OpenHandoff open_handoff)
    : LifecycleMessageHandler(page_url, allowed, placements, open_handoff,
                              Options{}) {}

LifecycleMessageHandler::LifecycleMessageHandler(
    const GURL& page_url,
    base::span<const LifecycleCommand> allowed,
    base::span<const SetupPlacement> placements,
    OpenHandoff open_handoff,
    Options options)
    : page_origin_(url::Origin::Create(page_url)),
      allowed_(allowed.begin(), allowed.end()),
      placements_(placements.begin(), placements.end()),
      open_handoff_(open_handoff),
      options_(options) {
  DCHECK(options_.message);
}

LifecycleMessageHandler::~LifecycleMessageHandler() = default;

void LifecycleMessageHandler::RegisterMessages() {
  web_ui()->RegisterMessageCallback(
      options_.message,
      base::BindRepeating(&LifecycleMessageHandler::HandleInvoke,
                          base::Unretained(this)));
}

void LifecycleMessageHandler::OnJavascriptDisallowed() {
  // A reload or navigation drops the replies still in flight, and the next
  // page starts without a port check.
  weak_factory_.InvalidateWeakPtrs();
  last_port_check_.clear();
  start_continuation_.Clear();
}

content::RenderFrameHost* LifecycleMessageHandler::PageFrame() {
  content::RenderFrameHost* frame = web_ui()->GetRenderFrameHost();
  if (!frame || frame != web_ui()->GetWebContents()->GetPrimaryMainFrame() ||
      !frame->GetLastCommittedOrigin().IsSameOriginWith(page_origin_)) {
    return nullptr;
  }
  // Only the document the page owns, when it shares its origin: an invoke
  // from any other is left without an answer, as one from no page is.
  if (options_.path && frame->GetLastCommittedURL().path() != options_.path) {
    return nullptr;
  }
  return frame;
}

void LifecycleMessageHandler::HandleInvoke(const base::ListValue& args) {
  content::RenderFrameHost* frame = PageFrame();
  // Without the page's frame or a callback id there is no one to answer.
  if (!frame || args.empty() || !args[0].is_string()) {
    // Any invoke other than the granted start ends the continuation.
    start_continuation_.Clear();
    return;
  }
  AllowJavascript();
  base::Value callback_id = args[0].Clone();
  if (args.size() < 2 || args.size() > 3 || !args[1].is_string()) {
    start_continuation_.Clear();
    RejectJavascriptCallback(
        callback_id,
        base::Value(InvokeRefusalText(InvokeRefusal::kNotAvailable)));
    return;
  }
  const base::Value* command_args = args.size() == 3 ? &args[2] : nullptr;
  const auto command = DecideInvoke(
      args[1].GetString(), command_args, allowed_, placements_,
      [frame] { return frame->ConsumeTransientUserActivation(); },
      start_continuation_, base::TimeTicks::Now());
  if (!command.has_value()) {
    RejectJavascriptCallback(callback_id,
                             base::Value(InvokeRefusalText(command.error())));
    return;
  }
  scoped_refptr<network::SharedURLLoaderFactory> factory =
      web_ui()
          ->GetWebContents()
          ->GetBrowserContext()
          ->GetDefaultStoragePartition()
          ->GetURLLoaderFactoryForBrowserProcess();
  switch (*command) {
    case LifecycleCommand::kFinishSetup:
      HandleFinishSetup(callback_id, command_args);
      return;
    case LifecycleCommand::kRestartWithNewConfig: {
      // DecideInvoke has checked the arguments.
      std::optional<DesktopConfig> config =
          ParseRestartWithNewConfigArgs(command_args);
      if (!config) {
        RejectJavascriptCallback(
            callback_id,
            base::Value(InvokeRefusalText(InvokeRefusal::kBadArguments)));
        return;
      }
      RuntimeLifecycleService::GetInstance().RunRestartWithNewConfig(
          std::move(*config),
          base::BindOnce(&LifecycleMessageHandler::OnResult,
                         weak_factory_.GetWeakPtr(), std::move(callback_id)));
      return;
    }
    case LifecycleCommand::kUninstall: {
      // DecideInvoke has checked the arguments.
      const std::optional<UninstallRequest> request =
          ParseUninstallArgs(command_args);
      if (!request) {
        RejectJavascriptCallback(
            callback_id,
            base::Value(InvokeRefusalText(InvokeRefusal::kBadArguments)));
        return;
      }
      RuntimeLifecycleService::GetInstance().Uninstall(
          std::move(*request),
          base::BindOnce(&LifecycleMessageHandler::OnUninstallResult,
                         weak_factory_.GetWeakPtr(), std::move(callback_id)));
      return;
    }
    case LifecycleCommand::kGetUninstallDataPaths:
      RuntimeLifecycleService::GetInstance().GetUninstallDataPaths(
          base::BindOnce(&LifecycleMessageHandler::OnResult,
                         weak_factory_.GetWeakPtr(), std::move(callback_id)));
      return;
    case LifecycleCommand::kGetEnvironmentSnapshot:
      RuntimeLifecycleService::GetInstance().GetEnvironmentSnapshot(
          base::BindOnce(&LifecycleMessageHandler::OnResult,
                         weak_factory_.GetWeakPtr(), std::move(callback_id)));
      return;
    case LifecycleCommand::kSaveEnvironmentValue: {
      // DecideInvoke has checked the arguments.
      std::optional<EnvValueEdit> edit =
          ParseSaveEnvironmentValueArgs(command_args);
      if (!edit) {
        RejectJavascriptCallback(
            callback_id,
            base::Value(InvokeRefusalText(InvokeRefusal::kBadArguments)));
        return;
      }
      RuntimeLifecycleService::GetInstance().SaveEnvironmentValue(
          std::move(*edit),
          base::BindOnce(&LifecycleMessageHandler::OnResult,
                         weak_factory_.GetWeakPtr(), std::move(callback_id)));
      return;
    }
    case LifecycleCommand::kPerformUpdate: {
      // DecideInvoke has checked the arguments. app and all still re-parse
      // the offer, as save_environment_value re-parses its edit.
      const std::optional<UpdateType> type =
          ParseUpdateTypeArgs(command_args);
      std::optional<AppUpdateOfferMatch> app_offer;
      if (type && *type != UpdateType::kContainer) {
        app_offer = ParseAppUpdateOfferArgs(command_args);
      }
      if (!type || (*type != UpdateType::kContainer && !app_offer)) {
        RejectJavascriptCallback(
            callback_id,
            base::Value(InvokeRefusalText(InvokeRefusal::kBadArguments)));
        return;
      }
      RuntimeLifecycleService::GetInstance().RunUpdate(
          *type, std::move(factory), std::move(app_offer),
          base::BindOnce(&LifecycleMessageHandler::OnResult,
                         weak_factory_.GetWeakPtr(), std::move(callback_id)));
      return;
    }
    case LifecycleCommand::kPerformAppUpdate: {
      std::optional<AppUpdateOfferMatch> offer =
          ParseAppUpdateOfferArgs(command_args);
      if (!offer || !command_args || !command_args->is_dict() ||
          command_args->GetDict().size() != 4) {
        RejectJavascriptCallback(
            callback_id,
            base::Value(InvokeRefusalText(InvokeRefusal::kBadArguments)));
        return;
      }
      RuntimeLifecycleService::GetInstance().ApplyOfferedAppUpdate(
          std::move(*offer), std::move(factory),
          base::BindOnce(&LifecycleMessageHandler::OnResult,
                         weak_factory_.GetWeakPtr(), std::move(callback_id)));
      return;
    }
    case LifecycleCommand::kGetSetupOptions:
    case LifecycleCommand::kApplySetupSelection:
    case LifecycleCommand::kApproveSetup:
      RuntimeLifecycleService::GetInstance().RunSetup(
          *command, command_args, std::move(factory),
          base::BindRepeating(&LifecycleMessageHandler::OnSetupEvent,
                              weak_factory_.GetWeakPtr()),
          base::BindOnce(&LifecycleMessageHandler::OnResult,
                         weak_factory_.GetWeakPtr(), std::move(callback_id)));
      return;
    case LifecycleCommand::kGetStatus:
    case LifecycleCommand::kStartContainer:
    case LifecycleCommand::kStopContainer:
    case LifecycleCommand::kRestartContainer:
    case LifecycleCommand::kCheckPorts:
    case LifecycleCommand::kFreePorts:
    case LifecycleCommand::kActivateOnboarding:
    case LifecycleCommand::kCheckForUpdates:
    case LifecycleCommand::kRecreateLoopback:
      break;
  }
  PortConflicts to_free;
  if (*command == LifecycleCommand::kFreePorts) {
    // DecideInvoke has checked the arguments. D6 = B: only the holders this
    // page's last port check found on the ports it names (C1 15:30), which
    // one free_ports spends.
    const std::optional<std::vector<uint16_t>> ports =
        ParseFreePortsArgs(command_args);
    if (ports) {
      to_free = ConflictsForPorts(*ports, last_port_check_);
    }
    last_port_check_.clear();
  }
  RuntimeLifecycleService::GetInstance().Run(
      *command, std::move(factory), std::move(to_free),
      base::BindOnce(*command == LifecycleCommand::kFreePorts
                         ? &LifecycleMessageHandler::OnFreePortsResult
                         : &LifecycleMessageHandler::OnResult,
                     weak_factory_.GetWeakPtr(), std::move(callback_id)));
}

void LifecycleMessageHandler::OnFreePortsResult(
    base::Value callback_id,
    RuntimeLifecycleService::Reply reply) {
  // Before the page sees the answer, so the start it sends next finds the
  // grant. free_ports answers the ports still blocked; Settings starts only
  // when there are none (Settings.svelte:1256-1260).
  start_continuation_.OnFreePortsAnswered(
      IsJavascriptAllowed() && PageFrame() && reply.result.has_value() &&
          reply.result->is_list() && reply.result->GetList().empty(),
      base::TimeTicks::Now());
  OnResult(std::move(callback_id), std::move(reply));
}

void LifecycleMessageHandler::OnUninstallResult(
    base::Value callback_id,
    RuntimeLifecycleService::Reply reply) {
  if (!IsJavascriptAllowed() || !PageFrame()) {
    return;
  }
  // The container, image or data may be gone, so the page needs setup
  // again. Tauri emits before it answers, and only after run_cleanup ran
  // (commands.rs:1546-1552). The tray update there is P2-06's.
  if (reply.result.has_value()) {
    FireWebUIListener(kNeedsSetupEvent, base::Value());
  }
  OnResult(std::move(callback_id), std::move(reply));
}

void LifecycleMessageHandler::OnResult(base::Value callback_id,
                                       RuntimeLifecycleService::Reply reply) {
  if (!IsJavascriptAllowed() || !PageFrame()) {
    return;
  }
  if (reply.port_check) {
    last_port_check_ = std::move(*reply.port_check);
    if (reply.emit_port_conflict) {
      // Before the reply, as Tauri emits before it returns the error.
      FireWebUIListener(kPortConflictEvent, PortCheckToValue(last_port_check_));
    }
  }
  if (reply.result.has_value()) {
    ResolveJavascriptCallback(callback_id, *reply.result);
  } else {
    RejectJavascriptCallback(callback_id, base::Value(reply.result.error()));
  }
}

void LifecycleMessageHandler::HandleFinishSetup(const base::Value& callback_id,
                                                const base::Value* args) {
  // DecideInvoke has checked the arguments.
  if (!ParseFinishSetupArgs(args)) {
    RejectJavascriptCallback(
        callback_id,
        base::Value(InvokeRefusalText(InvokeRefusal::kBadArguments)));
    return;
  }
  // Tauri's capabilitiesCompleted ran complete_onboarding (setup.rs:247-257,
  // onboarding.rs:1056-1081): after the model test it set a completed flag
  // in onboarding.json that only Desktop's own wizard read. The browser has
  // no reader of that flag, and the model test runs on the server's own
  // /setup after this handoff. So the flag changes nothing here: either
  // value hands off the same way, and nothing is marked complete unchecked.
  //
  // Tauri opens Settings, then closes the setup window (setup.rs:258-267).
  // The browser hands off to the configured server's own /setup instead
  // (C1, 3 Dec 00:10, answer 2): sign-in and client onboarding run there,
  // on the server's origin, from its client projection. magician.toml is
  // read off the UI thread.
  if (!open_handoff_) {
    ResolveJavascriptCallback(callback_id, base::Value());
    web_ui()->GetWebContents()->ClosePage();
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce([] { return SetupHandoffUrl(ReadRuntimeFacts().config); }),
      base::BindOnce(&LifecycleMessageHandler::OnHandoffUrl,
                     weak_factory_.GetWeakPtr(), callback_id.Clone()));
}

void LifecycleMessageHandler::OnHandoffUrl(base::Value callback_id, GURL url) {
  if (!IsJavascriptAllowed() || !PageFrame()) {
    return;
  }
  ResolveJavascriptCallback(callback_id, base::Value());
  // SetupHandoffUrl is an HTTP(S) origin from a magician.toml that loaded,
  // or the loopback default; anything else only closes the page.
  if (url.is_valid() && url.SchemeIsHTTPOrHTTPS()) {
    open_handoff_(web_ui()->GetWebContents(), url);
  }
  web_ui()->GetWebContents()->ClosePage();
}

void LifecycleMessageHandler::OnSetupEvent(std::string event,
                                           base::Value payload) {
  if (!IsJavascriptAllowed() || !PageFrame()) {
    return;
  }
  FireWebUIListener(event, payload);
}

}  // namespace magican::runtime
