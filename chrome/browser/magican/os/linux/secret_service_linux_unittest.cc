// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/secret_service_linux.h"

#include <stdint.h>

#include <atomic>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/scoped_refptr.h"
#include "base/strings/string_view_util.h"
#include "base/synchronization/lock.h"
#include "base/test/mock_log.h"
#include "base/test/task_environment.h"
#include "base/thread_annotations.h"
#include "base/types/expected.h"
#include "dbus/error.h"
#include "dbus/message.h"
#include "dbus/mock_bus.h"
#include "dbus/mock_object_proxy.h"
#include "dbus/object_path.h"
#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::os {
namespace {

using ::testing::_;
using ::testing::AnyNumber;
using ::testing::Contains;
using ::testing::ElementsAre;
using ::testing::HasSubstr;
using ::testing::Not;
using ::testing::Return;

constexpr char kSecretsName[] = "org.freedesktop.secrets";
constexpr char kServicePath[] = "/org/freedesktop/secrets";
constexpr char kCollectionPath[] = "/org/freedesktop/secrets/collection/login";
constexpr char kItemPath[] = "/org/freedesktop/secrets/collection/login/1";
constexpr char kSessionPath[] = "/org/freedesktop/secrets/session/s1";
constexpr char kPromptPath[] = "/org/freedesktop/secrets/prompt/p1";

constexpr char kAllowedService[] = "allowed.service";
constexpr char kAccount[] =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
constexpr char kSecret[] = "a-secret-that-must-not-be-logged";
constexpr size_t kLimit = 64;

std::optional<size_t> TestLimit(std::string_view service) {
  if (service == kAllowedService) {
    return kLimit;
  }
  return std::nullopt;
}

using CallResult = base::expected<std::unique_ptr<dbus::Response>, dbus::Error>;

std::unique_ptr<dbus::Response> Empty() {
  return dbus::Response::CreateEmpty();
}

std::unique_ptr<dbus::Response> Paths(
    const std::vector<dbus::ObjectPath>& first,
    const std::vector<dbus::ObjectPath>& second) {
  auto response = Empty();
  dbus::MessageWriter writer(response.get());
  writer.AppendArrayOfObjectPaths(first);
  writer.AppendArrayOfObjectPaths(second);
  return response;
}

std::unique_ptr<dbus::Response> PathsAndPrompt(
    const std::vector<dbus::ObjectPath>& paths,
    std::string_view prompt) {
  auto response = Empty();
  dbus::MessageWriter writer(response.get());
  writer.AppendArrayOfObjectPaths(paths);
  writer.AppendObjectPath(dbus::ObjectPath(std::string(prompt)));
  return response;
}

std::unique_ptr<dbus::Response> TwoPaths(std::string_view first,
                                         std::string_view second) {
  auto response = Empty();
  dbus::MessageWriter writer(response.get());
  writer.AppendObjectPath(dbus::ObjectPath(std::string(first)));
  writer.AppendObjectPath(dbus::ObjectPath(std::string(second)));
  return response;
}

std::unique_ptr<dbus::Response> OnePath(std::string_view path) {
  auto response = Empty();
  dbus::MessageWriter writer(response.get());
  writer.AppendObjectPath(dbus::ObjectPath(std::string(path)));
  return response;
}

std::unique_ptr<dbus::Response> SessionOpened() {
  auto response = Empty();
  dbus::MessageWriter writer(response.get());
  writer.AppendVariantOfString(std::string());
  writer.AppendObjectPath(dbus::ObjectPath(kSessionPath));
  return response;
}

std::unique_ptr<dbus::Response> SecretReply(std::string_view value) {
  auto response = Empty();
  dbus::MessageWriter writer(response.get());
  dbus::MessageWriter secret(nullptr);
  writer.OpenStruct(&secret);
  secret.AppendObjectPath(dbus::ObjectPath(kSessionPath));
  secret.AppendArrayOfBytes({});
  secret.AppendArrayOfBytes(base::as_byte_span(value));
  secret.AppendString("text/plain");
  writer.CloseContainer(&secret);
  return response;
}

std::map<std::string, std::string> ReadAttributes(dbus::MessageReader& reader) {
  std::map<std::string, std::string> attributes;
  dbus::MessageReader array(nullptr);
  if (!reader.PopArray(&array)) {
    return attributes;
  }
  while (array.HasMoreData()) {
    dbus::MessageReader entry(nullptr);
    std::string key;
    std::string value;
    if (!array.PopDictEntry(&entry) || !entry.PopString(&key) ||
        !entry.PopString(&value)) {
      break;
    }
    attributes[key] = value;
  }
  return attributes;
}

// What one test's Secret Service answers. Runs on the bus sequence.
using Responder =
    base::RepeatingCallback<CallResult(const std::string& path,
                                       const std::string& member,
                                       dbus::MethodCall* call)>;

class MagicanSecretServiceTest : public testing::Test {
 protected:
  void SetUp() override {
    bus_ = base::MakeRefCounted<dbus::MockBus>(dbus::Bus::Options());
    EXPECT_CALL(*bus_, Connect()).WillRepeatedly([this] {
      return connect_result_.load();
    });
    EXPECT_CALL(*bus_, ShutdownAndBlock()).Times(AnyNumber());
    for (const char* path : {kServicePath, kCollectionPath, kItemPath,
                             kSessionPath, kPromptPath}) {
      auto proxy = base::MakeRefCounted<dbus::MockObjectProxy>(
          bus_.get(), kSecretsName, dbus::ObjectPath(path));
      EXPECT_CALL(*bus_, GetObjectProxy(kSecretsName, dbus::ObjectPath(path)))
          .WillRepeatedly(Return(proxy.get()));
      const std::string name(path);
      EXPECT_CALL(*proxy, CallMethodAndBlock(_, _))
          .WillRepeatedly([this, name](dbus::MethodCall* call, int) {
            return Answer(name, call);
          });
      proxies_.push_back(std::move(proxy));
    }
  }

  void TearDown() override {
    // Every operation shuts its bus down before it returns.
    proxies_.clear();
  }

  SecretServiceOptions Options() {
    SecretServiceOptions options;
    options.limit = &TestLimit;
    options.prompt_timeout = base::Seconds(30);
    options.bus_factory = base::BindRepeating(
        [](MagicanSecretServiceTest* test) -> scoped_refptr<dbus::Bus> {
          ++test->factory_calls_;
          return test->bus_;
        },
        base::Unretained(this));
    return options;
  }

  // Makes the prompt at kPromptPath complete as `dismissed`, with `paths` as
  // its result, as soon as the browser subscribes to Completed.
  void CompletePrompt(bool dismissed, std::vector<dbus::ObjectPath> paths) {
    dbus::MockObjectProxy* prompt = proxies_.back().get();
    EXPECT_CALL(*prompt, ConnectToSignal("org.freedesktop.Secret.Prompt",
                                         "Completed", _, _))
        .WillOnce([dismissed, paths](
                      const std::string& interface_name,
                      const std::string& signal_name,
                      dbus::ObjectProxy::SignalCallback signal_callback,
                      dbus::ObjectProxy::OnConnectedCallback on_connected) {
          std::move(on_connected).Run(interface_name, signal_name, true);
          dbus::Signal signal(interface_name, signal_name);
          dbus::MessageWriter writer(&signal);
          writer.AppendBool(dismissed);
          dbus::MessageWriter variant(nullptr);
          writer.OpenVariant("ao", &variant);
          variant.AppendArrayOfObjectPaths(paths);
          writer.CloseContainer(&variant);
          signal_callback.Run(&signal);
        });
  }

  CallResult Answer(const std::string& path, dbus::MethodCall* call) {
    const std::string member = call->GetMember();
    {
      base::AutoLock guard(lock_);
      calls_.push_back(member);
      if (member == "Prompt") {
        prompt_marked_ = SecretServicePromptInFlight();
      }
    }
    if (!responder_) {
      return base::unexpected(dbus::Error(
          "org.freedesktop.DBus.Error.ServiceUnknown", "no responder"));
    }
    return responder_.Run(path, member, call);
  }

  std::vector<std::string> Calls() {
    base::AutoLock guard(lock_);
    return calls_;
  }

  bool PromptWasMarked() {
    base::AutoLock guard(lock_);
    return prompt_marked_;
  }

  base::test::TaskEnvironment task_environment_;
  scoped_refptr<dbus::MockBus> bus_;
  std::vector<scoped_refptr<dbus::MockObjectProxy>> proxies_;
  std::atomic<bool> connect_result_{true};
  std::atomic<int> factory_calls_{0};
  Responder responder_;

  base::Lock lock_;
  std::vector<std::string> calls_ GUARDED_BY(lock_);
  bool prompt_marked_ GUARDED_BY(lock_) = false;
};

// Answers the calls of an ordinary read of an item at kItemPath, unlocked
// or locked.
CallResult ReadAnswers(bool locked,
                       std::string value,
                       const std::string& path,
                       const std::string& member,
                       dbus::MethodCall* call) {
  if (member == "SearchItems") {
    std::vector<dbus::ObjectPath> item = {dbus::ObjectPath(kItemPath)};
    return locked ? Paths({}, item) : Paths(item, {});
  }
  if (member == "Unlock") {
    return PathsAndPrompt({}, kPromptPath);
  }
  if (member == "Prompt" || member == "Close" || member == "Dismiss") {
    return Empty();
  }
  if (member == "OpenSession") {
    return SessionOpened();
  }
  if (member == "GetSecret" && path == kItemPath) {
    return SecretReply(value);
  }
  return base::unexpected(
      dbus::Error("org.freedesktop.DBus.Error.UnknownMethod", member));
}

TEST(MagicanSecretServiceRulesTest, AttributesNameOneItem) {
  const std::map<std::string, std::string> expected = {
      {"account", "acct"},
      {"service", "svc"},
      {"xdg:schema", "ai.magicbeans.magican.Credential"},
  };
  EXPECT_EQ(expected, SecretServiceAttributes("svc", "acct"));
}

TEST_F(MagicanSecretServiceTest, QuietReadReturnsAnUnlockedItem) {
  std::map<std::string, std::string> searched;
  responder_ = base::BindRepeating(
      [](std::map<std::string, std::string>* searched, const std::string& path,
         const std::string& member, dbus::MethodCall* call) {
        if (member == "SearchItems") {
          dbus::MessageReader reader(call);
          *searched = ReadAttributes(reader);
        }
        return ReadAnswers(/*locked=*/false, kSecret, path, member, call);
      },
      base::Unretained(&searched));
  auto result =
      CreateSecretServiceStore(Options())->Read(kAllowedService, kAccount);
  ASSERT_TRUE(result.has_value());
  ASSERT_TRUE(result->has_value());
  EXPECT_EQ(kSecret, **result);
  EXPECT_EQ(searched, SecretServiceAttributes(kAllowedService, kAccount));
  EXPECT_THAT(Calls(), ElementsAre("SearchItems", "OpenSession", "GetSecret",
                                   "Close"));
}

TEST_F(MagicanSecretServiceTest, QuietReadOfALockedItemNeverUnlocks) {
  responder_ = base::BindRepeating(&ReadAnswers, /*locked=*/true,
                                   std::string(kSecret));
  auto result =
      CreateSecretServiceStore(Options())->Read(kAllowedService, kAccount);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kAuthorizationRequired, result.error().code);
  EXPECT_THAT(Calls(), ElementsAre("SearchItems"));
  EXPECT_THAT(Calls(), Not(Contains("Unlock")));
  EXPECT_THAT(Calls(), Not(Contains("Prompt")));
}

TEST_F(MagicanSecretServiceTest, QuietReadDuringAPromptIsBusy) {
  responder_ = base::BindRepeating(&ReadAnswers, /*locked=*/false,
                                   std::string(kSecret));
  {
    ScopedSecretServicePrompt prompt;
    auto result =
        CreateSecretServiceStore(Options())->Read(kAllowedService, kAccount);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(OsError::kBusy, result.error().code);
  }
  // Busy before any D-Bus traffic: no connection was even opened.
  EXPECT_EQ(0, factory_calls_.load());
  EXPECT_TRUE(Calls().empty());
  EXPECT_FALSE(SecretServicePromptInFlight());
}

TEST_F(MagicanSecretServiceTest, NoServiceIsUnavailable) {
  // No responder: every call fails with ServiceUnknown.
  auto result =
      CreateSecretServiceStore(Options())->Read(kAllowedService, kAccount);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kUnavailable, result.error().code);
}

TEST_F(MagicanSecretServiceTest, NoSessionBusIsUnavailable) {
  connect_result_ = false;
  responder_ = base::BindRepeating(&ReadAnswers, /*locked=*/false,
                                   std::string(kSecret));
  auto result =
      CreateSecretServiceStore(Options())->Read(kAllowedService, kAccount);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kUnavailable, result.error().code);
  EXPECT_TRUE(Calls().empty());
}

TEST_F(MagicanSecretServiceTest, AServiceOutsideTheAllowlistTouchesNothing) {
  responder_ = base::BindRepeating(&ReadAnswers, /*locked=*/false,
                                   std::string(kSecret));
  auto result =
      CreateSecretServiceStore(Options())->Read("other.service", kAccount);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kUnavailable, result.error().code);
  auto empty_account =
      CreateSecretServiceStore(Options())->Read(kAllowedService, "");
  EXPECT_FALSE(empty_account.has_value());
  EXPECT_EQ(0, factory_calls_.load());
}

TEST_F(MagicanSecretServiceTest, AMissingItemIsASuccessfulNullopt) {
  responder_ = base::BindRepeating(
      [](const std::string& path, const std::string& member,
         dbus::MethodCall* call) -> CallResult {
        if (member == "SearchItems") {
          return Paths({}, {});
        }
        return base::unexpected(
            dbus::Error("org.freedesktop.DBus.Error.UnknownMethod", member));
      });
  auto result =
      CreateSecretServiceStore(Options())->Read(kAllowedService, kAccount);
  ASSERT_TRUE(result.has_value());
  EXPECT_FALSE(result->has_value());
}

TEST_F(MagicanSecretServiceTest, AnOversizedSecretIsRefused) {
  responder_ = base::BindRepeating(&ReadAnswers, /*locked=*/false,
                                   std::string(kLimit + 1, 'x'));
  auto result =
      CreateSecretServiceStore(Options())->Read(kAllowedService, kAccount);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kUnavailable, result.error().code);
}

TEST_F(MagicanSecretServiceTest, AuthorizeReadUnlocksThroughOnePrompt) {
  responder_ = base::BindRepeating(&ReadAnswers, /*locked=*/true,
                                   std::string(kSecret));
  CompletePrompt(/*dismissed=*/false, {dbus::ObjectPath(kItemPath)});
  auto result = CreateSecretServiceMutation(Options(), /*allow_ui=*/true)
                    ->AuthorizeRead(kAllowedService, kAccount);
  ASSERT_TRUE(result.has_value());
  ASSERT_TRUE(result->has_value());
  EXPECT_EQ(kSecret, **result);
  EXPECT_THAT(Calls(), ElementsAre("SearchItems", "Unlock", "Prompt",
                                   "OpenSession", "GetSecret", "Close"));
  // Quiet reads saw the prompt in flight while it was up, and not after.
  EXPECT_TRUE(PromptWasMarked());
  EXPECT_FALSE(SecretServicePromptInFlight());
}

TEST_F(MagicanSecretServiceTest, ADismissedPromptIsPermissionDenied) {
  responder_ = base::BindRepeating(&ReadAnswers, /*locked=*/true,
                                   std::string(kSecret));
  CompletePrompt(/*dismissed=*/true, {});
  auto result = CreateSecretServiceMutation(Options(), /*allow_ui=*/true)
                    ->AuthorizeRead(kAllowedService, kAccount);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kPermissionDenied, result.error().code);
  EXPECT_THAT(Calls(), Not(Contains("GetSecret")));
}

CallResult StoreAnswers(bool collection_locked,
                        std::string* stored,
                        bool* replace,
                        const std::string& path,
                        const std::string& member,
                        dbus::MethodCall* call) {
  if (member == "ReadAlias") {
    return OnePath(kCollectionPath);
  }
  if (member == "Unlock") {
    if (collection_locked) {
      return PathsAndPrompt({}, kPromptPath);
    }
    return PathsAndPrompt({dbus::ObjectPath(kCollectionPath)}, "/");
  }
  if (member == "OpenSession") {
    return SessionOpened();
  }
  if (member == "CreateItem" && path == kCollectionPath) {
    dbus::MessageReader reader(call);
    dbus::MessageReader properties(nullptr);
    dbus::MessageReader secret(nullptr);
    dbus::ObjectPath session;
    base::span<const uint8_t> parameters;
    base::span<const uint8_t> value;
    if (!reader.PopArray(&properties) || !reader.PopStruct(&secret) ||
        !secret.PopObjectPath(&session) ||
        !secret.PopArrayOfBytes(&parameters) ||
        !secret.PopArrayOfBytes(&value) || !reader.PopBool(replace)) {
      return base::unexpected(
          dbus::Error("org.freedesktop.DBus.Error.InvalidArgs", "bad"));
    }
    *stored = std::string(base::as_string_view(base::as_chars(value)));
    return TwoPaths(kItemPath, "/");
  }
  if (member == "Close" || member == "Dismiss") {
    return Empty();
  }
  return base::unexpected(
      dbus::Error("org.freedesktop.DBus.Error.UnknownMethod", member));
}

TEST_F(MagicanSecretServiceTest, StoreCreatesOneReplacingItem) {
  std::string stored;
  bool replace = false;
  responder_ = base::BindRepeating(&StoreAnswers, /*collection_locked=*/false,
                                   base::Unretained(&stored),
                                   base::Unretained(&replace));
  auto result = CreateSecretServiceMutation(Options(), /*allow_ui=*/false)
                    ->Store(kAllowedService, kAccount, kSecret);
  EXPECT_TRUE(result.has_value());
  EXPECT_EQ(kSecret, stored);
  EXPECT_TRUE(replace);
  EXPECT_THAT(Calls(), ElementsAre("ReadAlias", "Unlock", "OpenSession",
                                   "CreateItem", "Close"));
}

TEST_F(MagicanSecretServiceTest, StoreWithoutUiDoesNotPromptALockedStore) {
  std::string stored;
  bool replace = false;
  responder_ = base::BindRepeating(&StoreAnswers, /*collection_locked=*/true,
                                   base::Unretained(&stored),
                                   base::Unretained(&replace));
  auto result = CreateSecretServiceMutation(Options(), /*allow_ui=*/false)
                    ->Store(kAllowedService, kAccount, kSecret);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kAuthorizationRequired, result.error().code);
  EXPECT_THAT(Calls(), ElementsAre("ReadAlias", "Unlock", "Dismiss"));
  EXPECT_TRUE(stored.empty());
}

TEST_F(MagicanSecretServiceTest, StoreRefusesAnOversizedValue) {
  auto result = CreateSecretServiceMutation(Options(), /*allow_ui=*/true)
                    ->Store(kAllowedService, kAccount,
                            std::string(kLimit + 1, 'x'));
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kUnavailable, result.error().code);
  EXPECT_EQ(0, factory_calls_.load());
}

TEST_F(MagicanSecretServiceTest, DeletingAMissingItemFollowsMissingOk) {
  responder_ = base::BindRepeating(
      [](const std::string& path, const std::string& member,
         dbus::MethodCall* call) -> CallResult {
        if (member == "SearchItems") {
          return Paths({}, {});
        }
        return base::unexpected(
            dbus::Error("org.freedesktop.DBus.Error.UnknownMethod", member));
      });
  EXPECT_TRUE(CreateSecretServiceMutation(Options(), /*allow_ui=*/true,
                                          /*missing_ok=*/true)
                  ->Delete(kAllowedService, kAccount)
                  .has_value());
  EXPECT_FALSE(CreateSecretServiceMutation(Options(), /*allow_ui=*/true,
                                           /*missing_ok=*/false)
                   ->Delete(kAllowedService, kAccount)
                   .has_value());
}

TEST_F(MagicanSecretServiceTest, DeleteRemovesTheItem) {
  responder_ = base::BindRepeating(
      [](const std::string& path, const std::string& member,
         dbus::MethodCall* call) -> CallResult {
        if (member == "SearchItems") {
          return Paths({dbus::ObjectPath(kItemPath)}, {});
        }
        if (member == "Delete" && path == kItemPath) {
          return OnePath("/");
        }
        return base::unexpected(
            dbus::Error("org.freedesktop.DBus.Error.UnknownMethod", member));
      });
  EXPECT_TRUE(CreateSecretServiceMutation(Options(), /*allow_ui=*/false)
                  ->Delete(kAllowedService, kAccount)
                  .has_value());
  EXPECT_THAT(Calls(), ElementsAre("SearchItems", "Delete"));
}

TEST_F(MagicanSecretServiceTest, TheSecretNeverReachesALog) {
  base::test::MockLog log;
  EXPECT_CALL(log, Log(_, _, _, _, Not(HasSubstr(kSecret))))
      .Times(AnyNumber());
  EXPECT_CALL(log, Log(_, _, _, _, HasSubstr(kSecret))).Times(0);
  log.StartCapturingLogs();
  responder_ = base::BindRepeating(&ReadAnswers, /*locked=*/true,
                                   std::string(kSecret));
  CompletePrompt(/*dismissed=*/false, {dbus::ObjectPath(kItemPath)});
  auto result = CreateSecretServiceMutation(Options(), /*allow_ui=*/true)
                    ->AuthorizeRead(kAllowedService, kAccount);
  ASSERT_TRUE(result.has_value());
  // A failure detail is fixed text, never the secret or the account.
  auto locked =
      CreateSecretServiceStore(Options())->Read(kAllowedService, kAccount);
  log.StopCapturingLogs();
  if (!locked.has_value()) {
    EXPECT_THAT(std::string(locked.error().detail), Not(HasSubstr(kSecret)));
    EXPECT_THAT(std::string(locked.error().detail), Not(HasSubstr(kAccount)));
  }
}

}  // namespace
}  // namespace magican::os
