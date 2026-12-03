// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/common/importer/imported_encrypted_login.h"

ImportedEncryptedLogin::ImportedEncryptedLogin() = default;
ImportedEncryptedLogin::ImportedEncryptedLogin(const ImportedEncryptedLogin&) =
    default;
ImportedEncryptedLogin::ImportedEncryptedLogin(ImportedEncryptedLogin&&) =
    default;
ImportedEncryptedLogin& ImportedEncryptedLogin::operator=(
    const ImportedEncryptedLogin&) = default;
ImportedEncryptedLogin& ImportedEncryptedLogin::operator=(
    ImportedEncryptedLogin&&) = default;
ImportedEncryptedLogin::~ImportedEncryptedLogin() = default;

bool IsWellFormedEncryptedLogin(const ImportedEncryptedLogin& login) {
  constexpr size_t kPrefixBytes = 3;
  constexpr size_t kAesBlockBytes = 16;
  if (login.origin_url.size() > kMaxEncryptedLoginUrlBytes ||
      login.signon_realm.size() > kMaxEncryptedLoginUrlBytes ||
      login.username.size() > kMaxEncryptedLoginUsernameChars ||
      login.encrypted_password.size() > kMaxEncryptedLoginBlobBytes) {
    return false;
  }
  const size_t blob_size = login.encrypted_password.size();
  return blob_size == 0 || (blob_size > kPrefixBytes &&
                            (blob_size - kPrefixBytes) % kAesBlockBytes == 0);
}
