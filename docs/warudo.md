# Coming from Warudo

The app looks for Warudo in your Steam libraries, reads its scene files and character mods, and never writes to them.

| In Warudo | Here |
|---|---|
| Character (`.warudo`, `.vrm` in `Characters/`) | copied into `avatars/` and opened directly |
| Cloth and colliders on the character (MagicaCloth 2, VRM spring bones, DynamicBone, PhysBones) | simulated by the app's own solver with the same settings, pinned bones and switched-off colliders included |
| Materials (Poiyomi, lilToon, MToon, Standard) | mapped to one toon material: textures, tint, shade, rim, matcap, emission, outline and its mask |
| Tracker: blendshape curves, sensitivities, head and eye intensity, body rotation, camera | same meaning, **Face** and **Motion** pages |
| Mirroring | Warudo's MediaPipe tracker already flips the picture, so its "off" is this app's *Mirror* on, and the other way round. With its other trackers the setting here stays as it is |
| Body movement | **Motion**, *Move along*. The feet come along too; *Feet stay on the ground* plants them |
| Pendulum physics, every entry | same parameters, **Jiggle** page |
| Additional bone offsets | **Avatar** page, *Pose*, *Any other bone* |
| Look at camera, smoothing | *Face the camera*, *Look at the camera*, *Smoothing* |
| Camera position, angle, field of view, brightness, contrast, bloom on/off, transparency, Spout | same view |
| Directional light | its direction only; strengths were tuned together with the room |

Not here: environments (rooms), props, hand and body tracking, blueprints beyond the generated face tracking one, idle
animation clips (arms hang by the app's own rule and the body breathes), redeems and other stream integrations.
If you want your room behind you, hide the character in Warudo, take a screenshot and set it as the background picture
on the **Look** page.

Pendulum sliders in Warudo show smoothing as ten times the real seconds; this app shows real seconds.
