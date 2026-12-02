// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/private_endpoint.h"

#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/posix/eintr_wrapper.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/threading/thread.h"
#include "build/build_config.h"
#include "chrome/browser/magican/automation/nul_framing.h"

namespace magican::automation {

namespace {

constexpr size_t kReadChunkBytes = 64 * 1024;
// The server sends up to kMaxOutboundMessageBytes per message; the client
// accepts that much, so a large reply does not end the connection.
constexpr size_t kMaxReadMessageBytes = kMaxOutboundMessageBytes;
// Bytes handed to the writer and not yet written. The server reads at most
// kMaxInboundMessageBytes per message.
constexpr size_t kMaxQueuedOutboundBytes = 4 * kMaxInboundMessageBytes;

// Shared by the reader thread, the writer sequence and the owner. The
// descriptor closes when the last user lets go.
class EndpointSocket : public base::RefCountedThreadSafe<EndpointSocket> {
 public:
  explicit EndpointSocket(base::ScopedFD fd) : fd_(std::move(fd)) {}

  int fd() const { return fd_.get(); }
  void Shutdown() {
    shut_down_.store(true);
    shutdown(fd_.get(), SHUT_RDWR);
  }
  bool is_shut_down() const { return shut_down_.load(); }

 private:
  friend class base::RefCountedThreadSafe<EndpointSocket>;
  ~EndpointSocket() = default;

  base::ScopedFD fd_;
  std::atomic<bool> shut_down_{false};
};

void DeleteThreadSoon(std::unique_ptr<base::Thread> thread) {
  if (!thread) {
    return;
  }
  base::ThreadPool::CreateSequencedTaskRunner(
      {base::MayBlock(), base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN,
       base::WithBaseSyncPrimitives(), base::TaskPriority::BEST_EFFORT})
      ->DeleteSoon(FROM_HERE, std::move(thread));
}

class PrivateEndpointClient : public PrivateEndpoint {
 public:
  explicit PrivateEndpointClient(base::ScopedFD fd)
      : socket_(base::MakeRefCounted<EndpointSocket>(std::move(fd))),
        writer_(base::ThreadPool::CreateSequencedTaskRunner(
            {base::MayBlock(), base::TaskPriority::USER_BLOCKING,
             base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN})) {}

  PrivateEndpointClient(const PrivateEndpointClient&) = delete;
  PrivateEndpointClient& operator=(const PrivateEndpointClient&) = delete;

  ~PrivateEndpointClient() override {
    // Messages already queued (the Edge worker's last closeLane and
    // revokeLane) still reach the server: the shutdown runs after them on
    // the writer. The reader then sees the shutdown and ends.
    writer_->PostTask(FROM_HERE,
                      base::BindOnce(&EndpointSocket::Shutdown, socket_));
    DeleteThreadSoon(std::move(reader_));
  }

  void Start(MessageCallback on_message, base::OnceClosure closed) override {
    CHECK(!reader_);
    on_message_ = std::move(on_message);
    closed_callback_ = std::move(closed);
    reader_ = std::make_unique<base::Thread>("MagicanPrivateEndpointRead");
    if (!reader_->Start()) {
      PostClosed();
      return;
    }
    reader_->task_runner()->PostTask(
        FROM_HERE, base::BindOnce(&PrivateEndpointClient::ReadLoop, socket_,
                                  base::SequencedTaskRunner::GetCurrentDefault(),
                                  weak_factory_.GetWeakPtr()));
  }

  bool Send(std::string_view message) override {
    if (closed_) {
      return false;
    }
    std::string framed = FrameMessage(message);
    queued_bytes_ += framed.size();
    if (queued_bytes_ > kMaxQueuedOutboundBytes) {
      LOG(WARNING) << "magican automation: method=private_endpoint "
                      "code=queue_limit";
      PostClosed();
      return false;
    }
    writer_->PostTask(
        FROM_HERE, base::BindOnce(&PrivateEndpointClient::Write, socket_,
                                  std::move(framed),
                                  base::SequencedTaskRunner::GetCurrentDefault(),
                                  weak_factory_.GetWeakPtr()));
    return true;
  }

 private:
  // Reader thread: blocking reads split on NUL, one task per message.
  static void ReadLoop(scoped_refptr<EndpointSocket> socket,
                       scoped_refptr<base::SequencedTaskRunner> owner,
                       base::WeakPtr<PrivateEndpointClient> client) {
    NulFrameReader reader(kMaxReadMessageBytes);
    std::vector<uint8_t> buffer(kReadChunkBytes);
    while (!socket->is_shut_down()) {
      const ssize_t read_bytes =
          HANDLE_EINTR(read(socket->fd(), buffer.data(), buffer.size()));
      if (read_bytes <= 0) {
        break;
      }
      std::vector<std::string> messages;
      const NulFrameReader::Result result = reader.Append(
          base::span(buffer).first(static_cast<size_t>(read_bytes)),
          messages);
      for (std::string& message : messages) {
        owner->PostTask(FROM_HERE,
                        base::BindOnce(&PrivateEndpointClient::OnMessage,
                                       client, std::move(message)));
      }
      if (result == NulFrameReader::Result::kOverflow) {
        LOG(WARNING) << "magican automation: method=private_endpoint "
                        "code=oversize";
        break;
      }
    }
    owner->PostTask(FROM_HERE,
                    base::BindOnce(&PrivateEndpointClient::OnClosed, client));
  }

  // Writer sequence: one framed message, written in full.
  static void Write(scoped_refptr<EndpointSocket> socket,
                    std::string data,
                    scoped_refptr<base::SequencedTaskRunner> owner,
                    base::WeakPtr<PrivateEndpointClient> client) {
    bool written = true;
    {
      base::ScopedBlockingCall blocking(FROM_HERE,
                                        base::BlockingType::WILL_BLOCK);
      base::span<const char> rest(data);
      while (!rest.empty()) {
#if BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_CHROMEOS)
        const ssize_t n = HANDLE_EINTR(
            send(socket->fd(), rest.data(), rest.size(), MSG_NOSIGNAL));
#else
        const ssize_t n =
            HANDLE_EINTR(write(socket->fd(), rest.data(), rest.size()));
#endif
        if (n <= 0) {
          written = false;
          break;
        }
        rest = rest.subspan(static_cast<size_t>(n));
      }
    }
    if (!written) {
      owner->PostTask(FROM_HERE,
                      base::BindOnce(&PrivateEndpointClient::OnClosed, client));
      return;
    }
    owner->PostTask(FROM_HERE, base::BindOnce(&PrivateEndpointClient::OnWritten,
                                              client, data.size()));
  }

  void OnMessage(std::string message) {
    if (!closed_ && on_message_) {
      on_message_.Run(std::move(message));
    }
  }

  void OnWritten(size_t bytes) {
    queued_bytes_ -= std::min(bytes, queued_bytes_);
  }

  void PostClosed() {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&PrivateEndpointClient::OnClosed,
                                  weak_factory_.GetWeakPtr()));
  }

  void OnClosed() {
    if (closed_) {
      return;
    }
    closed_ = true;
    socket_->Shutdown();
    if (closed_callback_) {
      // May destroy `this`.
      std::move(closed_callback_).Run();
    }
  }

  scoped_refptr<EndpointSocket> socket_;
  scoped_refptr<base::SequencedTaskRunner> writer_;
  std::unique_ptr<base::Thread> reader_;
  MessageCallback on_message_;
  base::OnceClosure closed_callback_;
  size_t queued_bytes_ = 0;
  bool closed_ = false;
  base::WeakPtrFactory<PrivateEndpointClient> weak_factory_{this};
};

}  // namespace

std::unique_ptr<PrivateEndpoint> CreatePrivateEndpoint(base::ScopedFD fd) {
  if (!fd.is_valid()) {
    return nullptr;
  }
#if BUILDFLAG(IS_APPLE)
  // A write after the server closed fails instead of raising SIGPIPE.
  const int on = 1;
  setsockopt(fd.get(), SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
  return std::make_unique<PrivateEndpointClient>(std::move(fd));
}

}  // namespace magican::automation
