// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_password_import_session.h"

#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/scoped_refptr.h"
#include "base/test/task_environment.h"
#include "base/test/test_future.h"
#include "chrome/browser/importer/chromium_password_decryptor.h"
#include "chrome/common/importer/chromium_import_test_util.h"
#include "chrome/common/importer/imported_encrypted_login.h"
#include "components/affiliations/core/browser/fake_affiliation_service.h"
#include "components/password_manager/core/browser/password_form.h"
#include "components/password_manager/core/browser/password_store/password_form_converters.h"
#include "components/password_manager/core/browser/password_store/test_password_store.h"
#include "components/password_manager/core/browser/password_string.h"
#include "components/password_manager/core/browser/ui/saved_passwords_presenter.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace {

using Outcome = ChromiumPasswordImportSession::Outcome;
using Summary = ChromiumPasswordImportSession::Summary;
using importer::SafeStorageKey;
using importer::SafeStorageKeyStatus;
using password_manager::IsAccountStore;
using password_manager::PasswordForm;
using password_manager::TestPasswordStore;

constexpr char kKeychainPassword[] = "fixture keychain password";
constexpr int32_t kHtml = 0;
constexpr int32_t kBasic = 1;

class ChromiumPasswordImportSessionTest : public testing::Test {
 protected:
  void SetUp() override {
    profile_store_->Init();
    account_store_->Init();
  }

  void TearDown() override {
    session_.reset();
    account_store_->ShutdownOnUIThread();
    profile_store_->ShutdownOnUIThread();
    task_environment_.RunUntilIdle();
  }

  void CreateSession(ChromiumPasswordImportSession::KeyReader key_reader) {
    session_ = std::make_unique<ChromiumPasswordImportSession>(
        std::make_unique<password_manager::SavedPasswordsPresenter>(
            &affiliation_service_, profile_store_, account_store_),
        std::move(key_reader), summaries_.GetRepeatingCallback());
  }

  // Counts its runs, so tests can tell whether the keychain was touched.
  ChromiumPasswordImportSession::KeyReader KeyFromKeychainPassword() {
    return base::BindOnce(
        [](std::atomic<int>* reads)
            -> base::expected<SafeStorageKey, SafeStorageKeyStatus> {
          ++*reads;
          return importer::DeriveSafeStorageKey(
              base::as_byte_span(std::string(kKeychainPassword)));
        },
        base::Unretained(&key_reads_));
  }

  ChromiumPasswordImportSession::KeyReader KeyError(
      SafeStorageKeyStatus status) {
    return base::BindOnce(
        [](std::atomic<int>* reads, SafeStorageKeyStatus status)
            -> base::expected<SafeStorageKey, SafeStorageKeyStatus> {
          ++*reads;
          return base::unexpected(status);
        },
        base::Unretained(&key_reads_), status);
  }

  static ImportedEncryptedLogin Login(
      std::string url,
      std::u16string username,
      std::string_view password,
      std::string_view keychain_password = kKeychainPassword) {
    const std::array<uint8_t, 16> key =
        importer::test::DeriveSafeStorageKeyForTesting(keychain_password);
    ImportedEncryptedLogin login;
    login.origin_url = url;
    login.signon_realm = url;
    login.username = std::move(username);
    login.encrypted_password =
        importer::test::EncryptV10ForTesting(key, password);
    login.scheme = kHtml;
    return login;
  }

  void SaveExisting(const std::string& url,
                    const std::u16string& username,
                    const std::u16string& password) {
    PasswordForm form;
    form.url = GURL(url);
    form.signon_realm = url;
    form.username_value = username;
    form.password_value =
        password_manager::PasswordString(std::u16string(password));
    form.in_store = PasswordForm::Store::kProfileStore;
    profile_store_->AddLogin(password_manager::FromPasswordForm(form));
    task_environment_.RunUntilIdle();
  }

  std::vector<PasswordForm> SavedFor(const std::string& signon_realm) {
    TestPasswordStore::PasswordMap all =
        password_manager::GetAllLoginsSync(profile_store_.get());
    auto it = all.find(signon_realm);
    return it == all.end() ? std::vector<PasswordForm>() : it->second;
  }

  base::test::TaskEnvironment task_environment_;
  affiliations::FakeAffiliationService affiliation_service_;
  scoped_refptr<TestPasswordStore> profile_store_ =
      base::MakeRefCounted<TestPasswordStore>(IsAccountStore(false));
  scoped_refptr<TestPasswordStore> account_store_ =
      base::MakeRefCounted<TestPasswordStore>(IsAccountStore(true));
  base::test::TestFuture<const Summary&> summaries_;
  std::atomic<int> key_reads_{0};
  std::unique_ptr<ChromiumPasswordImportSession> session_;
};

TEST_F(ChromiumPasswordImportSessionTest, ImportsDecryptedRowsSkipsTheRest) {
  CreateSession(KeyFromKeychainPassword());

  ImportedEncryptedLogin blocked = Login("https://never.example/", u"", "");
  blocked.blocked_by_user = true;
  blocked.encrypted_password.clear();
  ImportedEncryptedLogin basic_auth =
      Login("https://intranet.example/", u"me", "basic-pw");
  basic_auth.scheme = kBasic;
  ImportedEncryptedLogin federated = Login("https://fed.example/", u"me", "");
  federated.encrypted_password.clear();
  ImportedEncryptedLogin other_key =
      Login("https://other.example/", u"me", "other-pw", "another keychain");

  session_->OnEncryptedLogins({
      Login("https://a.example/", u"alice", "pw-a"),
      blocked,
      basic_auth,
      federated,
      other_key,
      // The same login from the account database.
      Login("https://a.example/", u"alice", "pw-a"),
  });
  Summary summary = summaries_.Take();

  EXPECT_EQ(Outcome::kImported, summary.outcome);
  EXPECT_EQ(6u, summary.rows_read);
  EXPECT_EQ(1u, summary.blocklisted_skipped);
  EXPECT_EQ(2u, summary.unsupported_skipped);
  EXPECT_EQ(1u, summary.undecryptable);
  EXPECT_EQ(1u, summary.duplicates_in_source);
  EXPECT_EQ(1u, summary.imported);
  EXPECT_FALSE(summary.offer_csv_fallback);
  EXPECT_EQ(1, key_reads_);

  std::vector<PasswordForm> saved = SavedFor("https://a.example/");
  ASSERT_EQ(1u, saved.size());
  EXPECT_EQ(u"alice", saved[0].username_value);
  EXPECT_TRUE(saved[0].password_value == std::u16string(u"pw-a"));
  EXPECT_TRUE(SavedFor("https://intranet.example/").empty());
  EXPECT_TRUE(SavedFor("https://never.example/").empty());
}

TEST_F(ChromiumPasswordImportSessionTest, EveryKeychainOutcomeSkipsWithCsv) {
  const struct {
    SafeStorageKeyStatus status;
    Outcome expected;
  } cases[] = {
      {SafeStorageKeyStatus::kDenied, Outcome::kSkippedKeychainDenied},
      {SafeStorageKeyStatus::kNotFound, Outcome::kSkippedNoKey},
      {SafeStorageKeyStatus::kLocked, Outcome::kSkippedKeychainLocked},
      {SafeStorageKeyStatus::kError, Outcome::kSkippedKeychainError},
  };
  for (const auto& test_case : cases) {
    CreateSession(KeyError(test_case.status));
    session_->OnEncryptedLogins({Login("https://a.example/", u"alice", "pw")});
    Summary summary = summaries_.Take();
    EXPECT_EQ(test_case.expected, summary.outcome);
    EXPECT_TRUE(summary.offer_csv_fallback);
    EXPECT_EQ(0u, summary.imported);
    EXPECT_TRUE(SavedFor("https://a.example/").empty());
    session_.reset();
  }
}

TEST_F(ChromiumPasswordImportSessionTest, NothingImportableNeverReadsKey) {
  CreateSession(KeyFromKeychainPassword());
  ImportedEncryptedLogin blocked = Login("https://never.example/", u"", "");
  blocked.blocked_by_user = true;
  session_->OnEncryptedLogins({blocked});
  Summary summary = summaries_.Take();
  EXPECT_EQ(Outcome::kNothingToImport, summary.outcome);
  EXPECT_EQ(1u, summary.blocklisted_skipped);
  task_environment_.RunUntilIdle();
  EXPECT_EQ(0, key_reads_);
}

TEST_F(ChromiumPasswordImportSessionTest, NoRowsAtAll) {
  CreateSession(KeyFromKeychainPassword());
  session_->OnSourceReadFinished(/*read_failed=*/false);
  EXPECT_EQ(Outcome::kNothingToImport, summaries_.Take().outcome);
  EXPECT_EQ(0, key_reads_);

  CreateSession(KeyFromKeychainPassword());
  session_->OnSourceReadFinished(/*read_failed=*/true);
  EXPECT_EQ(Outcome::kSourceUnreadable, summaries_.Take().outcome);
  EXPECT_EQ(0, key_reads_);
}

TEST_F(ChromiumPasswordImportSessionTest, WrongKeyDecryptsNothing) {
  CreateSession(KeyFromKeychainPassword());
  session_->OnEncryptedLogins(
      {Login("https://a.example/", u"alice", "pw", "a different password")});
  Summary summary = summaries_.Take();
  // A wrong key can, rarely, unpad garbage; either way nothing correct lands.
  if (summary.outcome == Outcome::kNothingDecrypted) {
    EXPECT_EQ(1u, summary.undecryptable);
    EXPECT_TRUE(summary.offer_csv_fallback);
  }
  for (const PasswordForm& form : SavedFor("https://a.example/")) {
    EXPECT_FALSE(form.password_value == std::u16string(u"pw"));
  }
}

TEST_F(ChromiumPasswordImportSessionTest,
       ConflictsGoToTheUserWithoutPasswords) {
  SaveExisting("https://a.example/", u"alice", u"old-pw");
  CreateSession(KeyFromKeychainPassword());

  session_->OnEncryptedLogins({Login("https://a.example/", u"alice", "new-pw"),
                               Login("https://b.example/", u"bob", "pw-b")});
  Summary conflicts = summaries_.Take();
  ASSERT_EQ(Outcome::kConflicts, conflicts.outcome);
  ASSERT_EQ(1u, conflicts.conflicts.size());
  EXPECT_EQ("alice", conflicts.conflicts[0].username);
  EXPECT_TRUE(conflicts.conflicts[0].password.empty());
  // Nothing written while the user decides.
  EXPECT_TRUE(SavedFor("https://b.example/").empty());

  session_->ResolveConflicts({conflicts.conflicts[0].id});
  Summary done = summaries_.Take();
  EXPECT_EQ(Outcome::kImported, done.outcome);
  EXPECT_TRUE(done.conflicts.empty());

  std::vector<PasswordForm> a = SavedFor("https://a.example/");
  ASSERT_EQ(1u, a.size());
  EXPECT_TRUE(a[0].password_value == std::u16string(u"new-pw"));
  ASSERT_EQ(1u, SavedFor("https://b.example/").size());
}

TEST_F(ChromiumPasswordImportSessionTest, KeepingSavedPasswordOnConflict) {
  SaveExisting("https://a.example/", u"alice", u"old-pw");
  CreateSession(KeyFromKeychainPassword());
  session_->OnEncryptedLogins(
      {Login("https://a.example/", u"alice", "new-pw")});
  ASSERT_EQ(Outcome::kConflicts, summaries_.Take().outcome);

  // Out-of-range ids are ignored rather than trusted.
  session_->ResolveConflicts({42, -1});
  EXPECT_EQ(Outcome::kImported, summaries_.Take().outcome);
  std::vector<PasswordForm> a = SavedFor("https://a.example/");
  ASSERT_EQ(1u, a.size());
  EXPECT_TRUE(a[0].password_value == std::u16string(u"old-pw"));
}

TEST_F(ChromiumPasswordImportSessionTest,
       IdenticalSavedPasswordIsNotAConflict) {
  SaveExisting("https://a.example/", u"alice", u"same-pw");
  CreateSession(KeyFromKeychainPassword());
  session_->OnEncryptedLogins(
      {Login("https://a.example/", u"alice", "same-pw")});
  Summary summary = summaries_.Take();
  EXPECT_EQ(Outcome::kImported, summary.outcome);
  EXPECT_EQ(1u, SavedFor("https://a.example/").size());
}

TEST_F(ChromiumPasswordImportSessionTest, OnlyFirstBatchCounts) {
  CreateSession(KeyFromKeychainPassword());
  session_->OnEncryptedLogins({Login("https://a.example/", u"alice", "pw-a")});
  EXPECT_EQ(Outcome::kImported, summaries_.Take().outcome);
  session_->OnEncryptedLogins({Login("https://b.example/", u"bob", "pw-b")});
  session_->OnSourceReadFinished(true);
  task_environment_.RunUntilIdle();
  EXPECT_FALSE(summaries_.IsReady());
  EXPECT_TRUE(SavedFor("https://b.example/").empty());
  EXPECT_EQ(1, key_reads_);
}

}  // namespace
