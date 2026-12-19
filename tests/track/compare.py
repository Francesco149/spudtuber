# /// script
# requires-python = ">=3.11,<3.13"
# dependencies = ["mediapipe==1.5.0", "ai-edge-litert", "numpy"]
# ///
"""Compares src/track with the official implementations. Needs face_landmarker.task and raw RGB24 clips.

    uv run --script tests/track/compare.py nets  TRACK_TEST face_landmarker.task assets/face.spud [CLIP W H]
    uv run --script tests/track/compare.py video TRACK_TEST face_landmarker.task assets/face.spud CLIP W H FPS [threads]

nets: each model on the same input tensors (noise, and crops of a clip) against TFLite's reference kernels.
video: the whole pipeline against MediaPipe's FaceLandmarker in video mode, frame by frame. Each frame's search square
comes from the last frame's points, so the smallest difference grows over a clip; with NOISE=1 a second MediaPipe whose
frames have 1 byte in 1000 off by one takes our place, which shows how far apart equal trackers drift.
"""
import os
import subprocess
import sys
import tempfile
import zipfile

import numpy as np

RESULT = 1 + 1 + 52 + 16 + 478 * 3 + 3  # FaceResult in floats


def nets(tool, task, blob, clip=None, w=0, h=0):
    from ai_edge_litert.interpreter import Interpreter, OpResolverType
    z = zipfile.ZipFile(task)
    rng = np.random.default_rng(1)
    images = {"noise": rng.random((256, 256, 3), np.float32)}
    if clip:
        w, h = int(w), int(h)
        frames = np.memmap(clip, np.uint8, "r").reshape(-1, h, w, 3)
        for i in np.linspace(0, len(frames) - 1, 5).astype(int):
            f, s = frames[i], min(w, h)
            x = (np.arange(256) * s / 256).astype(int)
            images[f"frame {i}"] = (f[x][:, x + (w - s) // 2] / 255).astype(np.float32)
    with tempfile.TemporaryDirectory() as tmp:
        points = None
        for which, name in enumerate(("face_detector", "face_landmarks_detector", "face_blendshapes")):
            tfl = Interpreter(model_content=z.read(name + ".tflite"),
                              experimental_op_resolver_type=OpResolverType.BUILTIN_REF)
            tfl.allocate_tensors()
            worst = {}
            for label, img in images.items():
                x = img if which == 1 else img[::2, ::2] * 2 - 1
                if which == 2:
                    x = points[label]
                x = x.astype(np.float32)[None]
                tfl.set_tensor(tfl.get_input_details()[0]["index"], x)
                tfl.invoke()
                out = {o["name"]: tfl.get_tensor(o["index"]).ravel() for o in tfl.get_output_details()}
                sizes = [v.size for v in out.values()]
                x.tofile(f"{tmp}/in")
                subprocess.run([tool, "net", blob, str(which), f"{tmp}/in", f"{tmp}/out"], check=True)
                got = np.fromfile(f"{tmp}/out", np.float32)
                by_size = dict(zip(sizes, out.values()))
                if which == 0:  # heads: scores 16x16x2, 8x8x6, boxes 16x16x32, 8x8x96
                    pairs = {"scores": (got[:896], by_size[896]), "boxes": (got[896:], by_size[896 * 16])}
                elif which == 1:
                    lm = by_size[1434]
                    points = points or {}
                    points[label] = lm.reshape(478, 3)[SUBSET, :2].copy()
                    raw_score = list(out.values())[1]  # the graph's second output
                    pairs = {"points (px of 256)": (got[:1434], lm), "face score (logit)": (got[1434:], raw_score)}
                else:
                    pairs = {"blendshapes": (got, by_size[52])}
                for k, (a, b) in pairs.items():
                    d, m = np.abs(a - b).max(), np.abs(b).max()
                    worst[k] = max(worst.get(k, (0, 0)), (float(d), float(m)))
            for k, (d, m) in worst.items():
                print(f"{name:24} {k:20} worst absolute error {d:.2e} (values up to {m:.3g}, {len(images)} inputs)")


def rotation_angle(a, b):
    ra, rb = (m[:3, :3] / np.linalg.norm(m[:3, 0]) for m in (a, b))
    return np.degrees(2 * np.arcsin(min(1.0, np.linalg.norm(ra - rb) / (2 * np.sqrt(2)))))


def video(tool, task, blob, clip, w, h, fps, threads="1"):
    import mediapipe as mp
    from mediapipe.tasks import python as tasks
    from mediapipe.tasks.python import vision
    w, h, fps = int(w), int(h), float(fps)
    frames = np.memmap(clip, np.uint8, "r").reshape(-1, h, w, 3)
    noise = os.environ.get("NOISE")
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([tool, "video", blob, clip, str(w), str(h), str(fps), threads, f"{tmp}/out"], check=True)
        ours = np.fromfile(f"{tmp}/out", np.float32).reshape(-1, RESULT)
    options = vision.FaceLandmarkerOptions(
        base_options=tasks.BaseOptions(model_asset_path=task), running_mode=vision.RunningMode.VIDEO, num_faces=1,
        output_face_blendshapes=True, output_facial_transformation_matrixes=True)
    rows, seen, missed, rng = [], [0, 0], [], np.random.default_rng(0)

    def track(lm, f, i):
        return lm.detect_for_video(mp.Image(image_format=mp.ImageFormat.SRGB, data=np.ascontiguousarray(f)),
                                   int((i + 1) * 1000 / fps))

    def flat(r):  # a MediaPipe result in the layout of ours
        if not r.face_landmarks:
            return np.zeros(RESULT, np.float32)
        return np.concatenate([np.frombuffer(b"\1\0\0\0", np.float32), [1],
                               [c.score for c in sorted(r.face_blendshapes[0], key=lambda c: c.index)],
                               np.array(r.facial_transformation_matrixes[0]).T.ravel(),
                               np.array([(q.x, q.y, q.z) for q in r.face_landmarks[0]]).ravel(), [0] * 3]).astype(np.float32)

    with (vision.FaceLandmarker.create_from_options(options) as lm,
          vision.FaceLandmarker.create_from_options(options) as other):
        for i, f in enumerate(frames[:len(ours)]):
            ref = track(lm, f, i)
            if noise:
                ours[i] = flat(track(other, f ^ (rng.random(f.shape) < 1e-3).astype(np.uint8), i))
            found = bool(ref.face_landmarks), ours[i, :1].view(np.uint8)[0] != 0
            seen = [seen[0] + found[0], seen[1] + found[1]]
            if found[0] != found[1]:
                missed.append(i)
            if not all(found):
                continue
            bs = np.array([c.score for c in sorted(ref.face_blendshapes[0], key=lambda c: c.index)])
            m = np.array(ref.facial_transformation_matrixes[0])
            p = np.array([(q.x, q.y, q.z) for q in ref.face_landmarks[0]])
            mine = ours[i, 54:70].reshape(4, 4).T
            rows.append((i, np.abs(ours[i, 2:54] - bs), rotation_angle(mine, m), np.linalg.norm(mine[:3, 3] - m[:3, 3]),
                         np.abs((ours[i, 70:70 + 1434].reshape(-1, 3) - p)[:, :2] * (w, h)).max(), bs, m))
    print(f"{os.path.basename(clip)}{' (MediaPipe + noise as ours)' if noise else ''}: {len(ours)} frames, face in {seen[0]} (MediaPipe) and {seen[1]} (ours); "
          f"differ on {missed}")
    bs, rot, move, px = (np.array([r[k] for r in rows]) for k in (1, 2, 3, 4))
    at = lambda v: rows[int(np.argmax(v))][0]
    print(f"  blendshapes    mean {bs.mean():.5f}  max {bs.max():.5f} (frame {at(bs.max(1))})")
    print(f"  rotation (deg) mean {rot.mean():.4f}  max {rot.max():.4f} (frame {at(rot)})")
    print(f"  position (cm)  mean {move.mean():.4f}  max {move.max():.4f} (frame {at(move)})")
    print(f"  landmarks (px) worst point per frame: mean {px.mean():.3f}  max {px.max():.3f}")
    # how much the clip itself moves, to judge the numbers above
    ref = np.array([r[5] for r in rows])
    print(f"  for scale: MediaPipe's own frame-to-frame blendshape change: mean {np.abs(np.diff(ref, axis=0)).mean():.5f}")
    if os.environ.get("DUMP"):
        for r in rows[:int(os.environ["DUMP"])]:
            print(r[0], f"bs {r[1].max():.5f} rot {r[2]:.4f} cm {r[3]:.4f} px {r[4]:.4f}")


SUBSET = [int(x) for x in """
0 1 4 5 6 7 8 10 13 14 17 21 33 37 39 40 46 52 53 54 55 58 61 63 65 66 67 70 78 80 81 82 84 87 88 91 93 95 103 105 107
109 127 132 133 136 144 145 146 148 149 150 152 153 154 155 157 158 159 160 161 162 163 168 172 173 176 178 181 185 191
195 197 234 246 249 251 263 267 269 270 276 282 283 284 285 288 291 293 295 296 297 300 308 310 311 312 314 317 318 321
323 324 332 334 336 338 356 361 362 365 373 374 375 377 378 379 380 381 382 384 385 386 387 388 389 390 397 398 400 402
405 409 415 454 466 468 469 470 471 472 473 474 475 476 477""".split()]

if __name__ == "__main__":
    {"nets": nets, "video": video}[sys.argv[1]](*sys.argv[2:])
