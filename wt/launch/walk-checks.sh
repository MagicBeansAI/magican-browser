#!/usr/bin/env bash
# Copyright 2026 The Chromium Authors
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.

set -euo pipefail

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
exec node "$script_dir/walk-checks.mjs" "$@"
