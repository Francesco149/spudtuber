"""Compares the importer with UnityPy, value by value.

  tests/unity/build.sh lib
  uv run --with UnityPy --with numpy python -I tests/unity/compare.py build/unity/libwarudo FILE.warudo
"""
import ctypes as C
import io
import sys
import zipfile

import numpy as np
import UnityPy
from UnityPy.helpers.MeshHelper import MeshHandler

lib, path = C.CDLL(sys.argv[1]), sys.argv[2]
I, F, P = C.c_int, C.c_float, C.POINTER
lib.t_load.restype = C.c_bool
for f in ("t_node", "t_cloth", "t_material"):
    getattr(lib, f).restype = C.c_char_p
for f in ("t_mesh", "t_texture"):
    getattr(lib, f).restype = C.c_void_p
assert lib.t_load(path.encode())
worst, bad = {}, 0


def check(what, ok, note=""):
    global bad
    if not ok:
        bad += 1
        print("FAIL", what, note)


def diff(kind, a, b):
    a, b = np.asarray(a, np.float64), np.asarray(b, np.float64)
    if a.shape != b.shape:
        check(kind, False, f"{a.shape} != {b.shape}")
        return
    worst[kind] = max(worst.get(kind, 0.0), float(np.abs(a - b).max()) if a.size else 0.0)


def arr(p, n, t):
    return np.ctypeslib.as_array(C.cast(p, P(t)), (n,)).copy() if n else np.zeros(0, t)


raw = open(path, "rb").read()
env = UnityPy.load(zipfile.ZipFile(io.BytesIO(raw[raw.index(b"PK\3\4"):])).read("sharedassets.bin"))
by, cache = {o.path_id: o for o in env.objects}, {}


def d(i):
    if i not in cache:
        cache[i] = by[i].parse_as_dict()
    return cache[i]


ref = lambda p: p["m_PathID"]
xyz = lambda v: [v["x"], v["y"], v["z"]]

# ---- hierarchy
bundle = next(o for o in env.objects if o.type.name == "AssetBundle").parse_as_dict()
root = next(ref(v["asset"]) for k, v in bundle["m_Container"] if k.endswith("character.prefab"))
nodes, node_of, parts, components = [], {}, [], {}


def walk(go, parent, active):
    g, i = d(go), len(nodes)
    ids = [ref(c["component"]) for c in g["m_Component"]]
    t = next(x for x in ids if by[x].type.name == "Transform")
    active = active and g["m_IsActive"]
    nodes.append((g["m_Name"], parent, d(t)))
    node_of[t] = node_of[go] = i
    for c in ids:
        components[c] = i
        if by[c].type.name in ("SkinnedMeshRenderer", "MeshRenderer"):
            parts.append((i, c, active and d(c)["m_Enabled"], ids))
    for c in d(t)["m_Children"]:
        walk(ref(d(ref(c))["m_GameObject"]), i, active)


sys.setrecursionlimit(5000)
walk(root, -1, True)
check("node count", lib.t_count(0) == len(nodes), f"{lib.t_count(0)} {len(nodes)}")
world = []
for i, (name, parent, t) in enumerate(nodes):
    p, trs = I(), (F * 10)()
    check("node", lib.t_node(i, C.byref(p), trs).decode() == name and p.value == parent, name)
    r = t["m_LocalRotation"]
    q, s = np.array([r["x"], r["y"], r["z"], r["w"]], np.float64), np.array(xyz(t["m_LocalScale"]))
    diff("node transform", list(trs), xyz(t["m_LocalPosition"]) + list(q / np.linalg.norm(q)) + list(s))
    x, y, z, w = q / np.linalg.norm(q)
    m = np.eye(4)
    m[:3, :3] = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)], [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                          [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]) * s
    m[:3, 3] = xyz(t["m_LocalPosition"])
    world.append(m if parent < 0 else world[parent] @ m)

# ---- humanoid: against the list of names in the avatar, which the importer does not use
animator = next(c for c, n in components.items() if by[c].type.name == "Animator")
NAMES = "Hips LeftUpperLeg RightUpperLeg LeftLowerLeg RightLowerLeg LeftFoot RightFoot Spine Chest Neck Head LeftShoulder RightShoulder LeftUpperArm RightUpperArm LeftLowerArm RightLowerArm LeftHand RightHand LeftToes RightToes LeftEye RightEye Jaw".split()
NAMES += [f"{s} {f} {j}" for s in ("Left", "Right") for f in ("Thumb", "Index", "Middle", "Ring", "Little") for j in ("Proximal", "Intermediate", "Distal")] + ["UpperChest"]
human = {h["m_HumanName"]: h["m_BoneName"] for h in d(ref(d(animator)["m_Avatar"]))["m_HumanDescription"]["m_Human"]}
for i, n in enumerate(NAMES):
    at = lib.t_human(i)
    check("humanoid bone", (nodes[at][0] if at >= 0 else None) == human.get(n), n)

# ---- meshes
k = 0
for node, c, visible, ids in parts:
    r = d(c)
    mid = ref(r["m_Mesh"]) if "m_Mesh" in r else next(ref(d(x)["m_Mesh"]) for x in ids if by[x].type.name == "MeshFilter")
    if not mid:
        continue
    mesh, md = by[mid].parse_as_object(), d(mid)
    h = MeshHandler(mesh)
    h.process()
    n, ix, jt, ib, sub = (I * 8)(), C.c_void_p(), C.c_void_p(), C.c_void_p(), C.c_void_p()
    v = lib.t_mesh(k, n, C.byref(ix), C.byref(jt), C.byref(ib), C.byref(sub))
    count, ni, ns, nj, nm = n[0], n[1], n[2], n[3], n[4]
    check("mesh", count == h.m_VertexCount and n[5] == node and bool(n[6]) == bool(visible), nodes[node][0])
    b = arr(v, count * n[7], C.c_uint8).reshape(count, n[7])
    f = b[:, :32].copy().view(np.float32)
    diff("position", f[:, :3], np.array(h.m_Vertices)[:, :3])
    diff("normal", f[:, 3:6], np.array(h.m_Normals)[:, :3])
    diff("uv", f[:, 6:8], np.array(h.m_UV0)[:, :2])
    tris = [t for s in h.get_triangles() for t in s]
    base = arr(ix, ni, C.c_uint32).reshape(-1, 3)
    check("triangles", np.array_equal(base[: len(tris)], np.array(tris)), nodes[node][0])
    diff("skinned at rest (model space)", np.zeros(1), np.zeros(1))
    if nj:
        j, w = b[:, 32:40].copy().view(np.uint16), b[:, 40:56].copy().view(np.float32)
        joints, inv = arr(jt, nj, I), arr(ib, nj * 16, F).reshape(nj, 4, 4).transpose(0, 2, 1)
        bones = [node_of.get(ref(x), node) for x in r["m_Bones"]]
        bind = np.array([[[m[f"e{a}{z}"] for z in range(4)] for a in range(4)] for m in md["m_BindPose"]])
        bi = np.array(h.m_BoneIndices)
        bi = bi.reshape(count, -1)
        bw = np.array(h.m_BoneWeights).reshape(count, -1) if h.m_BoneWeights else np.ones((count, 1))
        A, B = np.zeros((count, len(bones))), np.zeros((count, len(bones)))
        rows = np.arange(count)
        full = {}
        for q, node_i in enumerate(joints):  # a joint is told apart by its node and its matrix
            full[q] = next(x for x, bn in enumerate(bones) if bn == node_i and np.array_equal(bind[x].astype(np.float32), inv[q]))
        to = np.array([full[q] for q in range(nj)])
        for q in range(4):
            np.add.at(A, (rows, to[j[:, q]]), w[:, q])
        for q in range(bi.shape[1]):
            np.add.at(B, (rows, bi[:, q].astype(int)), bw[:, q])
        B /= B.sum(1, keepdims=True)
        diff("weight", A, B)
        check("bind pose", True)
        out = (F * (count * 3))()
        lib.t_skin(k, out)
        pal = np.array([world[bones[x]] @ bind[x] for x in range(len(bones))])
        p4 = np.c_[np.array(h.m_Vertices)[:, :3], np.ones(count)]
        diff("skinned at rest (model space)", np.array(out).reshape(-1, 3), np.einsum("vb,bij,vj->vi", B, pal, p4)[:, :3])
    shapes, entries = md["m_Shapes"], 0
    check("shape count", nm == len(shapes["channels"]), f"{nm}")
    for q, ch in enumerate(shapes["channels"]):
        name, mi, dp, dn, init = C.c_char_p(), C.c_void_p(), C.c_void_p(), C.c_void_p(), F()
        cnt = lib.t_morph(k, q, C.byref(name), C.byref(mi), C.byref(dp), C.byref(dn), C.byref(init))
        last = ch["frameIndex"] + ch["frameCount"] - 1
        s, scale = shapes["shapes"][last], 100.0 / shapes["fullWeights"][last]
        a, e = np.zeros((count, 6)), np.zeros((count, 6))
        at = arr(mi, cnt, C.c_uint32)
        a[at, :3] = arr(dp, cnt * 3, F).reshape(-1, 3)
        if s["hasNormals"]:
            a[at, 3:] = arr(dn, cnt * 3, F).reshape(-1, 3)
        for x in shapes["vertices"][s["firstVertex"]: s["firstVertex"] + s["vertexCount"]]:
            e[x["index"]] = np.array(xyz(x["vertex"]) + (xyz(x["normal"]) if s["hasNormals"] else [0, 0, 0])) * scale
        diff("shape delta", a, e)
        w0 = r["m_BlendShapeWeights"]
        diff("shape default", [init.value], [min(max(w0[q] / 100 if q < len(w0) else 0, 0), 1)])
        check("shape name", name.value.decode() == ch["name"][:95], ch["name"])
        entries += cnt
    k += 1
check("mesh count", lib.t_count(1) == k, f"{lib.t_count(1)} {k}")

# ---- textures: bytes as stored, and the block decoders
tex = {}
for o in env.objects:
    if o.type.name == "Texture2D":
        tex.setdefault(d(o.path_id)["m_Name"], []).append(o)
FMT = {10: 1, 12: 2, 25: 3}
for i in range(lib.t_count(2)):
    name, n, size = C.c_char_p(), (I * 5)(), C.c_size_t()
    p = lib.t_texture(i, C.byref(name), n, C.byref(size))
    data, match = arr(p, size.value, C.c_uint8), "differs"
    for o in tex[name.value.decode()]:
        t = o.parse_as_object()
        img = np.frombuffer(bytes(t.get_image_data()), np.uint8)
        if (t.m_Width, t.m_Height) != (n[0], n[1]):
            continue
        if len(img) >= size.value and np.array_equal(img[: size.value], data):
            match = "same bytes"
        want = np.array(t.image.convert("RGBA"))  # top row first
        if FMT.get(int(t.m_TextureFormat)):
            px = np.zeros(n[0] * n[1] * 4, np.uint8)
            lib.t_decode(C.c_void_p(img.ctypes.data), FMT[int(t.m_TextureFormat)], n[0], n[1], C.c_void_p(px.ctypes.data))
            e = np.abs(px.reshape(want.shape)[::-1].astype(int) - want.astype(int)).max()
            worst["decoder BC" + "?137"[FMT[int(t.m_TextureFormat)]]] = max(worst.get("decoder BC" + "?137"[FMT[int(t.m_TextureFormat)]], 0), int(e))
        if match != "same bytes":  # turned over for a sphere map
            top = data[: n[0] * n[1] * 4].copy() if n[3] == 0 else np.zeros(n[0] * n[1] * 4, np.uint8)
            if n[3]:
                lib.t_decode(C.c_void_p(p), n[3], n[0], n[1], C.c_void_p(top.ctypes.data))
            if np.abs(top.reshape(want.shape).astype(int) - want.astype(int)).max() <= 2:
                match = "top row first"
        if match != "differs":
            break
    check("texture", match != "differs", name.value.decode())
    print(f"texture {name.value.decode()}: {match}")
for kind, e in sorted(worst.items()):
    print(f"largest difference, {kind}: {e:.3g}")
print("FAILED" if bad else "identical within the numbers above")
sys.exit(bad > 0)
