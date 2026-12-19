# How it works

C11 and a little C++17, no engine. One process, three threads: main (window, rig, cloth, drawing), tracking (camera,
neural network), and the microphone's.

```
camera -> tracker.c -> TrackFrame --\
mic    -> lipsync.c -> vowels -------> rig.c -> Pose -> cloth.c -> render.c -> window, Spout
avatar file -> avatar.c: import_gltf.c | unity/ -> Avatar (avatar.h) --^
config.json <-> config.c <- warudo_scene.c
```

| File | What |
|---|---|
| `base.h` | conventions (Unity's: left-handed, +Z forward, degrees in Z-X-Y order), math, files, log |
| `avatar.h` | the one avatar format every importer fills and everything else reads |
| `rig.c` | tracking to pose. Works on a normalised skeleton, so bone orientation in the file does not matter. Neutral pose, gains, body follow-through, foot IK, look-at, pendulums, idle motion, shape matching by name |
| `pendulum.c` | n-link pendulum in joint angles, implicit springs |
| `cloth.c` | position-based dynamics: bone chains, springs, mesh cloth on a thinned copy of the mesh, VRM springs. Strengths are per step at 90 Hz and converted to the real step |
| `render.c`, `shaders/` | sokol_gfx; skinning from a bone texture, toon shading, outlines, bloom, FXAA, composite. Scene in linear light, premultiplied alpha |
| `track/` | MediaPipe's face landmarker on an own runtime (NEON, SSE2, AVX, AVX2). `NOTICE.md` there |
| `unity/` | UMOD zip, UnityFS bundles, serialized files with type trees, meshes, textures, materials, cloth components. Reads only |
| `lipsync.c` | band energies, a small network for a i u e o / none, adaptive gate. Trained by `tools/lips/train.py` |
| `capture.c`, `win_camera.cpp` | DirectShow, because it sees webcams, OBS Virtual Camera and odd drivers alike; `file:x.y4m` plays a video instead |
| `win_audio.cpp`, `win_share.cpp` | WASAPI microphone, Spout sender |
| `ui.cpp` | the panel, Dear ImGui |

## Testing without a person

```
spudtuber --data DIR --avatar FILE --camera file:face.y4m --shot out.png --frames 120    one picture, then quit
          --film out.bgra --frames N    every frame as raw BGRA, for ffmpeg -f rawvideo -pix_fmt bgra
          --click T,X,Y  --key T,CODE   input after T seconds, through the program's own event path
          --demo                  synthetic head and face motion instead of a camera
          --shot-panel N          the picture includes the panel at page N
          --bench SECONDS         frame times, CPU, memory, tracking speed in the log, then quit
          --import Scene.json     bring a Warudo scene over first (SPUDTUBER_WARUDO=DIR points at a StreamingAssets copy)
          --quality 0..3  --size WxH  --no-panel
SPUDTUBER_D3D=10 | warp           force a D3D10-class device or the software rasteriser
SPUD_TRACK_CPU=sse2 | avx         force older CPU kernels
```

`tests/`: tracker against MediaPipe, importer against UnityPy plus fuzzing, lip sync on a .wav, physics, a Spout receiver.

## Regenerating files

`tools/track/convert.py` (assets/face.spud), `tools/make_spud.py` (the mascot and icon), `tools/lips/train.py`
(lipsync_net.h), `tools/shaders.sh` (shader headers), `tools/patch_sokol.py` (our changes to sokol after an update).
