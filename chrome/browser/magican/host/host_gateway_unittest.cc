// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <sys/socket.h>

#include <string>
#include <string_view>
#include <utility>

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/files/scoped_temp_dir.h"
#include "base/strings/strcat.h"
#include "build/build_config.h"
#include "chrome/browser/magican/common/private_run_dir.h"
#include "chrome/browser/magican/host/forward_table.h"
#include "chrome/browser/magican/host/host_gateway_request.h"
#include "chrome/browser/magican/host/host_group2.h"
#include "chrome/browser/magican/host/host_group3.h"
#include "chrome/browser/magican/host/host_group4.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::host {
namespace {

int OwnershipEnforced(int, struct statfs* volume) {
  volume->f_flags = 0;
  return 0;
}

TEST(HostGatewayTest, RefusesVolumesThatIgnoreOwnership) {
  base::ScopedTempDir root;
  ASSERT_TRUE(root.CreateUniqueTempDir());
  const auto run = root.GetPath().AppendASCII("run");
  ASSERT_TRUE(base::CreateDirectory(run));
  ASSERT_TRUE(base::SetPosixFilePermissions(run, 0700));
  const auto result = PublishGatewayTokens(
      base::MakeAbsoluteFilePath(run), [](int, struct statfs* volume) {
        volume->f_flags = MNT_IGNORE_OWNERSHIP;
        return 0;
      });
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(TokenPublishError::kOwnershipIgnored, result.error());
  EXPECT_FALSE(base::PathExists(run.AppendASCII("host-gateway.token")));
  EXPECT_FALSE(base::PathExists(run.AppendASCII("host-imessage.token")));
  EXPECT_FALSE(
      PublishGatewayTokens(base::MakeAbsoluteFilePath(run), [](int,
                                                               struct statfs*) {
        return -1;
      }).has_value());
}

TEST(HostGatewayTest, ExactSingleRequestAndPartialBody) {
  constexpr std::string_view prefix =
      "POST /host/applescript HTTP/1.1\r\nContent-Length: 4\r\n\r\n";
  const auto header =
      ParseGatewayRequestHead(prefix.substr(0, prefix.size() - 1));
  ASSERT_FALSE(header.has_value());
  EXPECT_EQ(RequestFrameError::kIncompleteHead, header.error());
  const std::string partial = base::StrCat({prefix, "ab"});
  const auto parsed = ParseGatewayRequestHead(partial);
  ASSERT_TRUE(parsed.has_value());
  EXPECT_EQ(prefix.size() + 4, parsed->frame_size);
  const std::string complete = base::StrCat({prefix, "abcd"});
  EXPECT_TRUE(ParseGatewayRequestHead(complete).has_value());
  EXPECT_FALSE(ParseGatewayRequestHead(
                   base::StrCat({complete, "GET /health HTTP/1.1\r\n\r\n"}))
                   .has_value());
}

TEST(HostGatewayTest, RejectsUnsupportedOrAmbiguousFraming) {
  for (const char* headers : {
           "Transfer-Encoding: chunked",
           "tRaNsFeR-EnCoDiNg: identity\r\nContent-Length: 0",
           "Content-Length: 1\r\ncontent-length: 1",
           "Content-Length: 1\r\nContent-Length: 2",
           "Content-Length: 1, 1",
           "Content-Length: +1",
           "Content-Length: 18446744073709551616",
           "Content-Length : 1",
           "Malformed",
       }) {
    const auto parsed = ParseGatewayRequestHead(base::StrCat(
        {"POST /host/applescript HTTP/1.1\r\n", headers, "\r\n\r\n"}));
    ASSERT_FALSE(parsed.has_value());
    EXPECT_EQ(RequestFrameError::kInvalid, parsed.error());
  }
}

TEST(HostGatewayTest, EnforcesEachRouteBudgetBeforeReadingTheBody) {
  auto fits = [](std::string_view path, std::string_view size) {
    return ParseGatewayRequestHead(
               base::StrCat({"POST ", path, " HTTP/1.1\r\nContent-Length: ",
                             size, "\r\n\r\n"}))
        .has_value();
  };
  EXPECT_TRUE(fits("/host/apps/macos/action/?q=x", "262144"));
  EXPECT_FALSE(fits("/host/apps/macos/action", "262145"));
  EXPECT_FALSE(fits("/host/apps/android/action", "262145"));
  EXPECT_TRUE(fits("/host/speech/transcribe", "41943040"));
  EXPECT_FALSE(fits("/host/speech/synthesize", "41943041"));
  EXPECT_FALSE(
      ParseGatewayRequestHead("GET /host/speech/transcribe HTTP/1.1\r\n"
                              "Content-Length: 524289\r\n\r\n")
          .has_value());
  EXPECT_TRUE(fits("/host/anything", "524288"));
  EXPECT_FALSE(fits("/host/anything", "524289"));

  constexpr std::string_view start = "GET /health HTTP/1.1\r\nX-Field: ";
  const std::string field(64 * 1024 - start.size(), 'x');
  EXPECT_TRUE(ParseGatewayRequestHead(base::StrCat({start, field, "\r\n\r\n"}))
                  .has_value());
  EXPECT_FALSE(
      ParseGatewayRequestHead(base::StrCat({start, field, "x\r\n\r\n"}))
          .has_value());
}

TEST(HostGatewayTest, PreservesExactExemptionsAndBothMessagesHeaders) {
  auto admit = [](std::string_view request) {
    auto head = ParseGatewayRequestHead(request);
    return head ? AdmitGatewayRequest(*head, "host", "messages")
                : RequestAdmission::kHostToken;
  };
  for (const char* request : {
           "GET /health/?x=y HTTP/1.1\r\n\r\n",
           "GET /host/runtime/endpoints HTTP/1.1\r\n\r\n",
           "POST /host/contextual-assist/open HTTP/1.1\r\n\r\n",
           "POST /host/ui/android-observation HTTP/1.1\r\n\r\n",
       }) {
    EXPECT_EQ(RequestAdmission::kAllowed, admit(request));
  }
  EXPECT_EQ(RequestAdmission::kHostToken,
            admit("POST /health HTTP/1.1\r\n\r\n"));
  EXPECT_EQ(RequestAdmission::kHostToken,
            admit("OPTIONS /host/ui/android-observation HTTP/1.1\r\n\r\n"));
  EXPECT_EQ(RequestAdmission::kHostToken,
            admit("POST /host/imessage/query HTTP/1.1\r\n"
                  "x-magician-host-token: host\r\n"
                  "X-MAGICIAN-HOST-TOKEN: host\r\n\r\n"));
  EXPECT_EQ(RequestAdmission::kMessagesToken,
            admit("POST /host/imessage/query HTTP/1.1\r\n"
                  "x-magician-host-token: host\r\n\r\n"));
  EXPECT_EQ(RequestAdmission::kMessagesToken,
            admit("POST /host/imessage/query HTTP/1.1\r\n"
                  "x-magician-host-token: host\r\n"
                  "x-magician-imessage-token: messages\r\n"
                  "X-MAGICIAN-IMESSAGE-TOKEN: messages\r\n\r\n"));
  EXPECT_EQ(RequestAdmission::kAllowed,
            admit("POST /host/imessage/query HTTP/1.1\r\n"
                  "x-magician-host-token: host\r\n"
                  "x-magician-imessage-token: messages\r\n\r\n"));
  for (auto path : {"/host/permissions/status", "/host/automation/status",
                    "/host/status", "/host/presence/status"}) {
    EXPECT_TRUE(IsCheckedHostRoute("GET", path));
  }
  EXPECT_EQ(RequestAdmission::kHostToken,
            admit("GET /host/permissions/status HTTP/1.1\r\n\r\n"));
  EXPECT_EQ(RequestAdmission::kHostToken,
            admit("POST /host/app/pending-approvals HTTP/1.1\r\n\r\n"));
  EXPECT_TRUE(IsCheckedHostRoute("GET", "/health"));
  EXPECT_EQ(RequestAdmission::kHostToken,
            admit("GET /host/imessage/status HTTP/1.1\r\n\r\n"));
  EXPECT_EQ(RequestAdmission::kAllowed,
            admit("GET /host/imessage/status HTTP/1.1\r\n"
                  "x-magician-host-token: host\r\n\r\n"));
}

TEST(HostGatewayTest, DesktopHelperRoutesAreChecked) {
  // Every route the Desktop Helper serves (helpers::IsDesktopHelperRoute)
  // must pass the checked-route table, or the gateway answers 404 before
  // ServeHelperRoute sees it.
  for (const auto& [method, path] :
       {std::pair{"POST", "/host/contextual-assist/open"},
        std::pair{"POST", "/host/overlay/draw"},
        std::pair{"POST", "/host/overlay/status"}}) {
    SCOPED_TRACE(path);
    EXPECT_EQ(IsCheckedHostRoute(method, path), BUILDFLAG(IS_MAC));
  }
  EXPECT_FALSE(IsCheckedHostRoute("GET", "/host/contextual-assist/open"));
}

TEST(HostGatewayTest, CheckedSpeechRoutesStillRequireTheHostToken) {
  for (const auto& [method, path] :
       {std::pair{"GET", "/host/speech/status"},
        std::pair{"POST", "/host/speech/transcribe"},
        std::pair{"POST", "/host/speech/synthesize"}}) {
    EXPECT_TRUE(IsCheckedHostRoute(method, path));
    const std::string request =
        base::StrCat({method, " ", path, " HTTP/1.1\r\n\r\n"});
    const auto head = ParseGatewayRequestHead(request);
    ASSERT_TRUE(head);
    EXPECT_EQ(AdmitGatewayRequest(*head, "host", "messages"),
              RequestAdmission::kHostToken);
    const std::string authenticated_request = base::StrCat(
        {method, " ", path,
         " HTTP/1.1\r\nx-magician-host-token: host\r\n\r\n"});
    const auto authenticated = ParseGatewayRequestHead(authenticated_request);
    ASSERT_TRUE(authenticated);
    EXPECT_EQ(AdmitGatewayRequest(*authenticated, "host", "messages"),
              RequestAdmission::kAllowed);
  }
}

TEST(HostGatewayTest, CompleteSpeechRequestAllowsClientWriteShutdown) {
  constexpr std::string_view kRequest =
      "POST /host/speech/synthesize HTTP/1.1\r\n"
      "x-magician-host-token: host\r\nContent-Length: 2\r\n\r\n{}";
  int sockets[2];
  ASSERT_EQ(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));
  base::ScopedFD client(sockets[0]);
  base::ScopedFD server(sockets[1]);
  ASSERT_EQ(static_cast<ssize_t>(kRequest.size()),
            send(client.get(), kRequest.data(), kRequest.size(), 0));
  ASSERT_EQ(0, shutdown(client.get(), SHUT_WR));

  std::string request(kRequest.size(), '\0');
  ASSERT_EQ(static_cast<ssize_t>(request.size()),
            recv(server.get(), request.data(), request.size(), MSG_WAITALL));
  const auto head = ParseGatewayRequestHead(request);
  ASSERT_TRUE(head);
  ASSERT_EQ(head->frame_size, request.size());
  ASSERT_TRUE(IsCheckedHostRoute(head->method, head->path));
  ASSERT_EQ(AdmitGatewayRequest(*head, "host", "messages"),
            RequestAdmission::kAllowed);

  EXPECT_FALSE(SpeechClientSocketHasError(server.get()));
  EXPECT_TRUE(SpeechClientSocketHasError(-1));
}

TEST(HostGatewayTest, CheckedGroup3RoutesPreserveMethodsAndValidation) {
  EXPECT_TRUE(IsCheckedHostRoute("GET", "/host/imessage/status"));
  EXPECT_TRUE(IsCheckedHostRoute("POST", "/host/imessage/query"));
  EXPECT_FALSE(IsCheckedHostRoute("POST", "/host/imessage/status"));
  EXPECT_FALSE(IsCheckedHostRoute("GET", "/host/imessage/query"));
  EXPECT_FALSE(ReplyForHostGroup3("POST", "/host/imessage/status", {}));
  EXPECT_FALSE(ReplyForHostGroup3("GET", "/health", {}));

  const auto query = ReplyForHostGroup3("POST", "/host/imessage/query",
                                        R"({"sql":"","timeout_secs":0})");
  ASSERT_TRUE(query);
  EXPECT_EQ(400, query->status);
  for (const char* path : {"/host/reminders/create", "/host/screen/capture",
                           "/host/applescript"}) {
    SCOPED_TRACE(path);
    const auto reply = ReplyForHostGroup3("POST", path, "invalid JSON");
    ASSERT_TRUE(reply);
    EXPECT_EQ(500, reply->status);
    EXPECT_TRUE(IsCheckedHostRoute("POST", path));
    EXPECT_FALSE(IsCheckedHostRoute("GET", path));
    const std::string request =
        base::StrCat({"POST ", path, " HTTP/1.1\r\n\r\n"});
    const auto head = ParseGatewayRequestHead(request);
    ASSERT_TRUE(head);
    EXPECT_EQ(AdmitGatewayRequest(*head, "host", "messages"),
              RequestAdmission::kHostToken);
  }
}

TEST(HostGatewayTest, MessagesStatusReflectsOnlyTheOwnersGrant) {
  EXPECT_EQ(200, MessagesStatusReply("granted").status);
  EXPECT_EQ(R"({"readable":true})", MessagesStatusReply("granted").body);
  EXPECT_EQ(R"({"readable":false})", MessagesStatusReply("missing").body);
  EXPECT_EQ(R"({"readable":null})", MessagesStatusReply("unknown").body);
}

TEST(HostGatewayTest, ReminderCommandKeepsOptionsAndDataInOrder) {
  const auto command = MakeReminderCommand("-meeting", "--notes", "2026-12-02");
  const auto& args = command.argv();
  ASSERT_EQ(9u, args.size());
  EXPECT_EQ("/usr/bin/osascript", args[0]);
  EXPECT_EQ("-l", args[1]);
  EXPECT_EQ("JavaScript", args[2]);
  EXPECT_EQ("-e", args[3]);
  EXPECT_NE(std::string::npos, args[4].find("function run(argv)"));
  EXPECT_EQ("--", args[5]);
  EXPECT_EQ("-meeting", args[6]);
  EXPECT_EQ("--notes", args[7]);
  EXPECT_EQ("2026-12-02", args[8]);
}

TEST(HostGatewayTest, LegacyAxRequiresHostTokenAndMacDispatch) {
  EXPECT_FALSE(ReplyForHostGroup4("GET", "/host/ax/status", {}));
  EXPECT_FALSE(ReplyForHostGroup4("POST", "/host/apps/macos/action", "{}"));
  EXPECT_FALSE(IsCheckedHostRoute("GET", "/host/ax/status"));
  EXPECT_FALSE(IsCheckedHostRoute("POST", "/host/ax"));
  EXPECT_FALSE(IsCheckedHostRoute("POST", "/host/apps/macos/action"));
  for (const char* path : {"/host/ax/status", "/host/ax/serve",
                           "/host/ax/doctor", "/host/ax/stop",
                           "/host/ax/click"}) {
    EXPECT_EQ(BUILDFLAG(IS_MAC), IsCheckedHostRoute("POST", path)) << path;
  }
  const auto unauthenticated =
      ParseGatewayRequestHead("POST /host/ax/click HTTP/1.1\r\n\r\n");
  ASSERT_TRUE(unauthenticated);
  EXPECT_EQ(AdmitGatewayRequest(*unauthenticated, "host", "messages"),
            RequestAdmission::kHostToken);
  const auto authenticated = ParseGatewayRequestHead(
      "POST /host/ax/click HTTP/1.1\r\nx-magician-host-token: host\r\n\r\n");
  ASSERT_TRUE(authenticated);
  EXPECT_EQ(AdmitGatewayRequest(*authenticated, "host", "messages"),
            RequestAdmission::kAllowed);
  const auto invalid_path = ReplyForHostGroup4("POST", "/host/ax/-opt", "{}");
  ASSERT_TRUE(invalid_path);
  EXPECT_EQ(500, invalid_path->status);
  const auto invalid_body = ReplyForHostGroup4("POST", "/host/ax/click", "[]");
  ASSERT_TRUE(invalid_body);
  EXPECT_EQ(500, invalid_body->status);
}

TEST(HostGatewayTest, SettingsRootBeatsTheHomeNotesDirectory) {
  const base::FilePath home("/Users/someone");
  const base::FilePath notes = home.AppendASCII("MagicianNotes");
  const base::FilePath settings("/Volumes/SettingsRoot");
  EXPECT_EQ(notes, GatewayRuntimeRootFrom("", "", "", home));
  EXPECT_EQ(notes, GatewayRuntimeRootFrom("", "", "relative/notes", home));
  EXPECT_EQ(notes, GatewayRuntimeRootFrom("", "", "  notes  ", home));
  EXPECT_EQ(settings, GatewayRuntimeRootFrom("", "", settings.value(), home));
  EXPECT_EQ(settings, GatewayRuntimeRootFrom(
                          "", "", "  /Volumes/SettingsRoot\n", home));
  EXPECT_EQ(settings, GatewayRuntimeRootFrom("  ", "", settings.value(), home));
  EXPECT_EQ(base::FilePath("/from/env"),
            GatewayRuntimeRootFrom("/from/env", "/from/storage",
                                   settings.value(), home));
  EXPECT_EQ(base::FilePath("/from/storage"),
            GatewayRuntimeRootFrom(" ", "/from/storage", settings.value(),
                                   home));
  EXPECT_EQ(notes, GatewayRuntimeRootFrom("\xFF", "", "", home));
  EXPECT_TRUE(GatewayRuntimeRootFrom("", "", settings.value(), {}).empty());
}

TEST(HostGatewayTest, RuntimeRootComesFromDecodedSettings) {
  EXPECT_EQ("/Volumes/Data Folder",
            settings::ReadRuntimeRoot(
                "[general]\nruntime_root = '/Volumes/Data Folder'\n"));
  EXPECT_TRUE(
      settings::ReadRuntimeRoot("[other]\nruntime_root = '/other'\n").empty());
  EXPECT_TRUE(
      settings::ReadRuntimeRoot("[general]\nruntime_root = false\n").empty());
  EXPECT_TRUE(settings::ReadRuntimeRoot(
                  "[general]\nruntime_root = '/a'\nruntime_root = '/b'\n")
                  .empty());
}

TEST(HostGatewayTest, FailedPublicationLeavesExemptAdmissionOpen) {
  base::ScopedTempDir root;
  ASSERT_TRUE(root.CreateUniqueTempDir());
  const auto run = root.GetPath().AppendASCII("run");
  ASSERT_TRUE(base::CreateDirectory(run));
  ASSERT_TRUE(base::SetPosixFilePermissions(run, 0770));
  EXPECT_FALSE(
      PublishGatewayTokens(base::MakeAbsoluteFilePath(run), &OwnershipEnforced)
          .has_value());

  auto health = ParseGatewayRequestHead("GET /health HTTP/1.1\r\n\r\n");
  auto guarded = ParseGatewayRequestHead(
      "GET /host/imessage/status HTTP/1.1\r\nx-magician-host-token: old"
      "\r\n\r\n");
  ASSERT_TRUE(health.has_value());
  ASSERT_TRUE(guarded.has_value());
  EXPECT_EQ(RequestAdmission::kAllowed, AdmitGatewayRequest(*health, "", ""));
  EXPECT_EQ(RequestAdmission::kHostToken,
            AdmitGatewayRequest(*guarded, "", ""));

  ASSERT_TRUE(base::SetPosixFilePermissions(run, 0700));
  EXPECT_TRUE(
      PublishGatewayTokens(base::MakeAbsoluteFilePath(run), &OwnershipEnforced)
          .has_value());
}

TEST(HostGatewayTest, OperatorMarkerAndPrivateTokenRotation) {
  base::ScopedTempDir root;
  ASSERT_TRUE(root.CreateUniqueTempDir());
  const base::FilePath run = root.GetPath().AppendASCII("run");
  ASSERT_TRUE(base::CreateDirectory(run));
  ASSERT_TRUE(base::SetPosixFilePermissions(run, 0700));
  const auto canon = base::MakeAbsoluteFilePath(run);
  const auto marker = canon.AppendASCII(
      ScopedRuntimeOwnerMarker(root.GetPath(), "host-gateway.owner"));
  EXPECT_FALSE(BrowserOwnsHostGatewayAt(root.GetPath(), canon));
  EXPECT_FALSE(base::PathExists(marker));
  ASSERT_TRUE(base::WriteFile(marker, "browser\nextra"));
  EXPECT_FALSE(BrowserOwnsHostGatewayAt(root.GetPath(), canon));
  ASSERT_TRUE(base::WriteFile(marker, "browser\n"));
  EXPECT_TRUE(BrowserOwnsHostGatewayAt(root.GetPath(), canon));
  base::ScopedTempDir other_root;
  ASSERT_TRUE(other_root.CreateUniqueTempDir());
  EXPECT_FALSE(BrowserOwnsHostGatewayAt(other_root.GetPath(), canon));

  const auto first =
      PublishGatewayTokens(base::MakeAbsoluteFilePath(run), &OwnershipEnforced);
  ASSERT_TRUE(first.has_value());
  const auto second =
      PublishGatewayTokens(base::MakeAbsoluteFilePath(run), &OwnershipEnforced);
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(64u, second->host.size());
  EXPECT_EQ(64u, second->messages.size());
  EXPECT_TRUE(first->host != second->host);
  EXPECT_TRUE(first->messages != second->messages);
  EXPECT_TRUE(second->host != second->messages);
  const auto host = run.AppendASCII("host-gateway.token");
  const auto messages = run.AppendASCII("host-imessage.token");
  for (const auto& path : {host, messages}) {
    int mode = 0;
    EXPECT_TRUE(base::GetPosixFilePermissions(path, &mode));
    EXPECT_EQ(0600, mode);
  }
  std::string token;
  ASSERT_TRUE(base::ReadFileToString(host, &token));
  EXPECT_TRUE(second->host == token);
  ASSERT_TRUE(base::ReadFileToString(messages, &token));
  EXPECT_TRUE(second->messages == token);
}

}  // namespace
}  // namespace magican::host
