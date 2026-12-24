#!/usr/bin/env bash
# Build and install webrtc-audio-processing 1.3 (echo cancelling for two-way
# talk): Ubuntu 24.04 only packages the 0.3 series, which has another API.
# Run by the CI and AppImage jobs; needs meson, ninja and sudo (or root).
# The abseil copy it pulls in (pinned by hash in its meson wrap) is linked in
# statically, so the AppImage only gains this one library.
set -euo pipefail
VER=1.3
SHA=2365e93e778d7b61b5d6e02d21c47d97222e9c7deff9e1d0838ad6ec2e86f1b9
DIR="$(mktemp -d)"
trap 'rm -rf "$DIR"' EXIT
cd "$DIR"
curl -fsSL --retry 3 -o src.tar.xz \
    "https://freedesktop.org/software/pulseaudio/webrtc-audio-processing/webrtc-audio-processing-$VER.tar.xz"
echo "$SHA  src.tar.xz" | sha256sum -c -
tar xf src.tar.xz
cd "webrtc-audio-processing-$VER"
meson setup build --prefix=/usr --buildtype=release \
    --force-fallback-for=absl_base -Dabseil-cpp:default_library=static
ninja -C build
if [ "$(id -u)" -eq 0 ]; then ninja -C build install; else sudo ninja -C build install; fi
pkg-config --modversion webrtc-audio-processing-1
