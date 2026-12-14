// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/tab_audio_capture_session.h"

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "chrome/browser/magican/everyday_magic/em_profile_service.h"
#include "chrome/browser/magican/everyday_magic/tab_audio_input_ipc.h"
#include "content/public/browser/audio_service.h"
#include "content/public/browser/web_contents.h"
#include "media/base/audio_bus.h"
#include "net/base/load_flags.h"
#include "net/http/http_response_headers.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/mojom/url_loader_factory.mojom.h"
#include "services/network/public/mojom/url_response_head.mojom.h"

namespace magican::em {
namespace {

constexpr char kListenPath[] = "/api/magician/v2/meetings/listen";
constexpr size_t kMaxStartResponseBytes = 64 * 1024;
constexpr size_t kMaxChunkResponseBytes = 4 * 1024;

constexpr net::NetworkTrafficAnnotationTag kTraffic =
    net::DefineNetworkTrafficAnnotation("magican_tab_audio_capture", R"(
        semantics {
          sender: "Magican Tab Audio Capture"
          description:
            "After an explicit Listen to this tab action, captures only that "
            "WebContents' audio output via the Audio Service and pushes "
            "16 kHz mono PCM16 chunks to the owner's loopback Magician "
            "engine for transcription into the meeting chat thread. Never "
            "captures desktop audio, never mutes the tab, and stops on "
            "Pause, Stop, navigation, or tab close."
          trigger: "Explicit Listen to this tab click."
          data: "Per-tab audio PCM16 chunks and the tab URL and title."
          destination: "Local Magician engine on 127.0.0.1"
        })");

std::unique_ptr<network::ResourceRequest> ScopedRequest(const Caller& caller,
                                                        const GURL& url) {
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = url;
  request->method = "POST";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->redirect_mode = network::mojom::RedirectMode::kError;
  request->load_flags = net::LOAD_BYPASS_PROXY | net::LOAD_DISABLE_CACHE;
  request->headers.SetHeader("Authorization", "Bearer " + caller.bearer);
  request->headers.SetHeader("X-Principal", caller.principal);
  request->headers.SetHeader("X-Workspace", caller.workspace);
  return request;
}

int ResponseCode(network::SimpleURLLoader* loader) {
  return loader->ResponseInfo() && loader->ResponseInfo()->headers
             ? loader->ResponseInfo()->headers->response_code()
             : 0;
}

// Owns its loader independently of the tab/session so Stop or tab close
// never cancels engine teardown. Self-deletes on completion or factory loss.
class DetachedControlRequest
    : public base::RefCounted<DetachedControlRequest> {
 public:
  DetachedControlRequest(scoped_refptr<network::SharedURLLoaderFactory> factory,
                         std::unique_ptr<network::SimpleURLLoader> loader)
      : loader_(std::move(loader)) {
    scoped_refptr<DetachedControlRequest> keep_alive = this;
    auto* raw = loader_.get();
    raw->DownloadToString(
        factory.get(),
        base::BindOnce([](scoped_refptr<DetachedControlRequest>,
                          std::optional<std::string>) {},
                       std::move(keep_alive)),
        kMaxChunkResponseBytes);
  }

 private:
  friend class base::RefCounted<DetachedControlRequest>;
  ~DetachedControlRequest() = default;

  std::unique_ptr<network::SimpleURLLoader> loader_;
};

void SendControlRequest(scoped_refptr<network::SharedURLLoaderFactory> factory,
                        const Caller& caller,
                        const std::string& session_id,
                        const std::string& action) {
  auto loader = network::SimpleURLLoader::Create(
      ScopedRequest(caller, caller.origin.Resolve(
                                "/api/magician/v2/meetings/" + session_id +
                                "/" + action)),
      kTraffic);
  loader->SetAllowHttpErrorResults(true);
  loader->SetTimeoutDuration(base::Seconds(5));
  loader->AttachStringForUpload("", "application/json");
  // Bounded to one request per Stop; the request outlives the tab/session.
  base::MakeRefCounted<DetachedControlRequest>(std::move(factory),
                                               std::move(loader));
}

}  // namespace

TabAudioCaptureSession::TabAudioCaptureSession() = default;

TabAudioCaptureSession::~TabAudioCaptureSession() {
  Stop();
}

// static
scoped_refptr<TabAudioCaptureSession> TabAudioCaptureSession::Create() {
  return base::MakeRefCounted<TabAudioCaptureSession>();
}

bool TabAudioCaptureSession::Start(
    content::WebContents* contents,
    scoped_refptr<EmProfileService> service,
    StateCallback on_state) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!contents || !service || state_ != State::kStopped) {
    return false;
  }
  auto caller = service->CaptureCaller();
  if (!caller) {
    return false;
  }
  const GURL url = contents->GetLastCommittedURL();
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
    return false;
  }

  ui_runner_ = base::SequencedTaskRunner::GetCurrentDefault();
  ui_weak_self_ = weak_factory_.GetWeakPtr();
  mojo::PendingRemote<media::mojom::AudioStreamFactory> factory_remote;
  content::GetAudioService().BindStreamFactory(
      factory_remote.InitWithNewPipeAndPassReceiver());
  auto ipc = std::make_unique<TabAudioInputIPC>(
      std::move(factory_remote), contents->GetAudioGroupId());
  const media::AudioParameters params(
      media::AudioParameters::AUDIO_PCM_LOW_LATENCY,
      media::ChannelLayoutConfig::Mono(), kTabAudioSampleRateHz,
      kTabAudioChunkFrames / 4);
  scoped_refptr<media::AudioInputDevice> device =
      base::MakeRefCounted<media::AudioInputDevice>(
          std::move(ipc), media::AudioInputDevice::Purpose::kLoopback,
          media::AudioInputDevice::DeadStreamDetection::kEnabled);
  device->Initialize(params, this);

  service_ = std::move(service);
  on_state_ = std::move(on_state);
  page_url_ = url;
  title_ = base::UTF16ToUTF8(contents->GetTitle());
  state_ = State::kStarting;
  audio_interval_.fetch_add(1, std::memory_order_acq_rel);
  capturing_.store(true, std::memory_order_release);
  device_ = std::move(device);
  device_->Start();
  on_state_.Run(state_);
  StartMeetingSession();
  return true;
}

void TabAudioCaptureSession::Pause() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (state_ != State::kRecording && state_ != State::kStarting) {
    return;
  }
  capturing_.store(false, std::memory_order_release);
  audio_interval_.fetch_add(1, std::memory_order_acq_rel);
  if (device_) {
    device_->Stop();
  }
  audio_thread_pcm_.clear();
  queued_chunks_.clear();
  state_ = State::kPaused;
  if (!session_id_.empty()) {
    PostControl("pause");
  }
  on_state_.Run(state_);
}

void TabAudioCaptureSession::Resume() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (state_ != State::kPaused || !device_) {
    return;
  }
  state_ = State::kRecording;
  audio_interval_.fetch_add(1, std::memory_order_acq_rel);
  capturing_.store(true, std::memory_order_release);
  device_->Start();
  if (!session_id_.empty()) {
    PostControl("resume");
  }
  on_state_.Run(state_);
}

void TabAudioCaptureSession::Stop() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (state_ == State::kStopped) {
    return;
  }
  capturing_.store(false, std::memory_order_release);
  ++generation_;
  audio_interval_.fetch_add(1, std::memory_order_acq_rel);
  if (device_) {
    device_->Stop();
    device_.reset();
  }
  if (!session_id_.empty()) {
    PostControl("stop");
  }
  state_ = State::kStopped;
  upload_in_flight_ = false;
  queued_chunks_.clear();
  audio_thread_pcm_.clear();
  // In-flight loaders stay alive until their callbacks run (and self-erase).
  // If /listen is still in flight, OnMeetingStarted stops the late session.
  if (on_state_) {
    on_state_.Run(state_);
  }
}

void TabAudioCaptureSession::Capture(
    const media::AudioBus* audio_source,
    base::TimeTicks audio_capture_time,
    const media::AudioGlitchInfo& glitch_info,
    double volume) {
  if (!audio_source || !capturing_.load(std::memory_order_acquire)) {
    return;
  }
  const uint64_t interval = audio_interval_.load(std::memory_order_acquire);
  AppendAudioBusPcm16(*audio_source, &audio_thread_pcm_);
  std::vector<uint8_t> chunk = DrainChunk(&audio_thread_pcm_);
  if (chunk.empty() || !ui_runner_) {
    return;
  }
  ui_runner_->PostTask(
      FROM_HERE, base::BindOnce(&TabAudioCaptureSession::OnPcmChunk,
                                ui_weak_self_, interval, std::move(chunk)));
}

void TabAudioCaptureSession::OnCaptureError(
    media::AudioCapturerSource::ErrorCode code,
    const std::string& message) {
  if (!capturing_.load(std::memory_order_acquire) || !ui_runner_) {
    return;
  }
  const uint64_t generation = audio_interval_.load(std::memory_order_acquire);
  ui_runner_->PostTask(FROM_HERE,
                       base::BindOnce(&TabAudioCaptureSession::OnAudioError,
                                      ui_weak_self_, generation));
}

void TabAudioCaptureSession::OnCaptureMuted(bool is_muted) {}

void TabAudioCaptureSession::OnAudioError(uint64_t generation) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (generation == audio_interval_.load(std::memory_order_acquire) &&
      IsActive()) {
    Fail();
  }
}

void TabAudioCaptureSession::OnPcmChunk(uint64_t interval,
                                        std::vector<uint8_t> chunk) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (interval != audio_interval_.load(std::memory_order_acquire) ||
      (state_ != State::kStarting && state_ != State::kRecording)) {
    return;
  }
  if (queued_chunks_.size() >= kTabAudioMaxQueuedChunks) {
    queued_chunks_.erase(queued_chunks_.begin());
  }
  queued_chunks_.push_back(std::move(chunk));
  FlushChunks();
}

void TabAudioCaptureSession::FlushChunks() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (state_ != State::kRecording || upload_in_flight_ || session_id_.empty() ||
      queued_chunks_.empty()) {
    return;
  }
  auto caller = service_ ? service_->CaptureCaller() : std::nullopt;
  auto factory = service_ ? service_->CaptureFactory() : nullptr;
  if (!caller || !factory) {
    Fail();
    return;
  }
  std::vector<uint8_t> chunk = std::move(queued_chunks_.front());
  queued_chunks_.erase(queued_chunks_.begin());
  const std::string path = "/api/magician/v2/meetings/" + session_id_ +
                           "/audio?channel=primary&seq=" +
                           base::NumberToString(seq_++);
  auto request = ScopedRequest(*caller, caller->origin.Resolve(path));
  request->headers.SetHeader("X-Upload-Token", upload_token_);
  auto loader = network::SimpleURLLoader::Create(std::move(request), kTraffic);
  loader->SetAllowHttpErrorResults(true);
  loader->SetTimeoutDuration(base::Seconds(15));
  loader->AttachStringForUpload(
      std::string(reinterpret_cast<const char*>(chunk.data()), chunk.size()),
      "audio/pcm");
  network::SimpleURLLoader* raw = loader.get();
  loaders_.push_back(std::move(loader));
  upload_in_flight_ = true;
  raw->DownloadToString(
      factory.get(),
      base::BindOnce(&TabAudioCaptureSession::OnChunkPushed,
                     weak_factory_.GetWeakPtr(), generation_, raw),
      kMaxChunkResponseBytes);
}

std::optional<std::pair<std::string, std::string>>
TabAudioCaptureSession::ActiveMeeting() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!IsActive() || session_id_.empty() || thread_id_.empty() || !service_) {
    return std::nullopt;
  }
  const auto caller = service_->CaptureCaller();
  if (!caller || caller->origin != meeting_engine_ ||
      caller->principal != meeting_principal_ ||
      caller->workspace != meeting_workspace_) {
    return std::nullopt;
  }
  return std::make_pair(session_id_, thread_id_);
}

void TabAudioCaptureSession::StartMeetingSession() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto caller = service_ ? service_->CaptureCaller() : std::nullopt;
  auto factory = service_ ? service_->CaptureFactory() : nullptr;
  if (!caller || !factory) {
    Fail();
    return;
  }
  base::DictValue body;
  meeting_engine_ = caller->origin;
  meeting_principal_ = caller->principal;
  meeting_workspace_ = caller->workspace;
  body.Set("capture", "client");
  body.Set("url", page_url_.spec());
  body.Set("title", title_);
  body.Set("mic", false);
  auto loader = network::SimpleURLLoader::Create(
      ScopedRequest(*caller, caller->origin.Resolve(kListenPath)), kTraffic);
  loader->SetAllowHttpErrorResults(true);
  loader->SetTimeoutDuration(base::Seconds(10));
  loader->AttachStringForUpload(base::WriteJson(body).value_or("{}"),
                                "application/json");
  network::SimpleURLLoader* raw = loader.get();
  loaders_.push_back(std::move(loader));
  // A strong ref keeps the start-and-cancel handshake alive if Stop or tab
  // close drops the owner's handle before the engine answers /listen.
  scoped_refptr<TabAudioCaptureSession> keep_alive = this;
  raw->DownloadToString(
      factory.get(),
      base::BindOnce(&TabAudioCaptureSession::OnMeetingStarted,
                     std::move(keep_alive), generation_, raw),
      kMaxStartResponseBytes);
}

void TabAudioCaptureSession::OnMeetingStarted(
    uint64_t generation,
    network::SimpleURLLoader* loader,
    std::optional<std::string> body) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const int code = ResponseCode(loader);
  EraseLoader(loader);
  std::optional<base::DictValue> parsed =
      body ? base::JSONReader::ReadDict(*body, base::JSON_PARSE_RFC)
           : std::nullopt;
  const std::string* session_id =
      parsed ? parsed->FindString("session_id") : nullptr;
  const std::string* upload_token =
      parsed ? parsed->FindString("upload_token") : nullptr;
  const bool reused = parsed && parsed->FindBool("reused").value_or(false);
  if (generation != generation_ || state_ == State::kStopped) {
    // Stop won the race with /listen: end the newly created engine session
    // rather than leaking a listener nobody owns.
    if (code == 200 && !reused && session_id && !session_id->empty()) {
      if (auto caller = service_ ? service_->CaptureCaller() : std::nullopt) {
        if (auto factory = service_->CaptureFactory()) {
          SendControlRequest(factory, *caller, *session_id, "stop");
        }
      }
    }
    return;
  }
  if (code != 200 || !session_id || session_id->empty() || !upload_token ||
      upload_token->empty() || reused) {
    // `reused` belongs to another tab/source on the same meeting thread; do
    // not attach this tab's tap to it or stop the other owner's session.
    Fail();
    return;
  }
  session_id_ = *session_id;
  upload_token_ = *upload_token;
  const auto* thread = parsed->FindString("thread_id");
  if (thread && thread->starts_with("meeting-") && thread->size() <= 512 &&
      std::ranges::all_of(*thread,
                          [](char ch) { return ch > ' ' && ch < 127; })) {
    thread_id_ = *thread;
  }
  if (state_ == State::kStarting) {
    state_ = State::kRecording;
  }
  on_state_.Run(state_);
  if (state_ == State::kPaused) {
    PostControl("pause");
  } else {
    FlushChunks();
  }
}

void TabAudioCaptureSession::OnChunkPushed(
    uint64_t generation,
    network::SimpleURLLoader* loader,
    std::optional<std::string> body) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const int code = ResponseCode(loader);
  EraseLoader(loader);
  if (generation != generation_ || !IsActive()) {
    return;
  }
  upload_in_flight_ = false;
  if (code == 401 || code == 403 || code == 410) {
    Fail();
    return;
  }
  FlushChunks();
}

void TabAudioCaptureSession::PostControl(const char* suffix) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto caller = service_ ? service_->CaptureCaller() : std::nullopt;
  auto factory = service_ ? service_->CaptureFactory() : nullptr;
  if (!caller || !factory || session_id_.empty()) {
    return;
  }
  SendControlRequest(factory, *caller, session_id_, suffix);
}

void TabAudioCaptureSession::Fail() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Stop();
}

void TabAudioCaptureSession::EraseLoader(network::SimpleURLLoader* loader) {
  std::erase_if(loaders_, [loader](const auto& item) {
    return item.get() == loader;
  });
}

}  // namespace magican::em
