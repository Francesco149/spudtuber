#!/bin/sh
# Builds and runs the tests that need nothing but this repo, with sanitizers. FUZZ=seconds for a longer fuzz.
set -e
cd "$(dirname "$0")/.."
mkdir -p build/tests
CORE="src/avatar.c src/base.c src/cloth.c src/config.c src/import_gltf.c src/json.c src/pendulum.c src/pose.c src/rig.c src/unity/*.c"
SAN="-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined"
clang -std=c11 -w $SAN -Isrc -Ithird_party tests/core_test.c $CORE -o build/tests/core -lm
build/tests/core assets/spud.glb "${FUZZ:-20}" 2> build/tests/core.log || { tail -40 build/tests/core.log; exit 1; }
