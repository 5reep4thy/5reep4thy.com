#!/bin/sh
# Sends this project to the laptop over SSH, builds it there and installs it.
# Re-run it to update. Usage: ./deploy/push.sh user@laptop
set -e
[ $# = 1 ] || { echo "Usage: $0 user@laptop" >&2; exit 1; }
cd "$(dirname "$0")/.."

# The game is compiled here, as the laptop has no Emscripten.
./game/build.sh

# Only the sources go across: never the local accounts in data/.
COPYFILE_DISABLE=1 tar --no-xattrs -czf - CMakeLists.txt src web deploy game/shared |
  ssh "$1" 'mkdir -p 5reep4thy-com-src && cd 5reep4thy-com-src && rm -rf src web deploy game && tar xzf -'

# -t gives sudo a terminal to ask for your password on.
ssh -t "$1" 'cd 5reep4thy-com-src && cmake -S . -B build && cmake --build build --parallel 2 && sudo ./deploy/install.sh'
