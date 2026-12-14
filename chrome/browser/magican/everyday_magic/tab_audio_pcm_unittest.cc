// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/tab_audio_pcm.h"

#include <memory>
#include <vector>

#include "media/base/audio_bus.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::em {

TEST(TabAudioPcmTest, ConvertsMonoFloatToLittleEndianPcm16AndClamps) {
  auto bus = media::AudioBus::Create(/*channels=*/1, /*frames=*/4);
  bus->channel(0)[0] = 0.0f;
  bus->channel(0)[1] = 1.0f;
  bus->channel(0)[2] = -1.0f;
  bus->channel(0)[3] = 2.5f;

  std::vector<uint8_t> pcm;
  AppendAudioBusPcm16(*bus, &pcm);
  ASSERT_EQ(8u, pcm.size());
  EXPECT_EQ(0, pcm[0]);
  EXPECT_EQ(0, pcm[1]);
  EXPECT_EQ(0xff, pcm[2]);
  EXPECT_EQ(0x7f, pcm[3]);
  EXPECT_EQ(0x00, pcm[4]);
  EXPECT_EQ(0x80, pcm[5]);
  EXPECT_EQ(0xff, pcm[6]);
  EXPECT_EQ(0x7f, pcm[7]);
}

TEST(TabAudioPcmTest, DownmixesStereoToMono) {
  auto bus = media::AudioBus::Create(/*channels=*/2, /*frames=*/2);
  bus->channel(0)[0] = 1.0f;
  bus->channel(1)[0] = -1.0f;
  bus->channel(0)[1] = 0.5f;
  bus->channel(1)[1] = 0.5f;

  std::vector<uint8_t> pcm;
  AppendAudioBusPcm16(*bus, &pcm);
  ASSERT_EQ(4u, pcm.size());
  EXPECT_EQ(0, pcm[0]);
  EXPECT_EQ(0, pcm[1]);
  EXPECT_EQ(0xff, pcm[2]);
  EXPECT_EQ(0x3f, pcm[3]);
}

TEST(TabAudioPcmTest, DrainsOnlyWholeChunks) {
  auto bus = media::AudioBus::Create(/*channels=*/1, kTabAudioChunkFrames * 2);
  bus->Zero();
  std::vector<uint8_t> pcm;
  AppendAudioBusPcm16(*bus, &pcm);
  ASSERT_EQ(kTabAudioChunkFrames * 4u, pcm.size());

  std::vector<uint8_t> first = DrainChunk(&pcm);
  ASSERT_EQ(kTabAudioChunkFrames * 2u, first.size());
  EXPECT_EQ(kTabAudioChunkFrames * 2u, pcm.size());

  std::vector<uint8_t> second = DrainChunk(&pcm);
  EXPECT_EQ(first, second);
  EXPECT_TRUE(pcm.empty());
  EXPECT_TRUE(DrainChunk(&pcm).empty());
}

}  // namespace magican::em
