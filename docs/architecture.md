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
| `rig.c` | tracking to pose. Works on a normalised skeleton, so bone orientation in the file does not matter. Neutral position, gains, body follow-through, foot IK, look-at, pendulums, idle motion, shape matching by name. Details below |
| `pendulum.c` | n-link pendulum in joint angles, implicit springs |
| `cloth.c` | position-based dynamics: bone chains, springs, mesh cloth on a thinned copy of the mesh, VRM springs. Strengths are per step at 90 Hz and converted to the real step |
| `render.c`, `shaders/` | sokol_gfx; skinning from a bone texture, toon shading, outlines (also what fills the inside of one-sided clothes; without them the back faces take their colour), bloom, FXAA, composite. Scene in linear light, premultiplied alpha |
| `track/` | MediaPipe's face landmarker on an own runtime (NEON, SSE2, AVX, AVX2). `NOTICE.md` there |
| `unity/` | UMOD zip, UnityFS bundles, serialized files with type trees, meshes, textures, materials, cloth components. Reads only |
| `lipsync.c` | band energies, a small network for a i u e o / none, adaptive gate. Trained by `tools/lips/train.py` |
| `capture.c`, `win_camera.cpp` | DirectShow, because it sees webcams, OBS Virtual Camera and odd drivers alike; `file:x.y4m` plays a video instead |
| `win_audio.cpp`, `win_share.cpp` | WASAPI microphone, Spout sender |
| `ui.cpp` | the panel, Dear ImGui |

## Eyes, feet and the resting pose

- **Gaze** is counted in units: 1 is as far as this avatar's eyes go (`Avatar.eye_range`, from a VRM's look-at settings, at most
  12 degrees sideways and 10 up and down). Tracked, idle and look-at-the-camera gaze add up and ease into that limit, so
  eyes never leave their sockets. Neutral is whatever you looked at during calibration.
- **Steady eyes**: a follower that is slow for small errors, which are mostly the tracker's noise, and quick for large ones
  (`calm()`); it waits while the lids are closed. Lids and brows the same. `tests/track/eyes_test.c` measures it: a fifth of
  a degree of shake where a plain 0.06 s damper has half a degree, and a glance still arrives in 100 ms.
- **Turned far away** (`believe()` in rig.c): near profile the tracker drops the face for a picture or two at a time and sometimes
  reports one that points elsewhere, with a good score. A lost face is held for 0.7 s; a pose no head could have reached since
  the last picture has to repeat itself for 0.1 s first. The far eye is a guess there, so both lids follow the near one, and head
  and lids get slower the further the face points away (*When turned away*). The tracker itself asks the detector again in the
  same picture, where MediaPipe waits for the next: half as many pictures without a face; with a face the results stay the same.
- **Lids** are steadied before curve and gain (*Blink smoothing*): a gain of 5, as people need whose eyes never read as shut, turns
  noise into whole blinks.
- **Loose feet** (the default): the hips follow the head, the feet follow the hips a moment later (*Loose legs*; at 0% they never
  leave their place under the hips). Planted feet are the other
  mode: the hips then never go further than the legs reach.
- **Arms** hang from the avatar's own T- or A-pose at the angle asked for, or at the first angle where elbow, forearm and hand
  clear the body (`measure_body()`: how far hips, shirt and skirt reach sideways at each height and depth).
- **Poses** belong to avatars: the open one's is in `config.json` under `pose` and `bone_offsets`, the others in `poses`.
- **A changed default** needs a new `VERSION` in config.c and `since` on its field; otherwise old files keep the old default.

## Swinging bones

- What the avatar's maker painted on a bone counts: pinned bones follow the animation like a root does (the hair under a hat),
  bones that are neither pinned nor free go along with their parent. Colliders on switched-off objects do nothing.
  Bones a PhysBone or DynamicBone ignores are left out with everything below them.
- A free bone hangs on the nearest pinned bone above it; its depth counts along the longest strand of the whole cloth.
- A bone turns with the piece that leads to it, then half-way towards the piece that hangs on it.
- Two kinds of movement with their own settings: the cloth component's node moving (the character goes somewhere) and the rest
  (a turning head).
- `tests/clip_test.c AVATAR MESH COVER` counts the vertices that come out from under a cover while the head moves.

## Behind a busy program

Windows gives the program in front longer turns. One that sleeps between pictures, as this one does, then waits for a whole
turn of somebody else's thread each time it wakes: 0.1.4 fell to 26 frames a second with freezes of 240 ms as soon as another
window was in front and every core busy.

- **Priority** (`platform_set_priority()`): High by default, set again twice a second because game boosters and task managers change
  it. At Above normal 4% of the pictures were still late with one busy thread for each core, 14 to 28% with two.
  The app needs about a fifth of one core, so others hardly notice. Without a graphics chip drawing takes several cores: then it
  stops at Above normal.
- **The multimedia scheduler** (`platform_thread_rank()`), part of High: a program in front that runs at High itself, or has
  time-critical threads, still kept 0.1.5 waiting for 2.5 s at a time (2 to 5 frames a second), and focusing our window cured it, because that adds a
  little to our rank. Main, tracking, camera and microphone threads now join the scheduler, as sound does, and rank above all of that.
- **No helper threads in the graphics driver** (`tools/patch_sokol.py`): drawing waited for the driver's own threads, which have no such
  rank. The scheduler without this still hung for 2.4 s.
- **Stall report** (`watch_stalls()`): a picture that takes over 80 ms longer than it should says in the log where it was and how long the processor
  really worked. "screen" is Present, so the graphics chip; "sleep", or any other part with little processor time, is waiting for a turn.
- **Graphics priority** (`gpu_rank()`), part of High too: the chip has its own queue. Behind a game that keeps it busy, a picture waits until
  all the game has handed over is drawn (and focusing our window helps, probably because many games draw less then). The real-time class goes first, "high" changes nothing (integrated
  Intel chip: 31 pictures a second on screen with normal or high, 60 with real-time, the game 25 to 24). No administrator
  needed. NVIDIA cards with hardware scheduling get "high", as in OBS, and share fairly by themselves.
- Nothing can interrupt a game that hands over a whole picture as one piece: then everybody, the desktop too, gets one turn a picture.
  `busy.cpp` does that without `split`; measure graphics priorities with it.
- `platform_steady()` asks Windows not to take exact timers and fast cores away while the window is covered or minimised.
  Windows documents that it may; its share was not measured apart from the rest.
- sokol slept 16 ms more for every picture while minimised; `tools/patch_sokol.py` takes that out (a limit of 120 gave 60).
- `tests/win/busy.cpp` is the busy program: run it beside `--bench`. Look at the late pictures, not at the average. Try
  `high` and `rank 15`, not only plain busy threads, and look at its own pictures a second: at 0 the graphics load never ran.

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

`tests/`: tracker against MediaPipe, steadiness of the eyes, hair through a hat, importer against UnityPy plus fuzzing, lip sync on a .wav, physics, a Spout receiver, a busy program in front.

## Regenerating files

`tools/track/convert.py` (assets/face.spud), `tools/make_spud.py` (the mascot and icon), `tools/lips/train.py`
(lipsync_net.h), `tools/shaders.sh` (shader headers), `tools/patch_sokol.py` (our changes to sokol after an update).
