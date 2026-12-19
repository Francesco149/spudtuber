#!/bin/sh
# CMake calls the resource compiler as windres or rc; zig has an rc-compatible one that writes .res
in= out=
while [ $# -gt 0 ]; do case "$1" in -o|/fo|-fo) out=$2; shift;; *.rc) in=$1;; esac; shift; done
exec zig rc /:auto-includes gnu /fo "$out" "$in"
