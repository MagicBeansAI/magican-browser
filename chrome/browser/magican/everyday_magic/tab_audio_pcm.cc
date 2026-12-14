// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/tab_audio_pcm.h"

#include <algorithm>
#include <cmath>

#include "media/base/audio_bus.h"

namespace magican::em {

void AppendAudioBusPcm16(const media::AudioBus& bus,
                         std::vector<uint8_t>* pending) {
  const int channels = bus.channels();
  const int frames = bus.frames();
  if (channels <= 0 || frames <= 0) {
    return;
  }
  pending->reserve(pending->size() + static_cast<size_t>(frames) * 2);
  for (int frame = 0; frame < frames; ++frame) {
    float mixed = 0.0f;
    for (int channel = 0; channel < channels; ++channel) {
      mixed += bus.channel(channel)[frame];
    }
    mixed = std::clamp(mixed / static_cast<float>(channels), -1.0f, 1.0f);
    const int16_t sample = static_cast<int16_t>(
        std::lrintf(mixed * (mixed < 0.0f ? 32768.0f : 32767.0f)));
    const uint16_t bits = static_cast<uint16_t>(sample);
    pending->push_back(static_cast<uint8_t>(bits & 0xff));
    pending->push_back(static_cast<uint8_t>((bits >> 8) & 0xff));
  }
}

std::vector<uint8_t> DrainChunk(std::vector<uint8_t>* pending) {
  constexpr size_t kChunkBytes = kTabAudioChunkFrames * 2;
  if (pending->size() < kChunkBytes) {
    return {};
  }
  std::vector<uint8_t> chunk(pending->begin(), pending->begin() + kChunkBytes);
  pending->erase(pending->begin(), pending->begin() + kChunkBytes);
  return chunk;
}

}  // namespace magican::em
