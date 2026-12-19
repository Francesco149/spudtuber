# /// script
# requires-python = ">=3.11"
# dependencies = ["tflite", "numpy"]
# ///
"""Turns MediaPipe's face_landmarker.task into assets/face.spud, the one file src/track loads.

    uv run --script tools/track/convert.py face_landmarker.task assets/face.spud

The bundle holds three float16 TFLite models and the canonical face. The convolution graphs are fused here into
three operations, so the C side has no graph optimiser; weights stay float16 and lie in the order they are used.

File (little endian): u32 magic 'SPFT', version, total size, crc32 of everything after this 16-byte header;
two graphs (detector, landmarks), the blendshape mixer, the face geometry, then nothing.
  graph:  u32 tensors, ops, outputs, weights; tensors x i32[3] h,w,c (0 is the input); ops x i32[10]
          kind, x, res, out, k, stride, pad, mid, act, 0; outputs x i32; weights x f16 (padded to 4 bytes)
  mixer:  u32 weights; f16 ...   (shapes are fixed, see nn.c)
  face:   u32 n; n x f32[3] canonical positions (cm); n x f32 Procrustes weights
Weights of an op:
  CONV   W[out][k][k][in] bias[out] (slope[out] when act == 2)
  BLOCK  (mid > 0: squeeze 1x1 W[mid][in] bias[mid] slope[mid]) depthwise [3][3][d] bias[d], 1x1 W[out][d] bias[out]
         (slope[out] when act == 2); out = act(pointwise(depthwise(squeeze(x))) + res), res zero-padded in channels
  POOL   none (2x2 max, stride 2)
"""
import struct
import sys
import zipfile
import zlib

import numpy as np
import tflite

CONV, BLOCK, POOL = 0, 1, 2
NONE, RELU, PRELU = 0, 1, 2
OPS = {getattr(tflite.BuiltinOperator, k): k for k in dir(tflite.BuiltinOperator) if k.isupper()}
OPTIONS = {"CONV_2D": tflite.Conv2DOptions, "DEPTHWISE_CONV_2D": tflite.DepthwiseConv2DOptions,
           "MAX_POOL_2D": tflite.Pool2DOptions}


class Op:
    def __init__(self, kind, ins, outs, opt):
        self.kind, self.ins, self.out, self.opt = kind, ins, outs[0], opt


class Model:
    """A TFLite file as a list of ops; constants that pass through DEQUANTIZE are resolved to their float16 data."""

    def __init__(self, data):
        self.m = tflite.Model.GetRootAs(data, 0)
        self.g = self.m.Subgraphs(0)
        self.alias, self.ops, self.users, self.maker = {}, [], {}, {}
        for i in range(self.g.OperatorsLength()):
            o = self.g.Operators(i)
            code = self.m.OperatorCodes(o.OpcodeIndex())
            kind = OPS[max(code.BuiltinCode(), code.DeprecatedBuiltinCode())]
            ins, outs = [int(x) for x in o.InputsAsNumpy()], [int(x) for x in o.OutputsAsNumpy()]
            if kind == "DEQUANTIZE":
                self.alias[outs[0]] = ins[0]
                continue
            opt = None
            if kind in OPTIONS:
                opt, raw = OPTIONS[kind](), o.BuiltinOptions()
                opt.Init(raw.Bytes, raw.Pos)
            op = Op(kind, ins, outs, opt)
            self.ops.append(op)
            self.maker[op.out] = op
            for t in ins:
                self.users.setdefault(t, []).append(op)

    def shape(self, t):
        g = self.g.Tensors(t)
        return [int(g.Shape(i)) for i in range(g.ShapeLength())]

    def const(self, t):
        t = self.alias.get(t, t)
        raw = self.m.Buffers(self.g.Tensors(t).Buffer()).DataAsNumpy()
        kind = {tflite.TensorType.FLOAT16: "<f2", tflite.TensorType.FLOAT32: "<f4"}[self.g.Tensors(t).Type()]
        a = np.frombuffer(raw.tobytes(), kind).reshape(self.shape(t))
        half = a.astype("<f2")
        assert np.array_equal(half.astype("<f4"), a.astype("<f4")), "a constant does not fit float16"
        return half

    def only_user(self, t):
        u = self.users.get(t, [])
        return u[0] if len(u) == 1 else None


def same_pad(size, k, stride):
    """TensorFlow's SAME padding before the first row or column."""
    out = (size + stride - 1) // stride
    return max((out - 1) * stride + k - size, 0) // 2


def convert_graph(m, outputs):
    need, todo = set(), list(outputs)   # ops an output depends on; the rest (the tongue score) is dropped
    while todo:
        op = m.maker.get(todo.pop())
        if op and op.out not in need:
            need.add(op.out)
            todo += op.ins

    tensors, index, ops, weights, done = [], {}, [], [], set()

    def tensor(t):
        if t not in index:
            _, h, w, c = m.shape(t)
            index[t] = len(tensors)
            tensors.append((h, w, c))
        return index[t]

    def activation(t):
        """(act, slopes, tensor after it) of the op that follows t."""
        u = m.only_user(t)
        if u and u.kind == "RELU":
            return RELU, [], u
        if u and u.kind == "PRELU":
            return PRELU, [m.const(u.ins[1])], u
        return NONE, [], None

    def emit_pool(op):
        assert op.opt.FilterHeight() == op.opt.FilterWidth() == op.opt.StrideH() == op.opt.StrideW() == 2
        ops.append((POOL, tensor(op.ins[0]), -1, tensor(op.out), 2, 2, 0, 0, NONE, 0))
        done.add(op.out)

    tensor(int(m.g.InputsAsNumpy()[0]))
    for op in m.ops:
        if op.out not in need or op.out in done:
            continue
        if op.kind == "MAX_POOL_2D":
            emit_pool(op)
            continue
        if op.kind in ("PAD", "RELU", "PRELU", "ADD", "RESHAPE", "CONCATENATION"):
            assert op.kind in ("PAD",) or op.out in done, f"unfused {op.kind}"
            continue
        x, dw, squeeze, mid = op.ins[0], None, [], 0
        if op.kind == "CONV_2D":
            act, slopes, act_op = activation(op.out)
            end = act_op.out if act_op else op.out
            user = m.only_user(end)
            if user and user.kind == "DEPTHWISE_CONV_2D" and m.shape(op.ins[1])[1] == 1:
                assert act == PRELU
                w = m.const(op.ins[1])
                squeeze, mid, dw = [w, m.const(op.ins[2]), *slopes], w.shape[0], user
                done |= {op.out, end}
            else:
                w, (_, h, wd, _) = m.const(op.ins[1]), m.shape(x)
                k, s = w.shape[1], op.opt.StrideH()
                assert k == w.shape[2] and s == op.opt.StrideW() and h == wd
                pad = same_pad(h, k, s) if op.opt.Padding() == tflite.Padding.SAME else 0
                ops.append((CONV, tensor(x), -1, tensor(end), k, s, pad, 0, act, 0))
                weights += [w, m.const(op.ins[2]), *slopes]
                done |= {op.out, end}
                continue
        elif op.kind == "DEPTHWISE_CONV_2D":
            dw = op
        assert dw, f"unexpected {op.kind}"
        k = m.const(dw.ins[1])
        assert k.shape[1:3] == (3, 3) and dw.opt.Padding() == tflite.Padding.SAME
        point = m.only_user(dw.out)
        add = m.only_user(point.out)
        assert point.kind == "CONV_2D" and m.shape(point.ins[1])[1] == 1 and add.kind == "ADD"
        res = next(t for t in add.ins if t != point.out)
        if res in m.maker and m.maker[res].kind == "PAD":   # widening shortcut: zeros in the new channels
            pad = m.maker[res]
            t = m.alias.get(pad.ins[1], pad.ins[1])
            amount = np.frombuffer(m.m.Buffers(m.g.Tensors(t).Buffer()).DataAsNumpy().tobytes(), "<i4").reshape(4, 2)
            assert not amount[:3].any() and amount[3, 0] == 0
            res = pad.ins[0]
        if res in m.maker and m.maker[res].kind == "MAX_POOL_2D" and res not in done:
            emit_pool(m.maker[res])   # the file lists it after the depthwise step
        act, slopes, act_op = activation(add.out)
        s = dw.opt.StrideH()
        ops.append((BLOCK, tensor(x), tensor(res), tensor(act_op.out), 3, s, same_pad(m.shape(dw.ins[0])[1], 3, s), mid,
                    act, 0))
        weights += [*squeeze, k, m.const(dw.ins[2]), m.const(point.ins[1]), m.const(point.ins[2]), *slopes]
        done |= {dw.out, point.out, add.out, act_op.out}

    flat = np.concatenate([w.ravel() for w in weights]).astype("<f2")
    out = struct.pack("<4I", len(tensors), len(ops), len(outputs), len(flat))
    out += b"".join(struct.pack("<3i", *t) for t in tensors) + b"".join(struct.pack("<10i", *o) for o in ops)
    out += struct.pack(f"<{len(outputs)}i", *(index[t] for t in outputs))
    return out + pad4(flat.tobytes())


def convert_mixer(m):
    """The blendshape model is an MLP-Mixer: 146 points -> 97 tokens of 64 -> 4 x (token MLP, channel MLP) -> 52."""
    convs = [o for o in m.ops if o.kind == "CONV_2D"]
    scale = next(m.const(o.ins[1]) for o in m.ops if o.kind == "MUL" and o.ins[1] in m.alias)
    token = next(m.const(o.ins[0]) for o in m.ops if o.kind == "CONCATENATION")
    eps = next(m.const(o.ins[1]) for o in m.ops if o.kind == "ADD" and o.ins[1] in m.alias)
    gammas = [m.const(o.ins[1]) for o in m.ops if o.kind == "MUL" and o.ins[1] in m.alias][1:]
    assert len(convs) == 19 and len(gammas) == 8
    wb = [[m.const(c.ins[1]), m.const(c.ins[2])] for c in convs]
    parts = [scale, eps, token, *wb[0], *wb[1]]
    for i in range(8):
        parts += [gammas[i], *wb[2 + 2 * i], *wb[3 + 2 * i]]
    parts += wb[18]
    flat = np.concatenate([p.ravel() for p in parts]).astype("<f2")
    print("mixer", [p.shape for p in parts[:12]], float(scale), float(eps))
    return struct.pack("<I", len(flat)) + pad4(flat.tobytes())


def fields(b):
    """Minimal protobuf reader: yields (field, wire type, value)."""
    i = 0

    def varint():
        nonlocal i
        v = s = 0
        while True:
            c = b[i]
            i += 1
            v |= (c & 127) << s
            s += 7
            if c < 128:
                return v

    while i < len(b):
        key = varint()
        kind = key & 7
        if kind == 0:
            v = varint()
        else:
            n = varint() if kind == 2 else {1: 8, 5: 4}[kind]
            v = b[i:i + n]
            i += n
        yield key >> 3, kind, v


def convert_face(b):
    mesh = next(v for f, _, v in fields(b) if f == 1)
    vertices = b"".join(v for f, _, v in fields(mesh) if f == 3)   # packed or not, the floats follow each other
    v = np.frombuffer(vertices, "<f4").reshape(-1, 5)[:, :3]       # x y z u v
    weights = np.zeros(len(v), "<f4")
    for f, _, ref in fields(b):
        if f == 2:
            r = {a: c for a, _, c in fields(ref)}
            weights[r.get(1, 0)] = struct.unpack("<f", r[2])[0]
    print("face", v.shape, np.count_nonzero(weights), "weighted; input source", [v for f, _, v in fields(b) if f == 3])
    return struct.pack("<I", len(v)) + v.tobytes() + weights.tobytes()


def pad4(b):
    return b + b"\0" * (-len(b) % 4)


def main():
    with zipfile.ZipFile(sys.argv[1]) as z:
        det, lm, bs = (Model(z.read(f"face_{n}.tflite")) for n in ("detector", "landmarks_detector", "blendshapes"))
        face = z.read("geometry_pipeline_metadata_landmarks.binarypb")
    # detector: the four head tensors behind the two concatenations: scores 16x16, 8x8, then boxes 16x16, 8x8
    cats = [o for o in det.ops if o.kind == "CONCATENATION"]
    cats.sort(key=lambda o: det.shape(o.out)[-1])
    heads = [det.maker[t].ins[0] for o in cats for t in o.ins]
    lm_out = [int(t) for t in lm.g.OutputsAsNumpy()][:2]           # 478 x (x, y, z), then the face score
    body = convert_graph(det, heads) + convert_graph(lm, lm_out) + convert_mixer(bs) + convert_face(face)
    with open(sys.argv[2], "wb") as f:
        f.write(struct.pack("<4sIII", b"SPFT", 1, 16 + len(body), zlib.crc32(body)) + body)
    print(sys.argv[2], 16 + len(body), "bytes")


main()
