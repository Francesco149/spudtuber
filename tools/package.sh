#!/bin/sh
# Builds the Windows program and packs the portable zip: dist/spudtuber-VERSION-windows-x64.zip
set -e
cd "$(dirname "$0")/.."
version=$(sed -n 's/^project(spudtuber VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
[ -f build/win/build.ninja ] || cmake -G Ninja -B build/win -DCMAKE_TOOLCHAIN_FILE=cmake/zig-windows.cmake
ninja -C build/win spudtuber
name=spudtuber-$version-windows-x64
dir=dist/$name
mkdir -p "$dir/licenses"
cp build/win/spudtuber.exe "$dir/"
cp LICENSE "$dir/licenses/spudtuber.txt"
cp THIRD_PARTY.md "$dir/licenses/"
cp third_party/sokol/LICENSE "$dir/licenses/sokol.txt"
cp third_party/imgui/LICENSE.txt "$dir/licenses/imgui.txt"
cp third_party/stb/LICENSE "$dir/licenses/stb.txt"
cp assets/VarelaRound-OFL.txt "$dir/licenses/VarelaRound.txt"
cp src/track/NOTICE.md "$dir/licenses/mediapipe-notice.md"
cp src/track/LICENSE* "$dir/licenses/mediapipe-apache-2.0.txt"
cat > "$dir/README.txt" <<'TXT'
Spudtuber: run spudtuber.exe. Drop an avatar (.vrm, .glb or .warudo) on the window to use your own.

Settings, avatars and the log stay in this folder, so you can move or copy it as a whole.
Tab hides the panel, C sets your neutral position, F resets the view, F12 saves a picture.

If Windows says it protected your PC: the program is not signed. Choose "More info", then "Run anyway".
TXT
(cd dist && rm -f "$name.zip" && zip -qr9 "$name.zip" "$name")
ls -l "dist/$name.zip"
