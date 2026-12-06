// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_STORE_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_STORE_H_

#include <stdint.h>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "chrome/browser/magican/startup/startup_types.h"

namespace magican::startup {

// Durable metadata and ciphertext. A fresh process may read this and still
// must not treat it as display authority.
struct StartupRecord {
  std::string profile_nonce;
  uint64_t epoch = 0;
  std::string key_id;
  std::string installation_id;
  std::string ciphertext;
  bool has_scope = false;
  std::string principal;
  std::string workspace;
};

// Keyed by a stable profile id, not by the Profile pointer. Write returns
// false without changing the previous record.
class StartupStore {
 public:
  virtual ~StartupStore() = default;
  virtual std::optional<StartupRecord> Read(std::string_view profile_id) = 0;
  virtual bool Write(std::string_view profile_id,
                     const StartupRecord& record) = 0;
};

// Encrypts with the qualified platform key. Decrypt is not used to paint:
// a saved view exists only after AcceptGrant for this process.
class StartupCipher {
 public:
  virtual ~StartupCipher() = default;
  virtual KeyStatus status() const = 0;
  virtual std::optional<std::string> Encrypt(std::string_view plaintext) = 0;
  virtual std::optional<std::string> Decrypt(std::string_view ciphertext) = 0;
};

// Process cipher. Starts unqualified. Install takes a 32-byte AES-256-GCM
// key. Decrypt does not paint a saved view.
class SealingCipher : public StartupCipher {
 public:
  SealingCipher();
  ~SealingCipher() override;

  KeyStatus status() const override;
  std::optional<std::string> Encrypt(std::string_view plaintext) override;
  std::optional<std::string> Decrypt(std::string_view ciphertext) override;
  void Install(KeyKind kind, std::string key_id, std::vector<uint8_t> key);

 private:
  KeyStatus status_;
  std::vector<uint8_t> key_;
};

class MemoryStartupStore : public StartupStore {
 public:
  MemoryStartupStore();
  ~MemoryStartupStore() override;

  std::optional<StartupRecord> Read(std::string_view profile_id) override;
  bool Write(std::string_view profile_id, const StartupRecord& record) override;

  const StartupRecord* Find(std::string_view profile_id) const;

 private:
  std::map<std::string, StartupRecord, std::less<>> records_;
};

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_STORE_H_
