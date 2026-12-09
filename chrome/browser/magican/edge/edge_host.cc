// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_host.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/magican/common/private_run_dir.h"
#include "chrome/browser/magican/edge/edge_protocol.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom-shared.h"
#include "url/gurl.h"

namespace magican::edge {
namespace {

constexpr std::string_view kGateway = "http://127.0.0.1:3017";
// The gateway bounds queueing, startup and the full AX action independently.
constexpr auto kCuaHandlerLimit = base::Seconds(130);

base::ScopedFD OpenLegacyRunDirectory(const base::FilePath& runtime_root) {
  if (!runtime_root.IsAbsolute()) {
    return {};
  }
  base::ScopedFD root(
      HANDLE_EINTR(open(runtime_root.value().c_str(),
                        O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)));
  struct statfs volume = {};
  if (!root.is_valid() || fstatfs(root.get(), &volume) != 0 ||
      (volume.f_flags & MNT_IGNORE_OWNERSHIP)) {
    return {};
  }
  base::ScopedFD run(HANDLE_EINTR(openat(
      root.get(), "run", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)));
  struct stat directory = {};
  if (!run.is_valid() || fstat(run.get(), &directory) != 0 ||
      directory.st_uid != geteuid() || (directory.st_mode & 0022) ||
      fstatfs(run.get(), &volume) != 0 ||
      (volume.f_flags & MNT_IGNORE_OWNERSHIP)) {
    return {};
  }
  return run;
}

// Keep the complete Edge authority in one directory generation.
base::ScopedFD OpenRunDirectory(const base::FilePath& runtime_root,
                                std::string* owner_leaf = nullptr) {
  const auto scoped_leaf =
      ScopedRuntimeOwnerMarker(runtime_root, "edge-client.owner");
  if (scoped_leaf.empty()) {
    return {};
  }
  const auto path = GetPrivateRunDirectory();
  if (!path.has_value()) {
    return {};
  }
  auto run = OpenPrivateRunDirectory(*path);
  if (run.has_value()) {
    // A present or unreadable canonical entry is authoritative for the group.
    for (const char* leaf : {scoped_leaf.c_str(), "edge-client.lock",
                             "host-gateway.token", "host-imessage.token"}) {
      struct stat info = {};
      if (fstatat(run->get(), leaf, &info, AT_SYMLINK_NOFOLLOW) == 0 ||
          errno != ENOENT) {
        if (owner_leaf) {
          *owner_leaf = scoped_leaf;
        }
        return std::move(*run);
      }
    }
  } else if (run.error() != RunDirError::kMissing) {
    return {};
  }
  // TODO: Remove this checked read after the cutover release.
  if (owner_leaf) {
    *owner_leaf = "edge-client.owner";
  }
  return OpenLegacyRunDirectory(runtime_root);
}

std::optional<std::string> ReadOwnedSmallFile(int directory,
                                              const char* name,
                                              bool private_file) {
  base::ScopedFD file(HANDLE_EINTR(
      openat(directory, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)));
  struct stat status;
  if (!file.is_valid() || fstat(file.get(), &status) != 0 ||
      !S_ISREG(status.st_mode) || status.st_nlink != 1 ||
      status.st_uid != geteuid() ||
      (status.st_mode & (private_file ? 0077 : 0022))) {
    return std::nullopt;
  }
  std::array<char, 129> buffer;
  const ssize_t bytes =
      HANDLE_EINTR(read(file.get(), buffer.data(), buffer.size()));
  if (bytes <= 0 || bytes >= static_cast<ssize_t>(buffer.size()) ||
      bytes != status.st_size) {
    return std::nullopt;
  }
  return std::string(base::TrimWhitespaceASCII(
      std::string_view(buffer.data(), static_cast<size_t>(bytes)),
      base::TRIM_ALL));
}

std::optional<std::string> ReadToken(int directory, const char* name) {
  auto token = ReadOwnedSmallFile(directory, name, true);
  if (!token || token->size() != 64 || !std::ranges::all_of(*token, [](char c) {
        return base::IsHexDigit(c);
      })) {
    return std::nullopt;
  }
  return token;
}

constexpr net::NetworkTrafficAnnotationTag kHostTraffic =
    net::DefineNetworkTrafficAnnotation("magican_edge_host", R"(
      semantics {
        sender: "Magican Edge"
        description: "Runs an enrolled device operation through its local host."
        trigger: "An Edge capability readiness check or an authenticated, scoped invocation from the selected server."
        data: "A CUA or Messages request and local host authentication headers."
        destination: LOCAL
      }
      policy {
        cookies_allowed: NO
        setting: "Only available when Edge is enrolled and the operator has switched ownership."
        policy_exception_justification: "Local device integration is opt-in."
      })");

}  // namespace

bool BrowserEdgeSelected(const base::FilePath& runtime_root) {
  std::string leaf;
  const auto run = OpenRunDirectory(runtime_root, &leaf);
  return run.is_valid() &&
         ReadOwnedSmallFile(run.get(), leaf.c_str(), false) == "browser";
}

HostReadinessTokens CheckHostReadinessTokens(
    const base::FilePath& runtime_root) {
  const auto run = OpenRunDirectory(runtime_root);
  if (!run.is_valid()) {
    return {};
  }
  return {.host = ReadToken(run.get(), "host-gateway.token").has_value(),
          .messages = ReadToken(run.get(), "host-imessage.token").has_value()};
}

EdgeOwnershipAttempt AcquireEdgeOwnership(
    const base::FilePath& runtime_root,
    const std::optional<base::FilePath>& run_dir_for_testing) {
  const auto leaf = ScopedRuntimeOwnerMarker(runtime_root, "edge-client.owner");
  if (leaf.empty()) {
    return {};
  }
  const auto path = run_dir_for_testing
                        ? *run_dir_for_testing
                        : GetPrivateRunDirectory().value_or(base::FilePath());
  const auto run = OpenPrivateRunDirectory(path);
  if (!run.has_value() ||
      ReadOwnedSmallFile(run->get(), leaf.c_str(), false) != "browser") {
    return {};
  }
  base::ScopedFD lock(HANDLE_EINTR(
      openat(run->get(), "edge-client.lock",
             O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600)));
  struct stat status;
  if (!lock.is_valid() || fstat(lock.get(), &status) != 0 ||
      !S_ISREG(status.st_mode) || status.st_nlink != 1 ||
      status.st_uid != geteuid() || (status.st_mode & 0077) ||
      HANDLE_EINTR(flock(lock.get(), LOCK_EX | LOCK_NB)) != 0) {
    return {.lease = {}, .browser_selected = true};
  }
  if (ReadOwnedSmallFile(run->get(), leaf.c_str(), false) != "browser") {
    return {};
  }
  return {.lease = std::move(lock), .browser_selected = true};
}

HostRequest::HostRequest(scoped_refptr<network::SharedURLLoaderFactory> factory,
                         Callback callback)
    : factory_(std::move(factory)), callback_(std::move(callback)) {}

HostRequest::~HostRequest() = default;

void HostRequest::Start(const base::FilePath& runtime_root,
                        const Invocation& invocation) {
  const bool messages = invocation.capability == kMessages;
  if (messages && invocation.operation == "query") {
    path_ = "/host/imessage/query";
  } else if (invocation.capability == kCua &&
             IsOperationToken(invocation.operation) &&
             invocation.operation != "." && invocation.operation != "..") {
    path_ = base::StrCat({"/host/ax/", invocation.operation});
  }

  auto body = base::WriteJson(invocation.payload);
  if (path_.empty() || !body || body->size() > invocation.max_request_bytes) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&HostRequest::FinishInvalidRequest,
                                  weak_factory_.GetWeakPtr()));
    return;
  }
  body_ = std::move(*body);
  response_limit_ = invocation.max_response_bytes;
  deadline_ =
      base::Time::FromMillisecondsSinceUnixEpoch(invocation.deadline_ms);
  LoadTokens(runtime_root, messages);
}

void HostRequest::StartReadiness(const base::FilePath& runtime_root) {
  readiness_ = true;
  path_ = "/host/imessage/status";
  response_limit_ = 1024;
  deadline_ = base::Time::Now() + base::Seconds(2);
  LoadTokens(runtime_root, false);
}

void HostRequest::LoadTokens(const base::FilePath& runtime_root,
                             bool messages) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock()},
      base::BindOnce(&HostRequest::ReadTokens, runtime_root, messages),
      base::BindOnce(&HostRequest::OnTokens, weak_factory_.GetWeakPtr()));
}

void HostRequest::FinishInvalidRequest() {
  std::move(callback_).Run(std::nullopt, "host_request_invalid");
}

std::optional<HostRequest::Credentials> HostRequest::ReadTokens(
    const base::FilePath& root,
    bool messages) {
  const auto run = OpenRunDirectory(root);
  if (!run.is_valid()) {
    return std::nullopt;
  }
  auto host = ReadToken(run.get(), "host-gateway.token");
  if (!host) {
    return std::nullopt;
  }
  Credentials credentials{std::move(*host), {}};
  if (messages) {
    auto token = ReadToken(run.get(), "host-imessage.token");
    if (!token) {
      return std::nullopt;
    }
    credentials.messages = std::move(*token);
  }
  return credentials;
}

void HostRequest::OnTokens(std::optional<Credentials> credentials) {
  const auto remaining = deadline_ - base::Time::Now();
  if (!remaining.is_positive()) {
    std::move(callback_).Run(std::nullopt, std::string(kDeadlineExceeded));
    return;
  }
  if (!credentials) {
    std::move(callback_).Run(std::nullopt, "host_unavailable");
    return;
  }
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = GURL(base::StrCat({kGateway, path_}));
  request->method = readiness_ ? "GET" : "POST";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->redirect_mode = network::mojom::RedirectMode::kError;
  request->load_flags = net::LOAD_BYPASS_PROXY | net::LOAD_DISABLE_CACHE;
  request->headers.SetHeader("x-magician-host-token", credentials->host);
  if (!credentials->messages.empty()) {
    request->headers.SetHeader("x-magician-imessage-token",
                               credentials->messages);
  }
  loader_ = network::SimpleURLLoader::Create(std::move(request), kHostTraffic);
  loader_->SetTimeoutDuration(path_.starts_with("/host/ax/")
                                  ? std::min(kCuaHandlerLimit, remaining)
                                  : remaining);
  if (!readiness_) {
    loader_->AttachStringForUpload(std::move(body_), "application/json");
  }
  loader_->DownloadAsStream(factory_.get(), this);
}

void HostRequest::OnDataReceived(std::string_view chunk,
                                 base::OnceClosure resume) {
  if (chunk.size() > response_limit_ - response_.size()) {
    loader_.reset();
    std::move(callback_).Run(std::nullopt, "capability_response_too_large");
    return;
  }
  response_.append(chunk);
  std::move(resume).Run();
}

void HostRequest::OnComplete(bool success) {
  if (deadline_ <= base::Time::Now() ||
      loader_->NetError() == net::ERR_TIMED_OUT) {
    std::move(callback_).Run(std::nullopt, std::string(kDeadlineExceeded));
    return;
  }
  if (!success) {
    std::move(callback_).Run(std::nullopt, "host_unavailable");
    return;
  }
  auto reply = base::JSONReader::Read(response_, base::JSON_PARSE_RFC);
  std::move(callback_).Run(std::move(reply), "host_response_invalid");
}

void HostRequest::OnRetry(base::OnceClosure) {
  // Host calls may have side effects. The loader never requests a retry.
  std::move(callback_).Run(std::nullopt, "host_unavailable");
}

}  // namespace magican::edge
