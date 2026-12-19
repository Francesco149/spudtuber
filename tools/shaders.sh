#!/bin/sh
# Regenerates src/shaders/*.glsl.h. Needed only after editing a shader; the headers are committed.
# SHDC: path to sokol-shdc (https://github.com/floooh/sokol-tools-bin)
set -e
cd "$(dirname "$0")/.."
: "${SHDC:=sokol-shdc}"
for s in avatar post; do
    "$SHDC" -i src/shaders/$s.glsl -o src/shaders/$s.glsl.h -l hlsl4:glsl410:metal_macos -f sokol_impl
done
