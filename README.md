<p align="center"><img src="assets/icon.png" width="160" alt="Spud"></p>

# Spudtuber

A small 3D VTuber app that runs on a potato. Your webcam moves your avatar's head, face and body; hair, clothes and
everything else that should swing does. One 6 MB program, no installer, no account, no internet connection.

**[Download for Windows](https://github.com/Francesco149/spudtuber/releases/latest)** (a 5 MB zip)


https://github.com/user-attachments/assets/ac6bee34-4855-4ae5-834b-cd2688f30f66


![The program with Spud, its built-in avatar](docs/screenshot.png)

- **Opens the avatars you have**: VRM 0.x and 1.0 (`.vrm`, `.glb`), and Warudo character mods (`.warudo`) with their
  cloth physics.
- **Brings a Warudo setup over in one click**: avatar, tracking curves, pendulum physics, pose, camera and light of a
  scene. Warudo itself is not touched.
- **Face tracking built in**: Google MediaPipe's face model on a tiny runtime written for this app. About 3 ms a frame on
  one CPU core, no graphics card needed. Same 52 face shapes and head pose as MediaPipe.
- **Stands the way you like**: five resting poses to start from, sliders for arms, hands and legs, and arms that stop where
  this avatar's skirt or shirt begins. Each avatar keeps its own.
- **Lip sync** from the microphone, without calibration, alone or together with the camera.
- **Jiggle**: bone and mesh cloth, soft springs, VRM spring bones, colliders, wind, and pendulums for loose arms and bouncy
  eyes.
- **Into OBS** with a see-through background, through Spout or plain Game Capture.
- **Stays smooth behind a game**: it keeps its frame rate when another program is in front and the processor or the graphics chip is busy.
  *Priority* on the Speed page decides who goes first.
- **Runs on weak PCs**: four presets from Potato to High; any graphics chip with Direct3D 10 (2008 on), or none at all.

Windows 10 and 11, 64 bit. Linux and macOS are planned; the code already runs on macOS without camera and microphone.

## Start

1. Unpack the [zip](https://github.com/Francesco149/spudtuber/releases/latest) anywhere and run `spudtuber.exe`. If Windows says it protected your PC: the
   program is not signed. Choose *More info*, then *Run anyway*.
2. Look at your screen for a second, as you do when streaming. Spud follows you, like a mirror.
3. Drop your avatar on the window, or pick it on the **Avatar** page.

`Tab` hides the panel. Drag turns the view, right drag moves it, the wheel zooms, `F` resets it. `C` sets your neutral
position again. `1` to `9` switch expressions. `F11` is full screen, `F12` saves a picture.

Everything lives in the program's folder: `config.json`, `avatars/` and a log. Copy the folder to another PC and it
runs there the same way.

### From Warudo

If Warudo is installed, the app offers to bring a scene over at the first start; later it is on the Avatar page.
What comes along and what does not: [docs/warudo.md](docs/warudo.md).

### Into OBS

Best: on the **OBS** page tick *Share with OBS*, and in OBS add a *Spout2 Capture* source (the free
[obs-spout2 plugin](https://github.com/Off-World-Live/obs-spout2-plugin)). Without a plugin: a *Game Capture* of the window, with
*Allow transparency* ticked when the background is set to Transparent.

## How fast

Measured with a 39,000 triangle avatar with 7 cloth parts, tracking a face all the time:

| PC | Preset | Frames a second | CPU (of one core) | Memory |
|---|---|---|---|---|
| Laptop, i5-1335U, Iris Xe | Potato | 30 | 41% | 130 MB |
| | Medium | 60 | 52% | 200 MB |
| Desktop, Ryzen 5900X, RTX 5060 | Medium | 60 | 25% | 180 MB |
| The laptop without its graphics chip (software drawing) | Potato | 34 | 3.4 cores | 90 MB |

Eight minutes on the laptop at Medium: 60 frames a second throughout, longest frame 19 ms, memory unchanged.

Behind a program that keeps every core of the desktop busy: 60 frames a second, longest frame 18 ms, at the default *High*
priority, even when that program runs at high priority itself. At *Normal*: 26 frames a second with freezes of a quarter of a second. The same beside a game-like load that keeps
the laptop's graphics chip busy: 60 on screen at *High*, 15 to 31 without it.

## Privacy

The app makes no network connections. Pictures and sound are measured on your computer and thrown away.

## Building

A single toolchain is enough: [zig](https://ziglang.org) 0.15 or newer (or clang 19+), CMake and Ninja.

```
cmake -G Ninja -B build/win -DCMAKE_TOOLCHAIN_FILE=cmake/zig-windows.cmake    # from macOS or Linux, for Windows
cmake -G Ninja -B build/mac                                                   # native, development only
ninja -C build/win
```

How it works inside: [docs/architecture.md](docs/architecture.md).

## Licence

MIT, see [LICENSE](LICENSE). Third-party parts and the face model keep theirs: [THIRD_PARTY.md](THIRD_PARTY.md).
Not affiliated with Warudo, Magica Soft, Google or the VRM Consortium.
