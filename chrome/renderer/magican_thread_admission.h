// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_THREAD_ADMISSION_H_
#define CHROME_RENDERER_MAGICAN_THREAD_ADMISSION_H_

#include "build/build_config.h"
#include "chrome/common/magican_ui_origin.h"
#include "url/gurl.h"

namespace magican {

// The native Thread panel document host is retired (AU1.shell.R5): no
// renderer document may install the legacy Thread binding. The Composer
// floor owns chat and page capture.
inline bool IsAdmittedThreadDocument(const GURL&) {
  return false;
}

// These match the RenderFrameCreated guards. A platform that constructs a
// binding the flag leaves out fails the static_assert beside that constructor.
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
inline constexpr bool kInstallThreadBindings = true;
#else
inline constexpr bool kInstallThreadBindings = false;
#endif

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
// The Linux renderer exposes only Drop through this binding.
inline constexpr bool kInstallSettingsBindings = true;
#else
inline constexpr bool kInstallSettingsBindings = false;
#endif

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
inline constexpr bool kInstallThemeBindings = true;
#else
inline constexpr bool kInstallThemeBindings = false;
#endif

}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_THREAD_ADMISSION_H_
