// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_FACTS_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_FACTS_H_

#include <optional>

#include "base/files/file_path.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/settings/settings_document.h"

namespace magican::runtime {

// What get_status and the commands read from disk and the environment.
struct RuntimeFacts {
  RuntimeFacts();
  RuntimeFacts(const RuntimeFacts&);
  RuntimeFacts(RuntimeFacts&&);
  RuntimeFacts& operator=(const RuntimeFacts&);
  RuntimeFacts& operator=(RuntimeFacts&&);
  ~RuntimeFacts();

  Placement placement() const;

  base::FilePath home;
  RuntimeConfig config;
  // magician.toml exists. Tauri picks its container runtime only after the
  // first run, which is "no config file" (main.rs:679,823-828,884-890), so
  // without the file get_status answers NoRuntime.
  bool config_file_exists = false;
  // magician.toml was read and `config` is what it says, not the defaults
  // ParseRuntimeConfig falls back to (ParseRuntimeConfigStrictly). A
  // missing file reads as the empty document and loads. Self c1-2050 r1
  // m5: recreate_loopback refuses a file that does not.
  bool config_loads = false;
  std::optional<settings::UpdatePreferences> updates;
  bool installed_by_desktop = false;
  std::optional<bool> env_manage;
};

// Reads the facts. Blocking.
RuntimeFacts ReadRuntimeFacts();

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_FACTS_H_
