#!/usr/bin/env bash
# Stage a Linux headless Magican Browser build for the server image
# (P5-headless S4, plans/work/out/design-C2-p5-headless-shell.md §3).
#
#   stage.sh <out dir, e.g. out/LinuxHeadless> <staging dir>
#
# The staging dir becomes /opt/magican-browser/ in the image (Magician's
# Dockerfile copies it from the `magican_browser` build context), except
# policies/, which it installs at /etc/magican-browser/policies. The browser
# binary is renamed magican-browser; the SUID sandbox helper is named
# chrome-sandbox, where the browser looks for it (next to its executable).
# Ownership (root) and the helper's 4755 are set by the Dockerfile, not here:
# this script runs as the build user.
set -euo pipefail

if [[ $# -ne 2 ]]; then
  echo "usage: $0 <out dir> <staging dir>" >&2
  exit 2
fi
out=$1
stage=$2

if [[ ! -x "$out/chrome" ]]; then
  echo "error: $out/chrome is missing; build chrome and chrome_sandbox first" >&2
  exit 1
fi
if [[ -e "$stage" && -n "$(ls -A "$stage")" ]]; then
  echo "error: $stage is not empty" >&2
  exit 1
fi
mkdir -p "$stage/locales"

# Required at runtime: a missing one fails the staging.
required=(
  chrome_crashpad_handler
  chrome_100_percent.pak
  chrome_200_percent.pak
  resources.pak
  icudtl.dat
  v8_context_snapshot.bin
  libEGL.so
  libGLESv2.so
  libvk_swiftshader.so
  vk_swiftshader_icd.json
)
# Present in some configurations only.
optional=(
  snapshot_blob.bin
  libvulkan.so.1
)

install -m 0755 "$out/chrome" "$stage/magican-browser"
install -m 0755 "$out/chrome_sandbox" "$stage/chrome-sandbox"
for file in "${required[@]}"; do
  if [[ ! -e "$out/$file" ]]; then
    echo "error: $out/$file is missing" >&2
    exit 1
  fi
  cp -p "$out/$file" "$stage/$file"
done
for file in "${optional[@]}"; do
  if [[ -e "$out/$file" ]]; then
    cp -p "$out/$file" "$stage/$file"
  fi
done
cp -p "$out"/locales/*.pak "$stage/locales/"

# The managed policy travels with the browser; the Dockerfile installs it at
# /etc/magican-browser/policies (the Linux policy path, S3).
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$stage/policies/managed"
cp -p "$here/policies/managed/magican.json" "$stage/policies/managed/"

# Nothing in the staged tree may be writable by group or others: the browser's
# own files sit beside the binary Magician's peer check pins (§2.4).
chmod -R go-w "$stage"

echo "staged $(du -sh "$stage" | cut -f1) into $stage"
