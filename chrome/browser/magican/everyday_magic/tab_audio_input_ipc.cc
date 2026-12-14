// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/tab_audio_input_ipc.h"

#include <utility>

#include "base/check.h"
#include "media/mojo/common/input_error_code_converter.h"
#include "media/mojo/mojom/audio_data_pipe.mojom.h"
#include "mojo/public/cpp/system/platform_handle.h"

namespace magican::em {

TabAudioInputIPC::TabAudioInputIPC(
    mojo::PendingRemote<media::mojom::AudioStreamFactory> factory,
    const base::UnguessableToken& group_id)
    : stream_factory_(std::move(factory)), group_id_(group_id) {
  DETACH_FROM_SEQUENCE(sequence_checker_);
}

TabAudioInputIPC::~TabAudioInputIPC() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  CloseStream();
}

void TabAudioInputIPC::CreateStream(media::AudioInputIPCDelegate* delegate,
                                    const media::AudioParameters& params,
                                    bool automatic_gain_control,
                                    uint32_t total_segments) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  DCHECK(delegate);
  DCHECK(!delegate_);
  DCHECK(stream_factory_.is_bound());
  delegate_ = delegate;
  if (automatic_gain_control) {
    delegate_->OnError(media::AudioCapturerSource::ErrorCode::kUnknown);
    return;
  }
  stream_factory_->CreateLoopbackStream(
      stream_.BindNewPipeAndPassReceiver(),
      client_receiver_.BindNewPipeAndPassRemote(),
      observer_receiver_.BindNewPipeAndPassRemote(), params, total_segments,
      group_id_,
      base::BindOnce(
          [](base::WeakPtr<TabAudioInputIPC> self,
             media::mojom::ReadWriteAudioDataPipePtr data_pipe) {
            if (!self || !self->delegate_ || !data_pipe ||
                !data_pipe->socket.is_valid_platform_file() ||
                !data_pipe->shared_memory.IsValid()) {
              if (self && self->delegate_) {
                self->delegate_->OnError(
                    media::AudioCapturerSource::ErrorCode::kUnknown);
              }
              return;
            }
            self->delegate_->OnStreamCreated(
                std::move(data_pipe->shared_memory),
                data_pipe->socket.TakePlatformFile(),
                /*initially_muted=*/false);
          },
          weak_factory_.GetWeakPtr()));
}

void TabAudioInputIPC::RecordStream() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (stream_.is_bound()) {
    stream_->Record();
  }
}

void TabAudioInputIPC::SetVolume(double volume) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (stream_.is_bound()) {
    stream_->SetVolume(volume);
  }
}

void TabAudioInputIPC::SetOutputDeviceForAec(
    const std::string& output_device_id) {
  // Loopback streams cannot use echo cancellation.
}

void TabAudioInputIPC::CloseStream() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // The factory connection survives Pause. An outstanding create reply must
  // not deliver its pipe to the delegate installed by the next Resume.
  weak_factory_.InvalidateWeakPtrs();
  delegate_ = nullptr;
  client_receiver_.reset();
  observer_receiver_.reset();
  stream_.reset();
}

void TabAudioInputIPC::OnError(media::mojom::InputStreamErrorCode code) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (delegate_) {
    delegate_->OnError(media::ConvertToCaptureCallbackCode(code));
  }
}

void TabAudioInputIPC::OnMutedStateChanged(bool is_muted) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (delegate_) {
    delegate_->OnMuted(is_muted);
  }
}

void TabAudioInputIPC::DidStartRecording() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
}

}  // namespace magican::em
