// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_NATIVE_CONTROL_AGENT_H_
#define CHROME_RENDERER_MAGICAN_NATIVE_CONTROL_AGENT_H_

namespace content {
class RenderFrame;
}

namespace magican {
void InstallNativeControlAgent(content::RenderFrame* frame);
}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_NATIVE_CONTROL_AGENT_H_
