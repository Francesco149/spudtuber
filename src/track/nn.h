// nn.h - the small neural network runner behind face_track: just the operations MediaPipe's face models need,
// fused by tools/track/convert.py, on the CPU with SSE2, AVX, AVX2+FMA or NEON kernels picked at runtime.
// Tensors are float32, height x width x channels, with the channel stride rounded up to 8 (padding holds zeros).
#pragma once
#include "../base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NN_PAD_C(c) (((c) + 7) & ~7)

// ---- kernels -------------------------------------------------------------------------------------
// out[p][o] = act(bias[o] + sum a[p][i] * w[o][i] + res[p][o]) for n pixels. The inputs of a pixel are `runs` runs
// of k floats, run_stride apart (one run for a 1x1 convolution, k rows of k pixels otherwise).
typedef struct NnGemm {
    const float* a; ptrdiff_t a_stride;   // input of pixel 0, distance to the next pixel's
    int k, runs; ptrdiff_t run_stride;
    const float* w;                       // packed: per panel of nr outputs bias[nr] slope[nr] then nr weights per input
    int n, oc;                            // pixels, outputs (a multiple of 8)
    const float* res; ptrdiff_t res_stride; int res_c; // added before the activation to the first res_c outputs, or NULL
    float* out; ptrdiff_t out_stride;
    bool act;                             // x < 0 ? x * slope : x
} NnGemm;

// One row of an affine, bilinear image crop to float RGB: source position of output x is (sx + dx*x, sy + dy*x).
typedef struct NnCrop {
    const uint8_t* pixels; int w, h, stride, bpp; bool bgr;
    bool zero_border;                     // outside pixels are 0, else the nearest edge pixel
    float scale, offset;                  // value = byte * scale + offset
} NnCrop;

typedef struct NnKernels {
    const char* name;
    int nr;                               // outputs per weight panel
    int vw;                               // floats per vector: the group size of depthwise weights
    void (*gemm)(const NnGemm* g);
    // 3x3 depthwise without bias: r = the three input rows at the left neighbour of output 0; w = vw-groups of 9 x vw
    void (*dw3)(const float* const r[3], int px_stride, int step, const float* w, int channels, float* out, int n);
    void (*max2)(const float* r0, const float* r1, int channels, float* out, int n); // 2x2 max pool, stride 2
    void (*norm)(const float* x, int cols, float eps, const float* gamma, float* out); // (x - mean) / std * gamma
    void (*crop)(const NnCrop* c, double sx, double sy, double dx, double dy, int n, float* out);
} NnKernels;
extern const NnKernels nn_kernels_base;   // SSE2, NEON or plain C, whatever the target always has
extern const NnKernels* const nn_kernels_avx2; // NULL where these files were built without their flags
extern const NnKernels* const nn_kernels_avx;
const NnKernels* nn_kernels_pick(void);   // best for this CPU; SPUD_TRACK_CPU=sse2 or avx in the environment asks for less

// ---- threads -------------------------------------------------------------------------------------
typedef struct NnPool NnPool;
NnPool* nn_pool_create(int threads);      // including the caller; workers sleep between runs
extern void (*nn_worker_hook)(void);     // each worker calls it before a run, if set
void nn_pool_destroy(NnPool* p);
int nn_pool_threads(const NnPool* p);
void nn_pool_run(NnPool* p, void (*fn)(void* ctx, int tid), void* ctx); // on every thread; returns when all are done
void nn_pool_barrier(NnPool* p);          // inside a run
int nn_next(volatile int* counter);       // atomic counter++

unsigned nn_fp_enter(void);               // flush denormals to zero on this thread, returns the mode to restore
void nn_fp_leave(unsigned mode);

// ---- models --------------------------------------------------------------------------------------
typedef struct NnReader { const uint8_t* p; size_t left; bool bad; } NnReader;
const uint8_t* nn_read(NnReader* r, size_t bytes); // NULL (and r->bad) past the end
uint32_t nn_read_u32(NnReader* r);

typedef struct NnNet NnNet;               // a convolution graph
NnNet* nn_net_load(NnReader* r, const NnKernels* k, NnPool* pool); // NULL if the data makes no sense
void nn_net_free(NnNet* n);
// The input image: w x h pixels of 3 floats, `stride` floats per row. Write only inside it, its border must stay 0.
float* nn_net_input(NnNet* n, int* w, int* h, int* stride);
void nn_net_run(NnNet* n);
int nn_net_outputs(const NnNet* n);
const float* nn_net_output(const NnNet* n, int i, int* h, int* w, int* c); // pixels are NN_PAD_C(c) floats apart

typedef struct NnMixer NnMixer;           // the blendshape model
#define NN_MIXER_POINTS 146
#define NN_MIXER_OUT 52
NnMixer* nn_mixer_load(NnReader* r, const NnKernels* k, NnPool* pool);
void nn_mixer_free(NnMixer* m);
void nn_mixer_run(NnMixer* m, const float xy[NN_MIXER_POINTS * 2], float out[NN_MIXER_OUT]);

#ifdef __cplusplus
}
#endif
