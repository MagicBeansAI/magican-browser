// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_server.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/no_destructor.h"
#include "base/numerics/byte_conversions.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/string_view_util.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/threading/platform_thread.h"
#include "base/threading/thread.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/credential/credential_policy.h"

#if BUILDFLAG(IS_MAC)
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <bsm/libbsm.h>

#include "base/apple/scoped_cftyperef.h"
#include "base/mac/process_requirement.h"
#elif BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/common/linux_peer_rules.h"
#include "chrome/browser/magican/common/linux_peer_verifier.h"
#endif

namespace magican::credential {

std::vector<std::string> AdmittedCredentialPeerIdentifiers() {
  return {"com.magicbeans.magician", "ai.magicbeans.magican.desktop",
          "ai.magicbeans.magican.desktop-helper"};
}

std::vector<std::string> AdmittedAppsPeerIdentifiers() {
  return {"com.magicbeans.magician", "ai.magicbeans.magican.desktop"};
}

namespace {

constexpr int kListenBacklog = 4;
constexpr int kIoTimeoutSeconds = 15;
// The store and the transport wait on WaitableEvents: the Linux Secret
// Service for its bus sequence and prompts, both transports for the
// response.
constexpr base::TaskTraits kReplyTraits{
    base::MayBlock(), base::WithBaseSyncPrimitives(),
    base::TaskPriority::USER_VISIBLE,
    base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN};

std::string ErrorJson(std::string_view error) {
  base::DictValue dict;
  dict.Set("ok", false);
  dict.Set("error", error);
  std::optional<std::string> json = base::WriteJsonWithOptions(
      dict, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!json) {
    return "{\"ok\":false,\"error\":\"credential request is malformed\"}";
  }
  return *json;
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

// `run` is created 0700. An existing directory must be a real directory
// (not a symlink) owned by this user with no group or other bits.
bool PrepareRunDirectory(const base::FilePath& dir) {
  if (mkdir(dir.value().c_str(), 0700) != 0 && errno != EEXIST) {
    PLOG(ERROR) << "magican credential: cannot create the socket directory";
    return false;
  }
  struct stat info = {};
  if (lstat(dir.value().c_str(), &info) != 0 || !S_ISDIR(info.st_mode) ||
      info.st_uid != geteuid() || (info.st_mode & 077) != 0) {
    LOG(ERROR) << "magican credential: the socket directory must be mode 0700 "
                  "and owned by this user";
    return false;
  }
  return true;
}

bool ClearStaleSocket(const base::FilePath& path, const sockaddr_un& address) {
  struct stat info = {};
  if (lstat(path.value().c_str(), &info) != 0) {
    return errno == ENOENT;
  }
  if (!S_ISSOCK(info.st_mode) || info.st_uid != geteuid()) {
    LOG(ERROR) << "magican credential: the socket path exists and is not ours";
    return false;
  }
  base::ScopedFD probe(socket(AF_UNIX, SOCK_STREAM, 0));
  if (probe.is_valid() &&
      HANDLE_EINTR(connect(probe.get(),
                           reinterpret_cast<const sockaddr*>(&address),
                           sizeof(address))) == 0) {
    LOG(ERROR) << "magican credential: another process is already listening";
    return false;
  }
  return unlink(path.value().c_str()) == 0 || errno == ENOENT;
}

#if BUILDFLAG(IS_MAC)
struct PeerGate {
  std::optional<base::mac::ProcessRequirement> requirement;
  bool open = false;
};

// An ad-hoc signed browser has no Team ID. ProcessRequirement then admits
// every process, so a gate that cannot build a real requirement stays shut.
PeerGate MakePeerGate(std::vector<std::string> identifiers) {
  PeerGate gate;
  gate.requirement = base::mac::ProcessRequirement::Builder()
                         .IdentifierIsOneOf(std::move(identifiers))
                         .SignedWithSameIdentity()
                         .Build();
  gate.open = gate.requirement && gate.requirement->AsSecRequirement();
  return gate;
}

const PeerGate& CredentialPeerGate() {
  static const base::NoDestructor<PeerGate> gate(
      MakePeerGate(AdmittedCredentialPeerIdentifiers()));
  return *gate;
}

const PeerGate& AppsPeerGate() {
  static const base::NoDestructor<PeerGate> gate(
      MakePeerGate(AdmittedAppsPeerIdentifiers()));
  return *gate;
}

bool SignatureMatches(const base::mac::ProcessRequirement& requirement,
                      audit_token_t token) {
  base::apple::ScopedCFTypeRef<SecRequirementRef> sec_requirement =
      requirement.AsSecRequirement();
  if (!sec_requirement) {
    return false;
  }
  // A span of the token object. memcpy of the raw bytes fails unsafe-buffers.
  const auto token_bytes = base::byte_span_from_ref(token);
  base::apple::ScopedCFTypeRef<CFDataRef> token_data(CFDataCreate(
      nullptr, token_bytes.data(), static_cast<CFIndex>(token_bytes.size())));
  if (!token_data) {
    return false;
  }
  base::apple::ScopedCFTypeRef<CFMutableDictionaryRef> attributes(
      CFDictionaryCreateMutable(nullptr, 1, &kCFTypeDictionaryKeyCallBacks,
                                &kCFTypeDictionaryValueCallBacks));
  if (!attributes) {
    return false;
  }
  CFDictionarySetValue(attributes.get(), kSecGuestAttributeAudit,
                       token_data.get());
  base::apple::ScopedCFTypeRef<SecCodeRef> code;
  if (SecCodeCopyGuestWithAttributes(nullptr, attributes.get(),
                                     kSecCSDefaultFlags,
                                     code.InitializeInto()) != errSecSuccess) {
    return false;
  }
  return SecCodeCheckValidity(code.get(), kSecCSNoNetworkAccess,
                              sec_requirement.get()) == errSecSuccess;
}

// Uid, then the live audit token. A failed check is closed with no reply.
// The audit token itself is not logged.
bool PeerIsAdmitted(int fd, const PeerGate& gate) {
  uid_t uid = 0;
  gid_t gid = 0;
  if (getpeereid(fd, &uid, &gid) != 0 || uid != geteuid()) {
    return false;
  }
  audit_token_t token = {};
  socklen_t length = sizeof(token);
  if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERTOKEN, &token, &length) != 0 ||
      length != sizeof(token)) {
    return false;
  }
  if (!gate.open || !gate.requirement) {
    return false;
  }
  if (!gate.requirement->ValidateProcess(token)) {
    return false;
  }
  return SignatureMatches(*gate.requirement, token);
}

bool CredentialPeerIsAdmitted(int fd) {
  return PeerIsAdmitted(fd, CredentialPeerGate());
}

bool AppsPeerIsAdmitted(int fd) {
  return PeerIsAdmitted(fd, AppsPeerGate());
}

#elif BUILDFLAG(IS_LINUX)
// Linux has no code signatures. A credential peer must be running Magician's
// root-owned /opt/magician/bin/magician (the shared Linux peer verifier,
// P7-linux L5); Desktop and the desktop helper do not exist on Linux. The
// verifier also requires this user's uid, the browser's mount and user
// namespaces, and Yama ptrace_scope >= 1.
constexpr auto kCredentialLinuxPeers =
    std::to_array<linux_peer::AdmittedBinary>({linux_peer::kMagicianBinary});

// Null when this host cannot verify peers; Start then keeps the socket off.
const linux_peer::Verifier* CredentialPeerVerifier() {
  static const base::NoDestructor<std::unique_ptr<linux_peer::Verifier>>
      verifier(linux_peer::Verifier::Create(kCredentialLinuxPeers,
                                            "magican credential"));
  return verifier->get();
}

// Identity before any read. A failed check is closed with no reply.
bool CredentialPeerIsAdmitted(int fd) {
  const linux_peer::Verifier* verifier = CredentialPeerVerifier();
  return verifier && verifier->Check(fd).has_value();
}

// The typed Apps operations are macOS-only: no Linux peer is admitted.
bool AppsPeerIsAdmitted(int /*fd*/) {
  return false;
}

#endif

void ArmSocket(int fd) {
  const int one = 1;
#if defined(SO_NOSIGPIPE)
  setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#else
  (void)one;
#endif
  struct timeval tv;
  tv.tv_sec = kIoTimeoutSeconds;
  tv.tv_usec = 0;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

bool SendAll(int fd, std::string_view data) {
  base::span<const char> rest(data);
  while (!rest.empty()) {
#if defined(MSG_NOSIGNAL)
    constexpr int kFlags = MSG_NOSIGNAL;
#else
    constexpr int kFlags = 0;
#endif
    const ssize_t n =
        HANDLE_EINTR(send(fd, rest.data(), rest.size(), kFlags));
    if (n <= 0) {
      return false;
    }
    rest = rest.subspan(static_cast<size_t>(n));
  }
  return true;
}

bool SendFrame(int fd,
               std::string_view payload,
               size_t limit = kMaxResponseFrameBytes) {
  if (payload.size() > limit) {
    return false;
  }
  const std::array<uint8_t, sizeof(uint32_t)> prefix =
      base::U32ToLittleEndian(static_cast<uint32_t>(payload.size()));
  // as_string_view() is lifetime-bound to its span, so the span has to
  // outlive the call. It views `prefix`, which does.
  const auto prefix_chars = base::as_chars(base::span(prefix));
  return SendAll(fd, base::as_string_view(prefix_chars)) &&
         SendAll(fd, payload);
}

// True when the peer closed. False on timeout or a read past the cap.
// `out` still holds what was read.
bool ReadToEnd(int fd, std::string* out) {
  std::array<char, 8192> storage;
  const base::span<char> buf(storage);
  while (out->size() <= kMaxRequestFrameBytes + sizeof(uint32_t)) {
    const ssize_t n = HANDLE_EINTR(read(fd, buf.data(), buf.size()));
    if (n == 0) {
      return true;
    }
    if (n < 0) {
      return false;
    }
    out->append(base::as_string_view(buf.first(static_cast<size_t>(n))));
    if (out->size() > kMaxRequestFrameBytes + sizeof(uint32_t)) {
      return false;
    }
  }
  return false;
}

// Joins the accept thread off the UI thread. The UI thread disallows base
// sync primitives after startup, and PlatformThread::Join uses one.
void DeleteThreadSoon(std::unique_ptr<base::Thread> thread) {
  if (!thread) {
    return;
  }
  base::ThreadPool::CreateSequencedTaskRunner(
      {base::MayBlock(), base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN,
       base::WithBaseSyncPrimitives(), base::TaskPriority::BEST_EFFORT})
      ->DeleteSoon(FROM_HERE, std::move(thread));
}

// Workers hold the wake reader after the accept loop returns. Closing the
// writer wakes every request without any worker draining a shared byte.
class RequestWorkers : public base::RefCountedThreadSafe<RequestWorkers> {
 public:
  RequestWorkers(base::ScopedFD wake_read,
                 std::unique_ptr<SessionSource> sessions,
                 std::unique_ptr<FetchTransport> transport,
                 std::unique_ptr<TccStatusSource> tcc,
                 AppsOwnerHandler apps_owner)
      : wake_read(std::move(wake_read)),
        sessions(std::move(sessions)),
        transport(std::move(transport)),
        tcc(std::move(tcc)),
        apps_owner(std::move(apps_owner)) {}

  bool Stopping() const {
    pollfd wake = {wake_read.get(), POLLIN, 0};
    return HANDLE_EINTR(poll(&wake, 1, 0)) != 0;
  }

  const base::ScopedFD wake_read;
  const std::unique_ptr<SessionSource> sessions;
  const std::unique_ptr<FetchTransport> transport;
  const std::unique_ptr<TccStatusSource> tcc;
  const AppsOwnerHandler apps_owner;
  const scoped_refptr<base::SequencedTaskRunner> broker_runner =
      base::ThreadPool::CreateSequencedTaskRunner(kReplyTraits);
  std::atomic<int> broker_pending{0};
  std::atomic<int> authorize_pending{0};
  std::atomic<int> apps_pending{0};
  std::atomic<int> control_pending{0};

 private:
  friend class base::RefCountedThreadSafe<RequestWorkers>;
  ~RequestWorkers() = default;
};

struct AcceptState {
  base::ScopedFD listen_fd;
  scoped_refptr<RequestWorkers> workers;
};

base::ScopedClosureRunner ReleaseSlot(scoped_refptr<RequestWorkers> workers,
                                      std::atomic<int>* pending) {
  pending->fetch_add(1, std::memory_order_relaxed);
  return base::ScopedClosureRunner(base::BindOnce(
      [](scoped_refptr<RequestWorkers> /*workers*/, std::atomic<int>* pending) {
        pending->fetch_sub(1, std::memory_order_relaxed);
      },
      std::move(workers), base::Unretained(pending)));
}

void ReplyToAppsRequest(base::ScopedFD client,
                        scoped_refptr<RequestWorkers> workers,
                        AppsOwnerRequest request,
                        base::ScopedClosureRunner /*release_slot*/) {
  if (workers->Stopping()) {
    return;
  }
  const auto reply = workers->apps_owner.Run(request.operation, request.body,
                                             workers->wake_read.get());
  SendFrame(client.get(), EncodeAppsOwnerReply(reply),
            kMaxAppsOwnerResponseFrame);
}

void ReplyToBrokerRequest(base::ScopedFD client,
                          scoped_refptr<RequestWorkers> workers,
                          base::DictValue request,
                          base::ScopedClosureRunner /*release_slot*/) {
  if (workers->Stopping()) {
    return;
  }
  std::string json = HandleCredentialRequest(
      request, *workers->sessions, *workers->transport, *workers->tcc);
  if (json.size() > kMaxResponseFrameBytes) {
    json =
        ErrorJson("The Magican API response exceeds the Desktop size limit");
  }
  SendFrame(client.get(), json);
}

void Serve(base::ScopedFD client, scoped_refptr<RequestWorkers> workers) {
  // Identity before any read. A failed check is closed with no reply.
  if (!CredentialPeerIsAdmitted(client.get())) {
    return;
  }
  fcntl(client.get(), F_SETFD, FD_CLOEXEC);
  ArmSocket(client.get());
  std::string bytes;
  const bool closed = ReadToEnd(client.get(), &bytes);
  if (bytes.size() > kMaxRequestFrameBytes + sizeof(uint32_t)) {
    SendFrame(client.get(), ErrorJson(FrameStatusText(FrameStatus::kTooLarge)));
    return;
  }
  if (!closed) {
    return;
  }
  const CredentialFrame frame = ParseCredentialFrame(bytes);
  if (frame.status != FrameStatus::kOk) {
    SendFrame(client.get(), ErrorJson(FrameStatusText(frame.status)));
    return;
  }
  auto request =
      base::JSONReader::ReadDict(frame.payload, base::JSON_PARSE_RFC);
  if (!request) {
    SendFrame(client.get(), ErrorJson("credential request is malformed"));
    return;
  }
  const auto* op = request->FindString("op");
  if (op && *op == "apps_owner") {
    if (!AppsPeerIsAdmitted(client.get())) {
      return;
    }
    auto typed = ParseAppsOwnerRequest(std::move(*request));
    if (!typed || !workers->apps_owner) {
      SendFrame(client.get(), ErrorJson("Native Apps request unavailable"));
      return;
    }
    // Reserve control capacity even while actions are queued in the owner or
    // the fetch broker is waiting for an upstream response.
    const bool control = typed->operation == AppsOwnerOperation::kMacosCancel ||
                         typed->operation == AppsOwnerOperation::kMacosStop;
    auto& pending = control ? workers->control_pending : workers->apps_pending;
    if (pending.load(std::memory_order_relaxed) >= (control ? 2 : 4)) {
      SendFrame(client.get(), ErrorJson("Native Apps request limit reached"));
      return;
    }
    auto release_slot = ReleaseSlot(workers, &pending);
    base::ThreadPool::PostTask(
        FROM_HERE, kReplyTraits,
        base::BindOnce(&ReplyToAppsRequest, std::move(client), workers,
                       std::move(*typed), std::move(release_slot)));
    return;
  }
  const bool authorize = op && *op == "authorize";
  auto& pending = authorize ? workers->authorize_pending : workers->broker_pending;
  if (pending.load(std::memory_order_relaxed) >= (authorize ? 1 : kListenBacklog)) {
    SendFrame(client.get(), ErrorJson("Desktop API request limit reached"));
    return;
  }
  auto release_slot = ReleaseSlot(workers, &pending);
  auto reply = base::BindOnce(&ReplyToBrokerRequest, std::move(client),
                             workers, std::move(*request),
                             std::move(release_slot));
  if (authorize) {
    // An explicit Keychain prompt must not hold up quiet API requests.
    base::ThreadPool::PostTask(FROM_HERE, kReplyTraits, std::move(reply));
  } else {
    workers->broker_runner->PostTask(FROM_HERE, std::move(reply));
  }
}

void AcceptLoop(std::unique_ptr<AcceptState> state) {
  while (true) {
    std::array<pollfd, 2> fds = {{
        {state->listen_fd.get(), POLLIN, 0},
        {state->workers->wake_read.get(), POLLIN, 0},
    }};
    if (HANDLE_EINTR(poll(fds.data(), fds.size(), -1)) < 0) {
      PLOG(ERROR) << "magican credential: poll";
      return;
    }
    if (fds[1].revents) {
      return;
    }
    // POLLIN and POLLHUP are not exclusive. A readable listen socket still
    // has a client; only a dead socket with nothing to accept should stop
    // the loop.
    if (!(fds[0].revents & POLLIN)) {
      if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
        LOG(ERROR) << "magican credential: listen socket";
        return;
      }
      continue;
    }
    base::ScopedFD client(HANDLE_EINTR(
        accept(state->listen_fd.get(), nullptr, nullptr)));
    if (!client.is_valid()) {
      base::PlatformThread::Sleep(base::Milliseconds(20));
      continue;
    }
    Serve(std::move(client), state->workers);
  }
}

}  // namespace

CredentialServer::CredentialServer(base::FilePath socket_path)
    : socket_path_(std::move(socket_path)) {}

CredentialServer::~CredentialServer() {
  // Closing the pipe produces persistent POLLHUP for the accept loop and
  // outstanding typed requests. Join runs off the UI thread.
  wake_write_.reset();
  DeleteThreadSoon(std::move(thread_));
  if (bound_) {
    unlink(socket_path_.value().c_str());
  }
}

std::unique_ptr<CredentialServer> CredentialServer::Start(
    const base::FilePath& socket_path,
    std::unique_ptr<SessionSource> sessions,
    std::unique_ptr<FetchTransport> transport,
    std::unique_ptr<TccStatusSource> tcc,
    AppsOwnerHandler apps_owner) {
  if (!sessions || !transport || !tcc) {
    LOG(ERROR) << "magican credential: missing socket handler";
    return nullptr;
  }
#if BUILDFLAG(IS_LINUX)
  // A socket nobody can be verified on stays off, as browser.sock does.
  if (!CredentialPeerVerifier()) {
    LOG(ERROR) << "magican credential: this host can't verify peers (see "
                  "above); credential.sock stays off";
    return nullptr;
  }
#endif
  // make_unique cannot call the private constructor.
  std::unique_ptr<CredentialServer> server(new CredentialServer(socket_path));
  if (!server->Listen()) {
    return nullptr;
  }
  int pipe_fds[2] = {-1, -1};
  if (pipe(pipe_fds) != 0) {
    PLOG(ERROR) << "magican credential: wake pipe";
    return nullptr;
  }
  auto state = std::make_unique<AcceptState>();
  state->listen_fd = std::move(server->listen_fd_);
  auto wake_read = base::ScopedFD(pipe_fds[0]);
  server->wake_write_.reset(pipe_fds[1]);
  fcntl(server->wake_write_.get(), F_SETFD, FD_CLOEXEC);
  fcntl(wake_read.get(), F_SETFD, FD_CLOEXEC);
  state->workers = base::MakeRefCounted<RequestWorkers>(
      std::move(wake_read), std::move(sessions), std::move(transport),
      std::move(tcc), std::move(apps_owner));

  server->thread_ = std::make_unique<base::Thread>("MagicianCredentialAccept");
  if (!server->thread_->Start()) {
    server->thread_.reset();
    return nullptr;
  }
  server->thread_->task_runner()->PostTask(
      FROM_HERE, base::BindOnce(&AcceptLoop, std::move(state)));
  LOG(INFO) << "magican credential: listening";
  return server;
}

bool CredentialServer::Listen() {
  sockaddr_un address;
  if (!FillAddress(socket_path_, address)) {
    LOG(ERROR) << "magican credential: socket path is too long";
    return false;
  }
  if (!base::CreateDirectory(socket_path_.DirName().DirName()) ||
      !PrepareRunDirectory(socket_path_.DirName()) ||
      !ClearStaleSocket(socket_path_, address)) {
    return false;
  }
  listen_fd_.reset(socket(AF_UNIX, SOCK_STREAM, 0));
  if (!listen_fd_.is_valid()) {
    PLOG(ERROR) << "magican credential: socket";
    return false;
  }
  fcntl(listen_fd_.get(), F_SETFD, FD_CLOEXEC);
  if (bind(listen_fd_.get(), reinterpret_cast<const sockaddr*>(&address),
           sizeof(address)) != 0) {
    PLOG(ERROR) << "magican credential: bind";
    listen_fd_.reset();
    return false;
  }
  bound_ = true;
  if (chmod(socket_path_.value().c_str(), 0600) != 0 ||
      listen(listen_fd_.get(), kListenBacklog) != 0) {
    PLOG(ERROR) << "magican credential: listen";
    unlink(socket_path_.value().c_str());
    bound_ = false;
    listen_fd_.reset();
    return false;
  }
  return true;
}

}  // namespace magican::credential
