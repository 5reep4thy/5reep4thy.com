#!/bin/sh
# Build and start the server. See README.md for the settings it reads.
set -e
cd "$(dirname "$0")"
cmake -S . -B build >/dev/null
cmake --build build --parallel 4
exec ./build/5reep4thy-com-backend
