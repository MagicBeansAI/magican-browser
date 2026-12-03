// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/voice_transport_mac.h"

#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/base64.h"
#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/synchronization/lock.h"
#include "base/uuid.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/helpers/voice_broker.h"
#include "chrome/browser/magican/helpers/wire.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "crypto/hash.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::helpers::voice_detail {

constexpr size_t kHttpLimit = 64 * 1024;
constexpr size_t kSocketLimit = 256 * 1024;
constexpr size_t kPcmChunk = 18 * 1024;
constexpr size_t kMaxPendingOutput = 40;
constexpr size_t kMaxPendingAudio = 48;
constexpr auto kHeartbeat = base::Seconds(20);

class Turn : public base::RefCountedThreadSafe<Turn> {
 public:
  VoiceConnectionState state() const { return state_.load(); }
  void SetHalfDuplex(bool value) { half_duplex_.store(value); }
  bool half_duplex() const { return half_duplex_.load(); }
  bool stopped() const {
    const auto current = state();
    return current == VoiceConnectionState::kIdle ||
           current == VoiceConnectionState::kIdleEnded ||
           current == VoiceConnectionState::kFailed;
  }
  bool TryStart() {
    return SetState(VoiceConnectionState::kReady,
                    VoiceConnectionState::kReengaging);
  }
  void Reengaged() {
    SetState(VoiceConnectionState::kReengaging, VoiceConnectionState::kReady);
  }
  bool TryEndIdle() {
    base::AutoLock lock(lock_);
    if (!SetState(VoiceConnectionState::kReady,
                  VoiceConnectionState::kIdleEnded)) {
      return false;
    }
    output_.clear();
    return true;
  }
  void Ready() {
    SetState(VoiceConnectionState::kStarting, VoiceConnectionState::kReady);
  }
  void Stop(bool failed) {
    base::AutoLock lock(lock_);
    if (state() != VoiceConnectionState::kIdle &&
        state() != VoiceConnectionState::kIdleEnded) {
      state_.store(failed ? VoiceConnectionState::kFailed
                          : VoiceConnectionState::kIdle);
    }
    output_.clear();
  }

  bool Push(VoiceOutput output) {
    base::AutoLock lock(lock_);
    if (stopped()) {
      return false;
    }
    if (output.kind == VoiceOutput::Kind::kClear) {
      output_.clear();
    }
    if (output_.size() >= kMaxPendingOutput) {
      return false;
    }
    output_.push_back(std::move(output));
    return true;
  }

  std::optional<VoiceOutput> Take() {
    base::AutoLock lock(lock_);
    if (output_.empty()) {
      return std::nullopt;
    }
    auto next = std::move(output_.front());
    output_.pop_front();
    return next;
  }

  bool ReserveAudio() {
    if (pending_audio_.fetch_add(1) < kMaxPendingAudio) {
      return true;
    }
    ReleaseAudio();
    return false;
  }
  void ReleaseAudio() { pending_audio_.fetch_sub(1); }

 private:
  friend class base::RefCountedThreadSafe<Turn>;
  ~Turn() = default;

  bool SetState(VoiceConnectionState expected, VoiceConnectionState state) {
    return state_.compare_exchange_strong(expected, state);
  }

  std::atomic<VoiceConnectionState> state_{VoiceConnectionState::kStarting};
  std::atomic_size_t pending_audio_{0};
  std::atomic_bool half_duplex_{false};
  base::Lock lock_;
  std::deque<VoiceOutput> output_ GUARDED_BY(lock_);
};

struct Selection {
  settings::VoiceSettings config;
  credential::ApiOrigin origin;
  decltype(crypto::hash::Sha256(std::string_view())) credential_tag;

  bool SameOwner(const Selection& other) const {
    return origin == other.origin && credential_tag == other.credential_tag;
  }
};

std::optional<Selection> ReadSelection(std::string& bearer) {
  auto file = settings::ReadConfigFile(
      settings::ConfigPathForHome(base::GetHomeDir(), "macos"));
  auto config = file ? settings::ReadVoiceSettings(*file) : std::nullopt;
  if (!config) {
    return std::nullopt;
  }
  const GURL url(config->engine_origin);
  if (!url.SchemeIsHTTPOrHTTPS()) {
    return std::nullopt;
  }
  const auto normalized = url::Origin::Create(url).Serialize();
  auto origin = credential::ParseApiOrigin(config->engine_origin);
  if (!origin) {
    return std::nullopt;
  }
  config->engine_origin = normalized;
  const auto account = credential::EngineKeychainAccount(*origin);
  if (!credential::IsKeychainAccount(account)) {
    return std::nullopt;
  }
  auto store = credential::CreateLoginKeychain();
  auto blob = store->Read(credential::kEngineSessionService, account);
  if (!blob.has_value() || !*blob) {
    return std::nullopt;
  }
  auto token = credential::DecodeEngineSession(*origin, **blob);
  std::ranges::fill(base::span(**blob), '\0');
  if (!token.has_value() || !*token || (**token).empty()) {
    return std::nullopt;
  }
  if (!std::ranges::all_of(
          **token, [](unsigned char ch) { return ch >= 0x21 && ch <= 0x7e; })) {
    std::ranges::fill(base::span(**token), '\0');
    return std::nullopt;
  }
  bearer = std::move(**token);
  auto tag = crypto::hash::Sha256(bearer);
  return Selection{std::move(*config), std::move(*origin), tag};
}

std::optional<std::string> StreamingMode(std::string_view mode) {
  const auto value = base::ToLowerASCII(mode);
  if (value == "realtime" || value == "live") {
    return "realtime";
  }
  if (value == "hands_free" || value == "handsfree" || value == "hands-free") {
    return "hands_free";
  }
  return std::nullopt;
}

enum class HttpStep {
  kCheckDefaultThread,
  kCreateDefaultThread,
  kRegister,
  kHeartbeat,
  kDelete,
  kNote
};

const std::string& PresenceSession() {
  static const base::NoDestructor<std::string> id(
      base::Uuid::GenerateRandomV4().AsLowercaseString());
  return *id;
}

struct PendingFrame {
  NSURLSessionWebSocketMessage* __strong message;
  bool audio = false;
  base::TimeTicks expires;
};

}  // namespace magican::helpers::voice_detail

using magican::helpers::BrowserVoiceOperation;
using magican::helpers::GetBrowserVoiceEndpoint;
using magican::helpers::VoiceControl;
using magican::helpers::VoiceIdleTimer;
using magican::helpers::VoiceOutput;
using magican::helpers::VoiceStart;
using namespace magican::helpers::voice_detail;

@interface MagicanBrowserVoiceConnection
    : NSObject <NSURLSessionDataDelegate, NSURLSessionWebSocketDelegate>
- (instancetype)initWithQueue:(dispatch_queue_t)queue
                         turn:(scoped_refptr<Turn>)turn;
- (void)start:(VoiceStart)start deadline:(base::TimeTicks)deadline;
- (void)engageWithDeadline:(base::TimeTicks)deadline;
- (void)audio:(std::string)pcm deadline:(base::TimeTicks)deadline;
- (void)releaseWithDeadline:(base::TimeTicks)deadline;
- (void)control:(VoiceControl)control;
- (void)uploadNote:(std::string)wav;
- (void)noteEvent:(BOOL)started;
- (void)close:(BOOL)failed;
@end

@interface MagicanBrowserVoiceConnection ()
- (void)startMedia;
- (NSMutableURLRequest*)request:(BrowserVoiceOperation)op;
- (void)http:(HttpStep)step json:(base::DictValue)json;
- (void)sendHttp:(NSMutableURLRequest*)request
            step:(HttpStep)step
    limitSeconds:(int64_t)limit;
- (void)tick;
- (void)dispose;
- (void)command:(std::string_view)kind payload:(base::DictValue)payload;
- (void)pump;
- (void)sent:(NSError*)error;
- (void)receive;
- (void)received:(NSURLSessionWebSocketMessage*)message error:(NSError*)error;
@end

@implementation MagicanBrowserVoiceConnection {
  dispatch_queue_t queue_;
  scoped_refptr<Turn> turn_;
  NSURLSession* session_;
  NSURLSessionDataTask* http_;
  NSURLSessionWebSocketTask* socket_;
  NSMutableData* body_;
  NSString* authorization_;
  dispatch_source_t timer_;
  std::optional<Selection> selected_;
  std::optional<VoiceIdleTimer> idle_;
  std::string output_response_id_;
  std::string id_;
  std::string mode_;
  std::deque<PendingFrame> outbound_;
  base::TimeTicks deadline_;
  base::TimeTicks next_heartbeat_;
  HttpStep step_;
  NSInteger http_status_;
  bool continuous_;
  bool note_;
  bool output_muted_;
  bool tutor_focus_;
  bool closing_;
  bool sending_;
  bool output_open_;
}

- (instancetype)initWithQueue:(dispatch_queue_t)queue
                         turn:(scoped_refptr<Turn>)turn {
  if ((self = [super init])) {
    queue_ = queue;
    turn_ = std::move(turn);
  }
  return self;
}

- (void)start:(VoiceStart)start deadline:(base::TimeTicks)deadline {
  if (turn_->stopped() || base::TimeTicks::Now() >= deadline) {
    [self close:YES];
    return;
  }
  std::string token;
  selected_ = ReadSelection(token);
  if (!selected_) {
    [self close:YES];
    return;
  }
  continuous_ = start == VoiceStart::kWake;
  note_ = start == VoiceStart::kNote;
  idle_.emplace(start, base::Seconds(selected_->config.orb_follow_up_seconds));
  auto mode = StreamingMode(continuous_ ? selected_->config.orb_mode
                                        : selected_->config.ptt_mode);
  if (!mode && !note_) {
    std::ranges::fill(base::span(token), '\0');
    [self close:YES];
    return;
  }
  if (mode) {
    mode_ = std::move(*mode);
  }
  turn_->SetHalfDuplex(mode_ == "hands_free");
  output_muted_ = selected_->config.output_muted;
  token.insert(0, "Bearer ");
  authorization_ = base::SysUTF8ToNSString(token);
  std::ranges::fill(base::span(token), '\0');
  deadline_ = deadline;
  NSURLSessionConfiguration* config =
      [NSURLSessionConfiguration ephemeralSessionConfiguration];
  config.HTTPShouldSetCookies = NO;
  config.HTTPCookieStorage = nil;
  config.URLCredentialStorage = nil;
  config.URLCache = nil;
  config.timeoutIntervalForRequest = 12;
  NSOperationQueue* delegate = [[NSOperationQueue alloc] init];
  delegate.maxConcurrentOperationCount = 1;
  delegate.underlyingQueue = queue_;
  session_ = [NSURLSession sessionWithConfiguration:config
                                           delegate:self
                                      delegateQueue:delegate];
  if (selected_->config.thread == "desktop-general") {
    [self http:HttpStep::kCheckDefaultThread json:base::DictValue()];
  } else {
    [self startMedia];
  }
  if (closing_) {
    return;
  }
  timer_ = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue_);
  dispatch_source_set_timer(timer_,
                            dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC),
                            NSEC_PER_SEC, NSEC_PER_SEC / 10);
  __weak MagicanBrowserVoiceConnection* weak = self;
  dispatch_source_set_event_handler(timer_, ^{
    [weak tick];
  });
  dispatch_activate(timer_);
}

- (void)startMedia {
  if (closing_ || turn_->stopped() || base::TimeTicks::Now() >= deadline_) {
    [self close:!turn_->stopped()];
    return;
  }
  auto registration =
      base::DictValue()
          .Set("surface_type", "tray_macos")
          .Set("transport", "websocket")
          .Set("source_surface", "global_live_ptt")
          .Set("thread_id", selected_->config.thread)
          .Set("presence_session_id", PresenceSession())
          .Set("display_label", "Magican Live PTT")
          .Set("capabilities", base::DictValue()
                                   .Set("mic", true)
                                   .Set("realtime_voice", true)
                                   .Set("provider_tts", true))
          .Set("permissions", base::DictValue()
                                  .Set("mic", "granted")
                                  .Set("transcription", "granted")
                                  .Set("raw_media_persistence", "denied"));
  if (note_) {
    turn_->Ready();
  } else {
    [self http:HttpStep::kRegister json:std::move(registration)];
    if (closing_) {
      return;
    }
  }
}

- (NSMutableURLRequest*)request:(BrowserVoiceOperation)op {
  const auto endpoint = GetBrowserVoiceEndpoint(op, id_);
  if (!endpoint || !selected_) {
    return nil;
  }
  const GURL api(selected_->config.engine_origin + endpoint->path);
  if (!magican::credential::IsTrustedApiUrl(api.spec(), selected_->origin)) {
    return nil;
  }
  GURL url = api;
  if (op == BrowserVoiceOperation::kControlSocket) {
    GURL::Replacements scheme;
    scheme.SetSchemeStr(api.SchemeIs("https") ? "wss" : "ws");
    url = api.ReplaceComponents(scheme);
  }
  NSURL* destination =
      [NSURL URLWithString:base::SysUTF8ToNSString(url.spec())];
  if (!destination) {
    return nil;
  }
  NSMutableURLRequest* request =
      [NSMutableURLRequest requestWithURL:destination];
  request.HTTPMethod = base::SysUTF8ToNSString(endpoint->method);
  request.HTTPShouldHandleCookies = NO;
  [request setValue:authorization_ forHTTPHeaderField:@"Authorization"];
  return request;
}

- (void)http:(HttpStep)step json:(base::DictValue)json {
  BrowserVoiceOperation op;
  switch (step) {
    case HttpStep::kCheckDefaultThread:
      op = BrowserVoiceOperation::kReadDefaultThread;
      break;
    case HttpStep::kCreateDefaultThread:
      op = BrowserVoiceOperation::kCreateDefaultThread;
      break;
    case HttpStep::kRegister:
      op = BrowserVoiceOperation::kStartSession;
      break;
    case HttpStep::kHeartbeat:
      op = BrowserVoiceOperation::kHeartbeat;
      break;
    case HttpStep::kDelete:
      op = BrowserVoiceOperation::kEndSession;
      break;
    case HttpStep::kNote:
      return;
  }
  auto* request = [self request:op];
  auto data = base::WriteJson(json);
  if (!request || !data) {
    if (step == HttpStep::kDelete) {
      [self dispose];
    } else {
      [self close:YES];
    }
    return;
  }
  request.timeoutInterval = step == HttpStep::kRegister ? 12 : 5;
  if (step != HttpStep::kDelete && step != HttpStep::kCheckDefaultThread) {
    request.HTTPBody = [NSData dataWithBytes:data->data() length:data->size()];
    [request setValue:@"application/json" forHTTPHeaderField:@"Content-Type"];
  }
  [self sendHttp:request
              step:step
      limitSeconds:step == HttpStep::kRegister ? 12 : 5];
}

- (void)sendHttp:(NSMutableURLRequest*)request
            step:(HttpStep)step
    limitSeconds:(int64_t)limit {
  step_ = step;
  http_status_ = 0;
  body_ = [[NSMutableData alloc] init];
  http_ = [session_ dataTaskWithRequest:request];
  [http_ resume];
  // Bound slow-drip responses as well as inactivity.
  __weak NSURLSessionDataTask* weak_task = http_;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, limit * NSEC_PER_SEC), queue_,
                 ^{
                   [weak_task cancel];
                 });
}

- (void)uploadNote:(std::string)wav {
  if (closing_ || turn_->stopped() || !note_ || http_) {
    return;
  }
  std::string token;
  auto current = ReadSelection(token);
  std::ranges::fill(base::span(token), '\0');
  if (!current || !selected_->SameOwner(*current)) {
    [self close:YES];
    return;
  }
  auto* request = [self request:BrowserVoiceOperation::kVoiceNote];
  if (!request || wav.size() <= 44 ||
      wav.size() > magican::helpers::kMaxVoiceNoteBytes ||
      !wav.starts_with("RIFF") || wav.compare(8, 4, "WAVE") != 0) {
    [self close:YES];
    return;
  }
  const auto boundary = base::Uuid::GenerateRandomV4().AsLowercaseString();
  auto body = base::StrCat(
      {"--", boundary,
       "\r\nContent-Disposition: form-data; name=\"file\"; "
       "filename=\"voice-note.wav\"\r\nContent-Type: audio/wav\r\n\r\n"});
  body.append(wav);
  body.append("\r\n");
  const std::pair<std::string_view, std::string_view> fields[] = {
      {"thread_id", selected_->config.thread},
      {"source_surface", "global_voice_note"},
      {"mode", "ask"},
      {"presence_session_id", PresenceSession()},
      {"retain_audio", selected_->config.retain_audio ? "true" : "false"}};
  for (const auto& [name, value] : fields) {
    base::StrAppend(
        &body, {"--", boundary, "\r\nContent-Disposition: form-data; name=\"",
                name, "\"\r\n\r\n", value, "\r\n"});
  }
  base::StrAppend(&body, {"--", boundary, "--\r\n"});
  request.timeoutInterval = 120;
  [request setValue:base::SysUTF8ToNSString("multipart/form-data; boundary=" +
                                            boundary)
      forHTTPHeaderField:@"Content-Type"];
  request.HTTPBody = [NSData dataWithBytes:body.data() length:body.size()];
  [self sendHttp:request step:HttpStep::kNote limitSeconds:120];
}

- (void)noteEvent:(BOOL)started {
  if (closing_ || turn_->stopped() || !note_) {
    return;
  }
  auto* request = [self request:BrowserVoiceOperation::kVoiceNoteEvent];
  auto json = base::WriteJson(
      base::DictValue()
          .Set("event_type", started ? "media.voice_note.recording_started"
                                     : "media.voice_note.recording_stopped")
          .Set("payload", base::DictValue()
                              .Set("thread_id", selected_->config.thread)
                              .Set("presence_session_id", PresenceSession())
                              .Set("source_surface", "global_voice_note")));
  if (!request || !json) {
    return;
  }
  request.timeoutInterval = 5;
  [request setValue:@"application/json" forHTTPHeaderField:@"Content-Type"];
  request.HTTPBody = [NSData dataWithBytes:json->data() length:json->size()];
  NSURLSessionDataTask* task = [session_ dataTaskWithRequest:request];
  // A lifecycle receipt is best effort. The delegate refuses its body.
  [task resume];
}

- (void)tick {
  const auto now = base::TimeTicks::Now();
  if (turn_->stopped() ||
      (!outbound_.empty() && now >= outbound_.front().expires) ||
      (turn_->state() == magican::helpers::VoiceConnectionState::kStarting &&
       now >= deadline_)) {
    [self close:!turn_->stopped()];
    return;
  }
  if (idle_->Expired(now) && turn_->TryEndIdle()) {
    [self close:NO];
    return;
  }
  std::string token;
  auto current = ReadSelection(token);
  std::ranges::fill(base::span(token), '\0');
  if (!current || !selected_->SameOwner(*current) ||
      (!note_ && (current->config.thread != selected_->config.thread ||
                  current->config.realtime_profile !=
                      selected_->config.realtime_profile ||
                  current->config.ptt_mode != selected_->config.ptt_mode ||
                  current->config.orb_mode != selected_->config.orb_mode))) {
    [self close:YES];
    return;
  }
  if (current->config.output_muted != selected_->config.output_muted) {
    selected_->config.output_muted = current->config.output_muted;
    [self control:current->config.output_muted ? VoiceControl::kMuteOutput
                                               : VoiceControl::kUnmuteOutput];
  }
  if (!id_.empty() && !http_ && now >= next_heartbeat_) {
    next_heartbeat_ = now + kHeartbeat;
    [self http:HttpStep::kHeartbeat json:base::DictValue()];
  }
}

- (void)close:(BOOL)failed {
  turn_->Stop(failed);
  if (closing_) {
    return;
  }
  closing_ = true;
  if (timer_) {
    dispatch_source_cancel(timer_);
    timer_ = nil;
  }
  [socket_ cancelWithCloseCode:NSURLSessionWebSocketCloseCodeNormalClosure
                        reason:nil];
  socket_ = nil;
  for (const auto& frame : outbound_) {
    if (frame.audio) {
      turn_->ReleaseAudio();
    }
  }
  outbound_.clear();
  if (http_ && step_ == HttpStep::kRegister) {
    // An in-flight POST may already have created a session. Its bounded
    // response can identify the session for cleanup without opening a socket.
    return;
  }
  [http_ cancel];
  http_ = nil;
  if (!id_.empty()) {
    [self http:HttpStep::kDelete json:base::DictValue()];
  } else {
    [self dispose];
  }
}

- (void)dispose {
  [session_ invalidateAndCancel];
  session_ = nil;
  authorization_ = nil;
  body_ = nil;
}

- (void)URLSession:(NSURLSession*)session
                          task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest*))completion {
  completion(nil);
  [task cancel];
}

- (void)URLSession:(NSURLSession*)session
              dataTask:(NSURLSessionDataTask*)task
    didReceiveResponse:(NSURLResponse*)response
     completionHandler:(void (^)(NSURLSessionResponseDisposition))completion {
  if (task != http_ || ![response isKindOfClass:NSHTTPURLResponse.class] ||
      response.expectedContentLength > static_cast<int64_t>(kHttpLimit)) {
    completion(NSURLSessionResponseCancel);
    return;
  }
  http_status_ = static_cast<NSHTTPURLResponse*>(response).statusCode;
  completion(NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession*)session
          dataTask:(NSURLSessionDataTask*)task
    didReceiveData:(NSData*)data {
  if (task == http_) {
    if (data.length > kHttpLimit - body_.length) {
      [task cancel];
    } else {
      [body_ appendData:data];
    }
  }
}

- (void)URLSession:(NSURLSession*)session
                    task:(NSURLSessionTask*)task
    didCompleteWithError:(NSError*)error {
  if (task == socket_) {
    [self close:YES];
    return;
  }
  if (task != http_) {
    return;
  }
  http_ = nil;
  if (step_ == HttpStep::kDelete) {
    [self dispose];
    return;
  }
  if (step_ == HttpStep::kCheckDefaultThread ||
      step_ == HttpStep::kCreateDefaultThread) {
    if (turn_->stopped()) {
      [self close:NO];
    } else if (step_ == HttpStep::kCheckDefaultThread && !error &&
               http_status_ == 404) {
      [self http:HttpStep::kCreateDefaultThread
            json:base::DictValue()
                     .Set("id", "desktop-general")
                     .Set("name", "Desktop")];
    } else {
      [self startMedia];
    }
    return;
  }
  const bool ok = !error && http_status_ >= 200 && http_status_ < 300;
  if (step_ == HttpStep::kNote) {
    const auto result =
        ok && body_.length
            ? base::JSONReader::ReadDict(
                  std::string_view(static_cast<const char*>(body_.bytes),
                                   body_.length),
                  base::JSON_PARSE_RFC)
            : std::nullopt;
    const auto* transcript =
        result ? result->FindString("transcript") : nullptr;
    if (!transcript || transcript->size() > 8 * 1024 || turn_->stopped()) {
      [self close:YES];
      return;
    }
    turn_->Push({VoiceOutput::Kind::kTranscript, *transcript});
    closing_ = true;
    dispatch_source_cancel(timer_);
    timer_ = nil;
    [self dispose];
    return;
  }
  if (step_ == HttpStep::kHeartbeat) {
    if (!ok) {
      [self close:YES];
    }
    return;
  }
  const auto dict =
      ok && body_.length
          ? base::JSONReader::ReadDict(
                std::string_view(static_cast<const char*>(body_.bytes),
                                 body_.length),
                base::JSON_PARSE_RFC)
          : std::nullopt;
  const auto* registered = dict ? dict->FindDict("session") : nullptr;
  const auto* id = registered ? registered->FindString("session_id") : nullptr;
  if (id && GetBrowserVoiceEndpoint(BrowserVoiceOperation::kEndSession, *id)) {
    id_ = *id;
  }
  body_ = nil;
  if (closing_) {
    if (!id_.empty()) {
      [self http:HttpStep::kDelete json:base::DictValue()];
    } else {
      [self dispose];
    }
    return;
  }
  auto* request = [self request:BrowserVoiceOperation::kControlSocket];
  if (id_.empty() || !request || turn_->stopped() ||
      base::TimeTicks::Now() >= deadline_) {
    [self close:YES];
    return;
  }
  next_heartbeat_ = base::TimeTicks::Now() + kHeartbeat;
  socket_ = [session_ webSocketTaskWithRequest:request];
  socket_.maximumMessageSize = kSocketLimit;
  [socket_ resume];
}

- (void)URLSession:(NSURLSession*)session
          webSocketTask:(NSURLSessionWebSocketTask*)socket
    didOpenWithProtocol:(NSString*)protocol {
  if (socket != socket_ || turn_->stopped()) {
    return;
  }
  auto start = base::DictValue()
                   .Set("thread_id", selected_->config.thread)
                   .Set("ui_thread_id", selected_->config.thread)
                   .Set("realtime_profile", selected_->config.realtime_profile)
                   .Set("voice_mode", mode_)
                   .Set("echo_cancellation", false);
  if (continuous_ && mode_ == "realtime") {
    start.Set("turn_boundary", "server_vad");
  }
  [self command:"session.start" payload:std::move(start)];
  [self command:"ptt.engage" payload:base::DictValue()];
  [self receive];
}

- (void)URLSession:(NSURLSession*)session
       webSocketTask:(NSURLSessionWebSocketTask*)socket
    didCloseWithCode:(NSURLSessionWebSocketCloseCode)code
              reason:(NSData*)reason {
  if (socket == socket_) {
    [self close:YES];
  }
}

- (void)engageWithDeadline:(base::TimeTicks)deadline {
  if (closing_ || turn_->stopped() || base::TimeTicks::Now() >= deadline) {
    [self close:YES];
    return;
  }
  deadline_ = deadline;
  idle_->HoldEngaged();
  turn_->Push({VoiceOutput::Kind::kClear, {}});
  output_open_ = false;
  [self command:"ptt.engage" payload:base::DictValue()];
  turn_->Reengaged();
}

- (void)audio:(std::string)pcm deadline:(base::TimeTicks)deadline {
  if (closing_ || turn_->stopped() || base::TimeTicks::Now() >= deadline) {
    turn_->ReleaseAudio();
    if (!closing_) {
      [self close:YES];
    }
    return;
  }
  auto* data = [NSData dataWithBytes:pcm.data() length:pcm.size()];
  outbound_.push_back({[[NSURLSessionWebSocketMessage alloc] initWithData:data],
                       true, deadline});
  [self pump];
}

- (void)releaseWithDeadline:(base::TimeTicks)deadline {
  if (!closing_ && !turn_->stopped() && base::TimeTicks::Now() < deadline) {
    idle_->HoldReleased(base::TimeTicks::Now());
    [self command:"ptt.release" payload:base::DictValue()];
  } else if (!closing_) {
    [self close:YES];
  }
}

- (void)control:(VoiceControl)control {
  if (closing_) {
    return;
  }
  switch (control) {
    case VoiceControl::kMuteInput:
      if (!note_) {
        auto first = std::next(outbound_.begin(), sending_ ? 1 : 0);
        outbound_.erase(std::remove_if(first, outbound_.end(),
                                       [self](const auto& frame) {
                                         if (frame.audio) {
                                           self->turn_->ReleaseAudio();
                                         }
                                         return frame.audio;
                                       }),
                        outbound_.end());
        [self command:"input.clear" payload:base::DictValue()];
      }
      return;
    case VoiceControl::kUnmuteInput:
      return;
    case VoiceControl::kInterrupt:
      if (!note_) {
        [self command:"response.interrupt" payload:base::DictValue()];
      }
      break;
    case VoiceControl::kMuteOutput:
      output_muted_ = true;
      break;
    case VoiceControl::kUnmuteOutput:
      output_muted_ = false;
      return;
    case VoiceControl::kTutorFocus:
      tutor_focus_ = true;
      break;
    case VoiceControl::kTutorBlur:
      tutor_focus_ = false;
      return;
  }
  output_open_ = false;
  if (!note_) {
    turn_->Push({VoiceOutput::Kind::kClear, {}});
  }
}

- (void)command:(std::string_view)kind payload:(base::DictValue)payload {
  if (closing_) {
    return;
  }
  if (!socket_ || outbound_.size() >= kMaxPendingAudio + 8) {
    [self close:YES];
    return;
  }
  auto json = base::WriteJson(
      base::DictValue().Set("kind", kind).Set("payload", std::move(payload)));
  if (!json) {
    [self close:YES];
    return;
  }
  outbound_.push_back({[[NSURLSessionWebSocketMessage alloc]
                           initWithString:base::SysUTF8ToNSString(*json)],
                       false, base::TimeTicks::Now() + base::Seconds(2)});
  [self pump];
}

- (void)pump {
  if (closing_ || sending_ || outbound_.empty()) {
    return;
  }
  if (turn_->stopped() || base::TimeTicks::Now() >= outbound_.front().expires) {
    [self close:!turn_->stopped()];
    return;
  }
  sending_ = true;
  __weak MagicanBrowserVoiceConnection* weak = self;
  auto queue = queue_;
  [socket_ sendMessage:outbound_.front().message
      completionHandler:^(NSError* error) {
        dispatch_async(queue, ^{
          [weak sent:error];
        });
      }];
}

- (void)sent:(NSError*)error {
  if (closing_) {
    return;
  }
  if (error) {
    [self close:YES];
    return;
  }
  if (outbound_.front().audio) {
    turn_->ReleaseAudio();
  }
  outbound_.pop_front();
  sending_ = false;
  [self pump];
}

- (void)receive {
  if (closing_ || turn_->stopped()) {
    return;
  }
  __weak MagicanBrowserVoiceConnection* weak = self;
  auto queue = queue_;
  [socket_ receiveMessageWithCompletionHandler:^(
               NSURLSessionWebSocketMessage* message, NSError* error) {
    dispatch_async(queue, ^{
      [weak received:message error:error];
    });
  }];
}

- (void)received:(NSURLSessionWebSocketMessage*)message error:(NSError*)error {
  if (closing_ || turn_->stopped()) {
    return;
  }
  if (error || !message) {
    [self close:YES];
    return;
  }
  if (message.type == NSURLSessionWebSocketMessageTypeData) {
    NSData* data = message.data;
    if (data.length > kSocketLimit || data.length % 2 != 0) {
      [self close:YES];
      return;
    }
    if (output_open_ && data.length != 0) {
      std::string_view bytes(static_cast<const char*>(data.bytes), data.length);
      for (size_t offset = 0; offset < bytes.size(); offset += kPcmChunk) {
        if (!turn_->Push(
                {VoiceOutput::Kind::kPcm,
                 base::Base64Encode(bytes.substr(offset, kPcmChunk))})) {
          [self close:YES];
          return;
        }
      }
    }
  } else {
    const std::string text = base::SysNSStringToUTF8(message.string);
    auto incoming = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
    const auto* kind = incoming ? incoming->FindString("kind") : nullptr;
    if (!kind) {
      [self close:YES];
      return;
    }
    const auto now = base::TimeTicks::Now();
    const auto* payload = incoming->FindDict("payload");
    const auto* response = payload ? payload->FindDict("response") : nullptr;
    const auto* response_id =
        payload ? payload->FindString("response_id") : nullptr;
    if (!response_id && response) {
      response_id = response->FindString("id");
    }
    if (*kind == "session.ready") {
      idle_->Ready(now);
      turn_->Ready();
    } else if (*kind == "speech.started" || *kind == "speech.stopped") {
      idle_->SetSpeechActive(*kind == "speech.started", now);
    } else if (*kind == "audio.output.started") {
      idle_->SetOutputActive(true, now);
      output_response_id_ = response_id ? *response_id : std::string();
      output_open_ = !output_muted_ && !tutor_focus_;
      if (output_open_ && !turn_->Push({VoiceOutput::Kind::kBegin, {}})) {
        [self close:YES];
        return;
      }
    } else if (*kind == "audio.output.ended" ||
               *kind == "response.interrupted") {
      if (response_id && !output_response_id_.empty() &&
          *response_id != output_response_id_) {
        [self receive];
        return;
      }
      idle_->SetOutputActive(false, now);
      output_response_id_.clear();
      output_open_ = false;
      const bool clear = magican::helpers::ShouldClearVoicePlayback(
          *kind, payload ? payload->FindBool("interrupted") : std::nullopt);
      if (!turn_->Push(
              {clear ? VoiceOutput::Kind::kClear : VoiceOutput::Kind::kEnd,
               {}})) {
        [self close:YES];
        return;
      }
    } else if (*kind == "session.ended" ||
               ((*kind == "error" || *kind == "session.error") &&
                (!payload ||
                 !payload->FindBool("recoverable").value_or(false)))) {
      [self close:YES];
      return;
    }
  }
  [self receive];
}

@end

namespace magican::helpers {
namespace {

class MacBrowserVoiceTransport final : public BrowserVoiceTransport {
 public:
  MacBrowserVoiceTransport()
      : queue_(dispatch_queue_create("ai.magicbeans.magican.voice",
                                     DISPATCH_QUEUE_SERIAL)) {}
  ~MacBrowserVoiceTransport() override { Close(); }

  bool Begin(VoiceStart start, base::TimeTicks deadline) override {
    if (turn_ && start == start_ && start != VoiceStart::kNote &&
        turn_->TryStart()) {
      auto* connection = connection_;
      dispatch_async(queue_, ^{
        [connection engageWithDeadline:deadline];
      });
      return true;
    }
    Close();
    start_ = start;
    turn_ = base::MakeRefCounted<Turn>();
    connection_ = [[MagicanBrowserVoiceConnection alloc] initWithQueue:queue_
                                                                  turn:turn_];
    auto* connection = connection_;
    dispatch_async(queue_, ^{
      [connection start:start deadline:deadline];
    });
    return true;
  }

  VoiceConnectionState state() const override {
    return turn_ ? turn_->state() : VoiceConnectionState::kIdle;
  }

  bool half_duplex() const override { return turn_ && turn_->half_duplex(); }

  void Control(VoiceControl control) override {
    if (control == VoiceControl::kMuteInput ||
        control == VoiceControl::kUnmuteInput) {
      input_muted_ = control == VoiceControl::kMuteInput;
    }
    if (state() == VoiceConnectionState::kReady) {
      auto* connection = connection_;
      dispatch_async(queue_, ^{
        [connection control:control];
      });
    }
  }

  void NoteEvent(bool started) override {
    if (state() == VoiceConnectionState::kReady &&
        start_ == VoiceStart::kNote) {
      auto* connection = connection_;
      dispatch_async(queue_, ^{
        [connection noteEvent:started];
      });
    }
  }

  bool SubmitNote(std::string wav) override {
    if (state() != VoiceConnectionState::kReady ||
        start_ != VoiceStart::kNote) {
      return false;
    }
    auto* connection = connection_;
    dispatch_async(queue_, ^{
      [connection uploadNote:wav];
    });
    return true;
  }

  bool SendAudio(std::string_view pcm, base::TimeTicks deadline) override {
    if (input_muted_) {
      return true;
    }
    std::string bytes;
    if (state() != VoiceConnectionState::kReady || pcm.size() > 1280 ||
        !base::Base64Decode(pcm, &bytes) || bytes.empty() ||
        bytes.size() > 960 || bytes.size() % 2 != 0 || !turn_->ReserveAudio()) {
      return false;
    }
    auto* connection = connection_;
    dispatch_async(queue_, ^{
      [connection audio:bytes deadline:deadline];
    });
    return true;
  }

  bool Release(base::TimeTicks deadline) override {
    if (state() != VoiceConnectionState::kReady) {
      return false;
    }
    auto* connection = connection_;
    dispatch_async(queue_, ^{
      [connection releaseWithDeadline:deadline];
    });
    return true;
  }

  std::optional<VoiceOutput> TakeOutput() override {
    return turn_ ? turn_->Take() : std::nullopt;
  }

  void Close() override {
    if (!turn_) {
      return;
    }
    turn_->Stop(false);
    turn_.reset();
    auto* connection = connection_;
    connection_ = nil;
    dispatch_async(queue_, ^{
      [connection close:NO];
    });
  }

 private:
  dispatch_queue_t queue_;
  scoped_refptr<Turn> turn_;
  MagicanBrowserVoiceConnection* __strong connection_ = nil;
  VoiceStart start_ = VoiceStart::kHold;
  bool input_muted_ = false;
};

}  // namespace

void RegisterMacBrowserVoiceTransport() {
  RegisterBrowserVoiceTransportFactory(
      base::BindRepeating([]() -> std::unique_ptr<BrowserVoiceTransport> {
        return std::make_unique<MacBrowserVoiceTransport>();
      }));
}

}  // namespace magican::helpers
