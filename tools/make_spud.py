# /// script
# requires-python = ">=3.10"
# dependencies = ["numpy", "pillow"]
# ///
"""Makes assets/spud.glb, the built-in avatar: a potato with a sprout, as a VRM 1.0 file written from scratch.

  uv run --script tools/make_spud.py      (also writes assets/spud.ico)

The face is drawn as flat patches laid onto the potato's surface. Every face shape is the difference between two drawings.
glTF space: +Y up, the face looks along +Z, the potato's own left is +X.
"""
import io, json, pathlib, struct
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

out = pathlib.Path(__file__).resolve().parent.parent / "assets"
rng = np.random.default_rng(7)
CY = 0.60  # middle of the potato above the ground

# ---- the potato's surface ---------------------------------------------------------------------------------
def bump(d):  # unit directions -> a slightly lumpy radius
    x, y, z = d[..., 0], d[..., 1], d[..., 2]
    return 1 + 0.022 * np.sin(3.1 * x + 1.3) * np.cos(2.7 * y) + 0.018 * np.sin(4.3 * y + 2.1 * x) + 0.012 * np.sin(5 * z + 3 * x + 0.7) * (z < 0.4)
def widths(y):  # half width and half depth at height y (-1..1): a pear that is not quite a pear
    k = 1 - 0.13 * y - 0.05 * y * y
    return 0.315 * k, 0.275 * k
def surface(d):
    d = d / np.linalg.norm(d, axis=-1, keepdims=True); w, h = widths(d[..., 1]); r = bump(d)
    return np.stack([d[..., 0] * w * r + 0.012 * d[..., 1], d[..., 1] * 0.43 * r + CY, d[..., 2] * h * r], -1)
def on_face(x, y, lift):  # a point of the front at (x, y), and the normal there
    x, y = np.broadcast_arrays(np.asarray(x, float), np.asarray(y, float))
    d = np.stack([x / 0.3, (y - CY) / 0.43, np.ones_like(x)], -1)
    for _ in range(25):  # walk the direction until its surface point sits at (x, y)
        p = surface(d); u = d / np.linalg.norm(d, axis=-1, keepdims=True)
        u[..., 0] += (x - p[..., 0]) / 0.33; u[..., 1] += (y - p[..., 1]) / 0.45; u[..., 2] = np.maximum(u[..., 2], 0.05); d = u
    p, e = surface(d), 1e-3
    a = surface(d + np.array([e, 0, 0])) - surface(d - np.array([e, 0, 0])); b = surface(d + np.array([0, e, 0])) - surface(d - np.array([0, e, 0]))
    n = np.cross(a, b); n /= np.linalg.norm(n, axis=-1, keepdims=True)
    return p + n * np.asarray(lift)[..., None], n

# ---- meshes ---------------------------------------------------------------------------------------------------
class Mesh:
    def __init__(self, name): self.name, self.parts, self.n, self.morph = name, [], 0, {}
    def add(self, pos, nrm, uv, tri, mat, joints, weights):  # joints, weights: (n, 4)
        self.parts.append(dict(pos=pos, nrm=nrm, uv=uv, tri=tri + self.n, mat=mat, j=joints, w=weights)); start = self.n; self.n += len(pos); return start
    def shape(self, name, start, dp, dn=None):
        d = self.morph.setdefault(name, []); d.append((start, dp, dn if dn is not None else np.zeros_like(dp)))
def grid_tris(r, c, wrap=False):
    t = []
    for i in range(r - 1):
        for j in range(c - (0 if wrap else 1)):
            a, b = i * c + j, i * c + (j + 1) % c; t += [[a, b, a + c], [b, b + c, a + c]]
    return np.array(t)
def normals(p, t):
    n = np.zeros_like(p); f = np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]])
    for k in range(3): np.add.at(n, t[:, k], f)
    return n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)

def behind(x, y, depth): p, n = on_face(np.array([x]), np.array([y]), np.zeros(1)); return tuple(np.round(p[0] - n[0] * depth, 5))
BONES = [  # name, parent, position, humanoid bone. An eye turns about the middle of the curve it slides on
    ("root", None, (0, 0, 0), None), ("hips", "root", (0, 0.34, 0), "hips"), ("spine", "hips", (0, 0.44, 0), "spine"), ("chest", "spine", (0, 0.52, 0), "chest"),
    ("neck", "chest", (0, 0.57, 0), "neck"), ("head", "neck", (0, 0.62, 0), "head"), ("eye_l", "head", behind(0.098, 0.705, 0.30), "leftEye"), ("eye_r", "head", behind(-0.098, 0.705, 0.30), "rightEye"),
    ("sprout1", "head", (0.004, 1.005, -0.01), None), ("sprout2", "sprout1", (0.004, 1.055, -0.01), None),
    ("leaf_l1", "sprout2", (0.012, 1.09, -0.01), None), ("leaf_l2", "leaf_l1", (0.075, 1.135, -0.005), None), ("leaf_l3", "leaf_l2", (0.145, 1.15, 0), None),
    ("leaf_r1", "sprout2", (-0.006, 1.09, -0.01), None), ("leaf_r2", "leaf_r1", (-0.055, 1.12, -0.005), None), ("leaf_r3", "leaf_r2", (-0.105, 1.125, 0), None)]
for s, x, side in (("l", 1, "left"), ("r", -1, "right")):
    BONES += [(f"shoulder_{s}", "chest", (x * 0.18, 0.55, 0), side + "Shoulder"), (f"arm_{s}", f"shoulder_{s}", (x * 0.285, 0.555, 0.01), side + "UpperArm"), (f"fore_{s}", f"arm_{s}", (x * 0.375, 0.555, 0.01), side + "LowerArm"),
              (f"hand_{s}", f"fore_{s}", (x * 0.455, 0.555, 0.01), side + "Hand"), (f"thigh_{s}", "hips", (x * 0.115, 0.23, 0), side + "UpperLeg"), (f"shin_{s}", f"thigh_{s}", (x * 0.12, 0.135, 0.004), side + "LowerLeg"), (f"foot_{s}", f"shin_{s}", (x * 0.12, 0.04, 0), side + "Foot")]
BI = {b[0]: i for i, b in enumerate(BONES)}; BP = {b[0]: np.array(b[2], float) for b in BONES}
def rigid(n, bone): return np.tile([BI[bone], 0, 0, 0], (n, 1)), np.tile([1.0, 0, 0, 0], (n, 1))
def partly(n, bone, k): return np.tile([BI[bone], BI["head"], 0, 0], (n, 1)), np.tile([k, 1 - k, 0, 0], (n, 1))
def smooth(x): x = np.clip(x, 0, 1); return x * x * (3 - 2 * x)

SKIN, LEAF, INK, SHINE, MOUTH, TONGUE, BLUSH = range(7)
body, face = Mesh("Potato"), Mesh("Face")

R, C = 40, 56
th, ph = np.meshgrid(np.linspace(0.02, np.pi - 0.02, R), np.linspace(0, 2 * np.pi, C), indexing="ij")
d = np.stack([np.sin(th) * np.sin(ph), np.cos(th), np.sin(th) * np.cos(ph)], -1).reshape(-1, 3)
p = surface(d); t = grid_tris(R, C)[:, [0, 2, 1]]; n = normals(p, t)
n[(np.arange(R) * C)] = n[(np.arange(R) * C + C - 1)] = (n[(np.arange(R) * C)] + n[(np.arange(R) * C + C - 1)]) / 2  # the seam
def body_weights(p):  # legs' end follows the hips, the face follows the head, the middle bends
    k = np.clip((p[:, 1] - 0.26) / 0.46, 0, 1); k = k * 0.5 + smooth(k) * 0.5; order = ["hips", "spine", "chest", "head"]; pos = k * 3; i = np.clip(pos.astype(int), 0, 2); f = pos - i
    j = np.zeros((len(p), 4), int); w = np.zeros((len(p), 4)); ids = np.array([BI[o] for o in order])
    j[:, 0], j[:, 1], w[:, 0], w[:, 1] = ids[i], ids[i + 1], 1 - f, f; return j, w
start = body.add(p, n, np.stack([ph.ravel() / (2 * np.pi), th.ravel() / np.pi], -1), t, SKIN, *body_weights(p))
for name, fx in (("cheekPuff", (1, -1)), ("cheekSquintLeft", (1,)), ("cheekSquintRight", (-1,))):
    dp = np.zeros_like(p)
    for sx in fx: g = np.exp(-(((p[:, 0] - sx * 0.17) / 0.085) ** 2 + ((p[:, 1] - 0.60) / 0.08) ** 2)) * (p[:, 2] > 0); dp += n * (g * (0.04 if name == "cheekPuff" else 0.012))[:, None]
    body.shape(name, start, dp)

def tube(mesh, pts, radii, mat, bones, uv=(0.3, 0.55), seg=14, caps=5):  # a limb: rounded ends, weights blend at the joints
    pts, radii = np.array(pts, float), np.array(radii, float); rings = []
    def ring(c, r, axis):
        a = np.cross(axis, [0, 0, 1.0]); a = a / np.linalg.norm(a) if np.linalg.norm(a) > 1e-3 else np.array([1.0, 0, 0]); b = np.cross(axis, a)
        q = np.linspace(0, 2 * np.pi, seg); return c + r * (np.cos(q)[:, None] * a + np.sin(q)[:, None] * b)
    ax = [pts[min(i + 1, len(pts) - 1)] - pts[max(i - 1, 0)] for i in range(len(pts))]; ax = [a / np.linalg.norm(a) for a in ax]; centres = []
    for k in range(caps): a = np.pi / 2 * (1 - k / caps); c = pts[0] - ax[0] * radii[0] * np.sin(a); rings.append(ring(c, max(radii[0] * np.cos(a), 1e-4), ax[0])); centres.append(0.0)
    for i in range(len(pts)): rings.append(ring(pts[i], radii[i], ax[i])); centres.append(i / (len(pts) - 1))
    for k in range(1, caps + 1): a = np.pi / 2 * k / caps; c = pts[-1] + ax[-1] * radii[-1] * np.sin(a); rings.append(ring(c, max(radii[-1] * np.cos(a), 1e-4), ax[-1])); centres.append(1.0)
    p = np.concatenate(rings); t = grid_tris(len(rings), seg); n = normals(p, t)
    if np.mean(np.sum(n * (p - np.repeat([r.mean(0) for r in rings], seg, 0)), 1)) < 0: t = t[:, [0, 2, 1]]; n = -n
    f = np.repeat(centres, seg) * (len(bones) - 1); i = np.clip(f.astype(int), 0, max(len(bones) - 2, 0)); k = smooth(f - i) if len(bones) > 1 else f * 0
    ids = np.array([BI[b] for b in bones]); j = np.zeros((len(p), 4), int); w = np.zeros((len(p), 4)); j[:, 0] = ids[i]; j[:, 1] = ids[np.minimum(i + 1, len(bones) - 1)]; w[:, 0], w[:, 1] = 1 - k, k
    q = np.arctan2(p[:, 1], p[:, 0]); mesh.add(p, n, np.tile(uv, (len(p), 1)) + 0.04 * np.stack([np.cos(q), np.sin(q)], -1), t, mat, j, w)
for s, x in (("l", 1), ("r", -1)):
    tube(body, [(x * 0.255, 0.555, 0.01), (x * 0.33, 0.557, 0.012), (x * 0.40, 0.556, 0.012), (x * 0.455, 0.555, 0.012)], [0.040, 0.037, 0.036, 0.043], SKIN, [f"arm_{s}", f"arm_{s}", f"fore_{s}", f"hand_{s}"])
    tube(body, [(x * 0.105, 0.265, 0), (x * 0.115, 0.17, 0.004), (x * 0.12, 0.08, 0.002), (x * 0.12, 0.045, 0)], [0.055, 0.047, 0.043, 0.046], SKIN, [f"thigh_{s}", f"thigh_{s}", f"shin_{s}", f"foot_{s}"])
    tube(body, [(x * 0.12, 0.040, 0.0), (x * 0.123, 0.037, 0.05)], [0.047, 0.044], SKIN, [f"foot_{s}"])
tube(body, [(0.004, 0.985, -0.01), (0.004, 1.03, -0.01), (0.005, 1.085, -0.01)], [0.013, 0.011, 0.010], LEAF, ["sprout1", "sprout2"], (0.5, 0.9), 10, 3)

def leaf(a, b, width, bones, up):  # a cupped leaf with a tip, both sides visible
    a, b = np.array(a, float), np.array(b, float); U, W = 13, 7; u, v = np.meshgrid(np.linspace(0, 1, U), np.linspace(-1, 1, W), indexing="ij")
    axis = b - a; side = np.cross(axis, up); side /= np.linalg.norm(side); n0 = np.cross(side, axis); n0 /= np.linalg.norm(n0); w = width * np.sin(np.pi * u ** 0.75) ** 0.8 * (1 - 0.25 * u)
    p = a + u[..., None] * axis + (v * w)[..., None] * side + ((0.30 * v * v * w) + 0.16 * np.linalg.norm(axis) * np.sin(np.pi * u) * 0.5)[..., None] * n0
    p = p.reshape(-1, 3); t = grid_tris(U, W); n = normals(p, t)
    if np.mean(n @ n0) < 0: t = t[:, [0, 2, 1]]; n = -n
    f = u.ravel() * (len(bones) - 1); i = np.clip(f.astype(int), 0, len(bones) - 2); k = f - i; ids = np.array([BI[x] for x in bones]); j = np.zeros((len(p), 4), int); wt = np.zeros((len(p), 4))
    j[:, 0], j[:, 1], wt[:, 0], wt[:, 1] = ids[i], ids[i + 1], 1 - k, k
    body.add(p, n, np.stack([0.5 + 0.45 * v.ravel(), 0.05 + 0.75 * u.ravel()], -1), t, LEAF, j, wt)
leaf(BP["leaf_l1"] - [0.008, 0.006, 0], BP["leaf_l3"] + [0.03, 0.0, 0.01], 0.052, ["leaf_l1", "leaf_l2", "leaf_l3"], [0, 0.25, 1])
leaf(BP["leaf_r1"] + [0.006, -0.006, 0], BP["leaf_r3"] - [0.025, 0.0, -0.01], 0.042, ["leaf_r1", "leaf_r2", "leaf_r3"], [0, 0.25, 1])

# ---- the face: drawings of (u, v) -> (x, y), laid onto the potato -------------------------------------------------
def patch(draw, shapes, rows, cols, lift, mat, bone, uv=None, follow=1.0):  # follow: how much of the bone's movement it makes, the rest stays with the head
    u, v = np.meshgrid(np.linspace(0, 1, cols), np.linspace(0, 1, rows)); base = draw(u, v, {}); p, n = on_face(base[0].ravel(), base[1].ravel(), np.full(u.size, lift))
    t = grid_tris(rows, cols)
    if np.mean(np.sum(np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]) * n[t[:, 0]], 1)) < 0: t = t[:, [0, 2, 1]]
    start = face.add(p, n, np.stack([u.ravel(), v.ravel()], -1) if uv is None else np.tile(uv, (u.size, 1)), t, mat, *partly(len(p), bone, follow))
    for name in shapes:
        q = draw(u, v, {name: 1.0}); lift2 = np.full(u.size, lift) if len(q) < 3 else lift + np.broadcast_to(q[2], u.shape).ravel()
        p2, n2 = on_face(q[0].ravel(), q[1].ravel(), lift2)
        if np.abs(p2 - p).max() > 1e-5: face.shape(name, start, p2 - p, n2 - n)
def disc(u, v): a = 2 * np.pi * u; return np.cos(a) * v, np.sin(a) * v  # v: middle to rim

for s, x, S, far in (("l", 1, "Left", "Right"), ("r", -1, "Right", "Left")):
    ex, ey, rx, ry = x * 0.098, 0.705, 0.036, 0.050
    names = [f"eyeBlink{S}", f"eyeSquint{S}", f"eyeWide{S}", "eye_location_" + s, "eye_scale_" + s, "eye_rotation_" + s]
    def move(w): return ex + 0.004 * x * w.get("eye_location_" + s, 0), ey - 0.030 * w.get("eye_location_" + s, 0)
    def eye(u, v, w):
        a, b = disc(u, v); cx, cy = move(w); big = 1 + 0.30 * w.get("eye_scale_" + s, 0) + 0.13 * w.get(f"eyeWide{S}", 0)
        X, Y = a * rx * big, b * ry * big * (1 - 0.38 * w.get(f"eyeSquint{S}", 0)) - 0.008 * w.get(f"eyeSquint{S}", 0)
        k = w.get("eye_rotation_" + s, 0) * 0.35 * x; X, Y = X * np.cos(k) - Y * np.sin(k), X * np.sin(k) + Y * np.cos(k)
        if w.get(f"eyeBlink{S}", 0): X, Y = a * rx * 1.18, b * 0.0055 - 0.018 + 0.016 * (a * a)  # closed: a happy little bow
        return cx + X, cy + Y
    patch(eye, names, 7, 33, 0.0055, INK, "eye_" + s)
    for (hx, hy, hr), lift in (((-0.011, 0.017, 0.0125), 0.0080), ((0.012, -0.018, 0.0065), 0.0080)):
        def shine(u, v, w, hx=hx, hy=hy, hr=hr):
            a, b = disc(u, v); cx, cy = move(w); big = 1 + 0.30 * w.get("eye_scale_" + s, 0) + 0.13 * w.get(f"eyeWide{S}", 0); k = 1 - w.get(f"eyeBlink{S}", 0); q = 1 - 0.38 * w.get(f"eyeSquint{S}", 0)
            return cx + (hx + a * hr * k) * big * (k + 0.001), cy + (hy * k + b * hr * k) * big * q - 0.012 * (1 - k), np.where(k < 0.5, -0.004, 0.0)
        patch(shine, names, 4, 17, lift, SHINE, "eye_" + s, follow=0.8)  # a reflection lags behind the eye, which makes it look round
    def brow(u, v, w):
        q = u * 2 - 1; inner = (1 - q) / 2 if x > 0 else (1 + q) / 2
        lift = 0.030 * w.get("browInnerUp", 0) * inner + 0.028 * w.get(f"browOuterUp{S}", 0) * (1 - inner) - 0.024 * w.get(f"browDown{S}", 0) * (0.35 + inner)
        thick = 0.0058 * np.sqrt(np.clip(1 - q ** 4, 0.02, 1))
        return ex + x * 0.004 + q * 0.027, ey + 0.083 - 0.010 * q * q + lift + (v * 2 - 1) * thick
    patch(brow, ["browInnerUp", f"browOuterUp{S}", f"browDown{S}"], 3, 13, 0.0030, INK, "head")
    def blush(u, v, w):
        a, b = disc(u, v); return x * 0.172 + a * 0.034, 0.632 + b * 0.020 + 0.010 * w.get(f"mouthSmile{S}", 0) + 0.012 * w.get(f"cheekSquint{S}", 0)
    patch(blush, [f"mouthSmile{S}", f"cheekSquint{S}"], 4, 25, 0.0022, BLUSH, "head")

MOUTHS = ["jawOpen", "jawLeft", "jawRight", "mouthClose", "mouthFunnel", "mouthPucker", "mouthLeft", "mouthRight", "mouthSmileLeft", "mouthSmileRight", "mouthFrownLeft", "mouthFrownRight", "mouthStretchLeft", "mouthStretchRight",
          "mouthLowerDownLeft", "mouthLowerDownRight", "mouthUpperUpLeft", "mouthUpperUpRight", "mouthDimpleLeft", "mouthDimpleRight", "mouthPressLeft", "mouthPressRight", "mouthRollLower", "mouthRollUpper", "mouthShrugLower", "mouthShrugUpper"]
def lips(q, w):  # q: -1 right corner .. 1 left corner; returns the x, upper and lower edge of the opening
    g = w.get; l, r = np.clip(q, 0, 1), np.clip(-q, 0, 1); wide = 0.036 * (1 - 0.48 * g("mouthPucker", 0) - 0.30 * g("mouthFunnel", 0) - 0.10 * g("jawOpen", 0))
    X = q * wide + 0.011 * (g("mouthSmileLeft", 0) + g("mouthStretchLeft", 0)) * l ** 2 - 0.011 * (g("mouthSmileRight", 0) + g("mouthStretchRight", 0)) * r ** 2 + 0.014 * (g("mouthLeft", 0) - g("mouthRight", 0)) + 0.010 * (g("jawLeft", 0) - g("jawRight", 0))
    X = X + 0.004 * (g("mouthDimpleLeft", 0) * l ** 2 - g("mouthDimpleRight", 0) * r ** 2)
    Y = 0.612 + 0.0085 * q * q + 0.013 * (g("mouthSmileLeft", 0) * l ** 2 + g("mouthSmileRight", 0) * r ** 2) - 0.017 * (g("mouthFrownLeft", 0) * l ** 2 + g("mouthFrownRight", 0) * r ** 2) + 0.006 * g("mouthShrugUpper", 0) * (1 - q * q) + 0.003 * g("mouthShrugLower", 0) * (1 - q * q)
    arc = np.sqrt(np.clip(1 - q * q, 0, 1)); thin = 0.0030 * np.sqrt(np.clip(1 - q ** 6, 0.03, 1)) * (1 - 0.35 * (g("mouthPressLeft", 0) + g("mouthPressRight", 0)) / 2)
    up = 0.010 * g("mouthFunnel", 0) + 0.006 * g("jawOpen", 0) + 0.005 * g("mouthPucker", 0) + 0.006 * (g("mouthUpperUpLeft", 0) * l + g("mouthUpperUpRight", 0) * r) * 2 - 0.001 * g("mouthRollUpper", 0)
    down = 0.056 * g("jawOpen", 0) + 0.014 * g("mouthFunnel", 0) + 0.006 * g("mouthPucker", 0) + 0.010 * (g("mouthLowerDownLeft", 0) * l + g("mouthLowerDownRight", 0) * r) * 2 - 0.030 * g("mouthClose", 0) - 0.001 * g("mouthRollLower", 0)
    return X, Y + thin + up * arc, Y - thin - np.where(down > 0, down, down) * arc
def mouth(u, v, w): X, top, low = lips(u * 2 - 1, w); return X, low + (top - low) * v
patch(mouth, MOUTHS, 9, 25, 0.0030, MOUTH, "head")
def tongue(u, v, w):
    X, top, low = lips((u * 2 - 1) * 0.62, w); o = np.clip((top - low - 0.008) / 0.03, 0, 1); h = (top - low) * 0.42 * o; return X, low + 0.0035 * o + h * v * np.sqrt(np.clip(1 - (u * 2 - 1) ** 2, 0, 1)), np.where(o < 0.05, -0.004, 0.0)
patch(tongue, MOUTHS, 5, 15, 0.0042, TONGUE, "head")

# ---- textures ---------------------------------------------------------------------------------------------------------
def skin_texture(W=1024, H=512):
    img = Image.new("RGB", (W, H), (236, 190, 120)); a = np.asarray(img, float); yy = np.linspace(0, 1, H)[:, None, None]
    a = a * (1.03 - 0.10 * yy ** 2) + rng.normal(0, 1.2, (H, W, 1)); img = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)); soft = Image.new("L", (W, H), 0); dr = ImageDraw.Draw(soft)
    for _ in range(80):  # freckles, none over the face, which sits at u = 0 and 1
        u, v = rng.random(), 0.12 + 0.8 * rng.random()
        if min(u, 1 - u) < 0.14 and 0.2 < v < 0.75 or abs(u - 0.3) < 0.08 and abs(v - 0.55) < 0.12: continue  # nor where the limbs take their colour
        r = rng.uniform(1.5, 5); s = 1 / max(np.sin(np.pi * v), 0.25); dr.ellipse([u * W - r * s, v * H - r, u * W + r * s, v * H + r], fill=int(rng.uniform(90, 190)))
    for u, v in ((0.36, 0.30), (0.62, 0.55), (0.46, 0.75), (0.75, 0.3)):  # potato eyes
        x, y = u * W, v * H; dr.arc([x - 16, y - 9, x + 16, y + 9], 20, 160, fill=230, width=4)
    return Image.composite(Image.new("RGB", (W, H), (176, 120, 66)), img, soft.filter(ImageFilter.GaussianBlur(1.2)))
def leaf_texture():
    S = 128; a = np.zeros((S, S, 3)); v, u = np.mgrid[0:S, 0:S] / (S - 1); a[:] = (126, 196, 92); vein = np.exp(-((u - 0.5) / 0.025) ** 2) + 0.5 * np.exp(-(((v * 7 + np.abs(u - 0.5) * 5) % 1 - 0.5) / 0.09) ** 2) * (np.abs(u - 0.5) < 0.4)
    a += vein[..., None] * np.array([38, 30, 30]) - (v[..., None] < 0.2) * 14; return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))
def blush_texture():
    S = 64; img = np.zeros((S, S, 4), np.uint8); img[..., :3] = (240, 120, 110); img[..., 3] = (smooth(1 - np.linspace(0, 1, S)) * 150)[:, None]; return Image.fromarray(img)
TEX = [skin_texture(), leaf_texture(), blush_texture()]

# ---- the file ------------------------------------------------------------------------------------------------------------
blob, views, acc = bytearray(), [], []
def view(b, target=None):
    while len(blob) % 4: blob.append(0)
    views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": len(b), **({"target": target} if target else {})}); blob.extend(b); return len(views) - 1
def accessor(a, kind, ctype, target=None, bounds=False):
    i = view(a.tobytes(), target); e = {"bufferView": i, "componentType": ctype, "count": len(a), "type": kind}
    if bounds: e["min"], e["max"] = a.min(0).tolist(), a.max(0).tolist()
    acc.append(e); return len(acc) - 1
def sparse(n, idx, val): acc.append({"componentType": 5126, "count": n, "type": "VEC3", "min": np.minimum(val.min(0), 0).tolist(), "max": np.maximum(val.max(0), 0).tolist(), "sparse": {"count": len(idx), "indices": {"bufferView": view(idx.astype(np.uint16).tobytes()), "componentType": 5123}, "values": {"bufferView": view(val.astype(np.float32).tobytes())}}}); return len(acc) - 1
def write_mesh(m):
    cat = lambda k: np.concatenate([q[k] for q in m.parts]); f32 = lambda a: a.astype(np.float32)
    attr = {"POSITION": accessor(f32(cat("pos")), "VEC3", 5126, 34962, True), "NORMAL": accessor(f32(cat("nrm")), "VEC3", 5126, 34962), "TEXCOORD_0": accessor(f32(cat("uv")), "VEC2", 5126, 34962),
            "JOINTS_0": accessor(cat("j").astype(np.uint8), "VEC4", 5121, 34962), "WEIGHTS_0": accessor(f32(cat("w")), "VEC4", 5126, 34962)}
    names, targets = sorted(m.morph), []
    for name in names:
        dp, dn = np.zeros((m.n, 3)), np.zeros((m.n, 3))
        for start, a, b in m.morph[name]: dp[start:start + len(a)] += a; dn[start:start + len(b)] += b
        idx = np.nonzero(np.abs(dp).max(1) > 1e-6)[0]; targets.append({"POSITION": sparse(m.n, idx, dp[idx]), "NORMAL": sparse(m.n, idx, dn[idx])})
    prims = []
    for mat in sorted({q["mat"] for q in m.parts}):
        t = np.concatenate([q["tri"] for q in m.parts if q["mat"] == mat]).astype(np.uint16).ravel(); prims.append({"attributes": attr, "indices": accessor(t, "SCALAR", 5123, 34963), "material": mat, **({"targets": targets} if targets else {})})
    return {"name": m.name, "primitives": prims, "extras": {"targetNames": names}}, names
meshes = [write_mesh(body), write_mesh(face)]
def lin(*c): return [round(((v / 255) / 12.92 if v <= 10 else (((v / 255) + 0.055) / 1.055) ** 2.4), 4) for v in c]
def mtoon(name, color, shade, tex=None, outline=0.0, unlit=False, alpha="OPAQUE", both=False, rim=(0, 0, 0)):
    pbr = {"baseColorFactor": color + [1.0], "metallicFactor": 0.0, "roughnessFactor": 1.0}; mt = {"specVersion": "1.0", "shadeColorFactor": shade, "shadingShiftFactor": -0.05, "shadingToonyFactor": 0.75, "parametricRimColorFactor": list(rim), "parametricRimFresnelPowerFactor": 3.0}
    if tex is not None: pbr["baseColorTexture"] = {"index": tex}; mt["shadeMultiplyTexture"] = {"index": tex}
    if outline: mt |= {"outlineWidthMode": "worldCoordinates", "outlineWidthFactor": outline, "outlineColorFactor": lin(112, 66, 38), "outlineLightingMixFactor": 0.0}
    m = {"name": name, "pbrMetallicRoughness": pbr, "alphaMode": alpha, "doubleSided": both, "extensions": {"VRMC_materials_mtoon": mt}}
    if unlit: m["extensions"] = {"KHR_materials_unlit": {}}
    return m
materials = [mtoon("Skin", [1, 1, 1], lin(228, 176, 150), 0, 0.0032, rim=(0.10, 0.07, 0.04)), mtoon("Leaf", [1, 1, 1], lin(150, 205, 170), 1, 0.0026, both=True), mtoon("Ink", lin(48, 30, 30), lin(48, 30, 30), unlit=True), mtoon("Shine", [1, 1, 1], [1, 1, 1], unlit=True),
             mtoon("Mouth", lin(104, 38, 40), lin(104, 38, 40), unlit=True), mtoon("Tongue", lin(232, 118, 112), lin(232, 118, 112), unlit=True), mtoon("Blush", [1, 1, 1], [1, 1, 1], 2, unlit=True, alpha="BLEND")]
nodes = []
for name, parent, pos, _ in BONES: nodes.append({"name": name, "translation": [round(float(v), 5) for v in (np.array(pos) - (BP[parent] if parent else 0))]})
for i, (_, parent, _, _) in enumerate(BONES):
    if parent: nodes[BI[parent]].setdefault("children", []).append(i)
ibm = np.tile(np.eye(4, dtype=np.float32), (len(BONES), 1, 1)); ibm[:, 3, :3] = -np.array([b[2] for b in BONES], np.float32)
skin = {"joints": list(range(len(BONES))), "inverseBindMatrices": accessor(ibm.reshape(-1, 16), "MAT4", 5126), "skeleton": 0}
mesh_nodes = []
for i, (m, _) in enumerate(meshes): nodes.append({"name": m["name"], "mesh": i, "skin": 0}); mesh_nodes.append(len(nodes) - 1)
images = []
for im in TEX: b = io.BytesIO(); (im if im.mode == "RGBA" else im.quantize(160, dither=Image.Dither.NONE)).save(b, "PNG", optimize=True); images.append({"bufferView": view(b.getvalue()), "mimeType": "image/png"})
fn = meshes[1][1]
def expr(**w): return {"morphTargetBinds": [{"node": mesh_nodes[1], "index": fn.index(k), "weight": v} for k, v in w.items()], "isBinary": False}
both = lambda k, v: {k + "Left": v, k + "Right": v}
presets = {"happy": expr(**both("eyeBlink", 1.0), **both("mouthSmile", 1.0), jawOpen=0.45, browInnerUp=0.4), "angry": expr(**both("browDown", 1.0), **both("eyeSquint", 0.6), **both("mouthFrown", 0.9)), "sad": expr(browInnerUp=1.0, **both("mouthFrown", 1.0), **both("eyeSquint", 0.35)),
           "relaxed": expr(**both("eyeSquint", 0.9), **both("mouthSmile", 0.7)), "surprised": expr(**both("eyeWide", 1.0), browInnerUp=1.0, **both("browOuterUp", 1.0), mouthFunnel=0.8, jawOpen=0.3), "blink": expr(**both("eyeBlink", 1.0)), "blinkLeft": expr(eyeBlinkLeft=1.0), "blinkRight": expr(eyeBlinkRight=1.0),
           "aa": expr(jawOpen=0.85), "ih": expr(jawOpen=0.2, **both("mouthStretch", 0.8)), "ou": expr(mouthPucker=1.0, jawOpen=0.15), "ee": expr(jawOpen=0.4, **both("mouthStretch", 0.6)), "oh": expr(mouthFunnel=0.9, jawOpen=0.35)}
# The eyes turn about a point 0.3 m behind the face, so one degree is 5 mm on it: this keeps them within their sockets, half an eye wide.
LOOK = {"rangeMap" + k: {"inputMaxValue": 30.0, "outputScale": v} for k, v in (("HorizontalInner", 3.4), ("HorizontalOuter", 3.4), ("VerticalDown", 2.6), ("VerticalUp", 2.6))}
spring = lambda name, bones, k, drag: {"name": name, "joints": [{"node": BI[b], "stiffness": k, "gravityPower": 0.0, "gravityDir": [0, -1, 0], "dragForce": drag, "hitRadius": 0.01} for b in bones]}
gltf = {"asset": {"version": "2.0", "generator": "spudtuber tools/make_spud.py"}, "scene": 0, "scenes": [{"nodes": [0] + mesh_nodes}], "nodes": nodes, "meshes": [m for m, _ in meshes], "skins": [skin], "materials": materials,
        "textures": [{"source": i, "sampler": 0} for i in range(len(images))], "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 33071}], "images": images, "accessors": acc, "bufferViews": views,
        "extensionsUsed": ["VRMC_vrm", "VRMC_springBone", "VRMC_materials_mtoon", "KHR_materials_unlit"],
        "extensions": {"VRMC_vrm": {"specVersion": "1.0", "meta": {"name": "Spud", "authors": ["spudtuber"], "licenseUrl": "https://vrm.dev/licenses/1.0/", "copyrightInformation": "CC0 1.0", "avatarPermission": "everyone", "commercialUsage": "corporation", "creditNotation": "unnecessary", "allowRedistribution": True, "modification": "allowModificationRedistribution"},
                                     "humanoid": {"humanBones": {h: {"node": i} for i, (_, _, _, h) in enumerate(BONES) if h}}, "expressions": {"preset": presets}, "lookAt": {"type": "bone", "offsetFromHeadBone": [0, 0.08, 0.2], **LOOK}},
                       "VRMC_springBone": {"specVersion": "1.0", "springs": [spring("sprout", ["sprout1", "sprout2", "leaf_l1"], 1.6, 0.25), spring("leaf left", ["leaf_l1", "leaf_l2", "leaf_l3"], 0.9, 0.3), spring("leaf right", ["leaf_r1", "leaf_r2", "leaf_r3"], 0.9, 0.3)]}}}
while len(blob) % 4: blob.append(0)
gltf["buffers"] = [{"byteLength": len(blob)}]; js = json.dumps(gltf, separators=(",", ":")).encode(); js += b" " * (-len(js) % 4)
(out / "spud.glb").write_bytes(struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(blob)) + struct.pack("<II", len(js), 0x4E4F534A) + js + struct.pack("<II", len(blob), 0x004E4942) + blob)
print("spud.glb", (out / "spud.glb").stat().st_size, "bytes,", body.n + face.n, "vertices,", len(fn), "face shapes")

# ---- the icon: the same potato, drawn -------------------------------------------------------------------------------------
S = 1024; ic = Image.new("RGBA", (S, S), (0, 0, 0, 0)); dr = ImageDraw.Draw(ic); q = np.linspace(0, 2 * np.pi, 400)
line, fill = (112, 66, 38, 255), (238, 193, 124, 255)
def leaf2(x0, y0, x1, y1, w):
    a, b = np.array([x0, y0], float), np.array([x1, y1], float); s = np.linspace(0, 1, 60); n = np.array([-(b - a)[1], (b - a)[0]]) / np.linalg.norm(b - a); off = (w * np.sin(np.pi * s ** 0.75))[:, None] * n; m = a + s[:, None] * (b - a); dr.polygon([tuple(v) for v in np.concatenate([m + off, (m - off)[::-1]])], fill=(126, 196, 92, 255), outline=line, width=22)
leaf2(512, 250, 800, 95, 85); leaf2(508, 250, 290, 130, 66); dr.line([(510, 330), (510, 235)], fill=line, width=34)
X = 512 + 395 * np.cos(q) * (1 + 0.10 * np.sin(q)); Y = 625 + 355 * np.sin(q); dr.polygon(list(zip(X, Y)), fill=fill, outline=line, width=30)
for x in (-1, 1):
    cx = 512 + x * 150; dr.ellipse([cx - 58, 480, cx + 58, 645], fill=(48, 30, 30, 255)); dr.ellipse([cx - 38, 505, cx + 4, 550], fill=(255, 255, 255, 255)); dr.ellipse([cx + 12, 590, cx + 34, 613], fill=(255, 255, 255, 255)); dr.ellipse([512 + x * 285 - 55, 665, 512 + x * 285 + 55, 725], fill=(240, 150, 120, 255))
dr.chord([440, 620, 584, 780], 0, 180, fill=(104, 38, 40, 255)); dr.chord([475, 710, 549, 785], 190, 350, fill=(232, 118, 112, 255))
ic.resize((256, 256), Image.LANCZOS).save(out / "spud.ico", sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)]); ic.resize((512, 512), Image.LANCZOS).save(out / "icon.png", optimize=True)
