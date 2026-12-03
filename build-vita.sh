#!/usr/bin/env bash
# [Vita] Build lzdoom.vpk for the PS Vita.
#
# Needs VitaSDK (https://vitasdk.org) with: vitaGL sdl2_vitagl zlib
# libjpeg-turbo libpng openal-soft mpg123 libsndfile libogg libvorbis flac
# vitaShaRK libmathneon. Also needs a host C/C++ compiler, cmake and ninja.
#
# Usage: ./build-vita.sh [Release|Debug]
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
type="${1:-Release}"
: "${VITASDK:=$HOME/vita-dev/vitasdk}"
export VITASDK PATH="$VITASDK/bin:$PATH"

# 1. Host tools (lemon, re2c, zipdir) that generate sources and pk3s.
cmake -S "$here" -B "$here/build-host" -G Ninja -DCMAKE_BUILD_TYPE=Release \
	-DCMAKE_POLICY_VERSION_MINIMUM=3.5 -Wno-dev
ninja -C "$here/build-host" lemon re2c zipdir

# 2. The Vita build, using the host tools.
cmake -S "$here" -B "$here/build-vita" -G Ninja \
	-DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
	-DCMAKE_BUILD_TYPE="$type" -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -Wno-dev \
	-DIMPORT_EXECUTABLES="$here/build-host/ImportExecutables.cmake"
ninja -C "$here/build-vita" lzdoom.vpk-vpk

echo
echo "Built: $here/build-vita/src/lzdoom.vpk"
