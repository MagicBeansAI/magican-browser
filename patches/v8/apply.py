#!/usr/bin/env python3
# Copyright 2026 The Chromium Authors
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.

"""Apply the fork's inspector patch to the synced V8 checkout."""

from pathlib import Path
import subprocess
import sys


def main():
    patch = Path(__file__).resolve().with_name("magican-protected-worlds.patch")
    v8 = patch.parents[2] / "v8"
    top_level = subprocess.run(
        ["git", "rev-parse", "--show-toplevel"],
        cwd=v8,
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip()
    if Path(top_level).resolve() != v8:
        sys.exit(f"Expected a separate V8 checkout at {v8}")

    apply = ["git", "apply"]
    if subprocess.run(
        [*apply, "--reverse", "--check", "--", str(patch)],
        cwd=v8,
        capture_output=True,
    ).returncode == 0:
        return

    subprocess.run([*apply, "--check", "--", str(patch)], cwd=v8, check=True)
    subprocess.run([*apply, "--", str(patch)], cwd=v8, check=True)


if __name__ == "__main__":
    main()
