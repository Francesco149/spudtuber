# Status

2026-12-19: first version, 0.1.0, Windows. Not published yet: the owner tries it with a real webcam first, then the repo
goes public.

## Works (checked how)

- VRM 0.x, VRM 1.0, two unrelated `.warudo` characters (pictures; the importer against UnityPy).
- A Warudo scene brought over on the PC where Warudo is installed (picture beside Warudo's own thumbnail).
- Face tracking against official MediaPipe: same results within its own noise. 3 ms a frame on a desktop, 8 to 10 ms on a laptop
  that clocks down.
- Pendulums against MuJoCo: within 0.4% of the swing.
- Cloth: no jitter at rest (under 0.002 mm a frame), finite and still again after violent motion at 20 to 144 fps.
- Cameras: OBS Virtual Camera (NV12 1080p), a laptop webcam (YUY2), the PS3 Eye driver.
- Spout: a separate program opens the shared picture, alpha is right.
- D3D 11, a forced D3D 10.0 device, and no graphics driver at all (software, 34 fps on Potato).
- 12,000 damaged glTF files and 23,000 damaged `.warudo` files under sanitizers.

## Not checked

- A live person in front of a real webcam: feel, calibration, default gains, and whether an imported "not mirrored" matches what
  Warudo showed.
- A real microphone and a human voice (synthetic voices: 80% of 12 ms frames right on voices it never heard).
- OBS itself receiving the picture (the Spout side is tested without it).
- A real PC from before AVX2, or with a D3D 10 graphics chip.

## Next, when asked

- Rooms: Warudo environments behind the avatar. The reader can open them; missing are lightmaps (BC6H), crunched textures and a
  standard-like material. A still room could be drawn once and reused every frame, so it would cost almost nothing.
- Linux and macOS: cameras (V4L2, AVFoundation), microphones, PipeWire or Syphon output.
- Hand tracking. A virtual camera output. Expression hotkeys per avatar. Signed builds.
