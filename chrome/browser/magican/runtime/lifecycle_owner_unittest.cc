// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/lifecycle_owner.h"

#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/strings/string_util.h"
#include "base/uuid.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

class MagicanLifecycleOwnerTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(temp_.CreateUniqueTempDir());
    run_ = base::MakeAbsoluteFilePath(temp_.GetPath()).AppendASCII("run");
    ASSERT_TRUE(base::CreateDirectory(run_));
    ASSERT_TRUE(base::SetPosixFilePermissions(run_, 0700));
  }

  void WriteMarker(std::string_view contents, int mode = 0600) {
    const base::FilePath marker = run_.AppendASCII(kLifecycleOwnerMarker);
    ASSERT_TRUE(base::WriteFile(marker, contents));
    ASSERT_TRUE(base::SetPosixFilePermissions(marker, mode));
  }

  bool Owns() { return BrowserOwnsRuntimeLifecycle(temp_.GetPath()); }

  RunLockResult TakeLock(base::ScopedFD* lock) {
    return TakeHostRelayLock(run_, lock);
  }

  base::ScopedTempDir temp_;
  base::FilePath run_;
};

TEST(MagicanLifecycleOwner, MarkerNamesOnlyTheBrowser) {
  EXPECT_TRUE(MarkerNamesBrowser("browser"));
  EXPECT_TRUE(MarkerNamesBrowser("browser\n"));
  EXPECT_TRUE(MarkerNamesBrowser("browser\r\n"));
  EXPECT_FALSE(MarkerNamesBrowser(""));
  EXPECT_FALSE(MarkerNamesBrowser("desktop"));
  EXPECT_FALSE(MarkerNamesBrowser("Browser"));
  EXPECT_FALSE(MarkerNamesBrowser(" browser"));
  EXPECT_FALSE(MarkerNamesBrowser("browser\n\n"));
  EXPECT_FALSE(MarkerNamesBrowser("browser\nbrowser"));
}

TEST_F(MagicanLifecycleOwnerTest, BrowserMarkerHandsOverTheLifecycle) {
  WriteMarker("browser\n");
  EXPECT_TRUE(Owns());
}

TEST_F(MagicanLifecycleOwnerTest, MissingOrOtherMarkerKeepsTauri) {
  EXPECT_FALSE(Owns());
  WriteMarker("desktop\n");
  EXPECT_FALSE(Owns());
  EXPECT_FALSE(BrowserOwnsRuntimeLifecycle(base::FilePath()));
  EXPECT_FALSE(BrowserOwnsRuntimeLifecycle(base::FilePath("relative")));
}

TEST_F(MagicanLifecycleOwnerTest, SharedWritableMarkerIsIgnored) {
  WriteMarker("browser\n", 0620);
  EXPECT_FALSE(Owns());
  WriteMarker("browser\n", 0602);
  EXPECT_FALSE(Owns());
}

TEST_F(MagicanLifecycleOwnerTest, SharedWritableRunDirectoryIsIgnored) {
  WriteMarker("browser\n");
  ASSERT_TRUE(base::SetPosixFilePermissions(run_, 0770));
  EXPECT_FALSE(Owns());
}

TEST_F(MagicanLifecycleOwnerTest, SymlinkedMarkerIsIgnored) {
  const base::FilePath target = temp_.GetPath().AppendASCII("elsewhere");
  ASSERT_TRUE(base::WriteFile(target, "browser\n"));
  ASSERT_TRUE(base::SetPosixFilePermissions(target, 0600));
  ASSERT_TRUE(base::CreateSymbolicLink(
      target, run_.AppendASCII(kLifecycleOwnerMarker)));
  EXPECT_FALSE(Owns());
}

TEST_F(MagicanLifecycleOwnerTest, OversizedMarkerIsIgnored) {
  WriteMarker("browser\n                    ");
  EXPECT_FALSE(Owns());
}

TEST_F(MagicanLifecycleOwnerTest, OwnershipIgnoredVolumeIsRefused) {
  WriteMarker("browser\n");
  EXPECT_FALSE(BrowserOwnsRuntimeLifecycle(
      temp_.GetPath(), [](int, struct statfs* volume) {
        volume->f_flags = MNT_IGNORE_OWNERSHIP;
        return 0;
      }));
  EXPECT_FALSE(BrowserOwnsRuntimeLifecycle(
      temp_.GetPath(), [](int, struct statfs*) { return -1; }));
}

// Self r1 m3: only the owner that holds the per-user lock relays.
TEST(MagicanLifecycleOwner, RelayNeedsOwnershipAndTheLock) {
  EXPECT_TRUE(ShouldRelay(true, RunLockResult::kTaken));
  EXPECT_FALSE(ShouldRelay(true, RunLockResult::kHeldElsewhere));
  EXPECT_FALSE(ShouldRelay(true, RunLockResult::kRefused));
  EXPECT_FALSE(ShouldRelay(false, RunLockResult::kTaken));
  EXPECT_FALSE(ShouldRelay(false, RunLockResult::kHeldElsewhere));
}

TEST(MagicanLifecycleOwner, FlockAnswersMapToLockResults) {
  EXPECT_EQ(RunLockResultFor(0, 0), RunLockResult::kTaken);
  EXPECT_EQ(RunLockResultFor(-1, EWOULDBLOCK), RunLockResult::kHeldElsewhere);
  EXPECT_EQ(RunLockResultFor(-1, EBADF), RunLockResult::kRefused);
  EXPECT_EQ(RunLockResultFor(-1, ENOLCK), RunLockResult::kRefused);
}

// A second open of the lock stands in for a second browser process: flock
// locks belong to the open file, so they conflict within one process too.
TEST_F(MagicanLifecycleOwnerTest, RelayLockIsHeldByOneHolderAtATime) {
  base::ScopedFD first;
  ASSERT_EQ(TakeLock(&first), RunLockResult::kTaken);
  EXPECT_TRUE(first.is_valid());
  int mode = 0;
  ASSERT_TRUE(
      base::GetPosixFilePermissions(run_.AppendASCII(kHostRelayLock), &mode));
  EXPECT_EQ(mode & 0077, 0);

  base::ScopedFD second;
  EXPECT_EQ(TakeLock(&second), RunLockResult::kHeldElsewhere);
  EXPECT_FALSE(second.is_valid());

  // Stopping the relay closes the lock, and the next taker gets it.
  first.reset();
  EXPECT_EQ(TakeLock(&second), RunLockResult::kTaken);
  EXPECT_TRUE(second.is_valid());
}

TEST_F(MagicanLifecycleOwnerTest, SharedWritableRelayLockIsRefused) {
  const base::FilePath path = run_.AppendASCII(kHostRelayLock);
  ASSERT_TRUE(base::WriteFile(path, ""));
  ASSERT_TRUE(base::SetPosixFilePermissions(path, 0620));
  base::ScopedFD lock;
  EXPECT_EQ(TakeLock(&lock), RunLockResult::kRefused);
  EXPECT_FALSE(lock.is_valid());
}

TEST_F(MagicanLifecycleOwnerTest, RelayLockUnderASharedRunDirectoryIsRefused) {
  ASSERT_TRUE(base::SetPosixFilePermissions(run_, 0770));
  base::ScopedFD lock;
  EXPECT_EQ(TakeLock(&lock), RunLockResult::kRefused);
  EXPECT_FALSE(base::PathExists(run_.AppendASCII(kHostRelayLock)));
}

TEST_F(MagicanLifecycleOwnerTest, SymlinkedRelayLockIsRefused) {
  const base::FilePath target = temp_.GetPath().AppendASCII("elsewhere");
  ASSERT_TRUE(base::WriteFile(target, ""));
  ASSERT_TRUE(base::SetPosixFilePermissions(target, 0600));
  ASSERT_TRUE(
      base::CreateSymbolicLink(target, run_.AppendASCII(kHostRelayLock)));
  base::ScopedFD lock;
  EXPECT_EQ(TakeLock(&lock), RunLockResult::kRefused);
  EXPECT_FALSE(lock.is_valid());
}

TEST_F(MagicanLifecycleOwnerTest,
       RelayLockOnAnOwnershipIgnoredVolumeIsRefused) {
  base::ScopedFD lock;
  EXPECT_EQ(TakeHostRelayLock(run_, &lock,
                              [](int, struct statfs* volume) {
                                volume->f_flags = MNT_IGNORE_OWNERSHIP;
                                return 0;
                              }),
            RunLockResult::kRefused);
  EXPECT_FALSE(lock.is_valid());
  EXPECT_EQ(TakeHostRelayLock(base::FilePath("relative"), &lock),
            RunLockResult::kRefused);
}

// X1 r1 I3: a mutation runs only in the owner holding the lease; a lease
// held by another browser process is "busy", and a refused one fails
// closed.
TEST(MagicanLifecycleOwner, MutationNeedsOwnershipAndTheLease) {
  EXPECT_EQ(DecideMutation(true, RunLockResult::kTaken),
            MutationAdmission::kRun);
  EXPECT_EQ(DecideMutation(true, RunLockResult::kHeldElsewhere),
            MutationAdmission::kBusy);
  EXPECT_EQ(DecideMutation(true, RunLockResult::kRefused),
            MutationAdmission::kRefused);
  EXPECT_EQ(DecideMutation(false, RunLockResult::kTaken),
            MutationAdmission::kNotOwner);
  EXPECT_EQ(DecideMutation(false, RunLockResult::kHeldElsewhere),
            MutationAdmission::kNotOwner);
  EXPECT_EQ(DecideMutation(false, RunLockResult::kRefused),
            MutationAdmission::kNotOwner);
}

// C1 12:25: a mutation refused because the lease is held elsewhere answers
// one fixed text; the other refusals keep theirs.
TEST(MagicanLifecycleOwner, RefusedMutationsAnswerFixedTexts) {
  EXPECT_EQ(
      MutationRefusalText(DecideMutation(true, RunLockResult::kHeldElsewhere)),
      "Magican is busy, try again in a moment");
  EXPECT_EQ(MutationRefusalText(MutationAdmission::kBusy), kBusyText);
  EXPECT_EQ(MutationRefusalText(MutationAdmission::kNotOwner),
            "Magican Browser does not manage this Mac's Magician runtime");
  EXPECT_EQ(MutationRefusalText(MutationAdmission::kRefused),
            "The runtime lifecycle lock is unavailable");
  EXPECT_TRUE(MutationRefusalText(MutationAdmission::kRun).empty());
}

// Two opens of the lease stand in for two browser instances against one
// support directory, as for the relay lock.
TEST_F(MagicanLifecycleOwnerTest, LeaseIsHeldByOneMutationAtATime) {
  base::ScopedFD first;
  ASSERT_EQ(TakeRuntimeLifecycleLease(run_, &first), RunLockResult::kTaken);
  EXPECT_TRUE(first.is_valid());
  int mode = 0;
  ASSERT_TRUE(base::GetPosixFilePermissions(
      run_.AppendASCII(kRuntimeLifecycleLease), &mode));
  EXPECT_EQ(mode & 0077, 0);

  base::ScopedFD second;
  EXPECT_EQ(TakeRuntimeLifecycleLease(run_, &second),
            RunLockResult::kHeldElsewhere);
  EXPECT_FALSE(second.is_valid());

  // The finished mutation closes its lease, and the next one gets it.
  first.reset();
  EXPECT_EQ(TakeRuntimeLifecycleLease(run_, &second), RunLockResult::kTaken);
  EXPECT_TRUE(second.is_valid());
}

// The lease and the relay lock are independent: a relaying browser does not
// hold up a mutation, and a mutation does not stop a relay.
TEST_F(MagicanLifecycleOwnerTest, LeaseAndRelayLockAreIndependent) {
  base::ScopedFD relay;
  ASSERT_EQ(TakeHostRelayLock(run_, &relay), RunLockResult::kTaken);
  base::ScopedFD lease;
  EXPECT_EQ(TakeRuntimeLifecycleLease(run_, &lease), RunLockResult::kTaken);
  relay.reset();
  EXPECT_EQ(TakeHostRelayLock(run_, &relay), RunLockResult::kTaken);
}

TEST_F(MagicanLifecycleOwnerTest, LeaseHasTheRelayLocksChecks) {
  base::ScopedFD lease;
  const base::FilePath path = run_.AppendASCII(kRuntimeLifecycleLease);
  ASSERT_TRUE(base::WriteFile(path, ""));
  ASSERT_TRUE(base::SetPosixFilePermissions(path, 0620));
  EXPECT_EQ(TakeRuntimeLifecycleLease(run_, &lease), RunLockResult::kRefused);
  ASSERT_TRUE(base::DeleteFile(path));

  const base::FilePath target = temp_.GetPath().AppendASCII("elsewhere");
  ASSERT_TRUE(base::WriteFile(target, ""));
  ASSERT_TRUE(base::SetPosixFilePermissions(target, 0600));
  ASSERT_TRUE(base::CreateSymbolicLink(target, path));
  EXPECT_EQ(TakeRuntimeLifecycleLease(run_, &lease), RunLockResult::kRefused);
  ASSERT_TRUE(base::DeleteFile(path));

  EXPECT_EQ(TakeRuntimeLifecycleLease(run_, &lease,
                                      [](int, struct statfs* volume) {
                                        volume->f_flags = MNT_IGNORE_OWNERSHIP;
                                        return 0;
                                      }),
            RunLockResult::kRefused);

  ASSERT_TRUE(base::SetPosixFilePermissions(run_, 0770));
  EXPECT_EQ(TakeRuntimeLifecycleLease(run_, &lease), RunLockResult::kRefused);
  EXPECT_FALSE(lease.is_valid());
}

// X1 r1 I1: the gateway owner's token, read as Desktop's relay reads it.
class MagicanHostGatewayTokenTest : public MagicanLifecycleOwnerTest {
 protected:
  static constexpr char kToken[] =
      "0123456789abcdef0123456789abcdef0123456789ABCDEF0123456789abcdef";

  void WriteToken(std::string_view contents, int mode = 0600) {
    const base::FilePath path = run_.AppendASCII(kHostGatewayTokenFile);
    ASSERT_TRUE(base::WriteFile(path, contents));
    ASSERT_TRUE(base::SetPosixFilePermissions(path, mode));
  }

  std::optional<std::string> Read() {
    return ReadHostGatewayToken(temp_.GetPath());
  }
};

TEST(MagicanLifecycleOwner, HostGatewayTokensAre64HexDigits) {
  EXPECT_TRUE(IsHostGatewayToken(std::string(64, 'a')));
  EXPECT_TRUE(IsHostGatewayToken(std::string(64, 'F')));
  EXPECT_FALSE(IsHostGatewayToken(std::string(63, 'a')));
  EXPECT_FALSE(IsHostGatewayToken(std::string(65, 'a')));
  EXPECT_FALSE(IsHostGatewayToken(std::string(64, 'g')));
  EXPECT_FALSE(IsHostGatewayToken(std::string(63, 'a') + "\n"));
  EXPECT_FALSE(IsHostGatewayToken(""));
}

TEST_F(MagicanHostGatewayTokenTest, OwnersTokenIsRead) {
  WriteToken(kToken);
  EXPECT_EQ(Read(), std::string(kToken));
}

TEST_F(MagicanHostGatewayTokenTest, MissingOrMalformedTokenIsNone) {
  EXPECT_EQ(Read(), std::nullopt);
  WriteToken(std::string(kToken) + "\n");
  EXPECT_EQ(Read(), std::nullopt);
  WriteToken(std::string(64, 'z'));
  EXPECT_EQ(Read(), std::nullopt);
  WriteToken("");
  EXPECT_EQ(Read(), std::nullopt);
  EXPECT_EQ(ReadHostGatewayToken(base::FilePath()), std::nullopt);
  EXPECT_EQ(ReadHostGatewayToken(base::FilePath("relative")), std::nullopt);
}

TEST_F(MagicanHostGatewayTokenTest, TokenMustBeMode0600) {
  WriteToken(kToken, 0640);
  EXPECT_EQ(Read(), std::nullopt);
  WriteToken(kToken, 0600);
  ASSERT_TRUE(base::SetPosixFilePermissions(run_, 0770));
  EXPECT_EQ(Read(), std::nullopt);
  ASSERT_TRUE(base::SetPosixFilePermissions(run_, 0700));
  EXPECT_EQ(Read(), std::string(kToken));
  // Last: a 0400 file cannot be written again.
  ASSERT_TRUE(base::SetPosixFilePermissions(
      run_.AppendASCII(kHostGatewayTokenFile), 0400));
  EXPECT_EQ(Read(), std::nullopt);
}

TEST_F(MagicanHostGatewayTokenTest, SymlinkedTokenIsNone) {
  const base::FilePath target = temp_.GetPath().AppendASCII("elsewhere");
  ASSERT_TRUE(base::WriteFile(target, kToken));
  ASSERT_TRUE(base::SetPosixFilePermissions(target, 0600));
  ASSERT_TRUE(base::CreateSymbolicLink(
      target, run_.AppendASCII(kHostGatewayTokenFile)));
  EXPECT_EQ(Read(), std::nullopt);
}

TEST_F(MagicanHostGatewayTokenTest, OwnershipIgnoredVolumeIsNone) {
  WriteToken(kToken);
  EXPECT_EQ(ReadHostGatewayToken(temp_.GetPath(),
                                 [](int, struct statfs* volume) {
                                   volume->f_flags = MNT_IGNORE_OWNERSHIP;
                                   return 0;
                                 }),
            std::nullopt);
  EXPECT_EQ(ReadHostGatewayToken(temp_.GetPath(),
                                 [](int, struct statfs*) { return -1; }),
            std::nullopt);
}

TEST(MagicanLifecycleOwner, CanonicalClosedEnrollmentIgnoresUnsafeLegacyProof) {
  base::ScopedTempDir temp;
  ASSERT_TRUE(temp.CreateUniqueTempDir());
  const auto root = base::MakeAbsoluteFilePath(temp.GetPath());
  const auto notes = root.Append("notes");
  const auto old_run = notes.Append("run");
  ASSERT_TRUE(base::CreateDirectory(old_run));
  ASSERT_TRUE(base::WriteFile(old_run.Append("setup-enrollment.proof"),
                              "invalid legacy proof"));
  ASSERT_TRUE(base::SetPosixFilePermissions(old_run, 0770));

  const auto run = root.Append("ipc");
  const auto dir = run.Append("enroll");
  ASSERT_TRUE(base::CreateDirectory(dir));
  ASSERT_TRUE(base::SetPosixFilePermissions(run, 0700));
  ASSERT_TRUE(base::SetPosixFilePermissions(dir, 0700));

  // A v4-only existing engine can be selected as localhost.
  const base::ScopedFD tcp(socket(AF_INET, SOCK_STREAM, 0));
  ASSERT_TRUE(tcp.is_valid());
  sockaddr_in loopback = {};
  loopback.sin_len = sizeof(loopback);
  loopback.sin_family = AF_INET;
  loopback.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  ASSERT_EQ(bind(tcp.get(), reinterpret_cast<const sockaddr*>(&loopback),
                 sizeof(loopback)),
            0);
  ASSERT_EQ(listen(tcp.get(), 1), 0);
  socklen_t length = sizeof(loopback);
  ASSERT_EQ(
      getsockname(tcp.get(), reinterpret_cast<sockaddr*>(&loopback), &length),
      0);
  const std::string origin =
      "http://localhost:" + std::to_string(ntohs(loopback.sin_port)) + "/";
  const auto status = run.Append("setup-enrollment.status");
  const std::string first = base::Uuid::GenerateRandomV4().AsLowercaseString();
  const std::string second = base::Uuid::GenerateRandomV4().AsLowercaseString();
  std::string generation;
  base::RemoveChars(first + second, "-", &generation);
  ASSERT_TRUE(base::WriteFile(status, generation));
  ASSERT_TRUE(base::SetPosixFilePermissions(status, 0600));
  // A record alone is insufficient, even if a legacy proof exists.
  EXPECT_FALSE(SignInOverSetupSocketAt(notes, run, origin, "{}").has_value());
  const auto guest = SignInOverSetupSocketAt(notes, run, origin, "{}",
                                             /*verified_container=*/true);
  ASSERT_TRUE(guest.has_value());
  EXPECT_FALSE(guest->reply.has_value());
  EXPECT_EQ(guest->verified_http_host, "127.0.0.1");

  const auto socket_path = dir.Append("s").value();
  sockaddr_un address = {};
  address.sun_family = AF_UNIX;
  address.sun_len = sizeof(address);
  ASSERT_LT(socket_path.size(), sizeof(address.sun_path));
  base::span(address.sun_path).copy_prefix_from(base::span(socket_path));
  const base::ScopedFD listener(socket(AF_UNIX, SOCK_STREAM, 0));
  ASSERT_TRUE(listener.is_valid());
  ASSERT_EQ(bind(listener.get(), reinterpret_cast<const sockaddr*>(&address),
                 sizeof(address)),
            0);
  ASSERT_EQ(listen(listener.get(), 1), 0);
  ASSERT_TRUE(base::SetPosixFilePermissions(dir.Append("s"), 0600));
  std::thread engine([&] {
    pollfd ready{listener.get(), POLLIN, 0};
    ASSERT_EQ(poll(&ready, 1, 5000), 1);
    const base::ScopedFD fd(accept(listener.get(), nullptr, nullptr));
    ASSERT_TRUE(fd.is_valid());
    const timeval timeout{5, 0};
    ASSERT_EQ(setsockopt(fd.get(), SOL_SOCKET, SO_RCVTIMEO, &timeout,
                         sizeof(timeout)),
              0);
    uint32_t size = 0;
    ASSERT_TRUE(base::ReadFromFD(
        fd.get(), base::as_writable_chars(base::span_from_ref(size))));
    const uint32_t length = ntohl(size);
    ASSERT_GT(length, 0u);
    ASSERT_LE(length, 1024u);
    std::string payload(length, '\0');
    ASSERT_TRUE(base::ReadFromFD(fd.get(), base::span(payload)));
    const auto probe =
        base::JSONReader::ReadDict(payload, base::JSON_PARSE_RFC);
    ASSERT_TRUE(probe);
    EXPECT_EQ(probe->size(), 3u);
    ASSERT_TRUE(probe->FindString("listener"));
    EXPECT_EQ(*probe->FindString("listener"), "127.0.0.1");
    ASSERT_TRUE(probe->FindString("launch"));
    EXPECT_EQ(*probe->FindString("launch"), generation);
    ASSERT_TRUE(probe->FindString("origin"));
    EXPECT_EQ(*probe->FindString("origin"), origin);
    constexpr std::string_view reply = R"({"enrollment":"closed"})";
    size = htonl(static_cast<uint32_t>(reply.size()));
    ASSERT_TRUE(base::WriteFileDescriptor(
        fd.get(),
        std::string_view(reinterpret_cast<const char*>(&size), sizeof(size))));
    ASSERT_TRUE(base::WriteFileDescriptor(fd.get(), reply));
  });
  const auto result = SignInOverSetupSocketAt(notes, run, origin, "{}");
  engine.join();
  ASSERT_TRUE(result.has_value());
  EXPECT_FALSE(result->reply.has_value());
  EXPECT_EQ(result->verified_http_host, "127.0.0.1");
  EXPECT_TRUE(base::PathExists(old_run.Append("setup-enrollment.proof")));
}

class UnusedLoginSessionStore : public credential::SessionSource {
 public:
  base::expected<std::optional<std::string>, std::string> Read(
      std::string_view,
      std::string_view) override {
    ADD_FAILURE() << "Password login must not read credentials";
    return std::nullopt;
  }

  base::expected<std::optional<std::string>, std::string> Authorize(
      std::string_view,
      std::string_view) override {
    ADD_FAILURE() << "Password login must not prompt for credentials";
    return std::nullopt;
  }
};

class PasswordDestination : public credential::FetchTransport {
 public:
  base::expected<credential::InboundHttp, std::string> Send(
      const credential::OutboundHttp& request) override {
    ++calls;
    destination = request.url;
    EXPECT_EQ(request.method, "POST");
    EXPECT_TRUE(request.has_body);
    return credential::InboundHttp{.status = 200, .headers = {}, .body = "{}"};
  }

  int calls = 0;
  std::string destination;
};

TEST(MagicanLifecycleOwner,
     VerifiedIpv4PublishPinsPasswordPostWithIpv6Present) {
  // One checked IPv4 publish and an independent IPv6 listener share a port.
  const base::ScopedFD published(socket(AF_INET, SOCK_STREAM, 0));
  const base::ScopedFD unrelated(socket(AF_INET6, SOCK_STREAM, 0));
  ASSERT_TRUE(published.is_valid());
  ASSERT_TRUE(unrelated.is_valid());
  const int ipv6_only = 1;
  ASSERT_EQ(setsockopt(unrelated.get(), IPPROTO_IPV6, IPV6_V6ONLY, &ipv6_only,
                       sizeof(ipv6_only)),
            0);
  sockaddr_in ipv4 = {};
  ipv4.sin_len = sizeof(ipv4);
  ipv4.sin_family = AF_INET;
  ipv4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  ASSERT_EQ(bind(published.get(), reinterpret_cast<const sockaddr*>(&ipv4),
                 sizeof(ipv4)),
            0);
  ASSERT_EQ(listen(published.get(), 1), 0);
  socklen_t size = sizeof(ipv4);
  ASSERT_EQ(
      getsockname(published.get(), reinterpret_cast<sockaddr*>(&ipv4), &size),
      0);
  sockaddr_in6 ipv6 = {};
  ipv6.sin6_len = sizeof(ipv6);
  ipv6.sin6_family = AF_INET6;
  ipv6.sin6_addr = in6addr_loopback;
  ipv6.sin6_port = ipv4.sin_port;
  ASSERT_EQ(bind(unrelated.get(), reinterpret_cast<const sockaddr*>(&ipv6),
                 sizeof(ipv6)),
            0);
  ASSERT_EQ(listen(unrelated.get(), 1), 0);

  const auto port = std::to_string(ntohs(ipv4.sin_port));
  const auto selected = credential::ParseApiOrigin("http://localhost:" + port);
  ASSERT_TRUE(selected);
  UnusedLoginSessionStore sessions;
  PasswordDestination transport;
  const auto reply = credential::HandleLocalEngineSignIn(
      *selected, "{}", sessions, transport,
      base::BindOnce(
          [](std::string origin, std::string_view body) {
            return SignInOverSetupSocketAt(base::FilePath(), base::FilePath(),
                                           origin, body,
                                           /*verified_container=*/true);
          },
          "http://localhost:" + port + "/"));
  const auto parsed = base::JSONReader::ReadDict(reply, base::JSON_PARSE_RFC);
  ASSERT_TRUE(parsed);
  EXPECT_EQ(parsed->FindInt("status"), 200);
  EXPECT_EQ(transport.calls, 1);
  EXPECT_EQ(transport.destination,
            "http://127.0.0.1:" + port + "/api/magician/v2/auth/login");
}

}  // namespace
}  // namespace magican::runtime
