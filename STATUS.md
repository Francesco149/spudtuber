# Status

2026-12-20: 0.1.7, Windows. 0.1.3 was the first public release; the owner uses it with a real webcam and their own avatar.

0.1.7: 0.1.6 cured the processor's half (1.6 ms of work for a picture), but the owner's PC still fell to 1 to 4 pictures a second: an integrated AMD chip
kept busy by a game. High now also takes the real-time class of the graphics scheduler. Seen on an integrated Intel chip only; AMD: to be
confirmed by the owner.

0.1.6: 0.1.5 still froze for the owner (300 to 1000 ms of work for a picture, gone when the window has the focus). Cause found with a program in front that
runs at High or has time-critical threads: the app's threads now join Windows' multimedia scheduler, the graphics driver starts no
helpers, and the log says where a picture got stuck. The owner's own PC and game: to be confirmed.

0.1.5: stays at its frame rate when another program is in front and the processor is busy (the owner saw it freeze): *Priority* on the
Speed page, High by default and kept there; no slowdown while minimised.

0.1.4: head and eyelids stay calm while the face is turned far away (a lost face is held, nonsense is ignored, the near eye leads),
*Blink smoothing* and *When turned away* as settings; the inside of a hat is solid without outlines too.

0.1.3: how far loose legs trail behind is a setting, down to not at all.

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
- A face held 40 to 60 degrees away, on clips with webcam grain: the lids flip 0 to 0.5 times a second (0.1.3: 1 to 15), the head
  no longer saws back and forth. A quick blink still closes fully, ahead and turned.
- Resting poses on five avatars from 0.3 to 1.6 m, with skirt, coat, T-shirt and potato (pictures).
- Hair under a hat: 0.2 vertices poke out on average in natural motion (0.1.1: 1.6; MagicaCloth's rules on the same bones: 0.3).
- Cloth: no jitter at rest (under 0.002 mm a frame), finite and still again after violent motion at 20 to 144 fps.
- Cameras: OBS Virtual Camera (NV12 1080p), a laptop webcam (YUY2), the PS3 Eye driver.
- Spout: a separate program opens the shared picture, alpha is right.
- D3D 11, a forced D3D 10.0 device, and no graphics driver at all (software, 34 fps on Potato).
- 12,000 damaged glTF files and 23,000 damaged `.warudo` files under sanitizers.

- Behind a busy program (`tests/win/busy.cpp`), beside, covered and minimised. Desktop, Windows 11, one or two busy threads for each core, with
  and without a busy graphics chip: 60 fps, no late picture (0.1.4: 12 to 26 fps, freezes up to 500 ms). Laptop with fast and slow cores,
  Windows 10: 60 fps, at worst one late picture in 420 (0.1.4: 56).
- The same with the busy program at High and with time-critical threads, one or two for each core, on the desktop: 60 fps, no late picture (0.1.5: 2 to 5 fps, up
  to 2.7 s). Laptop: 60 with the program at High, also with its webcam; 56, at worst 40 ms, with two time-critical threads for each core.
- Integrated Intel chip kept busy by a game-like load (PresentMon, on screen): 60 pictures a second, no gap over 17 ms (0.1.6: 15 to 31, gaps of 117 ms).
- The priority comes back within a second after another program changed it.

## Not checked

- Graphics priority on AMD chips, and on NVIDIA cards without hardware scheduling.
- What asking Windows to leave timers and fast cores alone does by itself: not measured apart from the rest.
- A real microphone and a human voice (synthetic voices: 80% of 12 ms frames right on voices it never heard).
- OBS itself receiving the picture (the Spout side is tested without it).
- A real PC from before AVX2, or with a D3D 10 graphics chip.

## Next, when asked

- Rooms: Warudo environments behind the avatar. The reader can open them; missing are lightmaps (BC6H), crunched textures and a
  standard-like material. A still room could be drawn once and reused every frame, so it would cost almost nothing.
- Linux and macOS: cameras (V4L2, AVFoundation), microphones, PipeWire or Syphon output.
- Hand tracking. A virtual camera output. Expression hotkeys per avatar. Signed builds.
