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
#include "dbus/object_proxy.h"

namespace dbus {
class Bus;
class MethodCall;
class ObjectPath;
class Response;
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
// Every method blocks the caller. Never use it on the UI or IO thread. The
// caller's task needs base::MayBlock(); a caller in a ThreadPool task also
// needs base::WithBaseSyncPrimitives().
class PrivateSessionBus {
 public:
  // Runs on the bus sequence. Tests return a dbus::MockBus.
  using BusFactory = base::RepeatingCallback<scoped_refptr<dbus::Bus>()>;

  // Null when there is no session bus (no DBUS_SESSION_BUS_ADDRESS, the
  // daemon is gone) or the connection did not open in time.
  static std::unique_ptr<PrivateSessionBus> Connect(
      BusFactory factory = BusFactory());

  PrivateSessionBus(const PrivateSessionBus&) = delete;
  PrivateSessionBus& operator=(const PrivateSessionBus&) = delete;
  ~PrivateSessionBus();

  // A blocking method call to `service` at `path`. `timeout` bounds the
  // call; a bus sequence that does not answer within it plus a margin gives
  // `timed_out`. It goes straight to Bus::SendWithReplyAndBlock, so a
  // failure logs nothing: ObjectProxy::CallMethodAndBlock would log the
  // service's raw error message, which may carry caller data. Only the
  // error name comes back.
  BusCallOutcome Call(std::string_view service,
                      const dbus::ObjectPath& path,
                      std::unique_ptr<dbus::MethodCall> call,
                      base::TimeDelta timeout);

  // Connects `callback` to a signal and waits for the match rule. `callback`
  // runs on the bus sequence, so it must only touch thread-safe state. The
  // connection lasts as long as this object.
  bool ConnectToSignal(std::string_view service,
                       const dbus::ObjectPath& path,
                       const std::string& interface_name,
                       const std::string& signal_name,
                       dbus::ObjectProxy::SignalCallback callback);

 private:
  class Core;

  explicit PrivateSessionBus(scoped_refptr<Core> core);

  const scoped_refptr<Core> core_;
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_PRIVATE_BUS_LINUX_H_
