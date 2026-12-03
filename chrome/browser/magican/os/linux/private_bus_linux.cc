// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/private_bus_linux.h"

#include <dbus/dbus.h>

#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/memory/ptr_util.h"
#include "base/memory/ref_counted.h"
#include "base/strings/strcat.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/types/expected.h"
#include "dbus/bus.h"
#include "dbus/error.h"
#include "dbus/message.h"
#include "dbus/object_path.h"

namespace magican::os {

namespace {

// Opening the connection, adding a match rule and closing are quick local
// operations. A bus sequence that misses these is treated as no bus.
constexpr base::TimeDelta kSetupLimit = base::Seconds(10);
// How long past a call's own D-Bus timeout the caller waits for the bus
// sequence before it gives up on the result.
constexpr base::TimeDelta kCallMargin = base::Seconds(5);

// Signalled by the bus sequence once a posted task has run. Reference
// counted so a caller that stops waiting leaves nothing dangling.
class Completion : public base::RefCountedThreadSafe<Completion> {
 public:
  Completion() = default;
  Completion(const Completion&) = delete;
  Completion& operator=(const Completion&) = delete;

  base::WaitableEvent event{base::WaitableEvent::ResetPolicy::MANUAL,
                            base::WaitableEvent::InitialState::NOT_SIGNALED};

 private:
  friend class base::RefCountedThreadSafe<Completion>;
  ~Completion() = default;
};

void RunAndSignal(base::OnceClosure task, scoped_refptr<Completion> done) {
  std::move(task).Run();
  done->event.Signal();
}

// Runs `task` on `runner` and waits up to `limit`. False when the task was
// not posted or did not finish in time; `task` must then own all it touches.
bool RunOnBusSequence(base::SequencedTaskRunner& runner,
                      base::OnceClosure task,
                      base::TimeDelta limit) {
  auto done = base::MakeRefCounted<Completion>();
  if (!runner.PostTask(FROM_HERE,
                       base::BindOnce(&RunAndSignal, std::move(task), done))) {
    return false;
  }
  return done->event.TimedWait(limit);
}

// Written on the bus sequence before the completion is signalled, read by
// the caller only after a successful wait.
template <typename T>
class Slot : public base::RefCountedThreadSafe<Slot<T>> {
 public:
  Slot() = default;
  Slot(const Slot&) = delete;
  Slot& operator=(const Slot&) = delete;

  T value{};

 private:
  friend class base::RefCountedThreadSafe<Slot<T>>;
  ~Slot() = default;
};

// One watched signal. Owned by Core on the bus sequence; libdbus holds a raw
// pointer to it as the filter's user data until RemoveFilterFunction.
struct SignalWatch {
  std::string sender;
  dbus::ObjectPath path;
  std::string interface_name;
  std::string signal_name;
  PrivateSessionBus::SignalCallback callback;
};

// Runs on the bus sequence during dispatch. Matches the signal itself, the
// path and the sender, and logs nothing.
DBusHandlerResult FilterSignal(DBusConnection* /*connection*/,
                               DBusMessage* message,
                               void* user_data) {
  auto* watch = static_cast<SignalWatch*>(user_data);
  if (!dbus_message_is_signal(message, watch->interface_name.c_str(),
                              watch->signal_name.c_str()) ||
      !dbus_message_has_path(message, watch->path.value().c_str()) ||
      !dbus_message_has_sender(message, watch->sender.c_str())) {
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
  }
  // FromRawMessage adopts a reference; the dispatcher keeps its own.
  dbus_message_ref(message);
  std::unique_ptr<dbus::Signal> signal = dbus::Signal::FromRawMessage(message);
  watch->callback.Run(signal.get());
  return DBUS_HANDLER_RESULT_HANDLED;
}

}  // namespace

BusCallOutcome::BusCallOutcome() = default;
BusCallOutcome::BusCallOutcome(BusCallOutcome&&) = default;
BusCallOutcome& BusCallOutcome::operator=(BusCallOutcome&&) = default;
BusCallOutcome::~BusCallOutcome() = default;

// The bus and everything that touches it. `bus` is used only on `runner`.
class PrivateSessionBus::Core : public base::RefCountedThreadSafe<Core> {
 public:
  Core()
      : runner(base::ThreadPool::CreateSequencedTaskRunner(
            {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
             base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN})) {}
  Core(const Core&) = delete;
  Core& operator=(const Core&) = delete;

  void Open(BusFactory factory,
            CallHook hook,
            base::OnceClosure on_disconnect,
            scoped_refptr<Slot<bool>> connected) {
    call_hook = std::move(hook);
    if (factory) {
      bus = factory.Run();
    } else {
      dbus::Bus::Options options;
      options.bus_type = dbus::Bus::SESSION;
      options.connection_type = dbus::Bus::PRIVATE;
      // Without this a lost session bus is fatal. Later calls just fail.
      options.disconnected_callback =
          on_disconnect ? std::move(on_disconnect) : base::DoNothing();
      bus = base::MakeRefCounted<dbus::Bus>(std::move(options));
    }
    connected->value = bus && bus->Connect();
  }

  void Close() {
    StopWatch();
    if (bus) {
      bus->ShutdownAndBlock();
      bus.reset();
    }
  }

  void Call(std::string destination,
            dbus::ObjectPath path,
            std::unique_ptr<dbus::MethodCall> call,
            base::TimeDelta timeout,
            scoped_refptr<Slot<BusCallOutcome>> outcome) {
    if (!bus || !call->SetDestination(destination) || !call->SetPath(path)) {
      return;
    }
    if (call_hook) {
      base::expected<std::unique_ptr<dbus::Response>, dbus::Error> result =
          call_hook.Run(call.get());
      if (result.has_value()) {
        outcome->value.response = std::move(result.value());
      } else {
        outcome->value.error_name = result.error().name();
      }
      return;
    }
    // A libdbus pending call, blocked on here. Neither
    // ObjectProxy::CallMethodAndBlock (logs a failure's raw message) nor
    // Bus::SendWithReplyAndBlock (logs a slow call's object path, which the
    // peer chose) is used, so nothing the peer controls reaches a log.
    DBusPendingCall* pending = nullptr;
    bus->SendWithReply(call->raw_message(), &pending,
                       static_cast<int>(timeout.InMilliseconds()));
    if (!pending) {
      // The connection is gone.
      return;
    }
    // A timeout completes the call with a synthesized NoReply error.
    dbus_pending_call_block(pending);
    DBusMessage* reply = dbus_pending_call_steal_reply(pending);
    dbus_pending_call_unref(pending);
    if (!reply) {
      return;
    }
    if (dbus_message_get_type(reply) == DBUS_MESSAGE_TYPE_ERROR) {
      const char* name = dbus_message_get_error_name(reply);
      outcome->value.error_name = name ? name : "";
      dbus_message_unref(reply);
      return;
    }
    if (dbus_message_get_type(reply) != DBUS_MESSAGE_TYPE_METHOD_RETURN) {
      dbus_message_unref(reply);
      return;
    }
    // Adopts the reply.
    outcome->value.response = dbus::Response::FromRawMessage(reply);
  }

  void Name(scoped_refptr<Slot<std::string>> name) {
    if (bus) {
      name->value = bus->GetConnectionName();
    }
  }

  void Watch(std::string sender,
             dbus::ObjectPath path,
             std::string interface_name,
             std::string signal_name,
             SignalCallback callback,
             scoped_refptr<Slot<bool>> watching) {
    if (!bus || watch || !bus->SetUpAsyncOperations()) {
      return;
    }
    // Only fixed names and the daemon-assigned sender: Bus::AddMatch logs
    // a rule it cannot add, so no peer-chosen path goes in it. The filter
    // checks the path.
    std::string rule = base::StrCat(
        {"type='signal',sender='", sender, "',interface='", interface_name,
         "',member='", signal_name, "'"});
    dbus::Error error;
    bus->AddMatch(rule, &error);
    if (error.IsValid()) {
      return;
    }
    watch = std::make_unique<SignalWatch>(
        SignalWatch{std::move(sender), std::move(path),
                    std::move(interface_name), std::move(signal_name),
                    std::move(callback)});
    match_rule = std::move(rule);
    bus->AddFilterFunction(&FilterSignal, watch.get());
    watching->value = true;
  }

  void StopWatch() {
    if (!bus || !watch) {
      return;
    }
    bus->RemoveFilterFunction(&FilterSignal, watch.get());
    dbus::Error error;
    bus->RemoveMatch(match_rule, &error);
    watch.reset();
    match_rule.clear();
  }

  const scoped_refptr<base::SequencedTaskRunner> runner;
  scoped_refptr<dbus::Bus> bus;
  CallHook call_hook;
  std::unique_ptr<SignalWatch> watch;
  std::string match_rule;

 private:
  friend class base::RefCountedThreadSafe<Core>;
  ~Core() = default;
};

// static
std::unique_ptr<PrivateSessionBus> PrivateSessionBus::Connect(
    BusFactory factory,
    CallHook call_hook,
    base::OnceClosure on_disconnect) {
  auto core = base::MakeRefCounted<Core>();
  auto connected = base::MakeRefCounted<Slot<bool>>();
  const bool finished = RunOnBusSequence(
      *core->runner,
      base::BindOnce(&Core::Open, core, std::move(factory),
                     std::move(call_hook), std::move(on_disconnect), connected),
      kSetupLimit);
  if (!finished || !connected->value) {
    // Shut down whatever opened, on the bus sequence, without waiting.
    core->runner->PostTask(FROM_HERE, base::BindOnce(&Core::Close, core));
    return nullptr;
  }
  return base::WrapUnique(new PrivateSessionBus(std::move(core)));
}

PrivateSessionBus::PrivateSessionBus(scoped_refptr<Core> core)
    : core_(std::move(core)) {}

PrivateSessionBus::~PrivateSessionBus() {
  RunOnBusSequence(*core_->runner, base::BindOnce(&Core::Close, core_),
                   kSetupLimit);
}

BusCallOutcome PrivateSessionBus::Call(std::string_view destination,
                                       const dbus::ObjectPath& path,
                                       std::unique_ptr<dbus::MethodCall> call,
                                       base::TimeDelta timeout) {
  auto outcome = base::MakeRefCounted<Slot<BusCallOutcome>>();
  const bool finished = RunOnBusSequence(
      *core_->runner,
      base::BindOnce(&Core::Call, core_, std::string(destination), path,
                     std::move(call), timeout, outcome),
      timeout + kCallMargin);
  if (!finished) {
    BusCallOutcome late;
    late.timed_out = true;
    return late;
  }
  return std::move(outcome->value);
}

std::string PrivateSessionBus::ConnectionName() {
  auto name = base::MakeRefCounted<Slot<std::string>>();
  if (!RunOnBusSequence(*core_->runner,
                        base::BindOnce(&Core::Name, core_, name),
                        kSetupLimit)) {
    return std::string();
  }
  return name->value;
}

bool PrivateSessionBus::WatchSignal(std::string_view sender,
                                    const dbus::ObjectPath& path,
                                    const std::string& interface_name,
                                    const std::string& signal_name,
                                    SignalCallback callback) {
  auto watching = base::MakeRefCounted<Slot<bool>>();
  const bool finished = RunOnBusSequence(
      *core_->runner,
      base::BindOnce(&Core::Watch, core_, std::string(sender), path,
                     interface_name, signal_name, std::move(callback),
                     watching),
      kSetupLimit);
  return finished && watching->value;
}

void PrivateSessionBus::StopWatchingSignal() {
  RunOnBusSequence(*core_->runner, base::BindOnce(&Core::StopWatch, core_),
                   kSetupLimit);
}

}  // namespace magican::os
