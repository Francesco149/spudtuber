#!/bin/sh
# Builds the importer's test tools into build/unity. CC and FLAGS may be set from outside.
set -e
cd "$(dirname "$0")/../.."
mkdir -p build/unity
CC=${CC:-clang}
FLAGS=${FLAGS:--O2}
W="-std=c11 -Wall -Wextra"
SRC="src/base.c src/avatar.c src/unity/*.c tests/unity/gltf_stub.c"
case "${1:-tool}" in
tool) $CC $W $FLAGS -o build/unity/warudo_tool tests/unity/warudo_tool.c $SRC -lm ;;
lib) $CC $W $FLAGS -shared -fPIC -o build/unity/libwarudo tests/unity/compare_api.c $SRC -lm ;;
fuzz) $CC $W -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined -o build/unity/fuzz tests/unity/fuzz.c $SRC -lm ;;
windows) ${ZIG:-zig} cc -target x86_64-windows-gnu $W -O2 -o build/unity/warudo_tool.exe tests/unity/warudo_tool.c $SRC ;;
esac
