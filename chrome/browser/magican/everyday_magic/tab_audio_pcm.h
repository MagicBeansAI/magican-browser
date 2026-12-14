// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_TAB_AUDIO_PCM_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_TAB_AUDIO_PCM_H_

#include <cstdint>
#include <vector>

namespace media {
class AudioBus;
}

namespace magican::em {

// Matches POST /meetings/{id}/audio: 16 kHz mono PCM16 LE.
inline constexpr int kTabAudioSampleRateHz = 16000;
// 200 ms per pushed chunk: 3200 frames = 6400 bytes.
inline constexpr int kTabAudioChunkFrames = 3200;
// Never buffer more than this many unsent chunks while the session starts or
// the network stalls; the oldest partial backlog is dropped instead.
inline constexpr size_t kTabAudioMaxQueuedChunks = 8;

// Converts one mono (or downmixed multi-channel) float AudioBus to 16-bit LE
// PCM and appends it to `pending`. Call DrainChunk() to cut fixed-size chunks.
void AppendAudioBusPcm16(const media::AudioBus& bus,
                         std::vector<uint8_t>* pending);

// Removes and returns one 6400-byte chunk when `pending` holds at least one,
// or an empty vector otherwise.
std::vector<uint8_t> DrainChunk(std::vector<uint8_t>* pending);

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_TAB_AUDIO_PCM_H_
