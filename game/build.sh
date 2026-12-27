#!/bin/sh
# Compiles the Moon game to WebAssembly, into web/games/moon/. Needs Emscripten
# (brew install emscripten). Does nothing if the result is newer than the sources.
set -e
cd "$(dirname "$0")"
out=../web/games/moon/build
if [ -e $out/moon.wasm ] && [ -e $out/moon-1.wasm ] &&
   [ -z "$(find src shared build.sh -newer $out/moon.wasm -print -quit)" ] &&
   [ -z "$(find src shared build.sh -newer $out/moon-1.wasm -print -quit)" ]; then exit 0; fi
command -v em++ >/dev/null || { echo "Emscripten is needed to build the game: brew install emscripten" >&2; exit 1; }
work=../build/game
mkdir -p $out $work/many $work/one

flags="-std=c++20 -O3 -msimd128 -flto -fno-exceptions -fno-rtti -Wall -Wextra -Ishared"
link="-lwebsocket.js -sMODULARIZE -sEXPORT_ES6 -sENVIRONMENT=web,worker -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2
  -sINITIAL_MEMORY=201326592 -sSTACK_SIZE=1048576 -sDYNAMIC_EXECUTION=0 -sMALLOC=emmalloc -sFILESYSTEM=0 -sABORTING_MALLOC=1
  -sEXPORTED_RUNTIME_METHODS=stringToNewUTF8,UTF8ToString,HEAPF32,HEAPU8 -sDEFAULT_LIBRARY_FUNCS_TO_INCLUDE=\$stringToNewUTF8 -sEXPORTED_FUNCTIONS=_main,_free"

# Twice: for all the processor's cores, and for browsers and addresses where a page gets only one.
compile() {  # folder, extra flags
  for file in src/*.cpp; do
    echo "em++ $flags $2 -c $file -o $work/$1/$(basename "$file" .cpp).o"
  done
}
{ compile many -pthread; compile one ""; } | xargs -P "$(getconf _NPROCESSORS_ONLN)" -I{} sh -c "{}"
em++ $flags -pthread $work/many/*.o $link -sPTHREAD_POOL_SIZE='Math.min(8,Math.max(2,navigator.hardwareConcurrency-1))' -o $work/many/moon.js &
many=$!
em++ $flags $work/one/*.o $link -o $work/one/moon-1.js
wait $many
# Only now, so that a failed build leaves the last good one alone.
cp $work/many/moon.js $work/many/moon.wasm $work/one/moon-1.js $work/one/moon-1.wasm $out/
ls -l $out
