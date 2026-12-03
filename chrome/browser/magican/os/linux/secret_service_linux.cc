// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/secret_service_linux.h"

#include <stdint.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/files/scoped_file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ref.h"
#include "base/memory/ref_counted.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/synchronization/lock.h"
#include "base/synchronization/waitable_event.h"
#include "base/thread_annotations.h"
#include "chrome/browser/magican/common/linux_peer_rules.h"
#include "chrome/browser/magican/common/linux_peer_verifier.h"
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
constexpr char kLockedProperty[] = "Locked";
constexpr char kPropertiesInterface[] = "org.freedesktop.DBus.Properties";
constexpr char kBusDaemonName[] = "org.freedesktop.DBus";
constexpr char kBusDaemonPath[] = "/org/freedesktop/DBus";
constexpr char kBusDaemonInterface[] = "org.freedesktop.DBus";
constexpr char kNameHasNoOwnerError[] =
    "org.freedesktop.DBus.Error.NameHasNoOwner";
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
constexpr OsFailure kNeedsAuthorization{
    OsError::kAuthorizationRequired,
    "The desktop credential store needs an explicit authorization"};
constexpr OsFailure kBusy{
    OsError::kBusy, "A desktop credential prompt is already in progress"};
constexpr OsFailure kDismissed{OsError::kPermissionDenied,
                               "The desktop credential prompt was dismissed"};

std::atomic<int>& PromptCount() {
  static std::atomic<int> count{0};
  return count;
}

// Executable names of Secret Service providers that never show a dialog for
// search, property reads or GetSecret on an unlocked collection. KeePassXC
// is absent on purpose: its SearchItems can raise the database unlock
// dialog and its GetSecret can ask to confirm access.
constexpr auto kQuietProviders = std::to_array<std::string_view>({
    "gnome-keyring-daemon",
    "ksecretd",  // KDE Plasma 6
    "kwalletd6",
    "kwalletd5",
});

// The "ProcessFD" entry of a GetConnectionCredentials reply (a{sv}), or an
// invalid fd when the daemon sent none.
base::ScopedFD ProcessFdFromCredentials(dbus::Response* response) {
  dbus::MessageReader reader(response);
  dbus::MessageReader credentials(nullptr);
  if (!reader.PopArray(&credentials)) {
    return base::ScopedFD();
  }
  while (credentials.HasMoreData()) {
    dbus::MessageReader entry(nullptr);
    std::string key;
    if (!credentials.PopDictEntry(&entry) || !entry.PopString(&key)) {
      return base::ScopedFD();
    }
    if (key != "ProcessFD") {
      continue;
    }
    dbus::MessageReader variant(nullptr);
    base::ScopedFD fd;
    if (!entry.PopVariant(&variant) ||
        variant.GetDataType() != dbus::Message::UNIX_FD ||
        !variant.PopFileDescriptor(&fd)) {
      return base::ScopedFD();
    }
    return fd;
  }
  return base::ScopedFD();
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

// One operation's connection to the Secret Service. Every method blocks.
class Operation {
 public:
  explicit Operation(const SecretServiceOptions& options)
      : options_(options) {}
  Operation(const Operation&) = delete;
  Operation& operator=(const Operation&) = delete;
  ~Operation() = default;

  bool Connect() {
    bus_ = PrivateSessionBus::Connect(options_->bus_factory,
                                      options_->call_hook);
    return !!bus_;
  }

  // Resolves the unique bus name that owns org.freedesktop.secrets and pins
  // the whole operation to it. Asked of the bus daemon, so it never reaches
  // a provider. `may_start`: an explicit authorization may start the service
  // by D-Bus activation; a quiet operation never does, and finds no owner
  // kUnavailable.
  OsResult<void> ResolveOwner(bool may_start) {
    std::optional<std::string> owner = NameOwner();
    if (!owner && may_start) {
      auto start = std::make_unique<dbus::MethodCall>(kBusDaemonInterface,
                                                      "StartServiceByName");
      dbus::MessageWriter writer(start.get());
      writer.AppendString(kSecretsName);
      writer.AppendUint32(0);
      CallBusDaemon(std::move(start));
      owner = NameOwner();
    }
    if (!owner) {
      return base::unexpected(kUnavailable);
    }
    owner_ = std::move(*owner);
    return base::ok();
  }

  // Whether the resolved owner is a provider known to answer quietly
  // (QuietProviderAdmitted: executable, namespaces, loader environment).
  // Runs before every quiet operation's first Secret Service call. The
  // process is the one bound to the unique name's connection, which later
  // calls are addressed to.
  OsResult<void> VerifyQuietProvider() {
    // GetConnectionCredentials' ProcessFD (dbus-broker; dbus-daemon 1.15.x
    // and later) is a pidfd the daemon took for this very connection. A
    // numeric pid (GetConnectionUnixProcessID) is never used: it could be
    // reused by another process before a pidfd is opened for it.
    auto call = std::make_unique<dbus::MethodCall>(kBusDaemonInterface,
                                                   "GetConnectionCredentials");
    dbus::MessageWriter writer(call.get());
    writer.AppendString(owner_);
    BusCallOutcome outcome = CallBusDaemon(std::move(call));
    if (!outcome.response) {
      if (outcome.error_name == kNameHasNoOwnerError) {
        // The owner has gone since it was resolved.
        return base::unexpected(kUnavailable);
      }
      // A daemon without GetConnectionCredentials cannot bind the process.
      return base::unexpected(kNeedsAuthorization);
    }
    base::ScopedFD pidfd = ProcessFdFromCredentials(outcome.response.get());
    if (!pidfd.is_valid()) {
      // No connection-bound pidfd: identity cannot be proven quietly.
      return base::unexpected(kNeedsAuthorization);
    }
    const SecretServiceProviderFacts facts =
        options_->provider_facts ? options_->provider_facts.Run(pidfd.get())
                                 : ReadSecretServiceProviderFacts(pidfd.get());
    if (!QuietProviderAdmitted(facts)) {
      return base::unexpected(kNeedsAuthorization);
    }
    return base::ok();
  }

  // ResolveOwner, then VerifyQuietProvider for a quiet operation.
  OsResult<void> Begin(bool quiet) {
    OsResult<void> resolved = ResolveOwner(/*may_start=*/!quiet);
    if (!resolved.has_value() || !quiet) {
      return resolved;
    }
    return VerifyQuietProvider();
  }

  // The collection behind the "default" alias, or std::nullopt when there is
  // none. ReadAlias never unlocks and never prompts.
  OsResult<std::optional<dbus::ObjectPath>> ReadDefaultCollection() {
    auto read =
        std::make_unique<dbus::MethodCall>(kServiceInterface, "ReadAlias");
    dbus::MessageWriter writer(read.get());
    writer.AppendString(kDefaultAlias);
    BusCallOutcome alias = Call(dbus::ObjectPath(kServicePath), std::move(read));
    if (!alias.response) {
      return base::unexpected(FailureFor(alias));
    }
    dbus::MessageReader reader(alias.response.get());
    dbus::ObjectPath collection;
    if (!reader.PopObjectPath(&collection) || !collection.IsValid()) {
      return base::unexpected(kUnavailable);
    }
    if (collection.value() == kNoPrompt) {
      return base::ok(std::optional<dbus::ObjectPath>());
    }
    return base::ok(std::optional<dbus::ObjectPath>(std::move(collection)));
  }

  // The collection's Locked property. A property read never unlocks.
  OsResult<bool> IsLocked(const dbus::ObjectPath& collection) {
    auto call =
        std::make_unique<dbus::MethodCall>(kPropertiesInterface, "Get");
    dbus::MessageWriter writer(call.get());
    writer.AppendString(kCollectionInterface);
    writer.AppendString(kLockedProperty);
    BusCallOutcome outcome = Call(collection, std::move(call));
    if (!outcome.response) {
      return base::unexpected(FailureFor(outcome));
    }
    dbus::MessageReader reader(outcome.response.get());
    bool locked = true;
    if (!reader.PopVariantOfBool(&locked)) {
      return base::unexpected(kUnavailable);
    }
    return locked;
  }

  // Collection.SearchItems in the one authoritative collection. Searching
  // never unlocks.
  OsResult<std::vector<dbus::ObjectPath>> Search(
      const dbus::ObjectPath& collection,
      const std::map<std::string, std::string>& attributes) {
    auto call =
        std::make_unique<dbus::MethodCall>(kCollectionInterface, "SearchItems");
    dbus::MessageWriter writer(call.get());
    AppendAttributes(writer, attributes);
    BusCallOutcome outcome = Call(collection, std::move(call));
    if (!outcome.response) {
      return base::unexpected(FailureFor(outcome));
    }
    dbus::MessageReader reader(outcome.response.get());
    std::vector<dbus::ObjectPath> items;
    if (!reader.PopArrayOfObjectPaths(&items)) {
      return base::unexpected(kUnavailable);
    }
    return items;
  }

  // Service.Unlock of one collection, showing its prompt if one is needed.
  // Only an explicit authorization gets here: AuthorizeRead, or Store and
  // Delete with `allow_ui`. A quiet operation never calls Unlock, because a
  // provider may unlock at once (an empty-password keyring) and dismissing
  // a prompt afterwards cannot undo that.
  OsResult<void> UnlockWithPrompt(const dbus::ObjectPath& object) {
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
    if (Contains(unlocked, object)) {
      return base::ok();
    }
    if (prompt.value() == kNoPrompt) {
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

  // The default collection, created when the keyring has none. Creating it
  // shows the daemon's new-password prompt, so it needs `allow_ui`.
  OsResult<dbus::ObjectPath> DefaultCollection(bool allow_ui) {
    OsResult<std::optional<dbus::ObjectPath>> existing =
        ReadDefaultCollection();
    if (!existing.has_value()) {
      return base::unexpected(existing.error());
    }
    if (existing->has_value()) {
      return std::move(**existing);
    }
    if (!allow_ui) {
      return base::unexpected(kLocked);
    }
    dbus::ObjectPath collection;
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
    // Every Secret Service call goes to the unique name resolved at the
    // start of the operation, never the well-known name. If that owner
    // exits, the call fails (unique names are never reused) instead of
    // reaching, or activating, a provider this operation did not check.
    return bus_->Call(owner_, path, std::move(call), kCallTimeout);
  }

  BusCallOutcome CallBusDaemon(std::unique_ptr<dbus::MethodCall> call) {
    return bus_->Call(kBusDaemonName, dbus::ObjectPath(kBusDaemonPath),
                      std::move(call), kCallTimeout);
  }

  // org.freedesktop.DBus.GetNameOwner of the well-known name.
  std::optional<std::string> NameOwner() {
    auto call =
        std::make_unique<dbus::MethodCall>(kBusDaemonInterface, "GetNameOwner");
    dbus::MessageWriter writer(call.get());
    writer.AppendString(kSecretsName);
    BusCallOutcome outcome = CallBusDaemon(std::move(call));
    if (!outcome.response) {
      return std::nullopt;
    }
    dbus::MessageReader reader(outcome.response.get());
    std::string owner;
    if (!reader.PopString(&owner) || !owner.starts_with(':')) {
      return std::nullopt;
    }
    return owner;
  }

  // Shows `prompt` and waits for Completed. Quiet reads see the in-flight
  // mark for the whole wait and return kBusy instead of waiting.
  OsResult<PromptResult> RunPrompt(const dbus::ObjectPath& prompt) {
    ScopedSecretServicePrompt in_flight;
    auto waiter = base::MakeRefCounted<PromptWaiter>();
    // Subscribe before Prompt, so a fast Completed is not missed.
    // Only the resolved owner's Completed for this prompt counts.
    if (!bus_->WatchSignal(
            owner_, prompt, kPromptInterface, "Completed",
            base::BindRepeating(&PromptWaiter::OnCompleted, waiter))) {
      Dismiss(prompt);
      return base::unexpected(kUnavailable);
    }
    std::optional<PromptResult> result = ShowAndWait(prompt, *waiter);
    bus_->StopWatchingSignal();
    if (!result) {
      return base::unexpected(kUnavailable);
    }
    if (result->dismissed) {
      return base::unexpected(kDismissed);
    }
    return std::move(*result);
  }

  // Calls Prompt and waits for Completed. Nullopt when Prompt failed. A
  // prompt that outlives the timeout is dismissed and counts as dismissed.
  std::optional<PromptResult> ShowAndWait(const dbus::ObjectPath& prompt,
                                          PromptWaiter& waiter) {
    auto call = std::make_unique<dbus::MethodCall>(kPromptInterface, "Prompt");
    dbus::MessageWriter writer(call.get());
    // No parent window id: the browser has no stable one to offer here.
    writer.AppendString(std::string());
    BusCallOutcome shown = Call(prompt, std::move(call));
    if (!shown.response) {
      return std::nullopt;
    }
    std::optional<PromptResult> result = waiter.Wait(options_->prompt_timeout);
    if (!result) {
      Dismiss(prompt);
      return PromptResult();
    }
    return result;
  }

  void Dismiss(const dbus::ObjectPath& prompt) {
    Call(prompt, std::make_unique<dbus::MethodCall>(kPromptInterface,
                                                    "Dismiss"));
  }

  const raw_ref<const SecretServiceOptions> options_;
  std::unique_ptr<PrivateSessionBus> bus_;
  // The unique name pinned by ResolveOwner. Calls before it fail.
  std::string owner_;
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
  OsResult<void> begun = operation.Begin(/*quiet=*/!authorize);
  if (!begun.has_value()) {
    return base::unexpected(begun.error());
  }
  OsResult<std::optional<dbus::ObjectPath>> collection =
      operation.ReadDefaultCollection();
  if (!collection.has_value()) {
    return base::unexpected(collection.error());
  }
  // No default collection: nothing was ever stored here.
  if (!collection->has_value()) {
    return base::ok(std::optional<std::string>());
  }
  OsResult<bool> locked = operation.IsLocked(**collection);
  if (!locked.has_value()) {
    return base::unexpected(locked.error());
  }
  if (*locked) {
    // A quiet read never calls Unlock and never searches a locked store.
    if (!authorize) {
      return base::unexpected(kLocked);
    }
    OsResult<void> unlocked = operation.UnlockWithPrompt(**collection);
    if (!unlocked.has_value()) {
      return base::unexpected(unlocked.error());
    }
  }
  OsResult<std::vector<dbus::ObjectPath>> items =
      operation.Search(**collection, SecretServiceAttributes(service, account));
  if (!items.has_value()) {
    return base::unexpected(items.error());
  }
  // CreateItem with replace=true keeps at most one match per collection.
  if (items->empty()) {
    return base::ok(std::optional<std::string>());
  }
  OsResult<std::string> secret =
      operation.ReadSecret(items->front(), *max_bytes);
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
  OsResult<void> begun = operation.Begin(/*quiet=*/!allow_ui);
  if (!begun.has_value()) {
    return begun;
  }
  OsResult<dbus::ObjectPath> collection =
      operation.DefaultCollection(allow_ui);
  if (!collection.has_value()) {
    return base::unexpected(collection.error());
  }
  OsResult<bool> locked = operation.IsLocked(*collection);
  if (!locked.has_value()) {
    return base::unexpected(locked.error());
  }
  if (*locked) {
    // Without UI, never Unlock: the provider might unlock at once.
    if (!allow_ui) {
      return base::unexpected(kLocked);
    }
    OsResult<void> unlocked = operation.UnlockWithPrompt(*collection);
    if (!unlocked.has_value()) {
      return unlocked;
    }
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
  OsResult<void> begun = operation.Begin(/*quiet=*/!allow_ui);
  if (!begun.has_value()) {
    return begun;
  }
  const OsResult<void> missing =
      missing_ok ? OsResult<void>(base::ok())
                 : OsResult<void>(base::unexpected(kUnavailable));
  OsResult<std::optional<dbus::ObjectPath>> collection =
      operation.ReadDefaultCollection();
  if (!collection.has_value()) {
    return base::unexpected(collection.error());
  }
  if (!collection->has_value()) {
    return missing;
  }
  // Refuse a locked store before any item changes. Without UI, never
  // Unlock.
  OsResult<bool> locked = operation.IsLocked(**collection);
  if (!locked.has_value()) {
    return base::unexpected(locked.error());
  }
  if (*locked) {
    if (!allow_ui) {
      return base::unexpected(kLocked);
    }
    OsResult<void> unlocked = operation.UnlockWithPrompt(**collection);
    if (!unlocked.has_value()) {
      return unlocked;
    }
  }
  OsResult<std::vector<dbus::ObjectPath>> items =
      operation.Search(**collection, SecretServiceAttributes(service, account));
  if (!items.has_value()) {
    return base::unexpected(items.error());
  }
  if (items->empty()) {
    return missing;
  }
  for (const dbus::ObjectPath& item : *items) {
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

SecretServiceProviderFacts ReadSecretServiceProviderFacts(int pidfd) {
  SecretServiceProviderFacts facts;
  // The pid the connection-bound pidfd names now. It stays that process's
  // while the process lives, which still_running confirms after the reads.
  const std::optional<int> pid = linux_peer::ProcessIdOfPidFd(pidfd);
  if (!pid) {
    return facts;
  }
  const base::FilePath proc_dir =
      base::FilePath("/proc").Append(base::NumberToString(*pid));
  const base::FilePath exe = proc_dir.Append("exe");
  base::FilePath target;
  if (base::ReadSymbolicLink(exe, &target) && target.IsAbsolute()) {
    facts.executable_name = target.BaseName().value();
    const std::optional<linux_peer::FileId> trusted =
        linux_peer::TrustedBinaryId(target.value());
    struct stat running = {};
    facts.executable_trusted =
        trusted && stat(exe.value().c_str(), &running) == 0 &&
        *trusted ==
            linux_peer::FileId{static_cast<uint64_t>(running.st_dev),
                               static_cast<uint64_t>(running.st_ino)};
  }
  facts.process = linux_peer::ReadProcessFacts(proc_dir.value());
  facts.still_running = linux_peer::ProcessStillRunning(pidfd);
  return facts;
}

bool QuietProviderAdmitted(const SecretServiceProviderFacts& facts) {
  return facts.executable_name &&
         IsQuietSecretServiceProvider(*facts.executable_name) &&
         facts.executable_trusted &&
         linux_peer::EvaluateProcess(facts.process) ==
             linux_peer::ProcessVerdict::kAdmitted &&
         facts.still_running;
}

bool IsQuietSecretServiceProvider(std::string_view executable_name) {
  return !executable_name.empty() &&
         std::ranges::find(kQuietProviders, executable_name) !=
             kQuietProviders.end();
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
