// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/sync/engine/net/magican_sync_connection_manager.h"

#include <memory>
#include <string>
#include <utility>

#include "base/files/file_path.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/synchronization/waitable_event.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/threading/thread.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "components/sync/engine/cancelation_signal.h"
#include "components/sync/engine/engine_components_factory_impl.h"
#include "components/sync/engine/loopback_server/loopback_server.h"
#include "components/sync/engine/net/magican_sync_transport.h"
#include "components/sync/engine/net/server_connection_manager.h"
#include "components/sync/engine/syncer_proto_util.h"
#include "components/sync/protocol/entity_specifics.pb.h"
#include "components/sync/protocol/sync.pb.h"
#include "components/sync/protocol/sync_entity.pb.h"
#include "components/sync/protocol/sync_enums.pb.h"
#include "net/base/net_errors.h"
#include "net/http/http_status_code.h"
#include "testing/gtest/include/gtest/gtest.h"

// Magican: proves the profile-sync seam (slice F1) against the in-tree
// LoopbackServer, standing in for the Magican sync hub behind a transport.

namespace syncer {
namespace {

using sync_pb::ClientToServerMessage;
using sync_pb::ClientToServerResponse;
using sync_pb::EntitySpecifics;
using sync_pb::SyncEnums;

constexpr char kBookmarkBar[] = "bookmark_bar";
constexpr char kUrl[] = "https://magican.example/";

// What a transport saw; owned by the test so it outlives the transport.
struct TransportLog {
  int posts = 0;
  int aborts = 0;
  std::string last_request;
};

// The hub stand-in: answers every post with the in-tree LoopbackServer, the
// same way LoopbackConnectionManager does, but from behind the transport.
class LoopbackServerTransport : public MagicanSyncTransport {
 public:
  LoopbackServerTransport(const base::FilePath& persistent_file,
                          TransportLog* log)
      : server_(persistent_file,
                base::ImportantFileWriter::kBlockCurrentSequence),
        log_(log) {}
  ~LoopbackServerTransport() override = default;

  HttpResponse Post(const std::string& request_body,
                    std::string* response_body) override {
    ++log_->posts;
    log_->last_request = request_body;

    ClientToServerMessage message;
    if (!message.ParseFromString(request_body)) {
      return HttpResponse::ForHttpStatusCode(net::HTTP_BAD_REQUEST);
    }
    ClientToServerResponse response;
    const net::HttpStatusCode status =
        server_.HandleCommand(message, &response);
    if (status == net::HTTP_OK) {
      *response_body = response.SerializeAsString();
    }
    return HttpResponse::ForHttpStatusCode(status);
  }

  void Abort() override { ++log_->aborts; }

 private:
  LoopbackServer server_;
  const raw_ptr<TransportLog> log_;
};

// Returns a fixed answer, writing `body` first, so the manager's handling of
// failures can be checked.
class ScriptedTransport : public MagicanSyncTransport {
 public:
  ScriptedTransport(HttpResponse answer, std::string body, TransportLog* log)
      : answer_(answer), body_(std::move(body)), log_(log) {}
  ~ScriptedTransport() override = default;

  HttpResponse Post(const std::string& request_body,
                    std::string* response_body) override {
    ++log_->posts;
    log_->last_request = request_body;
    *response_body = body_;
    return answer_;
  }

  void Abort() override { ++log_->aborts; }

 private:
  const HttpResponse answer_;
  const std::string body_;
  const raw_ptr<TransportLog> log_;
};

// Signals `started` when Post() begins, then blocks until Abort() is called.
// Answers ERR_TIMED_OUT instead if Abort() never comes.
class BlockingTransport : public MagicanSyncTransport {
 public:
  BlockingTransport(base::WaitableEvent* started, TransportLog* log)
      : started_(started), log_(log) {}
  ~BlockingTransport() override = default;

  HttpResponse Post(const std::string& request_body,
                    std::string* response_body) override {
    ++log_->posts;
    started_->Signal();
    const bool aborted = aborted_.TimedWait(TestTimeouts::action_max_timeout());
    return HttpResponse::ForNetError(aborted ? net::ERR_ABORTED
                                             : net::ERR_TIMED_OUT);
  }

  // Called on the aborting thread; only signals, never blocks.
  void Abort() override { aborted_.Signal(); }

 private:
  base::WaitableEvent aborted_;
  const raw_ptr<base::WaitableEvent> started_;
  const raw_ptr<TransportLog> log_;
};

ClientToServerMessage MakeGetUpdates(int field_number,
                                     const std::string& birthday = "") {
  ClientToServerMessage request;
  SyncerProtoUtil::SetProtocolVersion(&request);
  request.set_share("required");
  if (!birthday.empty()) {
    request.set_store_birthday(birthday);
  }
  request.set_message_contents(ClientToServerMessage::GET_UPDATES);
  request.mutable_get_updates()->add_from_progress_marker()->set_data_type_id(
      field_number);
  return request;
}

// `client_id` must be a lowercase UUID; LoopbackServer rejects anything else.
ClientToServerMessage MakeBookmarkCommit(const std::string& url,
                                         const std::string& client_id) {
  ClientToServerMessage request;
  SyncerProtoUtil::SetProtocolVersion(&request);
  request.set_share("required");
  request.set_message_contents(ClientToServerMessage::COMMIT);
  request.set_invalidator_client_id("client_id");
  sync_pb::CommitMessage* commit = request.mutable_commit();
  commit->set_cache_guid("cache_guid");
  sync_pb::SyncEntity* entity = commit->add_entries();
  entity->mutable_specifics()->mutable_bookmark()->set_url(url);
  entity->set_parent_id_string(kBookmarkBar);
  entity->set_id_string(client_id);
  return request;
}

// Posts `request` with no access token, as account-less sync does, and parses
// the answer into `response`.
HttpResponse PostWithoutToken(ServerConnectionManager* manager,
                              const ClientToServerMessage& request,
                              ClientToServerResponse* response) {
  std::string buffer_out;
  HttpResponse http_response = manager->PostBufferWithAccessToken(
      request.SerializeAsString(), &buffer_out, signin::AccessTokenInfo());
  if (http_response.server_status == HttpResponse::SERVER_CONNECTION_OK) {
    EXPECT_TRUE(response->ParseFromString(buffer_out));
  }
  return http_response;
}

class MagicanSyncConnectionManagerTest : public testing::Test {
 public:
  // Public so that a transport getter bound in a test body can call it.
  std::unique_ptr<MagicanSyncTransport> MakeLoopbackTransport() {
    return std::make_unique<LoopbackServerTransport>(persistent_file_, &log_);
  }

 protected:
  void SetUp() override {
    ASSERT_TRUE(temp_dir_.CreateUniqueTempDir());
    persistent_file_ = temp_dir_.GetPath().AppendASCII("hub.pb");
  }

  base::test::TaskEnvironment task_environment_;
  base::ScopedTempDir temp_dir_;
  base::FilePath persistent_file_;
  TransportLog log_;
  CancelationSignal signal_;
};

// The third factory builds the token-less manager, builds the transport only
// when the engine asks for its connection manager, and a GetUpdates with no
// access token reaches the hub (stock sync would answer 401 itself).
TEST_F(MagicanSyncConnectionManagerTest, FactoryRoutesThroughTransport) {
  bool transport_built = false;
  std::unique_ptr<EngineComponentsFactoryImpl> factory =
      EngineComponentsFactoryImpl::CreateForMagicanSync(
          EngineComponentsFactory::Switches{
              EngineComponentsFactory::BACKOFF_NORMAL,
              /*force_short_nudge_delay_for_test=*/false},
          base::BindOnce(
              [](MagicanSyncConnectionManagerTest* test, bool* built) {
                *built = true;
                return test->MakeLoopbackTransport();
              },
              base::Unretained(this), base::Unretained(&transport_built)));
  EXPECT_FALSE(transport_built);

  std::unique_ptr<ServerConnectionManager> manager =
      factory->BuildConnectionManager("cache_guid", &signal_);
  ASSERT_TRUE(manager);
  EXPECT_TRUE(transport_built);

  ClientToServerResponse response;
  HttpResponse http_response = PostWithoutToken(
      manager.get(), MakeGetUpdates(EntitySpecifics::kBookmarkFieldNumber),
      &response);

  EXPECT_EQ(HttpResponse::SERVER_CONNECTION_OK, http_response.server_status);
  EXPECT_EQ(net::HTTP_OK, manager->http_status_code());
  EXPECT_EQ(1, log_.posts);
  EXPECT_EQ(SyncEnums::SUCCESS, response.error_code());
  EXPECT_FALSE(response.store_birthday().empty());
  // The hub's permanent bookmark folders come back.
  EXPECT_EQ(4, response.get_updates().entries_size());
}

// A commit and a later GetUpdates round-trip through the transport.
TEST_F(MagicanSyncConnectionManagerTest, CommitThenGetUpdates) {
  MagicanSyncConnectionManager manager(MakeLoopbackTransport(), &signal_);

  ClientToServerResponse commit_response;
  ASSERT_EQ(HttpResponse::SERVER_CONNECTION_OK,
            PostWithoutToken(
                &manager,
                MakeBookmarkCommit(
                    kUrl, base::Uuid::GenerateRandomV4().AsLowercaseString()),
                &commit_response)
                .server_status);
  ASSERT_EQ(SyncEnums::SUCCESS, commit_response.error_code());
  ASSERT_EQ(1, commit_response.commit().entryresponse_size());
  const std::string server_id =
      commit_response.commit().entryresponse(0).id_string();
  ASSERT_FALSE(server_id.empty());

  ClientToServerResponse updates;
  ASSERT_EQ(
      HttpResponse::SERVER_CONNECTION_OK,
      PostWithoutToken(&manager,
                       MakeGetUpdates(EntitySpecifics::kBookmarkFieldNumber,
                                      commit_response.store_birthday()),
                       &updates)
          .server_status);
  ASSERT_EQ(SyncEnums::SUCCESS, updates.error_code());

  bool found = false;
  for (const sync_pb::SyncEntity& entity : updates.get_updates().entries()) {
    if (entity.id_string() == server_id) {
      found = true;
      EXPECT_EQ(kUrl, entity.specifics().bookmark().url());
    }
  }
  EXPECT_TRUE(found);
  EXPECT_EQ(2, log_.posts);
}

// A stale store birthday reaches the hub and comes back as NOT_MY_BIRTHDAY,
// so a reset hub stops clients instead of letting them miss changes.
TEST_F(MagicanSyncConnectionManagerTest, WrongBirthdayIsReported) {
  MagicanSyncConnectionManager manager(MakeLoopbackTransport(), &signal_);

  ClientToServerResponse response;
  EXPECT_EQ(
      HttpResponse::SERVER_CONNECTION_OK,
      PostWithoutToken(&manager,
                       MakeGetUpdates(EntitySpecifics::kBookmarkFieldNumber,
                                      "not_your_birthday"),
                       &response)
          .server_status);
  EXPECT_EQ(SyncEnums::NOT_MY_BIRTHDAY, response.error_code());
}

// The body goes to the transport byte for byte, and a token handed to the
// manager is not consulted: the transport interface has no way to carry it.
TEST_F(MagicanSyncConnectionManagerTest, IgnoresAccessToken) {
  MagicanSyncConnectionManager manager(
      std::make_unique<ScriptedTransport>(
          HttpResponse::ForHttpStatusCode(net::HTTP_OK), "answer", &log_),
      &signal_);

  signin::AccessTokenInfo token;
  token.token = "google_oauth_token";
  token.expiration_time = base::Time::Now() + base::Hours(1);

  const std::string request("\x01\x02request", 9);
  std::string buffer_out;
  HttpResponse http_response =
      manager.PostBufferWithAccessToken(request, &buffer_out, token);

  EXPECT_EQ(HttpResponse::SERVER_CONNECTION_OK, http_response.server_status);
  EXPECT_EQ(1, log_.posts);
  EXPECT_EQ(request, log_.last_request);
  EXPECT_EQ("answer", buffer_out);
  EXPECT_EQ(6, http_response.content_length);
}

// No route to the hub: the engine sees a network error and backs off, and no
// partial body is kept.
TEST_F(MagicanSyncConnectionManagerTest, NetErrorIsConnectionUnavailable) {
  MagicanSyncConnectionManager manager(
      std::make_unique<ScriptedTransport>(
          HttpResponse::ForNetError(net::ERR_CONNECTION_REFUSED), "partial",
          &log_),
      &signal_);

  std::string buffer_out;
  HttpResponse http_response = manager.PostBufferWithAccessToken(
      "request", &buffer_out, signin::AccessTokenInfo());

  EXPECT_EQ(HttpResponse::CONNECTION_UNAVAILABLE, http_response.server_status);
  EXPECT_EQ(net::ERR_CONNECTION_REFUSED, http_response.net_error_code);
  EXPECT_EQ(HttpResponse::CONNECTION_UNAVAILABLE, manager.server_status());
  EXPECT_TRUE(buffer_out.empty());
}

// An HTTP error from the hub is a server error, and its body is dropped.
TEST_F(MagicanSyncConnectionManagerTest, HttpErrorIsServerError) {
  MagicanSyncConnectionManager manager(
      std::make_unique<ScriptedTransport>(
          HttpResponse::ForHttpStatusCode(net::HTTP_INTERNAL_SERVER_ERROR),
          "error page", &log_),
      &signal_);

  std::string buffer_out;
  HttpResponse http_response = manager.PostBufferWithAccessToken(
      "request", &buffer_out, signin::AccessTokenInfo());

  EXPECT_EQ(HttpResponse::SYNC_SERVER_ERROR, http_response.server_status);
  EXPECT_EQ(net::HTTP_INTERNAL_SERVER_ERROR, http_response.http_status_code);
  EXPECT_TRUE(buffer_out.empty());
}

// A transport that forgets to fill in its answer cannot crash the syncer.
TEST_F(MagicanSyncConnectionManagerTest, UninitializedAnswerIsAnError) {
  MagicanSyncConnectionManager manager(
      std::make_unique<ScriptedTransport>(HttpResponse::Uninitialized(), "",
                                          &log_),
      &signal_);

  std::string buffer_out;
  HttpResponse http_response = manager.PostBufferWithAccessToken(
      "request", &buffer_out, signin::AccessTokenInfo());

  EXPECT_EQ(HttpResponse::CONNECTION_UNAVAILABLE, http_response.server_status);
}

// Once the engine is shutting down, nothing is posted.
TEST_F(MagicanSyncConnectionManagerTest, NoPostAfterShutdownStarted) {
  MagicanSyncConnectionManager manager(MakeLoopbackTransport(), &signal_);
  signal_.Signal();

  std::string buffer_out;
  HttpResponse http_response = manager.PostBufferWithAccessToken(
      "request", &buffer_out, signin::AccessTokenInfo());

  EXPECT_EQ(HttpResponse::CONNECTION_UNAVAILABLE, http_response.server_status);
  EXPECT_EQ(0, log_.posts);
  EXPECT_EQ(0, log_.aborts);
}

// Shutdown during a post aborts the transport, and the post returns.
TEST_F(MagicanSyncConnectionManagerTest, ShutdownAbortsInFlightPost) {
  base::WaitableEvent post_started;
  MagicanSyncConnectionManager manager(
      std::make_unique<BlockingTransport>(&post_started, &log_), &signal_);

  // Signal shutdown only once the post is under way, so the abort path (not
  // the "already shutting down" path) is the one under test.
  base::Thread abort_thread("MagicanSync_AbortThread");
  ASSERT_TRUE(abort_thread.Start());
  abort_thread.task_runner()->PostTask(
      FROM_HERE,
      base::BindOnce(
          [](base::WaitableEvent* started, CancelationSignal* signal) {
            started->Wait();
            signal->Signal();
          },
          base::Unretained(&post_started), base::Unretained(&signal_)));

  std::string buffer_out;
  HttpResponse http_response = manager.PostBufferWithAccessToken(
      "request", &buffer_out, signin::AccessTokenInfo());

  EXPECT_EQ(HttpResponse::CONNECTION_UNAVAILABLE, http_response.server_status);
  EXPECT_EQ(net::ERR_ABORTED, http_response.net_error_code);
  EXPECT_EQ(1, log_.posts);
  abort_thread.Stop();
}

TEST(MagicanPollFloor, ShortIntervalRisesAndUpstreamStays) {
  const base::TimeDelta floor = base::Minutes(5);
  EXPECT_EQ(floor, ApplyMagicanPollFloor(base::Seconds(8), floor));
  EXPECT_EQ(base::Hours(8), ApplyMagicanPollFloor(base::Hours(8), floor));
  EXPECT_EQ(floor, ApplyMagicanPollFloor(floor, floor));
  EXPECT_EQ(base::Seconds(8),
            ApplyMagicanPollFloor(base::Seconds(8), base::TimeDelta()));
  EXPECT_EQ(base::TimeDelta(),
            ApplyMagicanPollFloor(base::TimeDelta(), floor));
}

}  // namespace
}  // namespace syncer
