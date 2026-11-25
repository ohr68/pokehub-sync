#!/bin/sh
# Builds the app inside devkitPro's own image, so nothing is installed on this machine.
# Output: pokehub-sync.3dsx (for the Homebrew Launcher, or to open in Azahar).
set -e
cd "$(dirname "$0")"
docker run --rm -v "$PWD":/project -w /project devkitpro/devkitarm make "$@"
