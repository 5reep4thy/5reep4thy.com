#!/bin/sh
# Build and start the server. See README.md for the settings it reads.
set -e
cd "$(dirname "$0")"
# The site works without the game, so carry on if it cannot be built.
./game/build.sh || echo "Starting without the Moon game." >&2
cmake -S . -B build >/dev/null
cmake --build build --parallel 4
exec ./build/5reep4thy-com-backend
