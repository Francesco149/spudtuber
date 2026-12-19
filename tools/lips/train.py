# /// script
# requires-python = ">=3.10"
# dependencies = ["numpy"]
# ///
"""Trains the vowel classifier in src/lipsync_net.h on macOS' built-in speech voices.

  uv run --script tools/lips/train.py WORKDIR     (macOS only; WORKDIR keeps the recordings between runs)

Languages with five plain vowels read "a, ma, la, ta, sa" and so on; loud frames are the vowel, hissing frames the
"no vowel" class. Features come from the C code itself, so training and program cannot drift apart. Whole voices are held
out for the score.
"""
import ctypes, pathlib, re, subprocess, sys, wave
from concurrent.futures import ThreadPoolExecutor
import numpy as np

root = pathlib.Path(__file__).resolve().parents[2]
work = pathlib.Path(sys.argv[1]); work.mkdir(parents=True, exist_ok=True)
V = "aiueo"
ROWS = {"ja": ["あー、まー、らー、たー、さー、かー", "いー、みー、りー、ちー、しー、きー", "うー、むー、るー、つー、すー、くー", "えー、めー、れー、てー、せー、けー", "おー、もー、ろー、とー、そー、こー"],
        "ko": ["아, 마, 라, 타, 사, 가", "이, 미, 리, 티, 시, 기", "우, 무, 루, 투, 수, 구", "에, 메, 레, 테, 세, 게", "오, 모, 로, 토, 소, 고"],
        "el": ["α, μα, λα, τα, σα, κα", "ι, μι, λι, τι, σι, κι", "ου, μου, λου, του, σου, κου", "ε, με, λε, τε, σε, κε", "ο, μο, λο, το, σο, κο"]}
for lang in ("es", "it", "pt", "id", "fi", "ro", "pl", "cs", "sk", "hr", "tr"):
    ROWS[lang] = [", ".join(c + v for c in ("", "m", "l", "t", "s", "p")) for v in V]

voices = []
for line in subprocess.run(["say", "-v", "?"], capture_output=True, text=True).stdout.splitlines():
    m = re.match(r"(.+?)\s+([a-z]{2})_[A-Z]{2}\s+#", line)
    if m and m[2] in ROWS and (m[1], m[2]) not in voices: voices.append((m[1], m[2]))

def speak(job):
    (voice, lang), k = job
    f = work / (re.sub(r"\W+", "_", f"{voice}_{lang}") + f"_{V[k]}.wav")
    if not f.exists():
        subprocess.run(["say", "-v", voice, "-r", "130", "-o", str(f), "--data-format=LEI16@22050", ROWS[lang][k]], capture_output=True, timeout=60)
    return voice, k, f
with ThreadPoolExecutor(4) as ex: files = list(ex.map(speak, [(v, k) for v in voices for k in range(5)]))

net = root / "src/lipsync_net.h"
if not net.exists():  # the C file needs some weights to compile
    net.write_text("#define LIPS_HIDDEN 1\n#define LIPS_CLASSES 6\nstatic const float lips_w1[1][24],lips_b1[1],lips_w2[6][1],lips_b2[6];\n")
lib = work / "lips.dylib"
subprocess.run(["clang", "-O2", "-w", "-dynamiclib", "-o", str(lib), str(root / "src/lipsync.c"), str(root / "src/base.c")], check=True)
feat = ctypes.CDLL(str(lib)).lipsync_features
feat.restype = ctypes.c_float
feat.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_void_p]
rng = np.random.default_rng(1)

def features(x, rate):
    win, hop = rate * 32 // 1000, rate * 12 // 1000
    x = np.ascontiguousarray(x, np.float32)
    out, db = [], []
    buf = np.zeros(24, np.float32)
    for i in range(0, len(x) - win, hop):
        db.append(feat(x[i:].ctypes.data, win, rate, buf.ctypes.data)); out.append(buf.copy())
    return np.array(out), np.array(db)

def colour(x, rate):  # another microphone and room: a gentle random equaliser plus noise
    f = np.fft.rfft(x); hz = np.fft.rfftfreq(len(x), 1 / rate)
    pts = rng.uniform(-6, 6, 6); gain = np.interp(np.log2(hz + 50), np.linspace(np.log2(60), np.log2(9000), 6), pts)
    y = np.fft.irfft(f * 10 ** (gain / 20), len(x))
    level = np.sqrt(np.mean(y ** 2)) + 1e-6
    noise = np.cumsum(rng.normal(size=len(y))); noise -= np.convolve(noise, np.ones(200) / 200, "same")
    mix = rng.uniform(0, 1); n = mix * rng.normal(size=len(y)) + (1 - mix) * noise / (noise.std() + 1e-9)
    return (y + n * level * 10 ** (-rng.uniform(12, 45) / 20)).astype(np.float32)

def one(job):  # all training rows of one recording
    voice, k, f = job
    global rng
    rng = np.random.default_rng(abs(hash((voice, k))) % 2**32)
    X, Y = [], []
    try:
        with wave.open(str(f)) as w: rate, raw = w.getframerate(), np.frombuffer(w.readframes(w.getnframes()), np.int16).astype(np.float32) / 32768
    except Exception: return voice, X, Y
    if len(raw) < 4000 or np.abs(raw).max() < 0.01: return voice, X, Y
    clean, db = features(raw, rate)
    near = np.array([db[max(0, i - 25):i + 26].max() for i in range(len(db))])  # the loudest moment of the same syllable
    loud = (db > near - 5) & (db > db.max() - 14)
    inner = loud & np.roll(loud, 1) & np.roll(loud, -1)  # without the edges, where the mouth is still on its way
    hiss = (db > db.max() - 32) & (clean[:, 18:].mean(1) - clean[:, 2:10].mean(1) > 1.2)
    for copy in range(4):  # the same voice with longer and shorter throats, through other microphones
        r = rate if copy == 0 else int(rate * rng.uniform(0.88, 1.2))
        fx, _ = features(raw if copy == 0 else colour(raw, rate), r)
        idx = np.minimum((np.arange(len(fx)) * len(clean) / len(fx)).astype(int), len(clean) - 1)
        lab = np.full(len(fx), -1); lab[inner[idx]] = k; lab[hiss[idx] & ~loud[idx]] = 5
        X.append(fx[lab >= 0]); Y.append(lab[lab >= 0])
    return voice, X, Y

if __name__ != "__main__": raise SystemExit
import multiprocessing
X, Y, G = [], [], []
with multiprocessing.get_context("fork").Pool(6) as pool:
    for voice, x, y in pool.imap_unordered(one, files, 8):
        X += x; Y += y; G += [voice.split(" ")[0]] * sum(map(len, y))
for _ in range(60):  # breath, keys, fans
    n = colour(rng.normal(size=22050).astype(np.float32) * 0.05, 22050); fx, _ = features(n, 22050)
    X.append(fx[::4]); Y.append(np.full(len(fx[::4]), 5)); G += ["noise"] * len(fx[::4])
X, Y, G = np.concatenate(X), np.concatenate(Y), np.array(G)
print(f"{len(voices)} voices, {len(X)} frames, per class {np.bincount(Y)}")

H = 32
def train(X, Y, steps=2200, seed=0):
    r = np.random.default_rng(seed)
    P = [r.normal(0, 0.15, (H, 24)), np.zeros(H), r.normal(0, 0.15, (6, H)), np.zeros(6)]
    M = [np.zeros_like(p) for p in P]; S = [np.zeros_like(p) for p in P]
    weight = 1 / np.bincount(Y, minlength=6).clip(1); pick = weight[Y] / weight[Y].sum(); cdf = np.cumsum(pick)
    for t in range(1, steps + 1):
        i = np.searchsorted(cdf, r.random(512)).clip(0, len(Y) - 1); x, y = X[i] + r.normal(0, 0.12, (512, 24)), Y[i]
        h = np.tanh(x @ P[0].T + P[1]); o = h @ P[2].T + P[3]; e = np.exp(o - o.max(1, keepdims=True)); q = e / e.sum(1, keepdims=True)
        target = np.full_like(q, 0.02); target[np.arange(512), y] = 0.9; d = (q - target) / 512; dh = (d @ P[2]) * (1 - h * h)
        grads = [dh.T @ x + 1e-5 * P[0], dh.sum(0), d.T @ h + 1e-5 * P[2], d.sum(0)]; lr = 0.004 * (1 - t / steps) + 2e-4
        for p, g, m, s in zip(P, grads, M, S): m += 0.1 * (g - m); s += 0.001 * (g * g - s); p -= lr * (m / (1 - 0.9 ** t)) / (np.sqrt(s / (1 - 0.999 ** t)) + 1e-8)
    return P
def predict(P, X): return (np.tanh(X @ P[0].T + P[1]) @ P[2].T + P[3]).argmax(1)

names = sorted(set(G) - {"noise"}); rng.shuffle(names); held = set(names[::4]); test = np.isin(G, list(held))
P = train(X[~test], Y[~test]); got = predict(P, X[test]); truth = Y[test]
conf = np.zeros((6, 6), int); np.add.at(conf, (truth, got), 1)
print("held-out voices:", ", ".join(sorted(held))); print("accuracy %.1f%%" % (100 * (got == truth).mean()))
for c in range(6): print("  ", (V + "-")[c], " ".join(f"{100 * v / max(conf[c].sum(), 1):5.1f}" for v in conf[c]))
P = train(X, Y, 3500)
def arr(name, a): a = np.atleast_2d(a) if a.ndim == 1 and name in ("w",) else a; return f"static const float lips_{name}" + "".join(f"[{n}]" for n in a.shape) + " = {" + ",".join("{" + ",".join(f"{v:.4g}f" if "." in f"{v:.4g}" or "e" in f"{v:.4g}" else f"{v:.4g}.0f" for v in row) + "}" for row in a) + "};" if a.ndim == 2 else f"static const float lips_{name}[{len(a)}] = {{" + ",".join(f"{v:.4g}f" if "." in f"{v:.4g}" or "e" in f"{v:.4g}" else f"{v:.4g}.0f" for v in a) + "};"
net.write_text("// lipsync_net.h - written by tools/lips/train.py, do not edit\n#define LIPS_HIDDEN %d\n#define LIPS_CLASSES 6 // a i u e o, none\n" % H + "\n".join([arr("w1", P[0]), arr("b1", P[1]), arr("w2", P[2]), arr("b2", P[3])]) + "\n")
print("wrote", net)
