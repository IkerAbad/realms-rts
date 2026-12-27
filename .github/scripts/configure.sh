#!/usr/bin/env bash
# Configures with CMake (vcpkg installs the dependencies during configuration) and, if what
# fails is a vcpkg download, retries up to 3 times with a growing wait.
# vcpkg downloads some patches from github.com (commit/<sha>.patch) that sometimes answer
# 503 several times in a row; what is already built stays in the binary cache
# (VCPKG_DEFAULT_BINARY_CACHE), so each attempt carries on from there. Other
# configuration errors fail at the first attempt.
#
# Usage: configure.sh <preset> [more cmake arguments...]
set -euo pipefail
preset="$1"
shift
wait_s="${CONFIGURE_WAIT_S:-60}"
log="$(mktemp)"
for attempt in 1 2 3; do
    if cmake --preset "$preset" "$@" 2>&1 | tee "$log"; then
        exit 0
    fi
    if ! grep -q "Download failed" "$log"; then
        exit 1
    fi
    echo "::warning::vcpkg could not download something (attempt $attempt of 3, preset $preset)"
    # Without the folder of the failed configuration: CMake does not carry over what it left half done.
    rm -rf "build/$preset"
    if [ "$attempt" -lt 3 ]; then
        sleep $((wait_s * attempt))
    fi
done
exit 1
