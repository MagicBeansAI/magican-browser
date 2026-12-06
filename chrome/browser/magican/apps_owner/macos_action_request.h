// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_ACTION_REQUEST_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_ACTION_REQUEST_H_

#include <stddef.h>
#include <stdint.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/flat_map.h"
#include "base/files/file_path.h"
#include "base/values.h"

namespace magican::apps_owner {

// Produced by the verified active pairing, including the native approval
// receipt and its authenticated application identities.
struct MacosActionAuthority {
  std::array<uint8_t, 32> key;
  std::string key_id;
  std::string host_identity_digest;
  std::string owner_profile_digest;
  std::string owner_implementation_digest;
  std::string cua_binary_digest;
  base::FilePath cua_binary;
  std::string tcc_policy_digest;
  uint64_t tcc_epoch;
  base::flat_map<std::string, std::string> app_identities;
};

struct MacosActionRequest {
  enum class Kind {
    kLaunch,
    kFocus,
    kObserveWindow,
    kObserveApplication,
    kClickElement,
    kTypeText,
    kPressKey,
    kScrollElement,
    kDragElements,
  };

  Kind kind;
  std::string_view cua_verb;
  std::string bundle_id;
  std::optional<int> pid;
  std::optional<uint32_t> window_id;
  base::DictValue arguments;
  std::vector<uint32_t> element_indexes;
  int drag_scale_millis = 0;
  std::string nonce;
  std::string effect_digest;
  std::optional<std::string> observation_fence_digest;
  size_t observation_fence_limit = 0;
  size_t result_limit = 0;
  size_t evidence_limit = 0;
  int64_t expires_at_ms = 0;
};

bool IsMacosProtectedApplication(std::string_view bundle_id);

// Authenticates the exact v2 request and lowers its closed action. This
// does not perform I/O. Observation-bound actions still require rebinding on
// the live owner snapshot, and every action requires durable nonce admission.
std::optional<MacosActionRequest> VerifyMacosActionRequest(
    std::string_view body,
    const MacosActionAuthority& authority,
    int64_t now_ms);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_ACTION_REQUEST_H_
