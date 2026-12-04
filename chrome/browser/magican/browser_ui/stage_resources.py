# Copyright 2026 The Chromium Authors
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.

"""Provide Chromium resource inputs for the packaged Magican WebUI."""

import argparse
from pathlib import Path
import shutil


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--assets", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    if args.assets is None:
        (args.output / "assets.bin").write_bytes(b"")
        (args.output / "index.json").write_text('{"assets":{},"scripts":[]}', encoding="utf-8")
        return
    for filename in ("assets.bin", "index.json"):
        shutil.copyfile(args.assets / filename, args.output / filename)


if __name__ == "__main__":
    main()
