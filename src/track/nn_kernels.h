// nn_kernels.h - the kernels, written once over a small vector type and compiled per instruction set. The including
// file picks AVX2 or AVX, or gets SSE2 / NEON / plain C from the target. Everything here is static.
#include "nn.h"

#if defined(_MSC_VER) && !defined(__clang__)
#define NN_INLINE static __forceinline
#else
#define NN_INLINE static inline __attribute__((always_inline))
#endif

#if defined(NN_USE_AVX2) || defined(NN_USE_AVX)
#define NN_INT_SSE2 1
#include <immintrin.h>
typedef __m256 V;
#define VW 8
#define MR 6  // pixels per tile: 12 sums + 2 weights + 1 input (+ 1 product without FMA) of 16 registers
#define VLOAD(p) _mm256_loadu_ps(p)
#define VSTORE(p, v) _mm256_storeu_ps(p, v)
#define VSET1(x) _mm256_set1_ps(x)
#define VDUP(p) _mm256_broadcast_ss(p)
#define VADD(a, b) _mm256_add_ps(a, b)
#define VSUB(a, b) _mm256_sub_ps(a, b)
#define VMUL(a, b) _mm256_mul_ps(a, b)
#define VMAX(a, b) _mm256_max_ps(a, b)
#if defined(NN_USE_AVX2)
#define VMADD(sum, a, b) _mm256_fmadd_ps(a, b, sum)
#else
#define VMADD(sum, a, b) _mm256_add_ps(sum, _mm256_mul_ps(a, b))
#endif
#define VPRELU(x, s) _mm256_blendv_ps(x, _mm256_mul_ps(x, s), x)
#elif defined(__SSE2__) || defined(_M_X64)
#define NN_INT_SSE2 1
#include <emmintrin.h>
typedef __m128 V;
#define VW 4
#define MR 4
#define VLOAD(p) _mm_loadu_ps(p)
#define VSTORE(p, v) _mm_storeu_ps(p, v)
#define VSET1(x) _mm_set1_ps(x)
#define VDUP(p) _mm_load1_ps(p)
#define VADD(a, b) _mm_add_ps(a, b)
#define VSUB(a, b) _mm_sub_ps(a, b)
#define VMUL(a, b) _mm_mul_ps(a, b)
#define VMAX(a, b) _mm_max_ps(a, b)
#define VMADD(sum, a, b) _mm_add_ps(sum, _mm_mul_ps(a, b))
#define VPRELU(x, s) _mm_add_ps(_mm_max_ps(x, _mm_setzero_ps()), _mm_mul_ps(_mm_min_ps(x, _mm_setzero_ps()), s))
#elif defined(__ARM_NEON) || defined(_M_ARM64)
#include <arm_neon.h>
typedef float32x4_t V;
#define VW 4
#define MR 8
#define VLOAD(p) vld1q_f32(p)
#define VSTORE(p, v) vst1q_f32(p, v)
#define VSET1(x) vdupq_n_f32(x)
#define VDUP(p) vld1q_dup_f32(p)
#define VADD(a, b) vaddq_f32(a, b)
#define VSUB(a, b) vsubq_f32(a, b)
#define VMUL(a, b) vmulq_f32(a, b)
#define VMAX(a, b) vmaxq_f32(a, b)
#define VMADD(sum, a, b) vfmaq_f32(sum, a, b)
#define VPRELU(x, s) vbslq_f32(vcltzq_f32(x), vmulq_f32(x, s), x)
#else
typedef struct { float f[4]; } V;
#define VW 4
#define MR 4
#define NN_V4(e) { V r_; for (int i = 0; i < 4; i++) r_.f[i] = (e); return r_; }
NN_INLINE V VLOAD(const float* p) NN_V4(p[i])
NN_INLINE void VSTORE(float* p, V v) { for (int i = 0; i < 4; i++) p[i] = v.f[i]; }
NN_INLINE V VSET1(float x) NN_V4(x)
NN_INLINE V VDUP(const float* p) NN_V4(*p)
NN_INLINE V VADD(V a, V b) NN_V4(a.f[i] + b.f[i])
NN_INLINE V VSUB(V a, V b) NN_V4(a.f[i] - b.f[i])
NN_INLINE V VMUL(V a, V b) NN_V4(a.f[i] * b.f[i])
NN_INLINE V VMAX(V a, V b) NN_V4(a.f[i] > b.f[i] ? a.f[i] : b.f[i])
NN_INLINE V VMADD(V s, V a, V b) NN_V4(s.f[i] + a.f[i] * b.f[i])
NN_INLINE V VPRELU(V x, V s) NN_V4(x.f[i] < 0 ? x.f[i] * s.f[i] : x.f[i])
#endif

#define NR (2 * VW)

// ---- matrix product ------------------------------------------------------------------------------
// One tile: mr pixels x nv vectors of outputs. mr and nv are constants at every call, so the ifs vanish.
#define EACH_ROW(M) M(0) M(1) M(2) M(3) M(4) M(5) M(6) M(7) M(8) M(9) M(10) M(11)

NN_INLINE void nn_tile(const NnGemm* g, const float* a, const float* w, const float* res, float* out, const int mr,
                       const int nv) {
    const ptrdiff_t as = g->a_stride, rs = g->res_stride, os = g->out_stride;
    const V bias0 = VLOAD(w), bias1 = nv > 1 ? VLOAD(w + VW) : bias0;
    const float* slope = w + nv * VW;
    const int k = g->k;
#define DECLARE(i) V c##i = bias0, d##i = bias1;
    EACH_ROW(DECLARE)
#undef DECLARE
    w += 2 * nv * VW;
    for (int run = 0; run < g->runs; run++) {
        const float* ap = a + run * g->run_stride;
        for (int j = 0; j < k; j++, w += nv * VW) {
            const V w0 = VLOAD(w), w1 = nv > 1 ? VLOAD(w + VW) : w0;
#define MULTIPLY(i) if (mr > i) { const V x = VDUP(ap + j + i * as); c##i = VMADD(c##i, x, w0); \
                                  if (nv > 1) d##i = VMADD(d##i, x, w1); }
            EACH_ROW(MULTIPLY)
#undef MULTIPLY
        }
    }
    if (res) {
#define ADD_RES(i) if (mr > i) { c##i = VADD(c##i, VLOAD(res + i * rs)); \
                                 if (nv > 1) d##i = VADD(d##i, VLOAD(res + i * rs + VW)); }
        EACH_ROW(ADD_RES)
#undef ADD_RES
    }
    if (g->act) {
        const V s0 = VLOAD(slope), s1 = nv > 1 ? VLOAD(slope + VW) : s0;
#define ACTIVATE(i) if (mr > i) { c##i = VPRELU(c##i, s0); if (nv > 1) d##i = VPRELU(d##i, s1); }
        EACH_ROW(ACTIVATE)
#undef ACTIVATE
    }
#define STORE(i) if (mr > i) { VSTORE(out + i * os, c##i); if (nv > 1) VSTORE(out + i * os + VW, d##i); }
    EACH_ROW(STORE)
#undef STORE
}

static void nn_gemm(const NnGemm* g) {
    const int inputs = g->k * g->runs;
    const float* w = g->w;
    for (int o = 0; o < g->oc;) {
        const int nv = g->oc - o >= NR ? 2 : 1; // the last panel may be one vector wide (AVX2 only)
        const float* a = g->a;
        const float* res = g->res && o < g->res_c ? g->res + o : NULL;
        float* out = g->out + o;
        for (int left = g->n; left > 0;) {
            int mr;
#define TILE(m, v) case m: nn_tile(g, a, w, res, out, m, v); break;
            if (nv == 2) {
                // split what is left evenly rather than end on a thin tile
                mr = left >= 2 * MR || left == MR ? MR : (left > MR ? (left + 1) / 2 : left);
                switch (mr) {
                    TILE(1, 2) TILE(2, 2) TILE(3, 2) TILE(4, 2)
#if MR > 4
                    TILE(5, 2) TILE(6, 2)
#endif
#if MR > 6
                    TILE(7, 2) TILE(8, 2)
#endif
                }
            } else {
                mr = left >= 12 ? 12 : (left >= 8 ? 8 : (left >= 4 ? 4 : (left >= 2 ? 2 : 1)));
#if VW == 8
                switch (mr) { TILE(1, 1) TILE(2, 1) TILE(4, 1) TILE(8, 1) TILE(12, 1) }
#endif
            }
#undef TILE
            a += mr * g->a_stride;
            out += mr * g->out_stride;
            if (res) res += mr * g->res_stride;
            left -= mr;
        }
        w += (size_t)(inputs + 2) * nv * VW;
        o += nv * VW;
    }
}

// ---- the rest ------------------------------------------------------------------------------------
static void nn_dw3(const float* const r[3], int px, int step, const float* w, int channels, float* out, int n) {
    for (int c = 0; c < channels; c += VW, w += 9 * VW) {
        const V k0 = VLOAD(w), k1 = VLOAD(w + VW), k2 = VLOAD(w + 2 * VW), k3 = VLOAD(w + 3 * VW),
                k4 = VLOAD(w + 4 * VW), k5 = VLOAD(w + 5 * VW), k6 = VLOAD(w + 6 * VW), k7 = VLOAD(w + 7 * VW),
                k8 = VLOAD(w + 8 * VW);
        const float *a = r[0] + c, *b = r[1] + c, *d = r[2] + c;
        float* o = out + c;
        for (int x = 0; x < n; x++, a += step, b += step, d += step, o += px) {
            V s = VMUL(k0, VLOAD(a));
            s = VMADD(s, k1, VLOAD(a + px));
            s = VMADD(s, k2, VLOAD(a + 2 * px));
            s = VMADD(s, k3, VLOAD(b));
            s = VMADD(s, k4, VLOAD(b + px));
            s = VMADD(s, k5, VLOAD(b + 2 * px));
            s = VMADD(s, k6, VLOAD(d));
            s = VMADD(s, k7, VLOAD(d + px));
            s = VMADD(s, k8, VLOAD(d + 2 * px));
            VSTORE(o, s);
        }
    }
}

static void nn_max2(const float* r0, const float* r1, int channels, float* out, int n) {
    for (int x = 0; x < n; x++, r0 += 2 * channels, r1 += 2 * channels, out += channels)
        for (int c = 0; c < channels; c += VW)
            VSTORE(out + c, VMAX(VMAX(VLOAD(r0 + c), VLOAD(r0 + c + channels)),
                                 VMAX(VLOAD(r1 + c), VLOAD(r1 + c + channels))));
}

NN_INLINE float nn_sum(V v) {
    float f[VW], s = 0;
    VSTORE(f, v);
    for (int i = 0; i < VW; i++) s += f[i];
    return s;
}

static void nn_norm(const float* x, int cols, float eps, const float* gamma, float* out) {
    V sum = VSET1(0.0f), sq = VSET1(0.0f);
    for (int c = 0; c < cols; c += VW) sum = VADD(sum, VLOAD(x + c));
    const V mean = VSET1(nn_sum(sum) / (float)cols);
    for (int c = 0; c < cols; c += VW) {
        const V d = VSUB(VLOAD(x + c), mean);
        sq = VMADD(sq, d, d);
    }
    const V scale = VSET1(1.0f / sqrtf(nn_sum(sq) / (float)cols + eps));
    for (int c = 0; c < cols; c += VW)
        VSTORE(out + c, VMUL(VSUB(VLOAD(x + c), mean), VMUL(scale, VLOAD(gamma + c))));
}

// Positions are rounded to 1/32 pixel and the result to a whole byte value: what OpenCV's warpPerspective does, and
// so what MediaPipe feeds its models.
static void nn_crop_pixel(const NnCrop* c, int fx, int fy, float* out) {
    const int x = fx >> 5, y = fy >> 5, ax = fx & 31, ay = fy & 31;
    const int wt[4] = {(32 - ax) * (32 - ay), ax * (32 - ay), (32 - ax) * ay, ax * ay};
    int sum[3] = {512, 512, 512};
    for (int i = 0; i < 4; i++) {
        int px = x + (i & 1), py = y + (i >> 1);
        if (px < 0 || py < 0 || px >= c->w || py >= c->h) {
            if (c->zero_border) continue;
            px = px < 0 ? 0 : (px >= c->w ? c->w - 1 : px);
            py = py < 0 ? 0 : (py >= c->h ? c->h - 1 : py);
        }
        const uint8_t* p = c->pixels + (ptrdiff_t)py * c->stride + (ptrdiff_t)px * c->bpp;
        for (int j = 0; j < 3; j++) sum[j] += wt[i] * p[j];
    }
    for (int j = 0; j < 3; j++) out[c->bgr ? 2 - j : j] = (float)(sum[j] >> 10) * c->scale + c->offset;
}

#if NN_INT_SSE2 || defined(__ARM_NEON) || defined(_M_ARM64)
// Pixels that lie well inside the image. at and step are x, y in 1/32 pixel with 32 more fraction bits.
NN_INLINE void nn_crop_inside(const NnCrop* c, const int64_t at[2], const int64_t step[2], int n, float* out, const int bpp) {
    int64_t px = at[0], py = at[1];
#if NN_INT_SSE2
    const __m128i zero = _mm_setzero_si128(), half = _mm_set1_epi32(512);
    const __m128 scale = _mm_set1_ps(c->scale), offset = _mm_set1_ps(c->offset);
#else
    const float32x4_t scale = vdupq_n_f32(c->scale), offset = vdupq_n_f32(c->offset);
#endif
    for (int i = 0; i < n; i++, out += 3, px += step[0], py += step[1]) {
        const int fx = (int)(px >> 32), fy = (int)(py >> 32), ax = fx & 31, ay = fy & 31;
        const uint8_t *p = c->pixels + (ptrdiff_t)(fy >> 5) * c->stride + (ptrdiff_t)(fx >> 5) * bpp, *q = p + c->stride;
#if NN_INT_SSE2
        // first between left and right, then between top and bottom; a weight pair is one 32-bit number
        const __m128i wx = _mm_set1_epi32(32 + ax * 0xFFFF), wy = _mm_set1_epi32(32 + ay * 0xFFFF);
        const __m128i t = _mm_loadl_epi64((const __m128i*)(const void*)p), b = _mm_loadl_epi64((const __m128i*)(const void*)q);
        const __m128i t2 = bpp == 3 ? _mm_srli_si128(t, 3) : _mm_srli_si128(t, 4);
        const __m128i b2 = bpp == 3 ? _mm_srli_si128(b, 3) : _mm_srli_si128(b, 4);
        const __m128i top = _mm_madd_epi16(_mm_unpacklo_epi8(_mm_unpacklo_epi8(t, t2), zero), wx);
        const __m128i bot = _mm_madd_epi16(_mm_unpacklo_epi8(_mm_unpacklo_epi8(b, b2), zero), wx);
        const __m128i both = _mm_packs_epi32(top, bot);
        __m128i s = _mm_madd_epi16(_mm_unpacklo_epi16(both, _mm_srli_si128(both, 8)), wy);
        s = _mm_srli_epi32(_mm_add_epi32(s, half), 10);
        if (c->bgr) s = _mm_shuffle_epi32(s, _MM_SHUFFLE(3, 0, 1, 2));
        _mm_storeu_ps(out, _mm_add_ps(_mm_mul_ps(_mm_cvtepi32_ps(s), scale), offset));
#else
        const uint16x8_t t = vmovl_u8(vld1_u8(p)), b = vmovl_u8(vld1_u8(q));
        const uint16x4_t t2 = vget_low_u16(bpp == 3 ? vextq_u16(t, t, 3) : vextq_u16(t, t, 4));
        const uint16x4_t b2 = vget_low_u16(bpp == 3 ? vextq_u16(b, b, 3) : vextq_u16(b, b, 4));
        const uint16x4_t top = vmla_n_u16(vmul_n_u16(vget_low_u16(t), (uint16_t)(32 - ax)), t2, (uint16_t)ax);
        const uint16x4_t bot = vmla_n_u16(vmul_n_u16(vget_low_u16(b), (uint16_t)(32 - ax)), b2, (uint16_t)ax);
        const uint32x4_t s = vmlal_n_u16(vmull_n_u16(top, (uint16_t)(32 - ay)), bot, (uint16_t)ay);
        const float32x4_t v = vfmaq_f32(offset, vcvtq_f32_u32(vrshrq_n_u32(s, 10)), scale);
        if (c->bgr) {
            vst1_f32(out, vrev64_f32(vreinterpret_f32_u32(vext_u32(vreinterpret_u32_f32(vget_low_f32(v)),
                                                                   vreinterpret_u32_f32(vget_high_f32(v)), 1))));
            vst1q_lane_f32(out + 2, v, 0);
        } else {
            vst1q_f32(out, v);
        }
#endif
    }
}
#define NN_CROP_INSIDE 1
#endif

static void nn_crop(const NnCrop* c, double sx, double sy, double dx, double dy, int n, float* out) {
    const double one = 4294967296.0 * 32.0;
    // a crop this far out or this large is nonsense; clamping keeps the numbers below in range
    const double start[2] = {sx, sy}, delta[2] = {dx, dy};
    int64_t at[2], step[2];
    for (int i = 0; i < 2; i++) {
        at[i] = (int64_t)(fmax(fmin(start[i], 1e6), -1e6) * one) + ((int64_t)1 << 31);
        step[i] = (int64_t)(fmax(fmin(delta[i], 1e4), -1e4) * one);
    }
#define CROP_X(i) ((int)((at[0] + step[0] * (i)) >> 32))
#define CROP_Y(i) ((int)((at[1] + step[1] * (i)) >> 32))
    int first = 0, last = n;
#if NN_CROP_INSIDE
    // The pixels that need no edge handling are one stretch of the row. They read 8 bytes, so stay 2 pixels from the
    // right edge, and write 4 floats, so the row's last pixel is not among them.
    const unsigned in_w = c->w > 2 ? (unsigned)(c->w - 2) : 0, in_h = c->h > 1 ? (unsigned)(c->h - 1) : 0;
#define CROP_INSIDE(i) ((unsigned)(CROP_X(i) >> 5) < in_w && (unsigned)(CROP_Y(i) >> 5) < in_h)
    while (first < n && !CROP_INSIDE(first)) first++;
    last = maxi(first, n - 1);
    while (last > first && !CROP_INSIDE(last - 1)) last--;
    const int64_t from[2] = {at[0] + step[0] * first, at[1] + step[1] * first};
    if (c->bpp == 3) nn_crop_inside(c, from, step, last - first, out + 3 * first, 3);
    else nn_crop_inside(c, from, step, last - first, out + 3 * first, 4);
#undef CROP_INSIDE
#else
    last = 0;
#endif
    for (int i = 0; i < first; i++) nn_crop_pixel(c, CROP_X(i), CROP_Y(i), out + 3 * i);
    for (int i = last; i < n; i++) nn_crop_pixel(c, CROP_X(i), CROP_Y(i), out + 3 * i);
#undef CROP_X
#undef CROP_Y
}
