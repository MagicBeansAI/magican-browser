// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_TAB_AUDIO_INPUT_IPC_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_TAB_AUDIO_INPUT_IPC_H_

#include <string>

#include "base/gtest_prod_util.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/unguessable_token.h"
#include "media/audio/audio_input_ipc.h"
#include "media/mojo/mojom/audio_input_stream.mojom.h"
#include "media/mojo/mojom/audio_stream_factory.mojom.h"
#include "mojo/public/cpp/bindings/pending_remote.h"
#include "mojo/public/cpp/bindings/receiver.h"
#include "mojo/public/cpp/bindings/remote.h"

namespace magican::em {

// Browser-side AudioInputIPC that loops back one WebContents' audio group via
// the Audio Service. Never mutes the tab and never uses desktop or
// ScreenCaptureKit capture. UI thread only; owned by media::AudioInputDevice.
class TabAudioInputIPC final
    : public media::AudioInputIPC,
      public media::mojom::AudioInputStreamClient,
      public media::mojom::AudioInputStreamObserver {
 public:
  TabAudioInputIPC(
      mojo::PendingRemote<media::mojom::AudioStreamFactory> factory,
      const base::UnguessableToken& group_id);
  ~TabAudioInputIPC() override;

  TabAudioInputIPC(const TabAudioInputIPC&) = delete;
  TabAudioInputIPC& operator=(const TabAudioInputIPC&) = delete;

  // media::AudioInputIPC:
  void CreateStream(media::AudioInputIPCDelegate* delegate,
                    const media::AudioParameters& params,
                    bool automatic_gain_control,
                    uint32_t total_segments) override;
  void RecordStream() override;
  void SetVolume(double volume) override;
  void SetOutputDeviceForAec(const std::string& output_device_id) override;
  void CloseStream() override;

 private:
  FRIEND_TEST_ALL_PREFIXES(TabAudioInputIPCTest,
                           CloseRetiresThePreviousFactoryReply);

  // media::mojom::AudioInputStreamClient:
  void OnError(media::mojom::InputStreamErrorCode code) override;
  void OnMutedStateChanged(bool is_muted) override;

  // media::mojom::AudioInputStreamObserver:
  void DidStartRecording() override;

  SEQUENCE_CHECKER(sequence_checker_);
  mojo::Remote<media::mojom::AudioStreamFactory> stream_factory_;
  const base::UnguessableToken group_id_;
  mojo::Remote<media::mojom::AudioInputStream> stream_;
  mojo::Receiver<media::mojom::AudioInputStreamClient> client_receiver_{this};
  mojo::Receiver<media::mojom::AudioInputStreamObserver> observer_receiver_{
      this};
  raw_ptr<media::AudioInputIPCDelegate> delegate_ = nullptr;
  base::WeakPtrFactory<TabAudioInputIPC> weak_factory_{this};
};

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_TAB_AUDIO_INPUT_IPC_H_
