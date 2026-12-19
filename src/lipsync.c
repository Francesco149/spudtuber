// lipsync.c - see lipsync.h. Every 12 ms a 32 ms piece of sound becomes 24 band energies, and a very small neural
// network (trained by tools/lips/train.py on synthetic voices) says which vowel they sound like. How far the mouth opens
// comes from the loudness, measured against the room's own noise and the speaker's own level.
#include "lipsync.h"
#include "lipsync_net.h"
#include "thread.h"

#define MAX_FFT 4096
#define MAX_WIN 3200 // 32 ms at up to 100 kHz

struct LipSync {
    Mutex lock;
    float ring[MAX_WIN];
    int fill, rate;
    float floor_db, top_db, level, v[5], loud;
    double last;
    bool primed;
};

static void fft(float* re, float* im, int n) { // in place, n a power of two
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (int len = 2; len <= n; len <<= 1) {
        float ang = -2 * SPUD_PI / (float)len, wr = cosf(ang), wi = sinf(ang);
        for (int i = 0; i < n; i += len) {
            float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; k++) {
                int a = i + k, b = a + len / 2;
                float xr = re[b] * cr - im[b] * ci, xi = re[b] * ci + im[b] * cr;
                re[b] = re[a] - xr; im[b] = im[a] - xi;
                re[a] += xr; im[a] += xi;
                float t = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = t;
            }
        }
    }
}
static float mel(float hz) { return 1127 * logf(1 + hz / 700); }
float lipsync_features(const float* s, int count, int rate, float out[LIPS_BANDS]) {
    float re[MAX_FFT], im[MAX_FFT];
    int n = 256;
    count = mini(count, MAX_WIN);
    while (n < count) n *= 2;
    float mean = 0, power = 0, prev;
    for (int i = 0; i < count; i++) mean += s[i];
    mean /= (float)maxi(count, 1);
    for (int i = 0; i < count; i++) power += (s[i] - mean) * (s[i] - mean);
    prev = s[0] - mean;
    for (int i = 0; i < count; i++) { // high bands carry the difference between i, e and u but little energy: lift them
        float x = s[i] - mean, w = 0.5f - 0.5f * cosf(2 * SPUD_PI * ((float)i + 0.5f) / (float)count);
        re[i] = (x - 0.95f * prev) * w;
        im[i] = 0;
        prev = x;
    }
    for (int i = count; i < n; i++) re[i] = im[i] = 0;
    fft(re, im, n);
    float lo = mel(90), step = (mel(7200) - lo) / (LIPS_BANDS + 1), hz = (float)rate / (float)n, sum = 0;
    for (int b = 0; b < LIPS_BANDS; b++) {
        float m0 = lo + step * (float)b, acc = 1e-10f;
        for (int k = 1; k < n / 2; k++) {
            float m = (mel((float)k * hz) - m0) / step;
            if (m <= 0) continue;
            if (m >= 2) break;
            acc += (re[k] * re[k] + im[k] * im[k]) * (m < 1 ? m : 2 - m);
        }
        out[b] = logf(acc / (float)count);
        sum += out[b];
    }
    for (int b = 0; b < LIPS_BANDS; b++) out[b] = (out[b] - sum / LIPS_BANDS) * 0.5f;
    return 10 * log10f(power / (float)maxi(count, 1) + 1e-10f);
}

static void classify(const float* x, float p[LIPS_CLASSES]) {
    float h[LIPS_HIDDEN], top = -1e9f, sum = 0;
    for (int i = 0; i < LIPS_HIDDEN; i++) {
        float a = lips_b1[i];
        for (int k = 0; k < LIPS_BANDS; k++) a += lips_w1[i][k] * x[k];
        h[i] = tanhf(a);
    }
    for (int c = 0; c < LIPS_CLASSES; c++) {
        p[c] = lips_b2[c];
        for (int i = 0; i < LIPS_HIDDEN; i++) p[c] += lips_w2[c][i] * h[i];
        top = maxf(top, p[c]);
    }
    for (int c = 0; c < LIPS_CLASSES; c++) sum += p[c] = expf(p[c] - top);
    for (int c = 0; c < LIPS_CLASSES; c++) p[c] /= sum;
}
static void analyse(LipSync* l, int win, float dt) {
    float x[LIPS_BANDS], p[LIPS_CLASSES];
    float db = lipsync_features(l->ring, win, l->rate, x);
    if (!l->primed) { l->primed = true; l->floor_db = clampf(db, -75, -45); l->top_db = -28; }
    // the room: falls quickly to any quieter moment, creeps up slowly; the voice: the other way round
    l->floor_db += (db - l->floor_db) * (db < l->floor_db ? 0.2f : dt * 0.12f);
    l->floor_db = clampf(l->floor_db, -90, -32);
    if (db > l->top_db) l->top_db += (db - l->top_db) * 0.3f; else l->top_db -= dt * 1.0f;
    l->top_db = clampf(l->top_db, l->floor_db + 18, 0);
    float open = clamp01((db - (l->floor_db + 8)) / maxf(l->top_db - 5 - (l->floor_db + 8), 6));
    float target[5] = {0};
    if (open > 0) {
        classify(x, p);
        float voiced = 1 - p[5]; // the sixth class is everything that is no vowel: s, sh, breath, clicks
        for (int i = 0; i < 5; i++) target[i] = p[i] / maxf(voiced, 0.2f) * voiced * powf(open, 0.7f);
    }
    float k = 1 - expf(-dt / 0.03f);
    mutex_lock(&l->lock);
    for (int i = 0; i < 5; i++) l->v[i] += (target[i] - l->v[i]) * k;
    l->loud = open;
    l->last = time_now();
    mutex_unlock(&l->lock);
}

LipSync* lipsync_create(void) {
    LipSync* l = XNEW(LipSync);
    Mutex m = MUTEX_INIT;
    l->lock = m;
    return l;
}
void lipsync_free(LipSync* l) { free(l); }
void lipsync_feed(LipSync* l, const float* s, int count, int rate) {
    if (rate < 8000 || rate > 100000) return;
    if (rate != l->rate) { l->rate = rate; l->fill = 0; l->primed = false; }
    int win = mini(rate * 32 / 1000, MAX_WIN), hop = rate * 12 / 1000;
    while (count > 0) {
        int n = mini(count, win - l->fill);
        memcpy(l->ring + l->fill, s, (size_t)n * sizeof(float));
        l->fill += n;
        s += n;
        count -= n;
        if (l->fill < win) break;
        analyse(l, win, 0.012f);
        memmove(l->ring, l->ring + hop, (size_t)(win - hop) * sizeof(float));
        l->fill = win - hop;
    }
}
void lipsync_get(LipSync* l, float v[5], float* loud) {
    mutex_lock(&l->lock);
    bool fresh = time_now() - l->last < 0.25; // the microphone stopped: close the mouth
    for (int i = 0; i < 5; i++) v[i] = fresh ? l->v[i] : 0;
    *loud = fresh ? l->loud : 0;
    mutex_unlock(&l->lock);
}
