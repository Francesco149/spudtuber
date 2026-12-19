# Status

2026-12-19: 0.1.2, Windows. Not published yet: the owner tries it with a real webcam first, then the repo goes public.

0.1.2: hair no longer swings where its maker pinned it, which made it poke through hats; strands move like MagicaCloth's (3.5 mm
apart on average in an 18 mm swing, 13.8 before); the face points show without the camera picture.

0.1.1, after the owner's first try: steady eyes with a limit for each avatar, loose feet, mirror on (the import from Warudo
had turned it off by misreading its tracker), camera picture off, resting poses kept for each avatar.

## Works (checked how)

- VRM 0.x, VRM 1.0, two unrelated `.warudo` characters (pictures; the importer against UnityPy).
- A Warudo scene brought over on the PC where Warudo is installed (picture beside Warudo's own thumbnail).
- Face tracking against official MediaPipe: same results within its own noise. 3 ms a frame on a desktop, 8 to 10 ms on a laptop
  that clocks down.
- Pendulums against MuJoCo: within 0.4% of the swing.
- Eyes: 0.19 degrees of shake on a filmed face (0.1.0: 1.57; Warudo's way of smoothing: 0.56), a glance in 100 ms.
- Resting poses on five avatars from 0.3 to 1.6 m, with skirt, coat, T-shirt and potato (pictures).
- Hair under a hat: 0.2 vertices poke out on average in natural motion (0.1.1: 1.6; a private model of MagicaCloth's rules: 0.3).
- Cloth: no jitter at rest (under 0.002 mm a frame), finite and still again after violent motion at 20 to 144 fps.
- Cameras: OBS Virtual Camera (NV12 1080p), a laptop webcam (YUY2), the PS3 Eye driver.
- Spout: a separate program opens the shared picture, alpha is right.
- D3D 11, a forced D3D 10.0 device, and no graphics driver at all (software, 34 fps on Potato).
- 12,000 damaged glTF files and 23,000 damaged `.warudo` files under sanitizers.

## Not checked

- 0.1.1 and 0.1.2 with a live person: the eyes were measured on a video of a face with added camera noise, not on a real webcam.
- A real microphone and a human voice (synthetic voices: 80% of 12 ms frames right on voices it never heard).
- OBS itself receiving the picture (the Spout side is tested without it).
- A real PC from before AVX2, or with a D3D 10 graphics chip.

## Next, when asked

- Rooms: Warudo environments behind the avatar. The reader can open them; missing are lightmaps (BC6H), crunched textures and a
  standard-like material. A still room could be drawn once and reused every frame, so it would cost almost nothing.
- Linux and macOS: cameras (V4L2, AVFoundation), microphones, PipeWire or Syphon output.
- Hand tracking. A virtual camera output. Expression hotkeys per avatar. Signed builds.
