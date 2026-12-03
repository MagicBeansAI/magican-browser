// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/private_bus_linux.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/memory/ptr_util.h"
#include "base/memory/ref_counted.h"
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

void NoteConnected(scoped_refptr<Slot<bool>> connected,
                   const std::string& /*interface_name*/,
                   const std::string& /*signal_name*/,
                   bool success) {
  connected->value = success;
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

  void Open(BusFactory factory, scoped_refptr<Slot<bool>> connected) {
    if (factory) {
      bus = factory.Run();
    } else {
      dbus::Bus::Options options;
      options.bus_type = dbus::Bus::SESSION;
      options.connection_type = dbus::Bus::PRIVATE;
      // Without this a lost session bus is fatal. Later calls just fail.
      options.disconnected_callback = base::DoNothing();
      bus = base::MakeRefCounted<dbus::Bus>(std::move(options));
    }
    connected->value = bus && bus->Connect();
  }

  void Close() {
    if (bus) {
      bus->ShutdownAndBlock();
      bus.reset();
    }
  }

  void Call(std::string service,
            dbus::ObjectPath path,
            std::unique_ptr<dbus::MethodCall> call,
            base::TimeDelta timeout,
            scoped_refptr<Slot<BusCallOutcome>> outcome) {
    if (!bus || !call->SetDestination(service) || !call->SetPath(path)) {
      return;
    }
    // Straight to the bus, not through ObjectProxy::CallMethodAndBlock: the
    // proxy logs a failed call's raw error message, which the service
    // writes and may echo caller data into. Only the error name is kept.
    base::expected<std::unique_ptr<dbus::Response>, dbus::Error> result =
        bus->SendWithReplyAndBlock(call->raw_message(),
                                   static_cast<int>(timeout.InMilliseconds()));
    if (result.has_value()) {
      outcome->value.response = std::move(result.value());
    } else {
      outcome->value.error_name = result.error().name();
    }
  }

  void ConnectSignal(std::string service,
                     dbus::ObjectPath path,
                     std::string interface_name,
                     std::string signal_name,
                     dbus::ObjectProxy::SignalCallback callback,
                     scoped_refptr<Slot<bool>> connected) {
    if (!bus) {
      return;
    }
    dbus::ObjectProxy* proxy = bus->GetObjectProxy(service, path);
    if (!proxy) {
      return;
    }
    // This bus has no separate D-Bus thread, so ConnectToSignal adds the
    // match rule and runs the connected callback before it returns.
    proxy->ConnectToSignal(interface_name, signal_name, std::move(callback),
                           base::BindOnce(&NoteConnected, connected));
  }

  const scoped_refptr<base::SequencedTaskRunner> runner;
  scoped_refptr<dbus::Bus> bus;

 private:
  friend class base::RefCountedThreadSafe<Core>;
  ~Core() = default;
};

// static
std::unique_ptr<PrivateSessionBus> PrivateSessionBus::Connect(
    BusFactory factory) {
  auto core = base::MakeRefCounted<Core>();
  auto connected = base::MakeRefCounted<Slot<bool>>();
  const bool finished = RunOnBusSequence(
      *core->runner,
      base::BindOnce(&Core::Open, core, std::move(factory), connected),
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

BusCallOutcome PrivateSessionBus::Call(std::string_view service,
                                       const dbus::ObjectPath& path,
                                       std::unique_ptr<dbus::MethodCall> call,
                                       base::TimeDelta timeout) {
  auto outcome = base::MakeRefCounted<Slot<BusCallOutcome>>();
  const bool finished = RunOnBusSequence(
      *core_->runner,
      base::BindOnce(&Core::Call, core_, std::string(service), path,
                     std::move(call), timeout, outcome),
      timeout + kCallMargin);
  if (!finished) {
    BusCallOutcome late;
    late.timed_out = true;
    return late;
  }
  return std::move(outcome->value);
}

bool PrivateSessionBus::ConnectToSignal(
    std::string_view service,
    const dbus::ObjectPath& path,
    const std::string& interface_name,
    const std::string& signal_name,
    dbus::ObjectProxy::SignalCallback callback) {
  auto connected = base::MakeRefCounted<Slot<bool>>();
  const bool finished = RunOnBusSequence(
      *core_->runner,
      base::BindOnce(&Core::ConnectSignal, core_, std::string(service), path,
                     interface_name, signal_name, std::move(callback),
                     connected),
      kSetupLimit);
  return finished && connected->value;
}

}  // namespace magican::os
