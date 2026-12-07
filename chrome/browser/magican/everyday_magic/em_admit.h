// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_ADMIT_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_ADMIT_H_

#include <optional>
#include <string>

#include "url/gurl.h"

class GURL;

namespace magican::em {

// One admitted browser caller. The engine derives the scope from the
// credential; the headers must name that same scope or the engine answers
// 403 scope_mismatch. Built only from the browser's verified session, never
// from the renderer.
struct Caller {
  GURL origin;
  std::string bearer;
  std::string principal;
  std::string workspace;

  Caller() = default;
  Caller(const Caller&) = delete;
  Caller& operator=(const Caller&) = delete;
  Caller(Caller&&) = default;
  Caller& operator=(Caller&&) = default;
  ~Caller();
};

// nullopt wipes `bearer`. The origin must be a literal loopback engine.
// The bearer and both scope labels must be header-safe (no controls, no
// CR, LF or colon) and non-empty.
std::optional<Caller> AdmitCaller(GURL origin,
                                  std::string bearer,
                                  std::string principal,
                                  std::string workspace);

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_ADMIT_H_
