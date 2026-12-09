// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_admit.h"

#include "chrome/browser/magican/everyday_magic/em_text.h"
#include "chrome/browser/magican/everyday_magic/em_url.h"

namespace magican::em {
namespace {

bool HeaderSafe(std::string_view value, size_t max_chars) {
  if (value.empty() || value.size() > max_chars) {
    return false;
  }
  for (const unsigned char c : value) {
    if (c < 0x20 || c == 0x7F || c == ':') {
      return false;
    }
  }
  return true;
}

}  // namespace

Caller::Caller() = default;

Caller::Caller(Caller&&) = default;

Caller::~Caller() {
  Wipe(&bearer);
  Wipe(&principal);
  Wipe(&workspace);
}

std::optional<Caller> AdmitCaller(GURL origin,
                                  std::string bearer,
                                  std::string principal,
                                  std::string workspace) {
  const bool ok = IsLoopbackEngine(origin) && HeaderSafe(bearer, 16384) &&
                  HeaderSafe(principal, 512) && HeaderSafe(workspace, 512);
  if (!ok) {
    Wipe(&bearer);
    Wipe(&principal);
    Wipe(&workspace);
    return std::nullopt;
  }
  Caller caller;
  caller.origin = std::move(origin);
  caller.bearer = std::move(bearer);
  caller.principal = std::move(principal);
  caller.workspace = std::move(workspace);
  return caller;
}

}  // namespace magican::em
