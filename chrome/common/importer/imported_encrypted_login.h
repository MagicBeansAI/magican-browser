// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_IMPORTER_IMPORTED_ENCRYPTED_LOGIN_H_
#define CHROME_COMMON_IMPORTER_IMPORTED_ENCRYPTED_LOGIN_H_

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

// One row of a Chromium-family browser's `logins` table, password still
// encrypted. The import process reads these and hands them to the browser
// process, which alone can decrypt them after the user's consent. The import
// process never holds a key.
struct ImportedEncryptedLogin {
  ImportedEncryptedLogin();
  ImportedEncryptedLogin(const ImportedEncryptedLogin&);
  ImportedEncryptedLogin(ImportedEncryptedLogin&&);
  ImportedEncryptedLogin& operator=(const ImportedEncryptedLogin&);
  ImportedEncryptedLogin& operator=(ImportedEncryptedLogin&&);
  ~ImportedEncryptedLogin();

  std::string origin_url;
  std::string signon_realm;
  std::u16string username;
  // The `password_value` blob as stored ("v10" + ciphertext on macOS).
  std::vector<uint8_t> encrypted_password;
  // A "never save" entry: counted and skipped, never imported.
  bool blocked_by_user = false;
  // Chromium's PasswordForm::Scheme as stored (0 is an HTML form).
  int32_t scheme = 0;
  // The newest of the row's last-used, password-modified and created times,
  // in microseconds since 1601 (0 if unknown). When the source has several
  // rows for one site and username, the newest wins.
  int64_t recency = 0;
};

// Caps on one row, enforced by the import process and again by the browser
// (the import process is not sandboxed, but it is not trusted with this
// either). Longer rows are not real logins.
inline constexpr size_t kMaxEncryptedLoginUrlBytes = 4096;
inline constexpr size_t kMaxEncryptedLoginUsernameChars = 4096;
inline constexpr size_t kMaxEncryptedLoginBlobBytes = 4096;

// True if `login` fits the caps and its blob is empty ("never save" and
// federated rows) or has the shape of a "v10" blob: three prefix bytes plus a
// whole, non-zero number of 16-byte AES blocks.
bool IsWellFormedEncryptedLogin(const ImportedEncryptedLogin& login);

#endif  // CHROME_COMMON_IMPORTER_IMPORTED_ENCRYPTED_LOGIN_H_
