// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMPOSER_LINUX_STUDIO_LISTENER_H_
#define CHROME_BROWSER_MAGICAN_COMPOSER_LINUX_STUDIO_LISTENER_H_

#include <cstdint>
#include <optional>
#include <set>
#include <string>

#include "base/time/time.h"

namespace magican::composer {

struct LinuxEngineListener {
  int process_id;
  base::Time process_start;
  std::set<std::string> sockets;
  bool operator==(const LinuxEngineListener&) const = default;
};

// Blocking reads of this browser's kernel network namespace.
std::optional<std::set<std::string>> ReadLinuxListenerSockets(uint16_t port);
std::optional<LinuxEngineListener> ReadLinuxEngineListener(uint16_t port);

}  // namespace magican::composer

#endif  // CHROME_BROWSER_MAGICAN_COMPOSER_LINUX_STUDIO_LISTENER_H_
