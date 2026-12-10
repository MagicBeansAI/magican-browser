// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import {html} from '//resources/lit/v3_0/lit.rollup.js';

// clang-format off
export function getHtml() {
  return html`<!--_html_template_start_-->
<if expr="_google_chrome">
  <img src="chrome://resources/cr_components/searchbox/icons/google_g_gradient.svg"
      class="top-toolbar-logo"
      alt=""
      aria-hidden="true">
</if>
<if expr="not _google_chrome">
  <img class="top-toolbar-logo"
      srcset="chrome://theme/current-channel-logo@1x 1x,
              chrome://theme/current-channel-logo@2x 2x"
      alt=""
      aria-hidden="true">
</if>
<!--_html_template_end_-->`;
}
// clang-format on
