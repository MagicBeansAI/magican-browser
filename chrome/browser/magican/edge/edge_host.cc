// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_host.h"

#include <fcntl.h>
#include <sys/file.h>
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

std::optional<std::string> ReadOwnedSmallFile(const base::FilePath& path,
                                              bool private_file) {
  base::ScopedFD file(HANDLE_EINTR(open(
      path.value().c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)));
  struct stat status;
  if (!file.is_valid() || fstat(file.get(), &status) != 0 ||
      !S_ISREG(status.st_mode) || status.st_uid != geteuid() ||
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

std::optional<std::string> ReadToken(const base::FilePath& path) {
  auto token = ReadOwnedSmallFile(path, true);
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
        trigger: "An authenticated, scoped Edge invocation from the selected server."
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
  return runtime_root.IsAbsolute() &&
         ReadOwnedSmallFile(runtime_root.AppendASCII("run/edge-client.owner"),
                            false) == "browser";
}

EdgeOwnershipAttempt AcquireEdgeOwnership(const base::FilePath& runtime_root) {
  if (!runtime_root.IsAbsolute()) {
    return {};
  }
  const base::FilePath run = runtime_root.AppendASCII("run");
  const base::FilePath marker = run.AppendASCII("edge-client.owner");
  if (ReadOwnedSmallFile(marker, false) != "browser") {
    return {};
  }
  base::ScopedFD lock(HANDLE_EINTR(
      open(run.AppendASCII("edge-client.lock").value().c_str(),
           O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600)));
  struct stat status;
  if (!lock.is_valid() || fstat(lock.get(), &status) != 0 ||
      !S_ISREG(status.st_mode) || status.st_uid != geteuid() ||
      (status.st_mode & 0077) ||
      HANDLE_EINTR(flock(lock.get(), LOCK_EX | LOCK_NB)) != 0) {
    return {.lease = {}, .browser_selected = true};
  }
  if (ReadOwnedSmallFile(marker, false) != "browser") {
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
  const base::FilePath run = root.AppendASCII("run");
  auto host = ReadToken(run.AppendASCII("host-gateway.token"));
  if (!host) {
    return std::nullopt;
  }
  Credentials credentials{std::move(*host), {}};
  if (messages) {
    auto token = ReadToken(run.AppendASCII("host-imessage.token"));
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
  request->method = "POST";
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
  loader_->AttachStringForUpload(std::move(body_), "application/json");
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
