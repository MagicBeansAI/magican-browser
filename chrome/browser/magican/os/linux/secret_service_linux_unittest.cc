// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/secret_service_linux.h"

#include <dbus/dbus.h>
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
#include "base/memory/scoped_refptr.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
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
constexpr char kBusDaemonPath[] = "/org/freedesktop/DBus";
constexpr char kCollectionPath[] = "/org/freedesktop/secrets/collection/login";
constexpr char kOldCollectionPath[] =
    "/org/freedesktop/secrets/collection/old";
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
using Attributes = std::map<std::string, std::string>;

std::unique_ptr<dbus::Response> Empty() {
  return dbus::Response::CreateEmpty();
}

std::unique_ptr<dbus::Response> OnePath(std::string_view path) {
  auto response = Empty();
  dbus::MessageWriter writer(response.get());
  writer.AppendObjectPath(dbus::ObjectPath(std::string(path)));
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

CallResult Fail(std::string name, std::string message) {
  return base::unexpected(dbus::Error(std::move(name), std::move(message)));
}

Attributes ReadAttributes(dbus::MessageReader& reader) {
  Attributes attributes;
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

// A small Secret Service: collections with a lock state, items in them, the
// default alias, and the bus daemon's view of the owner. Answers on the bus
// sequence; the test reads it after the operation has returned.
class FakeKeyring {
 public:
  struct Item {
    std::string collection;
    Attributes attributes;
    std::string value;
  };

  CallResult Answer(const std::string& path,
                    const std::string& member,
                    dbus::MethodCall* call) {
    base::AutoLock guard(lock_);
    calls_.push_back(member);
    paths_.push_back(path);
    if (member == "Prompt") {
      prompt_marked_ = SecretServicePromptInFlight();
    }
    if (!error_message_.empty()) {
      return Fail("org.freedesktop.Secret.Error.NoSuchObject", error_message_);
    }
    if (path == kBusDaemonPath && member == "GetConnectionUnixProcessID") {
      if (!has_owner_) {
        return Fail("org.freedesktop.DBus.Error.NameHasNoOwner", "no owner");
      }
      auto response = Empty();
      dbus::MessageWriter(response.get()).AppendUint32(4242);
      return response;
    }
    if (member == "ReadAlias") {
      return OnePath(alias_.empty() ? std::string("/") : alias_);
    }
    if (member == "Get" && locked_.contains(path)) {
      auto response = Empty();
      dbus::MessageWriter(response.get()).AppendVariantOfBool(locked_[path]);
      return response;
    }
    if (member == "SearchItems" && locked_.contains(path)) {
      dbus::MessageReader reader(call);
      const Attributes wanted = ReadAttributes(reader);
      std::vector<dbus::ObjectPath> found;
      for (const auto& [item_path, item] : items_) {
        if (item.collection == path && item.attributes == wanted) {
          found.emplace_back(item_path);
        }
      }
      auto response = Empty();
      dbus::MessageWriter(response.get()).AppendArrayOfObjectPaths(found);
      return response;
    }
    if (member == "Unlock") {
      dbus::MessageReader reader(call);
      std::vector<dbus::ObjectPath> objects;
      reader.PopArrayOfObjectPaths(&objects);
      auto response = Empty();
      dbus::MessageWriter writer(response.get());
      if (unlock_needs_prompt_) {
        pending_unlock_ = objects.empty() ? std::string() : objects[0].value();
        writer.AppendArrayOfObjectPaths({});
        writer.AppendObjectPath(dbus::ObjectPath(kPromptPath));
      } else {
        // An empty-password keyring unlocks at once.
        for (const auto& object : objects) {
          locked_[object.value()] = false;
        }
        writer.AppendArrayOfObjectPaths(objects);
        writer.AppendObjectPath(dbus::ObjectPath("/"));
      }
      return response;
    }
    if (member == "Prompt") {
      if (!prompt_dismissed_ && !pending_unlock_.empty()) {
        locked_[pending_unlock_] = false;
      }
      return Empty();
    }
    if (member == "Close" || member == "Dismiss") {
      return Empty();
    }
    if (member == "OpenSession") {
      auto response = Empty();
      dbus::MessageWriter writer(response.get());
      writer.AppendVariantOfString(std::string());
      writer.AppendObjectPath(dbus::ObjectPath(kSessionPath));
      return response;
    }
    if (member == "GetSecret" && items_.contains(path)) {
      const Item& item = items_[path];
      if (locked_[item.collection]) {
        return Fail("org.freedesktop.Secret.Error.IsLocked", "locked");
      }
      auto response = Empty();
      dbus::MessageWriter writer(response.get());
      dbus::MessageWriter secret(nullptr);
      writer.OpenStruct(&secret);
      secret.AppendObjectPath(dbus::ObjectPath(kSessionPath));
      secret.AppendArrayOfBytes({});
      secret.AppendArrayOfBytes(base::as_byte_span(item.value));
      secret.AppendString("text/plain");
      writer.CloseContainer(&secret);
      return response;
    }
    if (member == "CreateItem" && locked_.contains(path)) {
      if (locked_[path]) {
        return Fail("org.freedesktop.Secret.Error.IsLocked", "locked");
      }
      return CreateItem(path, call);
    }
    if (member == "Delete" && items_.contains(path)) {
      items_.erase(path);
      return OnePath("/");
    }
    return Fail("org.freedesktop.DBus.Error.UnknownMethod", member);
  }

  // Test setup and inspection, before and after an operation.
  void AddCollection(const std::string& path, bool locked) {
    base::AutoLock guard(lock_);
    locked_[path] = locked;
  }
  void AddItem(const std::string& collection, std::string value) {
    base::AutoLock guard(lock_);
    items_[collection + "/" + base::NumberToString(next_item_++)] = {
        collection, SecretServiceAttributes(kAllowedService, kAccount),
        std::move(value)};
  }
  void SetAlias(std::string alias) {
    base::AutoLock guard(lock_);
    alias_ = std::move(alias);
  }
  void SetOwner(bool has_owner) {
    base::AutoLock guard(lock_);
    has_owner_ = has_owner;
  }
  void SetUnlockNeedsPrompt(bool needs, bool dismissed) {
    base::AutoLock guard(lock_);
    unlock_needs_prompt_ = needs;
    prompt_dismissed_ = dismissed;
  }
  void FailEveryCallWith(std::string message) {
    base::AutoLock guard(lock_);
    error_message_ = std::move(message);
  }
  bool Locked(const std::string& collection) {
    base::AutoLock guard(lock_);
    return locked_[collection];
  }
  size_t ItemCount() {
    base::AutoLock guard(lock_);
    return items_.size();
  }
  std::vector<std::string> Calls() {
    base::AutoLock guard(lock_);
    return calls_;
  }
  std::vector<std::string> Paths() {
    base::AutoLock guard(lock_);
    return paths_;
  }
  bool PromptWasMarked() {
    base::AutoLock guard(lock_);
    return prompt_marked_;
  }
  bool last_replace() {
    base::AutoLock guard(lock_);
    return last_replace_;
  }

 private:
  CallResult CreateItem(const std::string& collection, dbus::MethodCall* call)
      EXCLUSIVE_LOCKS_REQUIRED(lock_) {
    dbus::MessageReader reader(call);
    dbus::MessageReader properties(nullptr);
    if (!reader.PopArray(&properties)) {
      return Fail("org.freedesktop.DBus.Error.InvalidArgs", "properties");
    }
    Attributes attributes;
    while (properties.HasMoreData()) {
      dbus::MessageReader entry(nullptr);
      std::string key;
      dbus::MessageReader variant(nullptr);
      if (!properties.PopDictEntry(&entry) || !entry.PopString(&key) ||
          !entry.PopVariant(&variant)) {
        return Fail("org.freedesktop.DBus.Error.InvalidArgs", "property");
      }
      if (key == "org.freedesktop.Secret.Item.Attributes") {
        attributes = ReadAttributes(variant);
      }
    }
    dbus::MessageReader secret(nullptr);
    dbus::ObjectPath session;
    base::span<const uint8_t> parameters;
    base::span<const uint8_t> value;
    bool replace = false;
    if (!reader.PopStruct(&secret) || !secret.PopObjectPath(&session) ||
        !secret.PopArrayOfBytes(&parameters) ||
        !secret.PopArrayOfBytes(&value) || !reader.PopBool(&replace)) {
      return Fail("org.freedesktop.DBus.Error.InvalidArgs", "secret");
    }
    last_replace_ = replace;
    std::string item_path;
    for (const auto& [existing_path, item] : items_) {
      if (replace && item.collection == collection &&
          item.attributes == attributes) {
        item_path = existing_path;
      }
    }
    if (item_path.empty()) {
      item_path = collection + "/" + base::NumberToString(next_item_++);
    }
    items_[item_path] = {collection, attributes,
                         std::string(base::as_string_view(
                             base::as_chars(value)))};
    return TwoPaths(item_path, "/");
  }

  base::Lock lock_;
  std::map<std::string, bool> locked_ GUARDED_BY(lock_);
  std::map<std::string, Item> items_ GUARDED_BY(lock_);
  std::string alias_ GUARDED_BY(lock_) = kCollectionPath;
  bool has_owner_ GUARDED_BY(lock_) = true;
  bool unlock_needs_prompt_ GUARDED_BY(lock_) = true;
  bool prompt_dismissed_ GUARDED_BY(lock_) = false;
  std::string pending_unlock_ GUARDED_BY(lock_);
  std::string error_message_ GUARDED_BY(lock_);
  int next_item_ GUARDED_BY(lock_) = 1;
  bool last_replace_ GUARDED_BY(lock_) = false;
  bool prompt_marked_ GUARDED_BY(lock_) = false;
  std::vector<std::string> calls_ GUARDED_BY(lock_);
  std::vector<std::string> paths_ GUARDED_BY(lock_);
};

class MagicanSecretServiceTest : public testing::Test {
 protected:
  void SetUp() override {
    bus_ = base::MakeRefCounted<dbus::MockBus>(dbus::Bus::Options());
    EXPECT_CALL(*bus_, Connect()).WillRepeatedly([this] {
      return connect_result_.load();
    });
    EXPECT_CALL(*bus_, ShutdownAndBlock()).Times(AnyNumber());
    // Method calls reach the bus directly, as in production, so the real
    // PrivateSessionBus error handling runs. Only prompts use a proxy, for
    // their Completed signal.
    EXPECT_CALL(*bus_, SendWithReplyAndBlock(_, _))
        .WillRepeatedly([this](DBusMessage* raw, int) {
          // FromRawMessage adopts a reference; keep the caller's.
          dbus_message_ref(raw);
          std::unique_ptr<dbus::MethodCall> call =
              dbus::MethodCall::FromRawMessage(raw);
          return keyring_.Answer(call->GetPath().value(), call->GetMember(),
                                 call.get());
        });
    prompt_proxy_ = base::MakeRefCounted<dbus::MockObjectProxy>(
        bus_.get(), kSecretsName, dbus::ObjectPath(kPromptPath));
    EXPECT_CALL(*bus_,
                GetObjectProxy(kSecretsName, dbus::ObjectPath(kPromptPath)))
        .WillRepeatedly(Return(prompt_proxy_.get()));
    keyring_.AddCollection(kCollectionPath, /*locked=*/false);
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
    options.process_name = base::BindRepeating(
        [](MagicanSecretServiceTest* test,
           uint32_t pid) -> std::optional<std::string> {
          EXPECT_EQ(4242u, pid);
          base::AutoLock guard(test->provider_lock_);
          return test->provider_;
        },
        base::Unretained(this));
    return options;
  }

  void SetProvider(std::string name) {
    base::AutoLock guard(provider_lock_);
    provider_ = std::move(name);
  }

  // The prompt at kPromptPath completes as `dismissed` as soon as the
  // browser subscribes to Completed.
  void CompletePrompt(bool dismissed, std::vector<dbus::ObjectPath> paths) {
    EXPECT_CALL(*prompt_proxy_,
                ConnectToSignal("org.freedesktop.Secret.Prompt", "Completed",
                                _, _))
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

  OsResult<std::optional<std::string>> QuietRead() {
    return CreateSecretServiceStore(Options())->Read(kAllowedService,
                                                     kAccount);
  }

  base::test::TaskEnvironment task_environment_;
  scoped_refptr<dbus::MockBus> bus_;
  scoped_refptr<dbus::MockObjectProxy> prompt_proxy_;
  FakeKeyring keyring_;
  std::atomic<bool> connect_result_{true};
  std::atomic<int> factory_calls_{0};
  base::Lock provider_lock_;
  std::string provider_ GUARDED_BY(provider_lock_) = "gnome-keyring-d";
};

TEST(MagicanSecretServiceRulesTest, AttributesNameOneItem) {
  const Attributes expected = {
      {"account", "acct"},
      {"service", "svc"},
      {"xdg:schema", "ai.magicbeans.magican.Credential"},
  };
  EXPECT_EQ(expected, SecretServiceAttributes("svc", "acct"));
}

TEST(MagicanSecretServiceRulesTest, OnlyKnownQuietProvidersRunQuietly) {
  EXPECT_TRUE(IsQuietSecretServiceProvider("gnome-keyring-d"));
  EXPECT_TRUE(IsQuietSecretServiceProvider("ksecretd"));
  EXPECT_TRUE(IsQuietSecretServiceProvider("kwalletd6"));
  EXPECT_TRUE(IsQuietSecretServiceProvider("kwalletd5"));
  EXPECT_FALSE(IsQuietSecretServiceProvider("keepassxc"));
  EXPECT_FALSE(IsQuietSecretServiceProvider("gnome-keyring"));
  EXPECT_FALSE(IsQuietSecretServiceProvider(""));
}

TEST_F(MagicanSecretServiceTest, QuietReadReturnsAnUnlockedItem) {
  keyring_.AddItem(kCollectionPath, kSecret);
  auto result = QuietRead();
  ASSERT_TRUE(result.has_value());
  ASSERT_TRUE(result->has_value());
  EXPECT_EQ(kSecret, **result);
  EXPECT_THAT(keyring_.Calls(),
              ElementsAre("GetConnectionUnixProcessID", "ReadAlias", "Get",
                          "SearchItems", "OpenSession", "GetSecret", "Close"));
}

TEST_F(MagicanSecretServiceTest, QuietReadOfALockedStoreNeverUnlocksOrSearches) {
  keyring_.AddCollection(kCollectionPath, /*locked=*/true);
  keyring_.AddItem(kCollectionPath, kSecret);
  keyring_.SetUnlockNeedsPrompt(/*needs=*/false, /*dismissed=*/false);
  auto result = QuietRead();
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kAuthorizationRequired, result.error().code);
  EXPECT_THAT(keyring_.Calls(),
              ElementsAre("GetConnectionUnixProcessID", "ReadAlias", "Get"));
  EXPECT_TRUE(keyring_.Locked(kCollectionPath));
}

TEST_F(MagicanSecretServiceTest, QuietReadOnAnotherProviderMakesNoServiceCall) {
  // KeePassXC can raise a dialog on SearchItems or GetSecret.
  SetProvider("keepassxc");
  keyring_.AddItem(kCollectionPath, kSecret);
  auto result = QuietRead();
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kAuthorizationRequired, result.error().code);
  // Only the bus daemon was asked; the provider saw nothing.
  EXPECT_THAT(keyring_.Calls(), ElementsAre("GetConnectionUnixProcessID"));
}

TEST_F(MagicanSecretServiceTest, QuietReadDoesNotStartTheService) {
  keyring_.SetOwner(false);
  auto result = QuietRead();
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kUnavailable, result.error().code);
  EXPECT_THAT(keyring_.Calls(), ElementsAre("GetConnectionUnixProcessID"));
}

TEST_F(MagicanSecretServiceTest, QuietReadDuringAPromptIsBusy) {
  keyring_.AddItem(kCollectionPath, kSecret);
  {
    ScopedSecretServicePrompt prompt;
    auto result = QuietRead();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(OsError::kBusy, result.error().code);
  }
  // Busy before any D-Bus traffic: no connection was even opened.
  EXPECT_EQ(0, factory_calls_.load());
  EXPECT_TRUE(keyring_.Calls().empty());
  EXPECT_FALSE(SecretServicePromptInFlight());
}

TEST_F(MagicanSecretServiceTest, NoSessionBusIsUnavailable) {
  connect_result_ = false;
  auto result = QuietRead();
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kUnavailable, result.error().code);
  EXPECT_TRUE(keyring_.Calls().empty());
}

TEST_F(MagicanSecretServiceTest, AServiceOutsideTheAllowlistTouchesNothing) {
  auto result =
      CreateSecretServiceStore(Options())->Read("other.service", kAccount);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kUnavailable, result.error().code);
  EXPECT_FALSE(
      CreateSecretServiceStore(Options())->Read(kAllowedService, "").has_value());
  EXPECT_EQ(0, factory_calls_.load());
}

TEST_F(MagicanSecretServiceTest, AMissingItemIsASuccessfulNullopt) {
  auto result = QuietRead();
  ASSERT_TRUE(result.has_value());
  EXPECT_FALSE(result->has_value());
}

TEST_F(MagicanSecretServiceTest, NoDefaultCollectionIsASuccessfulNullopt) {
  keyring_.SetAlias(std::string());
  auto result = QuietRead();
  ASSERT_TRUE(result.has_value());
  EXPECT_FALSE(result->has_value());
}

TEST_F(MagicanSecretServiceTest, AnOversizedSecretIsRefused) {
  keyring_.AddItem(kCollectionPath, std::string(kLimit + 1, 'x'));
  auto result = QuietRead();
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kUnavailable, result.error().code);
}

TEST_F(MagicanSecretServiceTest, AuthorizeReadUnlocksThroughOnePrompt) {
  keyring_.AddCollection(kCollectionPath, /*locked=*/true);
  keyring_.AddItem(kCollectionPath, kSecret);
  CompletePrompt(/*dismissed=*/false, {dbus::ObjectPath(kCollectionPath)});
  auto result = CreateSecretServiceMutation(Options(), /*allow_ui=*/true)
                    ->AuthorizeRead(kAllowedService, kAccount);
  ASSERT_TRUE(result.has_value());
  ASSERT_TRUE(result->has_value());
  EXPECT_EQ(kSecret, **result);
  EXPECT_THAT(keyring_.Calls(),
              ElementsAre("ReadAlias", "Get", "Unlock", "Prompt",
                          "SearchItems", "OpenSession", "GetSecret", "Close"));
  // Quiet reads saw the prompt in flight while it was up, and not after.
  EXPECT_TRUE(keyring_.PromptWasMarked());
  EXPECT_FALSE(SecretServicePromptInFlight());
}

TEST_F(MagicanSecretServiceTest, ADismissedPromptIsPermissionDenied) {
  keyring_.AddCollection(kCollectionPath, /*locked=*/true);
  keyring_.AddItem(kCollectionPath, kSecret);
  keyring_.SetUnlockNeedsPrompt(/*needs=*/true, /*dismissed=*/true);
  CompletePrompt(/*dismissed=*/true, {});
  auto result = CreateSecretServiceMutation(Options(), /*allow_ui=*/true)
                    ->AuthorizeRead(kAllowedService, kAccount);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kPermissionDenied, result.error().code);
  EXPECT_THAT(keyring_.Calls(), Not(Contains("GetSecret")));
}

TEST_F(MagicanSecretServiceTest, StoreCreatesOneReplacingItem) {
  auto result = CreateSecretServiceMutation(Options(), /*allow_ui=*/false)
                    ->Store(kAllowedService, kAccount, kSecret);
  EXPECT_TRUE(result.has_value());
  EXPECT_TRUE(keyring_.last_replace());
  EXPECT_THAT(keyring_.Calls(),
              ElementsAre("GetConnectionUnixProcessID", "ReadAlias", "Get",
                          "OpenSession", "CreateItem", "Close"));
  auto read = QuietRead();
  ASSERT_TRUE(read.has_value());
  ASSERT_TRUE(read->has_value());
  EXPECT_EQ(kSecret, **read);
}

TEST_F(MagicanSecretServiceTest, NoUiStoreNeverCallsUnlock) {
  // This keyring would unlock at once (an empty password): a no-UI Store
  // must not ask it to.
  keyring_.AddCollection(kCollectionPath, /*locked=*/true);
  keyring_.SetUnlockNeedsPrompt(/*needs=*/false, /*dismissed=*/false);
  auto result = CreateSecretServiceMutation(Options(), /*allow_ui=*/false)
                    ->Store(kAllowedService, kAccount, kSecret);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kAuthorizationRequired, result.error().code);
  EXPECT_THAT(keyring_.Calls(),
              ElementsAre("GetConnectionUnixProcessID", "ReadAlias", "Get"));
  EXPECT_TRUE(keyring_.Locked(kCollectionPath));
  EXPECT_EQ(0u, keyring_.ItemCount());
}

TEST_F(MagicanSecretServiceTest, NoUiDeleteRefusesALockedStoreUnchanged) {
  keyring_.AddCollection(kCollectionPath, /*locked=*/true);
  keyring_.AddItem(kCollectionPath, kSecret);
  keyring_.SetUnlockNeedsPrompt(/*needs=*/false, /*dismissed=*/false);
  auto result = CreateSecretServiceMutation(Options(), /*allow_ui=*/false)
                    ->Delete(kAllowedService, kAccount);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(OsError::kAuthorizationRequired, result.error().code);
  EXPECT_THAT(keyring_.Calls(), Not(Contains("Unlock")));
  EXPECT_THAT(keyring_.Calls(), Not(Contains("Delete")));
  EXPECT_TRUE(keyring_.Locked(kCollectionPath));
  EXPECT_EQ(1u, keyring_.ItemCount());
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
  keyring_.AddItem(kCollectionPath, kSecret);
  EXPECT_TRUE(CreateSecretServiceMutation(Options(), /*allow_ui=*/false)
                  ->Delete(kAllowedService, kAccount)
                  .has_value());
  EXPECT_EQ(0u, keyring_.ItemCount());
  EXPECT_THAT(keyring_.Calls(),
              ElementsAre("GetConnectionUnixProcessID", "ReadAlias", "Get",
                          "SearchItems", "Delete"));
}

TEST_F(MagicanSecretServiceTest, ReadAfterWriteUsesTheDefaultCollectionOnly) {
  // The alias moved from an old collection that still holds an old bearer.
  keyring_.AddCollection(kOldCollectionPath, /*locked=*/false);
  keyring_.AddItem(kOldCollectionPath, "old-bearer");
  ASSERT_TRUE(CreateSecretServiceMutation(Options(), /*allow_ui=*/false)
                  ->Store(kAllowedService, kAccount, "new-bearer")
                  .has_value());
  auto read = QuietRead();
  ASSERT_TRUE(read.has_value());
  ASSERT_TRUE(read->has_value());
  EXPECT_EQ("new-bearer", **read);
  EXPECT_THAT(keyring_.Paths(), Not(Contains(HasSubstr(kOldCollectionPath))));
}

TEST_F(MagicanSecretServiceTest, AnOldUnlockedCopyNeverBeatsALockedStore) {
  keyring_.AddCollection(kOldCollectionPath, /*locked=*/false);
  keyring_.AddItem(kOldCollectionPath, "old-bearer");
  keyring_.AddCollection(kCollectionPath, /*locked=*/true);
  keyring_.AddItem(kCollectionPath, "new-bearer");
  auto read = QuietRead();
  ASSERT_FALSE(read.has_value());
  EXPECT_EQ(OsError::kAuthorizationRequired, read.error().code);
}

TEST_F(MagicanSecretServiceTest, ProviderErrorTextNeverReachesALog) {
  // A provider error message that echoes the secret goes through the real
  // PrivateSessionBus call path, which keeps only the error name.
  keyring_.FailEveryCallWith(base::StrCat({"item ", kSecret, " ", kAccount}));
  base::test::MockLog log;
  EXPECT_CALL(log, Log(_, _, _, _, _)).Times(AnyNumber());
  EXPECT_CALL(log, Log(_, _, _, _, HasSubstr(kSecret))).Times(0);
  EXPECT_CALL(log, Log(_, _, _, _, HasSubstr(kAccount))).Times(0);
  log.StartCapturingLogs();
  auto quiet = QuietRead();
  auto authorized = CreateSecretServiceMutation(Options(), /*allow_ui=*/true)
                        ->AuthorizeRead(kAllowedService, kAccount);
  auto stored = CreateSecretServiceMutation(Options(), /*allow_ui=*/true)
                    ->Store(kAllowedService, kAccount, kSecret);
  log.StopCapturingLogs();
  for (const OsFailure* failure :
       {quiet.has_value() ? nullptr : &quiet.error(),
        authorized.has_value() ? nullptr : &authorized.error(),
        stored.has_value() ? nullptr : &stored.error()}) {
    ASSERT_TRUE(failure);
    EXPECT_EQ(OsError::kUnavailable, failure->code);
    EXPECT_THAT(std::string(failure->detail), Not(HasSubstr(kSecret)));
    EXPECT_THAT(std::string(failure->detail), Not(HasSubstr(kAccount)));
  }
}

TEST_F(MagicanSecretServiceTest, TheSecretNeverReachesALog) {
  keyring_.AddCollection(kCollectionPath, /*locked=*/true);
  keyring_.AddItem(kCollectionPath, kSecret);
  base::test::MockLog log;
  EXPECT_CALL(log, Log(_, _, _, _, _)).Times(AnyNumber());
  EXPECT_CALL(log, Log(_, _, _, _, HasSubstr(kSecret))).Times(0);
  log.StartCapturingLogs();
  CompletePrompt(/*dismissed=*/false, {dbus::ObjectPath(kCollectionPath)});
  auto result = CreateSecretServiceMutation(Options(), /*allow_ui=*/true)
                    ->AuthorizeRead(kAllowedService, kAccount);
  log.StopCapturingLogs();
  ASSERT_TRUE(result.has_value());
}

}  // namespace
}  // namespace magican::os
