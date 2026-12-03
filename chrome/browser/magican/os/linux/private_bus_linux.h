// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_PRIVATE_BUS_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_PRIVATE_BUS_LINUX_H_

#include <memory>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "dbus/error.h"

namespace dbus {
class Bus;
class MethodCall;
class ObjectPath;
class Response;
class Signal;
}  // namespace dbus

// The private session-bus helper of the Linux session (P7-linux L1). Built
// only with use_dbus.
namespace magican::os {

// One blocking D-Bus method call's result. `response` is null on failure;
// `error_name` is then the D-Bus error name, or empty when the call never
// reached the bus. Never log `response`: it can hold a secret.
struct BusCallOutcome {
  BusCallOutcome();
  BusCallOutcome(BusCallOutcome&&);
  BusCallOutcome& operator=(BusCallOutcome&&);
  ~BusCallOutcome();

  std::unique_ptr<dbus::Response> response;
  std::string error_name;
  bool timed_out = false;
};

// A private connection to the user's session bus, owned by one blocking
// caller (a MayBlock worker). The connection lives on its own sequence, with
// that sequence as both origin and D-Bus thread, so the caller may block on a
// call while a signal is still delivered there. It never shares the
// browser's D-Bus thread, so a stuck service cannot stall the browser.
// Destruction shuts the connection down (ShutdownAndBlock) and waits for it.
//
// It writes nothing a peer controls to any log. Method calls go through a
// libdbus pending call, not ObjectProxy::CallMethodAndBlock (which logs a
// failed call's raw error message) nor Bus::SendWithReplyAndBlock (which
// logs a slow call's object path). Signals go through a filter of its own,
// not ObjectProxy (which VLOGs every signal it receives), and its match rule
// holds only fixed names and the daemon-assigned sender.
//
// Every method blocks the caller. Never use it on the UI or IO thread. The
// caller's task needs base::MayBlock(); a caller in a ThreadPool task also
// needs base::WithBaseSyncPrimitives().
class PrivateSessionBus {
 public:
  // Runs on the bus sequence. Tests return a dbus::MockBus.
  using BusFactory = base::RepeatingCallback<scoped_refptr<dbus::Bus>()>;
  // Tests only: answers method calls in place of the connection. Runs on the
  // bus sequence, with destination and path already set on the call.
  using CallHook = base::RepeatingCallback<
      base::expected<std::unique_ptr<dbus::Response>, dbus::Error>(
          dbus::MethodCall*)>;
  // Receives a matching signal on the bus sequence. The signal is valid only
  // during the call; the callback must only touch thread-safe state.
  using SignalCallback = base::RepeatingCallback<void(dbus::Signal*)>;

  // Null when there is no session bus (no DBUS_SESSION_BUS_ADDRESS, the
  // daemon is gone) or the connection did not open in time. If supplied,
  // on_disconnect runs on the bus sequence when the session bus disconnects.
  static std::unique_ptr<PrivateSessionBus> Connect(
      BusFactory factory = BusFactory(),
      CallHook call_hook = CallHook(),
      base::OnceClosure on_disconnect = {});

  PrivateSessionBus(const PrivateSessionBus&) = delete;
  PrivateSessionBus& operator=(const PrivateSessionBus&) = delete;
  ~PrivateSessionBus();

  // A blocking method call to `destination` (a well-known or unique bus
  // name) at `path`. `timeout` bounds the call; a bus sequence that does not
  // answer within it plus a margin gives `timed_out`. A failure logs
  // nothing; only the error name comes back.
  BusCallOutcome Call(std::string_view destination,
                      const dbus::ObjectPath& path,
                      std::unique_ptr<dbus::MethodCall> call,
                      base::TimeDelta timeout);

  // This connection's unique bus name (":1.42"), or empty when it is gone.
  // Portal request paths are derived from it (P7-linux L8).
  std::string ConnectionName();

  // Delivers `interface_name`.`signal_name` signals from the bus daemon or
  // a unique sender at `path` to `callback` until StopWatchingSignal or
  // destruction. One watch at a time. False when the match rule could not
  // be added.
  bool WatchSignal(std::string_view sender,
                   const dbus::ObjectPath& path,
                   const std::string& interface_name,
                   const std::string& signal_name,
                   SignalCallback callback);
  void StopWatchingSignal();

 private:
  class Core;

  explicit PrivateSessionBus(scoped_refptr<Core> core);

  const scoped_refptr<Core> core_;
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_PRIVATE_BUS_LINUX_H_
