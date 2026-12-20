// nn.c - graph runner, threads and the baseline kernels. See nn.h.
#include "nn_kernels.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#endif
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

#if defined(__SSE2__) || defined(_M_X64)
#define NN_X86 1
#define BASE_NAME "sse2"
#elif defined(__ARM_NEON) || defined(_M_ARM64)
#define BASE_NAME "neon"
#else
#define BASE_NAME "c"
#endif
const NnKernels nn_kernels_base = {BASE_NAME, NR, VW, nn_gemm, nn_dw3, nn_max2, nn_norm, nn_crop};

// ---- CPU -----------------------------------------------------------------------------------------
#if NN_X86
static void cpuid(int leaf, unsigned r[4]) {
#if defined(_MSC_VER) && !defined(__clang__)
    int v[4];
    __cpuidex(v, leaf, 0);
    for (int i = 0; i < 4; i++) r[i] = (unsigned)v[i];
#else
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0));
#endif
}

static unsigned xcr0(void) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (unsigned)_xgetbv(0);
#else
    unsigned a, d;
    __asm__ volatile("xgetbv" : "=a"(a), "=d"(d) : "c"(0));
    return a;
#endif
}

static int avx_level(void) { // 0, 1 (AVX) or 2 (AVX2 and FMA)
    unsigned r[4];
    cpuid(0, r);
    const unsigned leaves = r[0];
    cpuid(1, r);
    const unsigned need = 1u << 27 | 1u << 28; // OSXSAVE, AVX
    if ((r[2] & need) != need || (xcr0() & 6) != 6) return 0; // the OS must save the wide registers
    const bool fma = (r[2] >> 12 & 1) != 0;
    if (!fma || leaves < 7) return 1;
    cpuid(7, r);
    return r[1] >> 5 & 1 ? 2 : 1;
}

unsigned nn_fp_enter(void) {
    const unsigned old = _mm_getcsr();
    _mm_setcsr(old | 0x8040);
    return old;
}
void nn_fp_leave(unsigned mode) { _mm_setcsr(mode); }
#else
static int avx_level(void) { return 0; }
#if defined(__aarch64__)
unsigned nn_fp_enter(void) {
    uint64_t old;
    __asm__ volatile("mrs %0, fpcr" : "=r"(old));
    __asm__ volatile("msr fpcr, %0" : : "r"(old | 1u << 24));
    return (unsigned)old;
}
void nn_fp_leave(unsigned mode) { __asm__ volatile("msr fpcr, %0" : : "r"((uint64_t)mode)); }
#else
unsigned nn_fp_enter(void) { return 0; }
void nn_fp_leave(unsigned mode) { (void)mode; }
#endif
#endif

const NnKernels* nn_kernels_pick(void) {
    const char* want = getenv("SPUD_TRACK_CPU");
    const int level = want && str_ieq(want, BASE_NAME) ? 0 : mini(avx_level(), want && str_ieq(want, "avx") ? 1 : 2);
    if (level == 2 && nn_kernels_avx2) return nn_kernels_avx2;
    return level && nn_kernels_avx ? nn_kernels_avx : &nn_kernels_base;
}

// ---- threads -------------------------------------------------------------------------------------
#ifdef _WIN32
#define atomic_add(p, v) (InterlockedExchangeAdd((volatile LONG*)(p), (v)) + (v))
#define atomic_get(p) InterlockedCompareExchange((volatile LONG*)(p), 0, 0)
#define atomic_set(p, v) InterlockedExchange((volatile LONG*)(p), (v))
typedef CRITICAL_SECTION Mutex;
typedef CONDITION_VARIABLE Cond;
typedef HANDLE Thread;
#define mutex_init(m) InitializeCriticalSection(m)
#define mutex_free(m) DeleteCriticalSection(m)
#define mutex_lock(m) EnterCriticalSection(m)
#define mutex_unlock(m) LeaveCriticalSection(m)
#define cond_init(c) InitializeConditionVariable(c)
#define cond_free(c) ((void)(c))
#define cond_wait(c, m) SleepConditionVariableCS(c, m, INFINITE)
#define cond_all(c) WakeAllConditionVariable(c)
#define thread_yield() SwitchToThread()
#else
#define atomic_add(p, v) __atomic_add_fetch(p, v, __ATOMIC_ACQ_REL)
#define atomic_get(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define atomic_set(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)
typedef pthread_mutex_t Mutex;
typedef pthread_cond_t Cond;
typedef pthread_t Thread;
#define mutex_init(m) pthread_mutex_init(m, NULL)
#define mutex_free(m) pthread_mutex_destroy(m)
#define mutex_lock(m) pthread_mutex_lock(m)
#define mutex_unlock(m) pthread_mutex_unlock(m)
#define cond_init(c) pthread_cond_init(c, NULL)
#define cond_free(c) pthread_cond_destroy(c)
#define cond_wait(c, m) pthread_cond_wait(c, m)
#define cond_all(c) pthread_cond_broadcast(c)
#define thread_yield() sched_yield()
#endif

#if NN_X86
#define cpu_pause() _mm_pause()
#elif defined(__aarch64__)
#define cpu_pause() __asm__ volatile("yield")
#else
#define cpu_pause() ((void)0)
#endif

int nn_next(volatile int* counter) { return (int)atomic_add(counter, 1) - 1; }

#define MAX_THREADS 16
typedef struct Worker { NnPool* pool; int tid; Thread thread; } Worker;
struct NnPool {
    int threads, started;
    Mutex mutex;
    Cond wake;
    int job;                 // counts runs, under the mutex
    bool quit;
    void (*fn)(void*, int);
    void* ctx;
    volatile int waiting, phase; // the barrier
    Worker workers[MAX_THREADS];
};

void nn_pool_barrier(NnPool* p) {
    if (p->threads == 1) return;
    const int phase = atomic_get(&p->phase);
    if (atomic_add(&p->waiting, 1) == p->threads) {
        atomic_set(&p->waiting, 0);
        atomic_set(&p->phase, phase + 1);
        return;
    }
    // steps are a fraction of a millisecond, so spin; give the core away if another thread lost its own
    for (int spins = 0; atomic_get(&p->phase) == phase; spins++) {
        if (spins < 4000) cpu_pause();
        else thread_yield();
    }
}

void (*nn_worker_hook)(void);
#ifdef _WIN32
static DWORD WINAPI worker_main(LPVOID arg)
#else
static void* worker_main(void* arg)
#endif
{
    Worker* w = (Worker*)arg;
    NnPool* p = w->pool;
    nn_fp_enter();
    for (int seen = 0;;) {
        mutex_lock(&p->mutex);
        while (p->job == seen && !p->quit) cond_wait(&p->wake, &p->mutex);
        const bool quit = p->quit;
        seen = p->job;
        mutex_unlock(&p->mutex);
        if (quit) return 0;
        if (nn_worker_hook) nn_worker_hook();
        p->fn(p->ctx, w->tid);
        nn_pool_barrier(p);
    }
}

NnPool* nn_pool_create(int threads) {
    NnPool* p = XNEW(NnPool);
    p->threads = threads < 1 ? 1 : mini(threads, MAX_THREADS);
    mutex_init(&p->mutex);
    cond_init(&p->wake);
    for (int i = 1; i < p->threads; i++) {
        Worker* w = &p->workers[i];
        w->pool = p;
        w->tid = i;
#ifdef _WIN32
        w->thread = CreateThread(NULL, 0, worker_main, w, 0, NULL);
        const bool ok = w->thread != NULL;
#else
        const bool ok = pthread_create(&w->thread, NULL, worker_main, w) == 0;
#endif
        if (!ok) { // run with what we got; nobody looks at `threads` before the first job
            p->threads = i;
            break;
        }
    }
    return p;
}

void nn_pool_destroy(NnPool* p) {
    if (!p) return;
    mutex_lock(&p->mutex);
    p->quit = true;
    cond_all(&p->wake);
    mutex_unlock(&p->mutex);
    for (int i = 1; i < p->threads; i++) {
#ifdef _WIN32
        WaitForSingleObject(p->workers[i].thread, INFINITE);
        CloseHandle(p->workers[i].thread);
#else
        pthread_join(p->workers[i].thread, NULL);
#endif
    }
    cond_free(&p->wake);
    mutex_free(&p->mutex);
    free(p);
}

int nn_pool_threads(const NnPool* p) { return p->threads; }

void nn_pool_run(NnPool* p, void (*fn)(void*, int), void* ctx) {
    if (p->threads > 1) {
        mutex_lock(&p->mutex);
        p->fn = fn;
        p->ctx = ctx;
        p->job++;
        cond_all(&p->wake);
        mutex_unlock(&p->mutex);
    }
    fn(ctx, 0);
    nn_pool_barrier(p);
}

// ---- reading -------------------------------------------------------------------------------------
const uint8_t* nn_read(NnReader* r, size_t bytes) {
    if (r->bad || bytes > r->left) {
        r->bad = true;
        return NULL;
    }
    const uint8_t* p = r->p;
    r->p += bytes;
    r->left -= bytes;
    return p;
}

uint32_t nn_read_u32(NnReader* r) {
    const uint8_t* b = nn_read(r, 4);
    return b ? (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24 : 0;
}

static float half_to_float(unsigned h) {
    const unsigned e = h >> 10 & 31, m = h & 1023;
    const float v = e ? ldexpf((float)(m | 1024), (int)e - 25) : ldexpf((float)m, -24);
    return h & 0x8000 ? -v : v;
}

typedef struct Halves { const uint8_t* p; size_t left; } Halves; // a run of float16, in file order
static bool halves_open(NnReader* r, Halves* h) {
    h->left = nn_read_u32(r);
    h->p = h->left < 1u << 28 ? nn_read(r, (h->left * 2 + 3) & ~(size_t)3) : NULL;
    return h->p != NULL;
}
static bool halves_take(Halves* h, float* out, size_t n) {
    if (n > h->left) return false;
    for (size_t i = 0; i < n; i++) out[i] = half_to_float(h->p[2 * i] | (unsigned)h->p[2 * i + 1] << 8);
    h->p += 2 * n;
    h->left -= n;
    return true;
}

static float* alloc_floats(size_t n) { // zeroed, on a cache line; free with free_floats
    char* raw = (char*)xcalloc(n * sizeof(float) + 64 + sizeof(void*), 1);
    char* p = (char*)(((uintptr_t)raw + sizeof(void*) + 63) & ~(uintptr_t)63);
    memcpy(p - sizeof(void*), &raw, sizeof(void*));
    return (float*)(void*)p;
}
static void free_floats(float* p) {
    if (!p) return;
    void* raw;
    memcpy(&raw, (char*)p - sizeof(void*), sizeof(void*));
    free(raw);
}

// Lays out w[oc][ic] for nn_gemm. Missing outputs of the last vector are zero.
static float* pack_gemm(const NnKernels* k, const float* w, const float* bias, const float* slope, int oc, int ic) {
    const int padded = NN_PAD_C(oc);
    float *packed = alloc_floats((size_t)padded * (size_t)(ic + 2)), *p = packed;
    for (int o = 0, nr; o < padded; o += nr) {
        nr = mini(k->nr, padded - o);
        for (int j = 0; j < nr && o + j < oc; j++) {
            p[j] = bias[o + j];
            p[nr + j] = slope ? slope[o + j] : 0.0f;
            for (int i = 0; i < ic; i++) p[(2 + i) * nr + j] = w[(size_t)(o + j) * (size_t)ic + (size_t)i];
        }
        p += (ic + 2) * nr;
    }
    return packed;
}

// ---- convolution graph ---------------------------------------------------------------------------
enum { OP_CONV, OP_BLOCK, OP_POOL };
enum { ACT_NONE, ACT_RELU, ACT_PRELU };

typedef struct Tensor { int h, w, c, cs; float* data; float* mem; } Tensor; // cs: floats per pixel
typedef struct Op {
    int kind, x, res, out, k, stride, pad, mid, act;
    int dw_c;                  // channels of a block's depthwise step
    int group;                 // output rows made at a time
    float *squeeze, *dw, *w;   // packed weights
} Op;

struct NnNet {
    const NnKernels* k;
    NnPool* pool;
    int n_tensors, n_ops, n_outputs;
    Tensor* tensors;
    Op* ops;
    int* outputs;
    float* input_mem;
    float** scratch;           // per thread: the rows a block works on
    volatile int* counters;    // next chunk per op
};

static int block_slots(const Op* op) { return op->group * op->stride + 2; }

static size_t block_scratch(const NnNet* n, const Op* op) {
    const Tensor *x = &n->tensors[op->x], *out = &n->tensors[op->out];
    const size_t c = (size_t)NN_PAD_C(op->dw_c), row = (size_t)(x->w + 2) * c; // a zero pixel on either side
    return row * (size_t)(block_slots(op) + 1) + (size_t)op->group * (size_t)out->w * (c + (size_t)out->cs);
}

// Output rows [y0, y1) of a block: squeeze (or copy) input rows into a ring, depthwise, then pointwise + res + act.
// Writing over x is fine when the stride is 1: a row is only overwritten once the ring has what later rows need.
static void run_block(const NnNet* n, const Op* op, float* scratch, int y0, int y1) {
    const Tensor *x = &n->tensors[op->x], *res = &n->tensors[op->res], *out = &n->tensors[op->out];
    const int c = NN_PAD_C(op->dw_c), slots = block_slots(op), w = out->w;
    const size_t row = (size_t)(x->w + 2) * (size_t)c;
    float *zero = scratch, *ring = zero + row, *dw = ring + row * (size_t)slots;
    float* wide = dw + (size_t)op->group * (size_t)w * (size_t)c;
    int next_in = maxi(y0 * op->stride - op->pad, 0);
    memset(zero, 0, row * sizeof(float)); // the scratch comes from another op
    for (int y = y0; y < y1; y += op->group) {
        const int rows = mini(op->group, y1 - y);
        const int last = mini((y + rows - 1) * op->stride - op->pad + 2, x->h - 1);
        for (; next_in <= last; next_in++) {
            const float* from = x->data + (size_t)next_in * (size_t)x->w * (size_t)x->cs;
            float* to = ring + row * (size_t)(next_in % slots) + c;
            memset(to - c, 0, (size_t)c * sizeof(float));
            memset(to + x->w * c, 0, (size_t)c * sizeof(float));
            if (op->mid) {
                const NnGemm g = {from, x->cs, x->c, 1, 0, op->squeeze, x->w, c, NULL, 0, 0, to, c, true};
                n->k->gemm(&g);
            } else {
                memcpy(to, from, (size_t)x->w * (size_t)c * sizeof(float));
            }
        }
        for (int i = 0; i < rows; i++) {
            const float* r[3];
            for (int j = 0; j < 3; j++) {
                const int in = (y + i) * op->stride - op->pad + j;
                r[j] = (in < 0 || in >= x->h ? zero : ring + row * (size_t)(in % slots)) + (1 - op->pad) * c;
            }
            n->k->dw3(r, c, op->stride * c, op->dw, c, dw + (size_t)i * (size_t)w * (size_t)c, w);
        }
        const float* add = res->data + (size_t)y * (size_t)w * (size_t)res->cs;
        int add_cs = res->cs;
        if (add_cs < out->cs && add_cs % n->k->nr) { // the shortcut ends inside a panel: widen it here
            for (int i = 0; i < rows * w; i++) {
                float* to = wide + i * out->cs;
                memcpy(to, add + i * add_cs, (size_t)add_cs * sizeof(float));
                memset(to + add_cs, 0, (size_t)(out->cs - add_cs) * sizeof(float));
            }
            add = wide;
            add_cs = out->cs;
        }
        const NnGemm g = {dw, c, op->dw_c, 1, 0, op->w, rows * w, out->cs, add, add_cs, add_cs,
                          out->data + (size_t)y * (size_t)w * (size_t)out->cs, out->cs, op->act != ACT_NONE};
        n->k->gemm(&g);
    }
}

static void run_rows(const NnNet* n, const Op* op, float* scratch, int y0, int y1) {
    const Tensor *x = &n->tensors[op->x], *out = &n->tensors[op->out];
    const ptrdiff_t in_row = op->x ? (ptrdiff_t)x->w * x->cs : (ptrdiff_t)(x->w + 8) * 3;
    if (op->kind == OP_BLOCK) {
        run_block(n, op, scratch, y0, y1);
        return;
    }
    for (int y = y0; y < y1; y++) {
        const float* from = x->data + (y * op->stride - op->pad) * in_row - op->pad * x->cs;
        float* to = out->data + (size_t)y * (size_t)out->w * (size_t)out->cs;
        if (op->kind == OP_POOL) {
            n->k->max2(from, from + in_row, x->cs, to, out->w);
            continue;
        }
        // for k > 1 the channels are known to fill the stride, so a row of the window is one run
        const NnGemm g = {from, op->stride * x->cs, op->k * x->c, op->k, in_row, op->w, out->w, out->cs,
                          NULL, 0, 0, to, out->cs, op->act != ACT_NONE};
        n->k->gemm(&g);
    }
}

static int op_chunks(const NnNet* n, const Op* op) {
    const int h = n->tensors[op->out].h, t = nn_pool_threads(n->pool);
    return h >= 16 ? (t > 1 ? mini(t * 2, h / 8) : 1) : (h == 8 ? mini(t, 2) : 1);
}

static void run_ops(void* ctx, int tid) {
    NnNet* n = (NnNet*)ctx;
    for (int i = 0; i < n->n_ops; i++) {
        const Op* op = &n->ops[i];
        const int h = n->tensors[op->out].h, chunks = op_chunks(n, op);
        for (int c; (c = nn_next(&n->counters[i])) < chunks;)
            run_rows(n, op, n->scratch[tid], h * c / chunks, h * (c + 1) / chunks);
        nn_pool_barrier(n->pool);
    }
}

void nn_net_run(NnNet* n) {
    for (int i = 0; i < n->n_ops; i++) n->counters[i] = 0;
    nn_pool_run(n->pool, run_ops, n);
}

// Gives every tensor its memory, reused once the last reader is done. On one thread a block writes over its own input;
// threads cannot, as each also reads rows next to its share.
static void plan_memory(NnNet* n) {
    const bool in_place = nn_pool_threads(n->pool) == 1;
    int* last = XNEW_N(int, n->n_tensors);
    for (int i = 0; i < n->n_ops; i++) {
        last[n->ops[i].x] = i;
        if (n->ops[i].kind == OP_BLOCK) last[n->ops[i].res] = i;
    }
    for (int i = 0; i < n->n_outputs; i++) last[n->outputs[i]] = n->n_ops;
    float** spare = XNEW_N(float*, n->n_tensors);
    size_t* spare_size = XNEW_N(size_t, n->n_tensors);
    int n_spare = 0;
    for (int i = 0; i < n->n_ops; i++) {
        const Op* op = &n->ops[i];
        Tensor* out = &n->tensors[op->out];
        const Tensor* x = &n->tensors[op->x];
        const size_t size = (size_t)out->h * (size_t)out->w * (size_t)out->cs;
        if (in_place && op->kind == OP_BLOCK && op->x == op->res && last[op->x] == i && op->stride == 1 && x->cs == out->cs) {
            out->data = x->data;
            continue;
        }
        for (int j = 0; j < n_spare && !out->data; j++) {
            if (spare_size[j] != size) continue;
            out->data = spare[j];
            spare[j] = spare[--n_spare];
            spare_size[j] = spare_size[n_spare];
        }
        if (!out->data) out->data = out->mem = alloc_floats(size);
        const int in[2] = {op->x, op->kind == OP_BLOCK && op->res != op->x ? op->res : 0};
        for (int j = 0; j < 2; j++) {
            const Tensor* t = &n->tensors[in[j]];
            if (in[j] == 0 || last[in[j]] != i) continue;
            spare[n_spare] = t->data;
            spare_size[n_spare++] = (size_t)t->h * (size_t)t->w * (size_t)t->cs;
        }
    }
    free(last);
    free(spare);
    free(spare_size);
}

static bool load_op(NnNet* n, Op* op, Halves* weights) {
    const Tensor *x = &n->tensors[op->x], *out = &n->tensors[op->out];
    if (op->kind == OP_POOL) return true;
    const bool block = op->kind == OP_BLOCK;
    const int d = block ? op->dw_c : 0, oc = out->c, ic = block ? d : op->k * op->k * x->c;
    const size_t biggest = (size_t)maxi(oc, d) * (size_t)maxi(ic, x->c);
    float *w = XNEW_N(float, biggest), *bias = XNEW_N(float, maxi(oc, d)), *slope = XNEW_N(float, maxi(oc, d));
    float *dw = XNEW_N(float, 9 * d), *dw_bias = XNEW_N(float, d);
    bool ok = true;
    if (block) {
        if (op->mid) {
            ok = halves_take(weights, w, (size_t)d * (size_t)x->c) && halves_take(weights, bias, (size_t)d) &&
                 halves_take(weights, slope, (size_t)d);
            if (ok) op->squeeze = pack_gemm(n->k, w, bias, slope, d, x->c);
        }
        ok = ok && halves_take(weights, dw, 9 * (size_t)d) && halves_take(weights, dw_bias, (size_t)d);
        op->dw = alloc_floats(9 * (size_t)NN_PAD_C(d));
        const int vw = n->k->vw;
        for (int c = 0; c < d && ok; c++)
            for (int i = 0; i < 9; i++) op->dw[(c / vw * 9 + i) * vw + c % vw] = dw[i * d + c];
    }
    ok = ok && halves_take(weights, w, (size_t)oc * (size_t)ic) && halves_take(weights, bias, (size_t)oc) &&
         (op->act != ACT_PRELU || halves_take(weights, slope, (size_t)oc));
    if (ok && block) // the depthwise bias moves through the pointwise weights into its bias
        for (int o = 0; o < oc; o++)
            for (int i = 0; i < d; i++) bias[o] += w[o * d + i] * dw_bias[i];
    if (ok) op->w = pack_gemm(n->k, w, bias, op->act == ACT_PRELU ? slope : NULL, oc, ic);
    free(w);
    free(bias);
    free(slope);
    free(dw);
    free(dw_bias);
    return ok;
}

// Everything the kernels rely on is checked here, so a damaged file cannot make them leave their tensors.
static bool check_op(const NnNet* n, const Op* op, const bool* made) {
    if (op->kind < OP_CONV || op->kind > OP_POOL || op->act < ACT_NONE || op->act > ACT_PRELU) return false;
    if (op->x < 0 || op->x >= n->n_tensors || !made[op->x]) return false;
    if (op->out < 1 || op->out >= n->n_tensors || made[op->out]) return false;
    if (op->stride < 1 || op->stride > 2 || op->k < 1 || op->k > 5 || op->pad < 0 || op->pad > 2) return false;
    const Tensor *x = &n->tensors[op->x], *out = &n->tensors[op->out];
    if (op->kind == OP_BLOCK) {
        if (op->res < 1 || op->res >= n->n_tensors || !made[op->res] || op->x == 0 || op->mid < 0 || op->mid > 4096) return false;
        const Tensor* res = &n->tensors[op->res];
        return op->pad <= 1 && out->h * op->stride == x->h && out->w * op->stride == x->w && res->h == out->h &&
               res->w == out->w && res->c <= out->c;
    }
    if (op->kind == OP_POOL)
        return op->x && op->k == 2 && op->stride == 2 && !op->pad && x->h == 2 * out->h && x->w == 2 * out->w && x->c == out->c;
    const int edge = op->x ? 0 : 2; // only the input has a border to read
    if (op->pad > edge || (op->k > 1 && op->x && x->cs != x->c)) return false;
    return (out->h - 1) * op->stride - op->pad + op->k <= x->h + edge && (out->w - 1) * op->stride - op->pad + op->k <= x->w + edge;
}

NnNet* nn_net_load(NnReader* r, const NnKernels* k, NnPool* pool) {
    const uint32_t nt = nn_read_u32(r), no = nn_read_u32(r), nout = nn_read_u32(r);
    Halves weights = {NULL, 0};
    weights.left = nn_read_u32(r);
    if (r->bad || nt < 2 || nt > 4096 || no < 1 || no > 4096 || nout < 1 || nout > 16 || weights.left > 1u << 26) return NULL;
    NnNet* n = XNEW(NnNet);
    n->k = k;
    n->pool = pool;
    n->n_tensors = (int)nt;
    n->n_ops = (int)no;
    n->n_outputs = (int)nout;
    n->tensors = XNEW_N(Tensor, nt);
    n->ops = XNEW_N(Op, no);
    n->outputs = XNEW_N(int, nout);
    bool* made = XNEW_N(bool, nt);
    made[0] = true;
    bool ok = true;
    for (uint32_t i = 0; i < nt; i++) {
        Tensor* t = &n->tensors[i];
        t->h = (int)nn_read_u32(r);
        t->w = (int)nn_read_u32(r);
        t->c = (int)nn_read_u32(r);
        if (t->h < 1 || t->h > 512 || t->w < 1 || t->w > 512 || t->c < 1 || t->c > 4096) ok = false;
        t->cs = NN_PAD_C(t->c);
    }
    if (ok) {
        ok = n->tensors[0].c == 3;
        n->tensors[0].cs = 3;
    }
    for (uint32_t i = 0; i < no && ok; i++) {
        Op* op = &n->ops[i];
        int* fields[] = {&op->kind, &op->x, &op->res, &op->out, &op->k, &op->stride, &op->pad, &op->mid, &op->act};
        for (int j = 0; j < ARRAY_LEN(fields); j++) *fields[j] = (int)nn_read_u32(r);
        nn_read_u32(r);
        ok = !r->bad && check_op(n, op, made);
        if (!ok) break;
        made[op->out] = true;
        op->dw_c = op->mid ? op->mid : n->tensors[op->x].c;
        // small maps are done whole, which gives the matrix kernels full tiles; large ones row by row
        op->group = n->tensors[op->out].w <= 8 ? n->tensors[op->out].h : 1;
    }
    for (uint32_t i = 0; i < nout && ok; i++) {
        n->outputs[i] = (int)nn_read_u32(r);
        ok = n->outputs[i] > 0 && n->outputs[i] < n->n_tensors && made[n->outputs[i]];
    }
    free(made);
    if (ok) {
        weights.p = nn_read(r, (weights.left * 2 + 3) & ~(size_t)3);
        ok = weights.p != NULL;
    }
    for (uint32_t i = 0; i < no && ok; i++) ok = load_op(n, &n->ops[i], &weights);
    if (!ok || weights.left) {
        nn_net_free(n);
        return NULL;
    }

    Tensor* in = &n->tensors[0];
    const int in_row = (in->w + 8) * 3; // 2 pixels before, 6 after: the crop and 5x5 windows may run over
    n->input_mem = alloc_floats((size_t)(in->h + 4) * (size_t)in_row);
    in->data = n->input_mem + 2 * in_row + 2 * 3;
    plan_memory(n);
    size_t most = 0;
    for (int i = 0; i < n->n_ops; i++)
        if (n->ops[i].kind == OP_BLOCK) most = block_scratch(n, &n->ops[i]) > most ? block_scratch(n, &n->ops[i]) : most;
    n->scratch = XNEW_N(float*, nn_pool_threads(pool));
    for (int i = 0; i < nn_pool_threads(pool); i++) n->scratch[i] = alloc_floats(most);
    n->counters = XNEW_N(int, n->n_ops);
    return n;
}

void nn_net_free(NnNet* n) {
    if (!n) return;
    for (int i = 0; i < n->n_ops; i++) {
        free_floats(n->ops[i].squeeze);
        free_floats(n->ops[i].dw);
        free_floats(n->ops[i].w);
    }
    for (int i = 0; i < n->n_tensors; i++) free_floats(n->tensors[i].mem);
    for (int i = 0; n->scratch && i < nn_pool_threads(n->pool); i++) free_floats(n->scratch[i]);
    free_floats(n->input_mem);
    free(n->scratch);
    free(n->tensors);
    free(n->ops);
    free(n->outputs);
    free((void*)n->counters);
    free(n);
}

float* nn_net_input(NnNet* n, int* w, int* h, int* stride) {
    *w = n->tensors[0].w;
    *h = n->tensors[0].h;
    *stride = (n->tensors[0].w + 8) * 3;
    return n->tensors[0].data;
}

int nn_net_outputs(const NnNet* n) { return n->n_outputs; }

const float* nn_net_output(const NnNet* n, int i, int* h, int* w, int* c) {
    const Tensor* t = &n->tensors[n->outputs[i]];
    *h = t->h;
    *w = t->w;
    *c = t->c;
    return t->data;
}

// ---- blendshape mixer ----------------------------------------------------------------------------
// tokens = [class token; W1 (W0 points + b0)' + b1], then 4 times: x += token MLP(norm(x)), x += channel MLP(norm(x)).
// Only the class token is read at the end, so the last two MLPs compute only what reaches it.
enum { M_IN = 96, M_TOKENS = 97, M_TOKENS8 = 104, M_DIM = 64, M_WIDE = 384, M_DEEP = 256, M_MLPS = 8, M_CHUNK = 16 };
typedef struct Layer { float* w; int in, out; bool relu; } Layer;
struct NnMixer {
    const NnKernels* k;
    NnPool* pool;
    float scale, eps;
    float token[M_DIM], gamma[M_MLPS][M_DIM];
    Layer embed0, embed1, mlp[M_MLPS][2], head;
    float *x, *y;              // [M_TOKENS][M_DIM]
    float** scratch;           // per thread
    int threads;
    volatile int norm_next[M_MLPS], mlp_next[M_MLPS];
};

static void run_layer(const NnKernels* k, const Layer* l, const float* a, int a_stride, int n, int oc, const float* res,
                      float* out, int out_stride) {
    const NnGemm g = {a, a_stride, l->in, 1, 0, l->w, n, oc, res, res ? out_stride : 0, oc, out, out_stride, l->relu};
    k->gemm(&g);
}

static void mixer_mlps(void* ctx, int tid) {
    NnMixer* m = (NnMixer*)ctx;
    float *in = m->scratch[tid], *wide = in + M_CHUNK * M_TOKENS8;
    for (int i = 0; i < M_MLPS; i++) {
        const bool over_tokens = i % 2 == 0;
        const int rows = i == M_MLPS - 1 ? 1 : M_TOKENS;
        for (int c; (c = nn_next(&m->norm_next[i]) * M_CHUNK) < rows;)
            for (int t = c; t < mini(c + M_CHUNK, rows); t++)
                m->k->norm(m->x + t * M_DIM, M_DIM, m->eps, m->gamma[i], m->y + t * M_DIM);
        nn_pool_barrier(m->pool);
        const int items = over_tokens ? M_DIM : rows;
        for (int c; (c = nn_next(&m->mlp_next[i]) * M_CHUNK) < items;) {
            const int n = mini(M_CHUNK, items - c);
            if (over_tokens) {
                const int outs = i == M_MLPS - 2 ? 1 : M_TOKENS, oc = outs == 1 ? m->k->nr : M_TOKENS8;
                for (int t = 0; t < M_TOKENS; t++)
                    for (int j = 0; j < n; j++) in[j * M_TOKENS8 + t] = m->y[t * M_DIM + c + j];
                run_layer(m->k, &m->mlp[i][0], in, M_TOKENS8, n, M_WIDE, NULL, wide, M_WIDE);
                run_layer(m->k, &m->mlp[i][1], wide, M_WIDE, n, oc, NULL, in, M_TOKENS8);
                for (int t = 0; t < outs; t++)
                    for (int j = 0; j < n; j++) m->x[t * M_DIM + c + j] += in[j * M_TOKENS8 + t];
            } else {
                float* x = m->x + c * M_DIM;
                run_layer(m->k, &m->mlp[i][0], m->y + c * M_DIM, M_DIM, n, M_DEEP, NULL, wide, M_DEEP);
                run_layer(m->k, &m->mlp[i][1], wide, M_DEEP, n, M_DIM, x, x, M_DIM);
            }
        }
        nn_pool_barrier(m->pool);
    }
}

void nn_mixer_run(NnMixer* m, const float xy[NN_MIXER_POINTS * 2], float out[NN_MIXER_OUT]) {
    float mean[2] = {0, 0}, size = 0;
    for (int i = 0; i < NN_MIXER_POINTS; i++)
        for (int j = 0; j < 2; j++) mean[j] += xy[2 * i + j] / NN_MIXER_POINTS;
    for (int i = 0; i < NN_MIXER_POINTS; i++) {
        const float dx = xy[2 * i] - mean[0], dy = xy[2 * i + 1] - mean[1];
        size += sqrtf(dx * dx + dy * dy) / NN_MIXER_POINTS;
    }
    const float scale = size > 0 ? m->scale / size : 0;
    float points[2 * NN_MIXER_POINTS], mixed[2 * M_IN], pairs[M_IN * 2];
    for (int i = 0; i < NN_MIXER_POINTS; i++)
        for (int j = 0; j < 2; j++) points[j * NN_MIXER_POINTS + i] = (xy[2 * i + j] - mean[j]) * scale;
    run_layer(m->k, &m->embed0, points, NN_MIXER_POINTS, 2, M_IN, NULL, mixed, M_IN);
    for (int i = 0; i < M_IN; i++)
        for (int j = 0; j < 2; j++) pairs[2 * i + j] = mixed[j * M_IN + i];
    memcpy(m->x, m->token, sizeof m->token);
    run_layer(m->k, &m->embed1, pairs, 2, M_IN, M_DIM, NULL, m->x + M_DIM, M_DIM);
    for (int i = 0; i < M_MLPS; i++) m->norm_next[i] = m->mlp_next[i] = 0;
    nn_pool_run(m->pool, mixer_mlps, m);
    float head[NN_PAD_C(NN_MIXER_OUT)];
    run_layer(m->k, &m->head, m->x, M_DIM, 1, NN_PAD_C(NN_MIXER_OUT), NULL, head, NN_PAD_C(NN_MIXER_OUT));
    for (int i = 0; i < NN_MIXER_OUT; i++) out[i] = 1.0f / (1.0f + expf(-head[i]));
}

static bool load_layer(NnMixer* m, Layer* l, Halves* h, int in, int out, bool relu) {
    float *w = XNEW_N(float, in * out), *bias = XNEW_N(float, out);
    l->in = in;
    l->out = out;
    l->relu = relu;
    const bool ok = halves_take(h, w, (size_t)in * (size_t)out) && halves_take(h, bias, (size_t)out);
    if (ok) l->w = pack_gemm(m->k, w, bias, NULL, out, in);
    free(w);
    free(bias);
    return ok;
}

NnMixer* nn_mixer_load(NnReader* r, const NnKernels* k, NnPool* pool) {
    Halves h;
    if (!halves_open(r, &h)) return NULL;
    NnMixer* m = XNEW(NnMixer);
    m->k = k;
    m->pool = pool;
    bool ok = halves_take(&h, &m->scale, 1) && halves_take(&h, &m->eps, 1) && halves_take(&h, m->token, M_DIM) &&
              load_layer(m, &m->embed0, &h, NN_MIXER_POINTS, M_IN, false) && load_layer(m, &m->embed1, &h, 2, M_DIM, false);
    for (int i = 0; i < M_MLPS && ok; i++) {
        const int side = i % 2 ? M_DIM : M_TOKENS, inner = i % 2 ? M_DEEP : M_WIDE;
        ok = halves_take(&h, m->gamma[i], M_DIM) && load_layer(m, &m->mlp[i][0], &h, side, inner, true) &&
             load_layer(m, &m->mlp[i][1], &h, inner, side, false);
    }
    ok = ok && load_layer(m, &m->head, &h, M_DIM, NN_MIXER_OUT, false);
    if (!ok || h.left) {
        nn_mixer_free(m);
        return NULL;
    }
    m->x = alloc_floats(M_TOKENS * M_DIM);
    m->y = alloc_floats(M_TOKENS * M_DIM);
    m->threads = nn_pool_threads(pool);
    m->scratch = XNEW_N(float*, m->threads);
    for (int i = 0; i < m->threads; i++) m->scratch[i] = alloc_floats(M_CHUNK * (M_TOKENS8 + M_WIDE));
    return m;
}

void nn_mixer_free(NnMixer* m) {
    if (!m) return;
    free_floats(m->embed0.w);
    free_floats(m->embed1.w);
    for (int i = 0; i < M_MLPS; i++) {
        free_floats(m->mlp[i][0].w);
        free_floats(m->mlp[i][1].w);
    }
    free_floats(m->head.w);
    for (int i = 0; i < m->threads; i++) free_floats(m->scratch[i]);
    free(m->scratch);
    free_floats(m->x);
    free_floats(m->y);
    free(m);
}
