# Third-party parts

| Part | Where | Licence |
|---|---|---|
| [sokol](https://github.com/floooh/sokol) by Andre Weissflog, with small changes (`tools/patch_sokol.py`) | `third_party/sokol` | zlib |
| [Dear ImGui](https://github.com/ocornut/imgui) by Omar Cornut | `third_party/imgui` | MIT |
| [stb_image, stb_image_write](https://github.com/nothings/stb) by Sean Barrett | `third_party/stb` | MIT or public domain |
| [MediaPipe](https://github.com/google-ai-edge/mediapipe) face landmarker weights (`assets/face.spud`) and ported graph logic | `src/track` | Apache 2.0, text in `src/track`, notes in `src/track/NOTICE.md` |
| [Varela Round](https://fonts.google.com/specimen/Varela+Round) | `assets/VarelaRound-Regular.ttf` | SIL Open Font License 1.1 |

Spud (`assets/spud.glb`, the icon) is made by `tools/make_spud.py` and released as CC0.

The Spout sender, the cloth solver, the pendulums and the `.warudo` reader are written for this project from public
descriptions, file inspection and the meaning of the settings involved. No code of Spout, MagicaCloth, Unity or Warudo is
included.
