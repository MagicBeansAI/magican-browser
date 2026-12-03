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
#include "base/strings/string_number_conversions.h"
#include "base/test/bind.h"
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
#include "components/user_data_importer/common/importer_data_types.h"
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

  static user_data_importer::SourceProfile Source() {
    user_data_importer::SourceProfile source;
    source.importer_type = user_data_importer::TYPE_CHROMIUM;
    source.browser_id = "chrome";
    source.profile_dir = "Default";
    return source;
  }

  // Never dereferenced: sessions only compare target profile pointers.
  const Profile* Target() const {
    return reinterpret_cast<const Profile*>(&target_marker_);
  }

  void CreateSession(ChromiumPasswordImportSession::KeyReader key_reader) {
    session_ = ChromiumPasswordImportSession::CreateForTesting(
        std::make_unique<password_manager::SavedPasswordsPresenter>(
            &affiliation_service_, profile_store_, account_store_),
        std::move(key_reader), Source(), Target(),
        summaries_.GetRepeatingCallback());
  }

  void BlockSiteInTarget(const std::string& url) {
    PasswordForm form;
    form.url = GURL(url);
    form.signon_realm = url;
    form.blocked_by_user = true;
    form.in_store = PasswordForm::Store::kProfileStore;
    profile_store_->AddLogin(password_manager::FromPasswordForm(form));
    task_environment_.RunUntilIdle();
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
  int target_marker_ = 0;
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
  // This key/ciphertext pair fails the padding check (verified outside
  // Chromium).
  EXPECT_EQ(Outcome::kSkippedWrongKey, summary.outcome);
  EXPECT_EQ(1u, summary.undecryptable);
  EXPECT_TRUE(summary.offer_csv_fallback);
  EXPECT_TRUE(SavedFor("https://a.example/").empty());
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

TEST_F(ChromiumPasswordImportSessionTest, ManyFailuresMeanWrongKey) {
  CreateSession(KeyFromKeychainPassword());
  std::vector<ImportedEncryptedLogin> logins;
  // Six rows under the right key, four under another one: more than
  // kMaxUndecryptableRows fail, so the key is not trusted at all.
  for (int i = 0; i < 6; ++i) {
    logins.push_back(Login("https://ok" + base::NumberToString(i) + ".example/",
                           u"me", "good-pw"));
  }
  for (int i = 0; i < 4; ++i) {
    logins.push_back(
        Login("https://bad" + base::NumberToString(i) + ".example/", u"me",
              "pw", "another keychain"));
  }
  session_->OnEncryptedLogins(logins);
  Summary summary = summaries_.Take();
  EXPECT_EQ(Outcome::kSkippedWrongKey, summary.outcome);
  EXPECT_TRUE(summary.offer_csv_fallback);
  EXPECT_EQ(0u, summary.imported);
  EXPECT_TRUE(SavedFor("https://ok0.example/").empty());
}

TEST_F(ChromiumPasswordImportSessionTest, SameLoginTwiceKeepsNewest) {
  CreateSession(KeyFromKeychainPassword());
  ImportedEncryptedLogin older = Login("https://a.example/", u"alice", "old");
  older.recency = 100;
  ImportedEncryptedLogin newer = Login("https://a.example/", u"alice", "new");
  newer.recency = 200;
  session_->OnEncryptedLogins({newer, older});
  Summary summary = summaries_.Take();
  EXPECT_EQ(Outcome::kImported, summary.outcome);
  EXPECT_EQ(1u, summary.duplicates_in_source);
  std::vector<PasswordForm> saved = SavedFor("https://a.example/");
  ASSERT_EQ(1u, saved.size());
  EXPECT_TRUE(saved[0].password_value == std::u16string(u"new"));
}

TEST_F(ChromiumPasswordImportSessionTest, UnreadableNewestLoginKeepsOlderCopy) {
  CreateSession(KeyFromKeychainPassword());
  ImportedEncryptedLogin older = Login("https://a.example/", u"alice", "old");
  older.recency = 100;
  ImportedEncryptedLogin newer = Login("https://a.example/", u"alice", "new");
  newer.recency = 200;
  newer.encrypted_password.front() = 'x';
  session_->OnEncryptedLogins(
      {older, newer, Login("https://b.example/", u"bob", "other")});
  Summary summary = summaries_.Take();
  EXPECT_EQ(Outcome::kImported, summary.outcome);
  EXPECT_EQ(1u, summary.duplicates_in_source);
  EXPECT_EQ(0u, summary.undecryptable);
  EXPECT_EQ(2u, summary.imported);
  EXPECT_EQ(1, key_reads_);
  std::vector<PasswordForm> saved = SavedFor("https://a.example/");
  ASSERT_EQ(1u, saved.size());
  EXPECT_TRUE(saved[0].password_value == std::u16string(u"old"));
}

TEST_F(ChromiumPasswordImportSessionTest, TargetNeverSaveListIsHonoured) {
  BlockSiteInTarget("https://never.example/");
  CreateSession(KeyFromKeychainPassword());
  session_->OnEncryptedLogins({Login("https://never.example/", u"me", "pw"),
                               Login("https://a.example/", u"alice", "pw-a")});
  Summary summary = summaries_.Take();
  EXPECT_EQ(Outcome::kImported, summary.outcome);
  EXPECT_EQ(1u, summary.blocked_in_target);
  ASSERT_EQ(1u, SavedFor("https://a.example/").size());
  for (const PasswordForm& form : SavedFor("https://never.example/")) {
    EXPECT_TRUE(form.blocked_by_user);
  }
}

TEST_F(ChromiumPasswordImportSessionTest, OnlyBlockedInTargetNeverReadsKey) {
  BlockSiteInTarget("https://never.example/");
  CreateSession(KeyFromKeychainPassword());
  session_->OnEncryptedLogins({Login("https://never.example/", u"me", "pw")});
  EXPECT_EQ(Outcome::kNothingToImport, summaries_.Take().outcome);
  task_environment_.RunUntilIdle();
  EXPECT_EQ(0, key_reads_);
}

TEST_F(ChromiumPasswordImportSessionTest, BoundToSourceAndTarget) {
  CreateSession(KeyFromKeychainPassword());
  EXPECT_TRUE(session_->IsBoundTo(Source(), Target()));

  user_data_importer::SourceProfile other_browser = Source();
  other_browser.browser_id = "brave";
  EXPECT_FALSE(session_->IsBoundTo(other_browser, Target()));
  user_data_importer::SourceProfile other_profile = Source();
  other_profile.profile_dir = "Profile 1";
  EXPECT_FALSE(session_->IsBoundTo(other_profile, Target()));
  int other_target = 0;
  EXPECT_FALSE(session_->IsBoundTo(
      Source(), reinterpret_cast<const Profile*>(&other_target)));
  EXPECT_FALSE(session_->IsBoundTo(Source(), nullptr));

  // Single use.
  session_->OnEncryptedLogins({Login("https://a.example/", u"alice", "pw")});
  EXPECT_FALSE(session_->IsBoundTo(Source(), Target()));
}

TEST_F(ChromiumPasswordImportSessionTest, CancelStopsBeforeKeychain) {
  CreateSession(KeyFromKeychainPassword());
  session_->Cancel();
  EXPECT_EQ(Outcome::kCancelled, summaries_.Take().outcome);
  EXPECT_FALSE(session_->IsBoundTo(Source(), Target()));
  session_->OnEncryptedLogins({Login("https://a.example/", u"alice", "pw")});
  task_environment_.RunUntilIdle();
  EXPECT_EQ(0, key_reads_);
  EXPECT_TRUE(SavedFor("https://a.example/").empty());
  EXPECT_FALSE(summaries_.IsReady());
}

TEST_F(ChromiumPasswordImportSessionTest, KeychainCheckIsAnnouncedAroundRead) {
  CreateSession(KeyFromKeychainPassword());
  int reads_at_start = -1;
  int reads_at_finish = -1;
  session_->set_keychain_check_callbacks(
      base::BindLambdaForTesting([&] { reads_at_start = key_reads_.load(); }),
      base::BindLambdaForTesting([&] { reads_at_finish = key_reads_.load(); }));
  session_->OnEncryptedLogins({Login("https://a.example/", u"alice", "pw")});
  EXPECT_EQ(Outcome::kImported, summaries_.Take().outcome);
  // Both on the UI sequence: before the worker read the key, and after.
  EXPECT_EQ(0, reads_at_start);
  EXPECT_EQ(1, reads_at_finish);
}

TEST_F(ChromiumPasswordImportSessionTest, NoKeychainCheckWithoutARead) {
  CreateSession(KeyFromKeychainPassword());
  bool announced = false;
  session_->set_keychain_check_callbacks(
      base::BindLambdaForTesting([&] { announced = true; }),
      base::BindLambdaForTesting([&] { announced = true; }));
  ImportedEncryptedLogin blocked = Login("https://never.example/", u"", "");
  blocked.blocked_by_user = true;
  session_->OnEncryptedLogins({blocked});
  EXPECT_EQ(Outcome::kNothingToImport, summaries_.Take().outcome);
  task_environment_.RunUntilIdle();
  EXPECT_FALSE(announced);
}

TEST_F(ChromiumPasswordImportSessionTest,
       CancelWhileConflictsWaitWritesNothing) {
  SaveExisting("https://a.example/", u"alice", u"old-pw");
  CreateSession(KeyFromKeychainPassword());
  session_->OnEncryptedLogins({Login("https://a.example/", u"alice", "new-pw"),
                               Login("https://b.example/", u"bob", "b-pw")});
  ASSERT_EQ(Outcome::kConflicts, summaries_.Take().outcome);
  session_->Cancel();
  EXPECT_EQ(Outcome::kCancelled, summaries_.Take().outcome);
  // PasswordImporter is gone; resolving afterwards does nothing.
  session_->ResolveConflicts({0});
  task_environment_.RunUntilIdle();
  EXPECT_FALSE(summaries_.IsReady());
  std::vector<PasswordForm> a = SavedFor("https://a.example/");
  ASSERT_EQ(1u, a.size());
  EXPECT_TRUE(a[0].password_value == std::u16string(u"old-pw"));
  EXPECT_TRUE(SavedFor("https://b.example/").empty());
}

}  // namespace
