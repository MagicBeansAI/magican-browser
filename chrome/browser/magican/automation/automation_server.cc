// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/automation_server.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/ref_counted.h"
#include "base/posix/eintr_wrapper.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/threading/platform_thread.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/threading/thread.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/magican/automation/automation_session.h"
#include "chrome/browser/magican/automation/nul_framing.h"
#include "chrome/browser/magican/automation/peer_verifier.h"

namespace magican::automation {

namespace {

constexpr int kListenBacklog = 16;
// A client must say hello this soon, or the connection (and its reader
// thread) is closed.
constexpr base::TimeDelta kHelloTimeout = base::Seconds(10);
// A client that stops reading: a write that cannot progress for this long
// fails, and output queued beyond this many bytes closes the connection,
// so a stalled client cannot grow the browser's memory without bound.
constexpr int kSendTimeoutSeconds = 30;
constexpr size_t kMaxQueuedOutboundBytes = 4 * kMaxOutboundMessageBytes;
// A client that sends faster than the UI thread handles: the reader stops
// reading (the socket buffer then pushes back on the client) while this much
// read input is still waiting.
constexpr size_t kMaxQueuedInboundBytes = 4 * kMaxInboundMessageBytes;
constexpr base::TimeDelta kInboundBackoff = base::Milliseconds(10);
// After a client half-closes, replies to what it sent (some come back from
// content asynchronously) get this long before the connection closes.
constexpr base::TimeDelta kDrainAfterReadEnd = base::Seconds(5);
constexpr size_t kReadChunkBytes = 64 * 1024;

// A connected socket shared by the reader thread, the writer sequence and
// the UI thread. The descriptor closes when the last user lets go, so a
// queued write can never hit a reused descriptor number.
class SharedSocket : public base::RefCountedThreadSafe<SharedSocket> {
 public:
  explicit SharedSocket(base::ScopedFD fd) : fd_(std::move(fd)) {}

  int fd() const { return fd_.get(); }
  // Unblocks a pending read and makes later writes fail.
  void Shutdown() {
    shut_down_.store(true);
    shutdown(fd_.get(), SHUT_RDWR);
  }
  bool is_shut_down() const { return shut_down_.load(); }

  // Bytes read but not yet handled on the UI thread.
  std::atomic<size_t> inbound_pending{0};

 private:
  friend class base::RefCountedThreadSafe<SharedSocket>;
  ~SharedSocket() = default;

  base::ScopedFD fd_;
  std::atomic<bool> shut_down_{false};
};

// Contract §Endpoint: a peer running as another uid is closed unanswered.
bool PeerIsOwner(int fd) {
#if BUILDFLAG(IS_APPLE)
  uid_t uid = 0;
  gid_t gid = 0;
  if (getpeereid(fd, &uid, &gid) != 0) {
    return false;
  }
  return uid == geteuid();
#elif BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_CHROMEOS)
  struct ucred cred = {};
  socklen_t len = sizeof(cred);
  if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) {
    return false;
  }
  return cred.uid == geteuid();
#else
  return false;
#endif
}

bool FillAddress(const base::FilePath& path, sockaddr_un& address) {
  address = {};
  address.sun_family = AF_UNIX;
  const std::string& value = path.value();
  if (value.empty() || value.size() >= sizeof(address.sun_path)) {
    return false;
  }
  base::span(address.sun_path).copy_prefix_from(base::span(value));
  return true;
}

// The socket's directory is created 0700 if missing. An existing one, which
// Magician's own services create with the default mode
// (host_imessage.rs:58), must be a real directory (not a symlink) owned by
// this user that nobody else can write: then nobody else can create,
// replace or remove the socket, and the 0600 socket keeps other users from
// connecting (contract v1 §1.1; C1 decision on
// out/proposal-C2-run-dir-mode.md, option A).
bool PrepareDirectory(const base::FilePath& dir) {
  if (mkdir(dir.value().c_str(), 0700) != 0 && errno != EEXIST) {
    PLOG(ERROR) << "magican automation: cannot create the socket directory";
    return false;
  }
  struct stat info = {};
  if (lstat(dir.value().c_str(), &info) != 0 || !S_ISDIR(info.st_mode) ||
      info.st_uid != geteuid() || (info.st_mode & (S_IWGRP | S_IWOTH)) != 0) {
    LOG(ERROR) << "magican automation: the socket directory must be a "
                  "directory owned by this user that group and others "
                  "cannot write";
    return false;
  }
  return true;
}

// Removes a stale socket that nothing accepts on (contract §Endpoint). Any
// other file at the path is left alone and the bind fails.
bool ClearStaleSocket(const base::FilePath& path,
                      const sockaddr_un& address) {
  struct stat info = {};
  if (lstat(path.value().c_str(), &info) != 0) {
    return errno == ENOENT;
  }
  if (!S_ISSOCK(info.st_mode) || info.st_uid != geteuid()) {
    LOG(ERROR) << "magican automation: " << path << " exists and is not ours";
    return false;
  }
  base::ScopedFD probe(socket(AF_UNIX, SOCK_STREAM, 0));
  if (probe.is_valid() &&
      HANDLE_EINTR(connect(probe.get(),
                           reinterpret_cast<const sockaddr*>(&address),
                           sizeof(address))) == 0) {
    LOG(ERROR) << "magican automation: another browser serves " << path;
    return false;
  }
  return unlink(path.value().c_str()) == 0 || errno == ENOENT;
}

base::ScopedFD BindAndListen(const base::FilePath& path) {
  sockaddr_un address;
  if (!FillAddress(path, address)) {
    LOG(ERROR) << "magican automation: socket path too long: " << path;
    return base::ScopedFD();
  }
  if (!PrepareDirectory(path.DirName()) || !ClearStaleSocket(path, address)) {
    return base::ScopedFD();
  }
  base::ScopedFD fd(socket(AF_UNIX, SOCK_STREAM, 0));
  if (!fd.is_valid()) {
    PLOG(ERROR) << "magican automation: socket";
    return base::ScopedFD();
  }
  fcntl(fd.get(), F_SETFD, FD_CLOEXEC);
  if (bind(fd.get(), reinterpret_cast<const sockaddr*>(&address),
           sizeof(address)) != 0) {
    PLOG(ERROR) << "magican automation: bind " << path;
    return base::ScopedFD();
  }
  // The socket is 0600 before listen(): until then nothing can connect,
  // whatever mode the directory has; and every peer is checked by uid and
  // signature before a byte is read.
  if (chmod(path.value().c_str(), 0600) != 0 ||
      listen(fd.get(), kListenBacklog) != 0) {
    PLOG(ERROR) << "magican automation: listen " << path;
    unlink(path.value().c_str());
    return base::ScopedFD();
  }
  return fd;
}

// Joins and deletes a thread off the UI thread, as
// devtools_pipe_handler.cc does.
void DeleteThreadSoon(std::unique_ptr<base::Thread> thread) {
  if (!thread) {
    return;
  }
  base::ThreadPool::CreateSequencedTaskRunner(
      {base::MayBlock(), base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN,
       base::WithBaseSyncPrimitives(), base::TaskPriority::BEST_EFFORT})
      ->DeleteSoon(FROM_HERE, std::move(thread));
}

}  // namespace

// ---------------------------------------------------------------------------
// Acceptor: a blocking accept loop on its own thread, woken by a pipe.

class AutomationServer::Acceptor {
 public:
  Acceptor() = default;
  Acceptor(const Acceptor&) = delete;
  Acceptor& operator=(const Acceptor&) = delete;

  ~Acceptor() {
    if (wake_write_.is_valid()) {
      const char byte = 0;
      HANDLE_EINTR(write(wake_write_.get(), &byte, 1));
    }
    DeleteThreadSoon(std::move(thread_));
  }

  bool Start(base::ScopedFD listen_fd,
             std::unique_ptr<PeerVerifier> verifier,
             base::WeakPtr<AutomationServer> server) {
    int pipe_fds[2];
    if (pipe(pipe_fds) != 0) {
      return false;
    }
    base::ScopedFD wake_read(pipe_fds[0]);
    wake_write_.reset(pipe_fds[1]);

    thread_ = std::make_unique<base::Thread>("MagicanAutomationAccept");
    if (!thread_->Start()) {
      return false;
    }
    thread_->task_runner()->PostTask(
        FROM_HERE,
        base::BindOnce(&Acceptor::AcceptLoop, std::move(listen_fd),
                       std::move(wake_read), std::move(verifier),
                       base::SequencedTaskRunner::GetCurrentDefault(),
                       std::move(server)));
    return true;
  }

 private:
  static void AcceptLoop(base::ScopedFD listen_fd,
                         base::ScopedFD wake_fd,
                         std::unique_ptr<PeerVerifier> verifier,
                         scoped_refptr<base::SequencedTaskRunner> ui,
                         base::WeakPtr<AutomationServer> server) {
    while (true) {
      std::array<pollfd, 2> fds = {{{listen_fd.get(), POLLIN, 0},
                                    {wake_fd.get(), POLLIN, 0}}};
      if (HANDLE_EINTR(poll(fds.data(), fds.size(), -1)) < 0) {
        PLOG(ERROR) << "magican automation: poll";
        return;
      }
      if (fds[1].revents) {
        return;
      }
      if (!(fds[0].revents & POLLIN)) {
        continue;
      }
      base::ScopedFD client(HANDLE_EINTR(accept(listen_fd.get(), nullptr,
                                                nullptr)));
      if (!client.is_valid()) {
        continue;
      }
      if (!PeerIsOwner(client.get())) {
        LOG(WARNING) << "magican automation: method=peer_check code=uid_refused";
        continue;
      }
      // Lane authority B: only our own signed clients, unless the developer
      // escape is on. Checked here, off the UI thread: validation reads the
      // peer's binary from disk.
      std::optional<PeerIdentity> peer = verifier->Check(client.get());
      if (!peer) {
        continue;
      }
      fcntl(client.get(), F_SETFD, FD_CLOEXEC);
#if BUILDFLAG(IS_APPLE)
      const int on = 1;
      setsockopt(client.get(), SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
      const struct timeval send_timeout = {kSendTimeoutSeconds, 0};
      setsockopt(client.get(), SOL_SOCKET, SO_SNDTIMEO, &send_timeout,
                 sizeof(send_timeout));
      ui->PostTask(FROM_HERE,
                   base::BindOnce(&AutomationServer::OnAccepted, server,
                                  std::move(client), std::move(*peer)));
    }
  }

  base::ScopedFD wake_write_;
  std::unique_ptr<base::Thread> thread_;
};

// ---------------------------------------------------------------------------
// Connection: one client. Lives on the UI thread.

class AutomationServer::Connection {
 public:
  Connection(AutomationServer* server,
             AutomationHost* host,
             base::ScopedFD fd,
             PeerIdentity peer)
      : server_(server),
        socket_(base::MakeRefCounted<SharedSocket>(std::move(fd))),
        writer_(base::ThreadPool::CreateSequencedTaskRunner(
            {base::MayBlock(), base::TaskPriority::USER_BLOCKING,
             base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN})) {
    session_ = std::make_unique<AutomationSession>(
        host, std::move(peer),
        // Not bound to the method itself: a WeakPtr receiver only binds
        // methods that return void, and the session needs the result.
        base::BindRepeating(
            [](base::WeakPtr<Connection> connection, std::string message) {
              return connection && connection->SendToClient(std::move(message));
            },
            weak_factory_.GetWeakPtr()),
        base::BindOnce(&Connection::CloseAfterPendingWrites,
                       weak_factory_.GetWeakPtr()));
    session_->SetCancellableSender(base::BindRepeating(
        [](base::WeakPtr<Connection> connection, std::string message,
           scoped_refptr<TabOutputCancellation> cancellation) {
          return connection && connection->SendToClient(
                                   std::move(message), std::move(cancellation));
        },
        weak_factory_.GetWeakPtr()));
  }

  Connection(const Connection&) = delete;
  Connection& operator=(const Connection&) = delete;

  ~Connection() {
    // Detach every tab this connection attached (contract §Scope) before
    // the socket goes.
    session_.reset();
    socket_->Shutdown();
    DeleteThreadSoon(std::move(reader_));
  }

  bool Start() {
    reader_ = std::make_unique<base::Thread>("MagicanAutomationRead");
    if (!reader_->Start()) {
      return false;
    }
    reader_->task_runner()->PostTask(
        FROM_HERE,
        base::BindOnce(&Connection::ReadLoop, socket_,
                       base::SequencedTaskRunner::GetCurrentDefault(),
                       weak_factory_.GetWeakPtr()));
    hello_timer_.Start(FROM_HERE, kHelloTimeout,
                       base::BindOnce(&Connection::OnHelloTimeout,
                                      base::Unretained(this)));
    return true;
  }

 private:
  // Reader thread: blocking reads split on NUL, one UI task per message.
  static void ReadLoop(scoped_refptr<SharedSocket> socket,
                       scoped_refptr<base::SequencedTaskRunner> ui,
                       base::WeakPtr<Connection> connection) {
    NulFrameReader reader;
    std::vector<uint8_t> buffer(kReadChunkBytes);
    while (true) {
      while (socket->inbound_pending.load() > kMaxQueuedInboundBytes) {
        if (socket->is_shut_down()) {
          return;
        }
        base::PlatformThread::Sleep(kInboundBackoff);
      }
      const ssize_t read_bytes =
          HANDLE_EINTR(read(socket->fd(), buffer.data(), buffer.size()));
      if (read_bytes == 0 && !socket->is_shut_down()) {
        // The client closed its write side. Messages already read still
        // get their replies before the connection closes.
        ui->PostTask(FROM_HERE,
                     base::BindOnce(&Connection::OnReadEnded, connection));
        return;
      }
      if (read_bytes <= 0) {
        // A read error, or EOF after this side shut the socket down.
        break;
      }
      std::vector<std::string> messages;
      const NulFrameReader::Result result = reader.Append(
          base::span(buffer).first(static_cast<size_t>(read_bytes)),
          messages);
      for (std::string& message : messages) {
        socket->inbound_pending.fetch_add(message.size());
        ui->PostTask(FROM_HERE, base::BindOnce(&Connection::OnMessage,
                                               connection, std::move(message)));
      }
      if (result == NulFrameReader::Result::kOverflow) {
        // Contract §Framing: an oversize message closes the connection.
        LOG(WARNING) << "magican automation: method=frame code=oversize";
        break;
      }
    }
    ui->PostTask(FROM_HERE,
                 base::BindOnce(&Connection::OnClosed, connection));
  }

  // Writer sequence: one framed message, written in full.
  static bool WriteAll(const scoped_refptr<SharedSocket>& socket,
                       const std::string& data,
                       const TabOutputCancellation* cancellation) {
    // Lets the pool add a worker while this one waits on a slow reader.
    base::ScopedBlockingCall blocking(FROM_HERE,
                                      base::BlockingType::WILL_BLOCK);
    base::span<const char> rest(data);
    auto deadline = base::TimeTicks::Now() + base::Seconds(kSendTimeoutSeconds);
    while (!rest.empty()) {
      if (cancellation && cancellation->data.IsSet()) {
        // An unsent frame can be dropped. A partial frame requires closing the
        // stream so it cannot be joined to the next JSON message.
        return rest.size() == data.size();
      }
      int flags = cancellation ? MSG_DONTWAIT : 0;
#if BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_CHROMEOS)
      flags |= MSG_NOSIGNAL;
#endif
      const ssize_t n =
          HANDLE_EINTR(send(socket->fd(), rest.data(), rest.size(), flags));
      if (n < 0 && cancellation && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        // Check revocation even while the receiver keeps its socket full.
        struct pollfd writable = {socket->fd(), POLLOUT, 0};
        if (base::TimeTicks::Now() >= deadline ||
            HANDLE_EINTR(poll(&writable, 1, 25)) < 0) {
          return false;
        }
        continue;
      }
      if (n <= 0) {
        return false;
      }
      rest = rest.subspan(static_cast<size_t>(n));
      if (cancellation) {
        deadline = base::TimeTicks::Now() + base::Seconds(kSendTimeoutSeconds);
      }
    }
    return true;
  }

  static void Write(scoped_refptr<SharedSocket> socket,
                    std::string data,
                    scoped_refptr<TabOutputCancellation> cancellation,
                    scoped_refptr<base::SequencedTaskRunner> ui,
                    base::WeakPtr<Connection> connection) {
    if (!WriteAll(socket, data, cancellation.get())) {
      socket->Shutdown();
      ui->PostTask(FROM_HERE,
                   base::BindOnce(&Connection::OnClosed, connection));
      return;
    }
    ui->PostTask(FROM_HERE, base::BindOnce(&Connection::OnWritten, connection,
                                           data.size()));
  }

  // Runs after every write queued before it.
  static void ShutdownAfterWrites(scoped_refptr<SharedSocket> socket,
                                  scoped_refptr<base::SequencedTaskRunner> ui,
                                  base::WeakPtr<Connection> connection) {
    socket->Shutdown();
    ui->PostTask(FROM_HERE,
                 base::BindOnce(&Connection::OnClosed, connection));
  }

  // False when the frame was not queued for writing: the client stopped
  // reading and the connection is closing.
  bool SendToClient(
      std::string message,
      scoped_refptr<TabOutputCancellation> cancellation = nullptr) {
    std::string framed = FrameMessage(message);
    queued_bytes_ += framed.size();
    if (queued_bytes_ > kMaxQueuedOutboundBytes) {
      if (!overflowed_) {
        overflowed_ = true;
        LOG(WARNING) << "magican automation: method=outbound code=queue_limit";
        // Posted: this runs inside the session, which closing destroys.
        base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
            FROM_HERE,
            base::BindOnce(&Connection::OnClosed, weak_factory_.GetWeakPtr()));
      }
      return false;
    }
    writer_->PostTask(
        FROM_HERE,
        base::BindOnce(&Connection::Write, socket_, std::move(framed),
                       std::move(cancellation),
                       base::SequencedTaskRunner::GetCurrentDefault(),
                       weak_factory_.GetWeakPtr()));
    return true;
  }

  void OnWritten(size_t bytes) {
    queued_bytes_ -= std::min(bytes, queued_bytes_);
  }

  // The session asked to close (hello refused): its error reply is already
  // queued, so close only once the writer has sent it.
  void CloseAfterPendingWrites() {
    writer_->PostTask(
        FROM_HERE,
        base::BindOnce(&Connection::ShutdownAfterWrites, socket_,
                       base::SequencedTaskRunner::GetCurrentDefault(),
                       weak_factory_.GetWeakPtr()));
  }

  void OnMessage(std::string message) {
    socket_->inbound_pending.fetch_sub(message.size());
    session_->OnClientMessage(message);
  }

  // Orderly EOF: let replies to messages already handled go out (they are
  // queued on the writer, or still coming back from content), then close.
  void OnReadEnded() {
    hello_timer_.Stop();
    // A Magician that closed or crashed is no longer a control recipient,
    // even while its replies drain (Codex fix round 1, I-1).
    session_->OnClientReadEnded();
    drain_timer_.Start(FROM_HERE, kDrainAfterReadEnd,
                       base::BindOnce(&Connection::CloseAfterPendingWrites,
                                      base::Unretained(this)));
  }

  void OnHelloTimeout() {
    if (!session_->hello_done()) {
      LOG(WARNING) << "magican automation: method=Magican.hello code=timeout";
      // Deletes `this`.
      OnClosed();
    }
  }

  void OnClosed() {
    // A lost connection while the browser runs: the Edge worker's control
    // connection ends its lanes before it goes (Gap 5). Server shutdown
    // destroys connections without this.
    session_->OnConnectionLost();
    // Deletes `this`.
    server_->OnConnectionClosed(this);
  }

  const raw_ptr<AutomationServer> server_;
  scoped_refptr<SharedSocket> socket_;
  scoped_refptr<base::SequencedTaskRunner> writer_;
  std::unique_ptr<base::Thread> reader_;
  std::unique_ptr<AutomationSession> session_;
  base::OneShotTimer hello_timer_;
  base::OneShotTimer drain_timer_;
  // Framed bytes handed to the writer and not yet written. UI thread.
  size_t queued_bytes_ = 0;
  bool overflowed_ = false;
  base::WeakPtrFactory<Connection> weak_factory_{this};
};

// ---------------------------------------------------------------------------

// static
bool AutomationServer::IsServed(const base::FilePath& socket_path) {
  sockaddr_un address;
  if (!FillAddress(socket_path, address)) {
    return false;
  }
  base::ScopedFD probe(socket(AF_UNIX, SOCK_STREAM, 0));
  return probe.is_valid() &&
         HANDLE_EINTR(connect(probe.get(),
                              reinterpret_cast<const sockaddr*>(&address),
                              sizeof(address))) == 0;
}

// static
std::unique_ptr<AutomationServer> AutomationServer::Start(
    const base::FilePath& socket_path,
    AutomationHost* host,
    std::unique_ptr<PeerVerifier> verifier) {
  base::ScopedFD listen_fd = BindAndListen(socket_path);
  if (!listen_fd.is_valid()) {
    return nullptr;
  }
  std::unique_ptr<AutomationServer> server(
      new AutomationServer(socket_path, host));
  server->acceptor_ = std::make_unique<Acceptor>();
  if (!server->acceptor_->Start(std::move(listen_fd), std::move(verifier),
                                server->weak_factory_.GetWeakPtr())) {
    LOG(ERROR) << "magican automation: cannot start the accept thread";
    return nullptr;
  }
  LOG(WARNING) << "magican automation: serving " << socket_path;
  return server;
}

AutomationServer::AutomationServer(base::FilePath socket_path,
                                   AutomationHost* host)
    : socket_path_(std::move(socket_path)), host_(host) {}

AutomationServer::~AutomationServer() {
  // Tearing down is not the supervisor going away.
  on_supervisor_closed_.Reset();
  supervisor_connection_ = nullptr;
  acceptor_.reset();
  connections_.clear();
  unlink(socket_path_.value().c_str());
}

base::ScopedFD AutomationServer::OpenPrivateEndpoint(InternalRole role) {
  if (role == InternalRole::kNone) {
    return base::ScopedFD();
  }
  int fds[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
    PLOG(ERROR) << "magican automation: socketpair";
    return base::ScopedFD();
  }
  base::ScopedFD server_end(fds[0]);
  base::ScopedFD client_end(fds[1]);
  for (const int fd : {server_end.get(), client_end.get()}) {
    fcntl(fd, F_SETFD, FD_CLOEXEC);
#if BUILDFLAG(IS_APPLE)
    const int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
  }
  // As for an accepted socket: a client that stops reading cannot stall the
  // writer for long.
  const struct timeval send_timeout = {kSendTimeoutSeconds, 0};
  setsockopt(server_end.get(), SOL_SOCKET, SO_SNDTIMEO, &send_timeout,
             sizeof(send_timeout));
  auto connection = std::make_unique<Connection>(
      this, host_, std::move(server_end), PeerIdentity::Internal(role));
  Connection* key = connection.get();
  if (!connection->Start()) {
    return base::ScopedFD();
  }
  connections_.emplace(key, std::move(connection));
  return client_end;
}

bool AutomationServer::AdoptSupervisorChannel(base::ScopedFD fd,
                                              base::OnceClosure on_closed) {
  fcntl(fd.get(), F_SETFD, FD_CLOEXEC);
#if BUILDFLAG(IS_APPLE)
  const int on = 1;
  setsockopt(fd.get(), SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
  const struct timeval send_timeout = {kSendTimeoutSeconds, 0};
  setsockopt(fd.get(), SOL_SOCKET, SO_SNDTIMEO, &send_timeout,
             sizeof(send_timeout));
  auto connection = std::make_unique<Connection>(
      this, host_, std::move(fd), PeerIdentity::SupervisorChannel());
  Connection* key = connection.get();
  if (!connection->Start()) {
    return false;
  }
  supervisor_connection_ = key;
  on_supervisor_closed_ = std::move(on_closed);
  connections_.emplace(key, std::move(connection));
  return true;
}

void AutomationServer::OnAccepted(base::ScopedFD fd, PeerIdentity peer) {
  auto connection = std::make_unique<Connection>(this, host_, std::move(fd),
                                                 std::move(peer));
  Connection* key = connection.get();
  if (!connection->Start()) {
    return;
  }
  connections_.emplace(key, std::move(connection));
}

void AutomationServer::OnConnectionClosed(Connection* connection) {
  if (connection == supervisor_connection_) {
    supervisor_connection_ = nullptr;
    if (on_supervisor_closed_) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, std::move(on_supervisor_closed_));
    }
  }
  connections_.erase(connection);
}

}  // namespace magican::automation
