// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/common/magican_features.h"

#include "build/build_config.h"

namespace chrome::features {

// The name of each is the identifier without the leading k (MagicanPhase3,
// MagicanNativeAutomation, MagicanRetireDesktop), as --enable-features and
// --disable-features expect.
BASE_FEATURE(kMagicanPhase3, base::FEATURE_ENABLED_BY_DEFAULT);

BASE_FEATURE(kMagicanEverydayMagic, base::FEATURE_DISABLED_BY_DEFAULT);
BASE_FEATURE(kMagicanEverydayMagicFrames, base::FEATURE_DISABLED_BY_DEFAULT);

BASE_FEATURE(kMagicanNativeAutomation, base::FEATURE_ENABLED_BY_DEFAULT);

// Off until the cutover (P2-12 and the signed checkpoint).
BASE_FEATURE(kMagicanRetireDesktop, base::FEATURE_DISABLED_BY_DEFAULT);

BASE_FEATURE(kMagicanSelfUpdate, base::FEATURE_ENABLED_BY_DEFAULT);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
BASE_FEATURE(kMagicanLeftLoom, base::FEATURE_ENABLED_BY_DEFAULT);
#else
BASE_FEATURE(kMagicanLeftLoom, base::FEATURE_DISABLED_BY_DEFAULT);
#endif
BASE_FEATURE(kMagicanComposerBar,
             BUILDFLAG(IS_LINUX) ? base::FEATURE_ENABLED_BY_DEFAULT
                                 : base::FEATURE_DISABLED_BY_DEFAULT);
BASE_FEATURE(kMagicanNotifiers, base::FEATURE_DISABLED_BY_DEFAULT);
// Activate after the dedicated packaged Runs tree is available.
BASE_FEATURE(kMagicanNotchRunsPanel, base::FEATURE_DISABLED_BY_DEFAULT);
BASE_FEATURE(kMagicanComposerPanel, base::FEATURE_ENABLED_BY_DEFAULT);

bool IsMagicanComposerPanelEnabled() {
  return BUILDFLAG(IS_MAC) &&
         base::FeatureList::IsEnabled(kMagicanComposerPanel);
}
BASE_FEATURE(kMagicanThemePicker, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kMagicanWorkspaces, base::FEATURE_DISABLED_BY_DEFAULT);
// The avatar requires packaged /workspace-menu. Legacy route aliases also
// wait for the replacement Settings destinations.
BASE_FEATURE(kMagicanWorkspaceMenu, base::FEATURE_DISABLED_BY_DEFAULT);
BASE_FEATURE(kMagicanWorkspaceSettingsRoutes,
             base::FEATURE_DISABLED_BY_DEFAULT);

}  // namespace chrome::features
