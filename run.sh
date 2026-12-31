#!/bin/sh
# Build and start the server. See README.md for the settings it reads.
set -e
cd "$(dirname "$0")"
# The site works without the game, so carry on if it cannot be built.
./game/build.sh || echo "Starting without the Moon game." >&2
cmake -S . -B build >/dev/null
cmake --build build --parallel 4
# The root admin is the same here as on the laptop, unless set otherwise.
: "${SITE_ROOT_ADMIN:=$(sed -n 's/^SITE_ROOT_ADMIN=//p' deploy/site.env 2>/dev/null)}"
export SITE_ROOT_ADMIN
exec ./build/5reep4thy-com-backend
