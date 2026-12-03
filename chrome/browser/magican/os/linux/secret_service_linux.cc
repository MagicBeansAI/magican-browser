// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/secret_service_linux.h"

#include <stdint.h>

#include <algorithm>
#include <atomic>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ref.h"
#include "base/memory/ref_counted.h"
#include "base/strings/strcat.h"
#include "base/strings/string_view_util.h"
#include "base/synchronization/lock.h"
#include "base/synchronization/waitable_event.h"
#include "base/thread_annotations.h"
#include "dbus/message.h"
#include "dbus/object_path.h"

namespace magican::os {

namespace {

// Names from the Secret Service API 0.2 and os_crypt's
// FreedesktopSecretKeyProvider.
constexpr char kSecretsName[] = "org.freedesktop.secrets";
constexpr char kServicePath[] = "/org/freedesktop/secrets";
constexpr char kServiceInterface[] = "org.freedesktop.Secret.Service";
constexpr char kCollectionInterface[] = "org.freedesktop.Secret.Collection";
constexpr char kItemInterface[] = "org.freedesktop.Secret.Item";
constexpr char kSessionInterface[] = "org.freedesktop.Secret.Session";
constexpr char kPromptInterface[] = "org.freedesktop.Secret.Prompt";
constexpr char kItemLabelProperty[] = "org.freedesktop.Secret.Item.Label";
constexpr char kItemAttributesProperty[] =
    "org.freedesktop.Secret.Item.Attributes";
constexpr char kCollectionLabelProperty[] =
    "org.freedesktop.Secret.Collection.Label";
constexpr char kIsLockedError[] = "org.freedesktop.Secret.Error.IsLocked";
constexpr char kDefaultAlias[] = "default";
constexpr char kDefaultCollectionLabel[] = "Login";
constexpr char kNoPrompt[] = "/";
constexpr char kPlainAlgorithm[] = "plain";
constexpr char kTextPlain[] = "text/plain";

constexpr char kSchemaAttribute[] = "xdg:schema";
constexpr char kSchema[] = "ai.magicbeans.magican.Credential";
constexpr char kServiceAttribute[] = "service";
constexpr char kAccountAttribute[] = "account";

// One quick call to the local daemon. A daemon that stalls this long is
// treated as unavailable.
constexpr base::TimeDelta kCallTimeout = base::Seconds(10);

// Fixed caller-safe details. The credential owner maps the codes to its own
// words.
constexpr OsFailure kUnavailable{
    OsError::kUnavailable, "The desktop credential store is unavailable"};
constexpr OsFailure kLocked{OsError::kAuthorizationRequired,
                            "The desktop credential store is locked"};
constexpr OsFailure kBusy{
    OsError::kBusy, "A desktop credential prompt is already in progress"};
constexpr OsFailure kDismissed{OsError::kPermissionDenied,
                               "The desktop credential prompt was dismissed"};

std::atomic<int>& PromptCount() {
  static std::atomic<int> count{0};
  return count;
}

bool Contains(const std::vector<dbus::ObjectPath>& paths,
              const dbus::ObjectPath& path) {
  return std::ranges::find(paths, path) != paths.end();
}

OsFailure FailureFor(const BusCallOutcome& outcome) {
  // A raced lock (an item locked between search and read) is not a missing
  // service. Every other D-Bus error, including ServiceUnknown when no
  // daemon is installed, is the store being unavailable.
  if (outcome.error_name == kIsLockedError) {
    return kLocked;
  }
  return kUnavailable;
}

void AppendAttributes(dbus::MessageWriter& writer,
                      const std::map<std::string, std::string>& attributes) {
  dbus::MessageWriter array(nullptr);
  writer.OpenArray("{ss}", &array);
  for (const auto& [key, value] : attributes) {
    dbus::MessageWriter entry(nullptr);
    array.OpenDictEntry(&entry);
    entry.AppendString(key);
    entry.AppendString(value);
    array.CloseContainer(&entry);
  }
  writer.CloseContainer(&array);
}

// The result of a prompt's Completed signal. `paths` is its result variant:
// the unlocked objects ("ao") or the created object ("o").
struct PromptResult {
  bool dismissed = true;
  std::vector<dbus::ObjectPath> paths;
};

// Receives Completed on the bus sequence and hands it to the blocked caller.
class PromptWaiter : public base::RefCountedThreadSafe<PromptWaiter> {
 public:
  PromptWaiter() = default;
  PromptWaiter(const PromptWaiter&) = delete;
  PromptWaiter& operator=(const PromptWaiter&) = delete;

  void OnCompleted(dbus::Signal* signal) {
    PromptResult result;
    dbus::MessageReader reader(signal);
    bool dismissed = true;
    if (reader.PopBool(&dismissed) && !dismissed) {
      result.dismissed = false;
      dbus::MessageReader variant(nullptr);
      if (reader.PopVariant(&variant)) {
        if (variant.GetDataType() == dbus::Message::OBJECT_PATH) {
          dbus::ObjectPath path;
          if (variant.PopObjectPath(&path)) {
            result.paths.push_back(std::move(path));
          }
        } else if (variant.GetDataType() == dbus::Message::ARRAY) {
          if (!variant.PopArrayOfObjectPaths(&result.paths)) {
            result.paths.clear();
          }
        }
      }
    }
    base::AutoLock guard(lock_);
    if (result_) {
      return;
    }
    result_ = std::move(result);
    done_.Signal();
  }

  std::optional<PromptResult> Wait(base::TimeDelta limit) {
    if (!done_.TimedWait(limit)) {
      return std::nullopt;
    }
    base::AutoLock guard(lock_);
    return result_;
  }

 private:
  friend class base::RefCountedThreadSafe<PromptWaiter>;
  ~PromptWaiter() = default;

  base::Lock lock_;
  std::optional<PromptResult> result_ GUARDED_BY(lock_);
  base::WaitableEvent done_{base::WaitableEvent::ResetPolicy::MANUAL,
                            base::WaitableEvent::InitialState::NOT_SIGNALED};
};

struct SearchResult {
  std::vector<dbus::ObjectPath> unlocked;
  std::vector<dbus::ObjectPath> locked;
};

// One operation's connection to the Secret Service. Every method blocks.
class Operation {
 public:
  explicit Operation(const SecretServiceOptions& options)
      : options_(options) {}
  Operation(const Operation&) = delete;
  Operation& operator=(const Operation&) = delete;
  ~Operation() = default;

  bool Connect() {
    bus_ = PrivateSessionBus::Connect(options_->bus_factory);
    return !!bus_;
  }

  // Service.SearchItems. Searching never unlocks and never prompts.
  OsResult<SearchResult> Search(
      const std::map<std::string, std::string>& attributes) {
    auto call =
        std::make_unique<dbus::MethodCall>(kServiceInterface, "SearchItems");
    dbus::MessageWriter writer(call.get());
    AppendAttributes(writer, attributes);
    BusCallOutcome outcome =
        Call(dbus::ObjectPath(kServicePath), std::move(call));
    if (!outcome.response) {
      return base::unexpected(FailureFor(outcome));
    }
    dbus::MessageReader reader(outcome.response.get());
    SearchResult result;
    if (!reader.PopArrayOfObjectPaths(&result.unlocked) ||
        !reader.PopArrayOfObjectPaths(&result.locked)) {
      return base::unexpected(kUnavailable);
    }
    return result;
  }

  // Service.Unlock of one item or collection. Only an authorized caller
  // gets here. Without `allow_ui` a needed prompt is dismissed unshown.
  OsResult<void> Unlock(const dbus::ObjectPath& object, bool allow_ui) {
    auto call = std::make_unique<dbus::MethodCall>(kServiceInterface, "Unlock");
    dbus::MessageWriter writer(call.get());
    writer.AppendArrayOfObjectPaths({object});
    BusCallOutcome outcome =
        Call(dbus::ObjectPath(kServicePath), std::move(call));
    if (!outcome.response) {
      return base::unexpected(FailureFor(outcome));
    }
    dbus::MessageReader reader(outcome.response.get());
    std::vector<dbus::ObjectPath> unlocked;
    dbus::ObjectPath prompt;
    if (!reader.PopArrayOfObjectPaths(&unlocked) ||
        !reader.PopObjectPath(&prompt)) {
      return base::unexpected(kUnavailable);
    }
    // Already unlocked objects come back at once, with no prompt.
    if (Contains(unlocked, object)) {
      return base::ok();
    }
    if (prompt.value() == kNoPrompt) {
      return base::unexpected(kLocked);
    }
    if (!allow_ui) {
      Dismiss(prompt);
      return base::unexpected(kLocked);
    }
    OsResult<PromptResult> result = RunPrompt(prompt);
    if (!result.has_value()) {
      return base::unexpected(result.error());
    }
    if (!Contains(result->paths, object)) {
      return base::unexpected(kLocked);
    }
    return base::ok();
  }

  // Service.OpenSession with the "plain" algorithm, as os_crypt does. The
  // session bus is this user's own; nothing else sees the transfer.
  OsResult<dbus::ObjectPath> OpenSession() {
    auto call =
        std::make_unique<dbus::MethodCall>(kServiceInterface, "OpenSession");
    dbus::MessageWriter writer(call.get());
    writer.AppendString(kPlainAlgorithm);
    writer.AppendVariantOfString(std::string());
    BusCallOutcome outcome =
        Call(dbus::ObjectPath(kServicePath), std::move(call));
    if (!outcome.response) {
      return base::unexpected(FailureFor(outcome));
    }
    dbus::MessageReader reader(outcome.response.get());
    dbus::MessageReader output(nullptr);
    dbus::ObjectPath session;
    if (!reader.PopVariant(&output) || !reader.PopObjectPath(&session) ||
        !session.IsValid() || session.value() == kNoPrompt) {
      return base::unexpected(kUnavailable);
    }
    return session;
  }

  void CloseSession(const dbus::ObjectPath& session) {
    Call(session, std::make_unique<dbus::MethodCall>(kSessionInterface,
                                                     "Close"));
  }

  // Item.GetSecret through a fresh session. The reply's copy of the secret
  // lives in libdbus memory this process cannot wipe; the returned copy is
  // the caller's to wipe.
  OsResult<std::string> ReadSecret(const dbus::ObjectPath& item,
                                   size_t max_bytes) {
    OsResult<dbus::ObjectPath> session = OpenSession();
    if (!session.has_value()) {
      return base::unexpected(session.error());
    }
    auto call = std::make_unique<dbus::MethodCall>(kItemInterface, "GetSecret");
    dbus::MessageWriter writer(call.get());
    writer.AppendObjectPath(*session);
    BusCallOutcome outcome = Call(item, std::move(call));
    CloseSession(*session);
    if (!outcome.response) {
      return base::unexpected(FailureFor(outcome));
    }
    dbus::MessageReader reader(outcome.response.get());
    dbus::MessageReader secret(nullptr);
    dbus::ObjectPath secret_session;
    base::span<const uint8_t> parameters;
    base::span<const uint8_t> value;
    if (!reader.PopStruct(&secret) ||
        !secret.PopObjectPath(&secret_session) ||
        !secret.PopArrayOfBytes(&parameters) ||
        !secret.PopArrayOfBytes(&value)) {
      return base::unexpected(kUnavailable);
    }
    if (value.size() > max_bytes) {
      return base::unexpected(kUnavailable);
    }
    return std::string(base::as_string_view(base::as_chars(value)));
  }

  // The collection behind the "default" alias. A fresh keyring has none;
  // creating it shows the daemon's new-password prompt.
  OsResult<dbus::ObjectPath> DefaultCollection(bool allow_ui) {
    auto read =
        std::make_unique<dbus::MethodCall>(kServiceInterface, "ReadAlias");
    dbus::MessageWriter read_writer(read.get());
    read_writer.AppendString(kDefaultAlias);
    BusCallOutcome alias = Call(dbus::ObjectPath(kServicePath), std::move(read));
    if (!alias.response) {
      return base::unexpected(FailureFor(alias));
    }
    dbus::MessageReader alias_reader(alias.response.get());
    dbus::ObjectPath collection;
    if (!alias_reader.PopObjectPath(&collection)) {
      return base::unexpected(kUnavailable);
    }
    if (collection.value() != kNoPrompt) {
      return collection;
    }
    if (!allow_ui) {
      return base::unexpected(kLocked);
    }
    auto create = std::make_unique<dbus::MethodCall>(kServiceInterface,
                                                     "CreateCollection");
    dbus::MessageWriter writer(create.get());
    dbus::MessageWriter properties(nullptr);
    writer.OpenArray("{sv}", &properties);
    dbus::MessageWriter label(nullptr);
    properties.OpenDictEntry(&label);
    label.AppendString(kCollectionLabelProperty);
    label.AppendVariantOfString(kDefaultCollectionLabel);
    properties.CloseContainer(&label);
    writer.CloseContainer(&properties);
    writer.AppendString(kDefaultAlias);
    BusCallOutcome created =
        Call(dbus::ObjectPath(kServicePath), std::move(create));
    if (!created.response) {
      return base::unexpected(FailureFor(created));
    }
    dbus::MessageReader reader(created.response.get());
    dbus::ObjectPath prompt;
    if (!reader.PopObjectPath(&collection) || !reader.PopObjectPath(&prompt)) {
      return base::unexpected(kUnavailable);
    }
    if (prompt.value() == kNoPrompt) {
      if (collection.value() == kNoPrompt) {
        return base::unexpected(kUnavailable);
      }
      return collection;
    }
    OsResult<PromptResult> result = RunPrompt(prompt);
    if (!result.has_value()) {
      return base::unexpected(result.error());
    }
    if (result->paths.size() != 1 || result->paths[0].value() == kNoPrompt) {
      return base::unexpected(kUnavailable);
    }
    return result->paths[0];
  }

  // Collection.CreateItem with replace=true, so the attributes name at most
  // one item. The request's copy of the secret lives in libdbus memory this
  // process cannot wipe.
  OsResult<void> CreateItem(
      const dbus::ObjectPath& collection,
      const dbus::ObjectPath& session,
      std::string_view label,
      const std::map<std::string, std::string>& attributes,
      std::string_view value,
      bool allow_ui) {
    auto call =
        std::make_unique<dbus::MethodCall>(kCollectionInterface, "CreateItem");
    dbus::MessageWriter writer(call.get());
    dbus::MessageWriter properties(nullptr);
    writer.OpenArray("{sv}", &properties);
    {
      dbus::MessageWriter entry(nullptr);
      properties.OpenDictEntry(&entry);
      entry.AppendString(kItemLabelProperty);
      entry.AppendVariantOfString(std::string(label));
      properties.CloseContainer(&entry);
    }
    {
      dbus::MessageWriter entry(nullptr);
      properties.OpenDictEntry(&entry);
      entry.AppendString(kItemAttributesProperty);
      dbus::MessageWriter variant(nullptr);
      entry.OpenVariant("a{ss}", &variant);
      AppendAttributes(variant, attributes);
      entry.CloseContainer(&variant);
      properties.CloseContainer(&entry);
    }
    writer.CloseContainer(&properties);
    dbus::MessageWriter secret(nullptr);
    writer.OpenStruct(&secret);
    secret.AppendObjectPath(session);
    secret.AppendArrayOfBytes({});
    secret.AppendArrayOfBytes(base::as_byte_span(value));
    secret.AppendString(kTextPlain);
    writer.CloseContainer(&secret);
    writer.AppendBool(true);
    BusCallOutcome outcome = Call(collection, std::move(call));
    if (!outcome.response) {
      return base::unexpected(FailureFor(outcome));
    }
    dbus::MessageReader reader(outcome.response.get());
    dbus::ObjectPath item;
    dbus::ObjectPath prompt;
    if (!reader.PopObjectPath(&item) || !reader.PopObjectPath(&prompt)) {
      return base::unexpected(kUnavailable);
    }
    if (prompt.value() == kNoPrompt) {
      if (item.value() == kNoPrompt) {
        return base::unexpected(kUnavailable);
      }
      return base::ok();
    }
    if (!allow_ui) {
      Dismiss(prompt);
      return base::unexpected(kLocked);
    }
    OsResult<PromptResult> result = RunPrompt(prompt);
    if (!result.has_value()) {
      return base::unexpected(result.error());
    }
    if (result->paths.empty() || result->paths[0].value() == kNoPrompt) {
      return base::unexpected(kUnavailable);
    }
    return base::ok();
  }

  // Item.Delete.
  OsResult<void> DeleteItem(const dbus::ObjectPath& item, bool allow_ui) {
    BusCallOutcome outcome =
        Call(item, std::make_unique<dbus::MethodCall>(kItemInterface, "Delete"));
    if (!outcome.response) {
      return base::unexpected(FailureFor(outcome));
    }
    dbus::MessageReader reader(outcome.response.get());
    dbus::ObjectPath prompt;
    if (!reader.PopObjectPath(&prompt)) {
      return base::unexpected(kUnavailable);
    }
    if (prompt.value() == kNoPrompt) {
      return base::ok();
    }
    if (!allow_ui) {
      Dismiss(prompt);
      return base::unexpected(kLocked);
    }
    OsResult<PromptResult> result = RunPrompt(prompt);
    if (!result.has_value()) {
      return base::unexpected(result.error());
    }
    return base::ok();
  }

 private:
  BusCallOutcome Call(const dbus::ObjectPath& path,
                      std::unique_ptr<dbus::MethodCall> call) {
    return bus_->Call(kSecretsName, path, std::move(call), kCallTimeout);
  }

  // Shows `prompt` and waits for Completed. Quiet reads see the in-flight
  // mark for the whole wait and return kBusy instead of waiting.
  OsResult<PromptResult> RunPrompt(const dbus::ObjectPath& prompt) {
    ScopedSecretServicePrompt in_flight;
    auto waiter = base::MakeRefCounted<PromptWaiter>();
    // Subscribe before Prompt, so a fast Completed is not missed.
    if (!bus_->ConnectToSignal(
            kSecretsName, prompt, kPromptInterface, "Completed",
            base::BindRepeating(&PromptWaiter::OnCompleted, waiter))) {
      Dismiss(prompt);
      return base::unexpected(kUnavailable);
    }
    auto call = std::make_unique<dbus::MethodCall>(kPromptInterface, "Prompt");
    dbus::MessageWriter writer(call.get());
    // No parent window id: the browser has no stable one to offer here.
    writer.AppendString(std::string());
    BusCallOutcome shown = Call(prompt, std::move(call));
    if (!shown.response) {
      return base::unexpected(kUnavailable);
    }
    std::optional<PromptResult> result =
        waiter->Wait(options_->prompt_timeout);
    if (!result) {
      Dismiss(prompt);
      return base::unexpected(kDismissed);
    }
    if (result->dismissed) {
      return base::unexpected(kDismissed);
    }
    return std::move(*result);
  }

  void Dismiss(const dbus::ObjectPath& prompt) {
    Call(prompt, std::make_unique<dbus::MethodCall>(kPromptInterface,
                                                    "Dismiss"));
  }

  const raw_ref<const SecretServiceOptions> options_;
  std::unique_ptr<PrivateSessionBus> bus_;
};

std::string ItemLabel(std::string_view service) {
  return base::StrCat({"Magican credential (", service, ")"});
}

std::optional<size_t> LimitFor(const SecretServiceOptions& options,
                               std::string_view service) {
  if (!options.limit) {
    return std::nullopt;
  }
  return options.limit(service);
}

OsResult<std::optional<std::string>> ReadItem(
    const SecretServiceOptions& options,
    std::string_view service,
    std::string_view account,
    bool authorize) {
  const std::optional<size_t> max_bytes = LimitFor(options, service);
  if (!max_bytes || account.empty()) {
    return base::unexpected(kUnavailable);
  }
  // A prompt is already up. Do not wait for it and do not touch the bus.
  // Contention is not a refusal.
  if (!authorize && SecretServicePromptInFlight()) {
    return base::unexpected(kBusy);
  }
  Operation operation(options);
  if (!operation.Connect()) {
    return base::unexpected(kUnavailable);
  }
  OsResult<SearchResult> found =
      operation.Search(SecretServiceAttributes(service, account));
  if (!found.has_value()) {
    return base::unexpected(found.error());
  }
  dbus::ObjectPath item;
  if (!found->unlocked.empty()) {
    item = found->unlocked.front();
  } else if (!found->locked.empty()) {
    // A quiet read never calls Unlock: that could show a prompt.
    if (!authorize) {
      return base::unexpected(kLocked);
    }
    item = found->locked.front();
    OsResult<void> unlocked = operation.Unlock(item, /*allow_ui=*/true);
    if (!unlocked.has_value()) {
      return base::unexpected(unlocked.error());
    }
  } else {
    return base::ok(std::optional<std::string>());
  }
  OsResult<std::string> secret = operation.ReadSecret(item, *max_bytes);
  if (!secret.has_value()) {
    return base::unexpected(secret.error());
  }
  return base::ok(std::optional<std::string>(std::move(*secret)));
}

OsResult<void> StoreItem(const SecretServiceOptions& options,
                         bool allow_ui,
                         std::string_view service,
                         std::string_view account,
                         std::string_view value) {
  const std::optional<size_t> max_bytes = LimitFor(options, service);
  if (!max_bytes || account.empty() || value.size() > *max_bytes) {
    return base::unexpected(kUnavailable);
  }
  Operation operation(options);
  if (!operation.Connect()) {
    return base::unexpected(kUnavailable);
  }
  OsResult<dbus::ObjectPath> collection =
      operation.DefaultCollection(allow_ui);
  if (!collection.has_value()) {
    return base::unexpected(collection.error());
  }
  OsResult<void> unlocked = operation.Unlock(*collection, allow_ui);
  if (!unlocked.has_value()) {
    return unlocked;
  }
  OsResult<dbus::ObjectPath> session = operation.OpenSession();
  if (!session.has_value()) {
    return base::unexpected(session.error());
  }
  OsResult<void> created = operation.CreateItem(
      *collection, *session, ItemLabel(service),
      SecretServiceAttributes(service, account), value, allow_ui);
  operation.CloseSession(*session);
  return created;
}

OsResult<void> DeleteItems(const SecretServiceOptions& options,
                           bool allow_ui,
                           bool missing_ok,
                           std::string_view service,
                           std::string_view account) {
  if (!LimitFor(options, service) || account.empty()) {
    return base::unexpected(kUnavailable);
  }
  Operation operation(options);
  if (!operation.Connect()) {
    return base::unexpected(kUnavailable);
  }
  OsResult<SearchResult> found =
      operation.Search(SecretServiceAttributes(service, account));
  if (!found.has_value()) {
    return base::unexpected(found.error());
  }
  if (found->unlocked.empty() && found->locked.empty()) {
    if (missing_ok) {
      return base::ok();
    }
    return base::unexpected(kUnavailable);
  }
  for (const dbus::ObjectPath& item : found->locked) {
    OsResult<void> unlocked = operation.Unlock(item, allow_ui);
    if (!unlocked.has_value()) {
      return unlocked;
    }
  }
  std::vector<dbus::ObjectPath> items = std::move(found->unlocked);
  items.insert(items.end(), found->locked.begin(), found->locked.end());
  for (const dbus::ObjectPath& item : items) {
    OsResult<void> deleted = operation.DeleteItem(item, allow_ui);
    if (!deleted.has_value()) {
      return deleted;
    }
  }
  return base::ok();
}

class SecretServiceStore final : public CredentialStore {
 public:
  explicit SecretServiceStore(SecretServiceOptions options)
      : options_(std::move(options)) {}

  OsAvailability Availability() const override {
    return OsAvailability::kSupported;
  }

  OsResult<std::optional<std::string>> Read(
      std::string_view service,
      std::string_view account) const override {
    return ReadItem(options_, service, account, /*authorize=*/false);
  }

 private:
  const SecretServiceOptions options_;
};

class SecretServiceMutation final : public CredentialStoreMutation {
 public:
  SecretServiceMutation(SecretServiceOptions options,
                        bool allow_ui,
                        bool missing_ok)
      : options_(std::move(options)),
        allow_ui_(allow_ui),
        missing_ok_(missing_ok) {}

  OsAvailability Availability() const override {
    return OsAvailability::kSupported;
  }

  OsResult<std::optional<std::string>> AuthorizeRead(
      std::string_view service,
      std::string_view account) override {
    return ReadItem(options_, service, account, /*authorize=*/true);
  }

  OsResult<void> Store(std::string_view service,
                       std::string_view account,
                       std::string_view value) override {
    return StoreItem(options_, allow_ui_, service, account, value);
  }

  OsResult<void> Delete(std::string_view service,
                        std::string_view account) override {
    return DeleteItems(options_, allow_ui_, missing_ok_, service, account);
  }

 private:
  const SecretServiceOptions options_;
  const bool allow_ui_;
  const bool missing_ok_;
};

}  // namespace

SecretServiceOptions::SecretServiceOptions() = default;
SecretServiceOptions::SecretServiceOptions(const SecretServiceOptions&) =
    default;
SecretServiceOptions& SecretServiceOptions::operator=(
    const SecretServiceOptions&) = default;
SecretServiceOptions::~SecretServiceOptions() = default;

std::map<std::string, std::string> SecretServiceAttributes(
    std::string_view service,
    std::string_view account) {
  return {
      {kSchemaAttribute, kSchema},
      {kServiceAttribute, std::string(service)},
      {kAccountAttribute, std::string(account)},
  };
}

std::unique_ptr<CredentialStore> CreateSecretServiceStore(
    SecretServiceOptions options) {
  return std::make_unique<SecretServiceStore>(std::move(options));
}

std::unique_ptr<CredentialStoreMutation> CreateSecretServiceMutation(
    SecretServiceOptions options,
    bool allow_ui,
    bool missing_ok) {
  return std::make_unique<SecretServiceMutation>(std::move(options), allow_ui,
                                                 missing_ok);
}

ScopedSecretServicePrompt::ScopedSecretServicePrompt() {
  PromptCount().fetch_add(1, std::memory_order_acq_rel);
}

ScopedSecretServicePrompt::~ScopedSecretServicePrompt() {
  PromptCount().fetch_sub(1, std::memory_order_acq_rel);
}

bool SecretServicePromptInFlight() {
  return PromptCount().load(std::memory_order_acquire) > 0;
}

}  // namespace magican::os
