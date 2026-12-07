# Copyright 2026 The Chromium Authors
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.

"""Provide Chromium resource inputs for the packaged Magican WebUI."""

import argparse
import hashlib
from pathlib import Path
import shutil


# Byte-for-byte handoff from Magician's magician-bin/src/everyday_magic.
MADE_FRAME_TEMPLATE_SHA256 = (
    "d818a74955e013949544860e7191259dc742f6bc25d77c1278238b5b5fe43384")
VIDEO_FRAME_TEMPLATE_SHA256 = (
    "6f34b7261be2fff35ccdc6ab0bcc1a80bcaf4ac5253ed52f54b06106f844999b")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--assets", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    templates = Path(__file__).parent / "everyday_magic_frames"
    for filename, expected_hash in (
        ("made_frame.html", MADE_FRAME_TEMPLATE_SHA256),
        ("video_frame.html", VIDEO_FRAME_TEMPLATE_SHA256),
    ):
        data = (templates / filename).read_bytes()
        if hashlib.sha256(data).hexdigest() != expected_hash:
            parser.error(f"{filename} differs from the pinned Magician template")
        (args.output / filename).write_bytes(data)
    if args.assets is None:
        (args.output / "assets.bin").write_bytes(b"")
        (args.output / "index.json").write_text('{"assets":{},"scripts":[]}', encoding="utf-8")
        return
    for filename in ("assets.bin", "index.json"):
        shutil.copyfile(args.assets / filename, args.output / filename)


if __name__ == "__main__":
    main()
