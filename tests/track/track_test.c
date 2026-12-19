// track_test.c - drives src/track for compare.py, for timing, and for its own robustness checks.
//   track_test self BLOB [RGB W H]                           bad input must be refused, never crash; with a clip of a
//                                                            face: pixel formats and thread counts must agree exactly
//   track_test net BLOB 0|1|2 IN OUT [threads]               detector, landmarks or blendshapes on raw float32 input
//   track_test bench BLOB [threads]                          the networks alone: median time of each
//   track_test video BLOB RGB W H FPS THREADS OUT [quality]  raw RGB24 frames -> FaceResult records; OUT may be "-"
// SPUD_TRACK_CPU=sse2 forces the baseline kernels.
#include "../../src/track/face_track.h"
#include "../../src/track/nn.h"

static int failures;
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); failures++; } } while (0)

static uint8_t* need_file(const char* path, size_t* size) {
    uint8_t* p = file_read(path, size);
    if (!p) {
        printf("cannot read %s\n", path);
        exit(2);
    }
    return p;
}

static int compare_floats(const void* a, const void* b) {
    const float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

static int run_net(int argc, char** argv) {
    size_t size, in_size;
    uint8_t* blob = need_file(argv[2], &size);
    const int which = atoi(argv[3]);
    const float* in = (const float*)(const void*)need_file(argv[4], &in_size);
    FILE* f = fopen(argv[5], "wb");
    if (!f) return 2;
    NnPool* pool = nn_pool_create(argc > 6 ? atoi(argv[6]) : 1);
    const NnKernels* k = nn_kernels_pick();
    NnReader r = {blob + 16, size - 16, false};
    NnNet* nets[2];
    for (int i = 0; i < 2; i++) nets[i] = nn_net_load(&r, k, pool);
    NnMixer* mixer = nn_mixer_load(&r, k, pool);
    if (!mixer) return 2;
    if (which == 2) {
        float out[NN_MIXER_OUT];
        nn_mixer_run(mixer, in, out);
        fwrite(out, sizeof out, 1, f);
    } else {
        int w, h, c, stride;
        float* to = nn_net_input(nets[which], &w, &h, &stride);
        for (int y = 0; y < h; y++) memcpy(to + y * stride, in + y * w * 3, (size_t)w * 3 * sizeof(float));
        nn_net_run(nets[which]);
        for (int i = 0; i < nn_net_outputs(nets[which]); i++) {
            const float* o = nn_net_output(nets[which], i, &h, &w, &c);
            for (int p = 0; p < w * h; p++) fwrite(o + p * NN_PAD_C(c), sizeof(float), (size_t)c, f);
        }
    }
    fclose(f);
    nn_mixer_free(mixer);
    for (int i = 0; i < 2; i++) nn_net_free(nets[i]);
    nn_pool_destroy(pool);
    free(blob);
    free((void*)(uintptr_t)in);
    return 0;
}

static float median(float* v, int n) {
    if (n == 0) return 0;
    qsort(v, (size_t)n, sizeof(float), compare_floats);
    return v[n / 2];
}

static int run_bench(int argc, char** argv) {
    size_t size;
    uint8_t* blob = need_file(argv[2], &size);
    const int threads = argc > 3 ? atoi(argv[3]) : 1;
    NnPool* pool = nn_pool_create(threads);
    const NnKernels* k = nn_kernels_pick();
    NnReader r = {blob + 16, size - 16, false};
    NnNet* nets[2];
    for (int i = 0; i < 2; i++) nets[i] = nn_net_load(&r, k, pool);
    NnMixer* mixer = nn_mixer_load(&r, k, pool);
    if (!mixer) return 2;
    enum { RUNS = 300 };
    static float ms[3][RUNS];
    float xy[NN_MIXER_POINTS * 2], out[NN_MIXER_OUT];
    for (int i = 0; i < NN_MIXER_POINTS * 2; i++) xy[i] = (float)(i * 37 % 101);
    for (int which = 0; which < 3; which++) {
        for (int i = 0; i < RUNS; i++) {
            const double t0 = time_now();
            if (which < 2) nn_net_run(nets[which]);
            else nn_mixer_run(mixer, xy, out);
            ms[which][i] = (float)((time_now() - t0) * 1000.0);
        }
    }
    printf("%s x%d: networks alone, median ms: detector %.2f, landmarks %.2f, blendshapes %.2f\n", k->name, threads,
           median(ms[0], RUNS), median(ms[1], RUNS), median(ms[2], RUNS));
    nn_mixer_free(mixer);
    for (int i = 0; i < 2; i++) nn_net_free(nets[i]);
    nn_pool_destroy(pool);
    free(blob);
    return 0;
}

static int run_video(int argc, char** argv) {
    size_t size;
    uint8_t* blob = need_file(argv[2], &size);
    const int w = atoi(argv[4]), h = atoi(argv[5]);
    const double fps = atof(argv[6]);
    char err[200];
    FaceTracker* t = face_tracker_create(blob, size, atoi(argv[7]), err, sizeof err);
    free(blob);
    if (!t) {
        printf("%s\n", err);
        return 2;
    }
    if (argc > 9) face_tracker_set_quality(t, atoi(argv[9]));
    FILE* in = fopen(argv[3], "rb");
    FILE* out = strcmp(argv[8], "-") ? fopen(argv[8], "wb") : NULL;
    if (!in) return 2;
    enum { MAX = 20000 };
    static float det[MAX], lm[MAX], bs[MAX], all[MAX];
    int nd = 0, n = 0, frames = 0;
    uint8_t* px = (uint8_t*)xmalloc((size_t)w * (size_t)h * 3);
    static FaceResult r;
    for (; frames < MAX && fread(px, (size_t)w * 3, (size_t)h, in) == (size_t)h; frames++) {
        // the same clock compare.py gives MediaPipe: whole milliseconds
        face_tracker_process(t, px, w, h, w * 3, 3, false, floor((frames + 1) * 1000.0 / fps) / 1000.0, &r);
        if (out) fwrite(&r, sizeof r, 1, out);
        if (r.ms_detect > 0) det[nd++] = r.ms_detect;
        if (r.detected && r.ms_detect == 0) {
            lm[n] = r.ms_landmarks;
            bs[n] = r.ms_blendshapes;
            all[n++] = r.ms_landmarks + r.ms_blendshapes;
        }
    }
    const float a = median(all, n);
    printf("%s x%s: %d frames, %d tracked; median ms: detect %.2f, landmarks %.2f, blendshapes %.2f, tracked frame %.2f (p95 %.2f)\n",
           face_tracker_cpu(), argv[7], frames, n, median(det, nd), median(lm, n), median(bs, n), a, n ? all[n * 95 / 100] : 0);
    if (out) fclose(out);
    fclose(in);
    free(px);
    face_tracker_destroy(t);
    return 0;
}

static uint32_t rnd(void) {
    static uint32_t s = 2463534242u;
    s ^= s << 13;
    s ^= s >> 17;
    return s ^= s << 5;
}

static void fix_crc(uint8_t* b, size_t n) { // so damage gets past the checksum and reaches the parser
    uint32_t c = ~0u;
    for (size_t i = 16; i < n; i++) {
        c ^= b[i];
        for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xEDB88320u : c >> 1;
    }
    c = ~c;
    for (int i = 0; i < 4; i++) {
        b[12 + i] = (uint8_t)(c >> 8 * i);
        b[8 + i] = (uint8_t)(n >> 8 * i);
    }
}

static void same_everywhere(const uint8_t* blob, size_t size, const char* clip, int w, int h) {
    enum { FRAMES = 12, GONE = 5 }; // frame GONE is grey: the face must be lost there and found again after it
    size_t bytes;
    uint8_t* rgb = need_file(clip, &bytes);
    CHECK(bytes >= (size_t)w * (size_t)h * 3 * FRAMES);
    if (failures) return;
    uint8_t* px = (uint8_t*)xmalloc((size_t)(w * 4 + 20) * (size_t)h);
    static FaceResult first[FRAMES], r;
    for (int v = 0; v < 12; v++) {
        const int bpp = v & 1 ? 4 : 3, threads = 1 + v / 4, stride = w * bpp + (v & 1 ? 20 : 0);
        const bool bgr = (v & 2) != 0;
        FaceTracker* t = face_tracker_create(blob, size, threads, NULL, 0);
        for (int f = 0; f < FRAMES; f++) {
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                    for (int c = 0; c < bpp; c++)
                        px[y * stride + x * bpp + c] = c == 3 ? (uint8_t)rnd() : f == GONE ? 128 :
                            rgb[(((size_t)f * (size_t)h + (size_t)y) * (size_t)w + (size_t)x) * 3 + (size_t)(bgr ? 2 - c : c)];
            face_tracker_process(t, px, w, h, stride, bpp, bgr, 1 + f / 30.0, &r);
            CHECK(r.detected == (f != GONE));
            CHECK((r.ms_detect > 0) == (f == 0 || f == GONE || f == GONE + 1)); // a lost face is looked for in the same picture, then in every one
            r.ms_detect = r.ms_landmarks = r.ms_blendshapes = 0;
            if (v == 0) first[f] = r;
            else CHECK(!memcmp(&first[f], &r, sizeof r));
        }
        face_tracker_destroy(t);
    }
    free(px);
    free(rgb);
}

static int run_self(int argc, char** argv) {
    size_t size;
    uint8_t* blob = need_file(argv[2], &size);
    char err[200] = "";
    static FaceResult r;
    const size_t cuts[] = {0, 1, 15, 16, 17, 100, 5000, size / 2, size - 1};
    for (int i = 0; i < ARRAY_LEN(cuts); i++) {
        uint8_t* part = (uint8_t*)xmalloc(cuts[i] + 1); // its own block, so reading past the end is caught
        memcpy(part, blob, cuts[i]);
        err[0] = 0;
        CHECK(!face_tracker_create(part, cuts[i], 1, err, sizeof err) && err[0]);
        if (cuts[i] > 16) {
            fix_crc(part, cuts[i]);
            CHECK(!face_tracker_create(part, cuts[i], 1, err, sizeof err));
        }
        free(part);
    }
    CHECK(!face_tracker_create(NULL, 0, 1, NULL, 0));
    uint8_t* bad = (uint8_t*)xmalloc(size);
    memcpy(bad, blob, size);
    bad[size / 3] ^= 4;
    CHECK(!face_tracker_create(bad, size, 2, err, sizeof err));

    const int w = 97, h = 61;
    uint8_t* px = (uint8_t*)xmalloc((size_t)w * h * 4);
    for (int i = 0; i < w * h * 4; i++) px[i] = (uint8_t)rnd();
    for (int i = 0; i < 60; i++) { // damaged headers with a right checksum: refused, or harmless
        memcpy(bad, blob, size);
        for (int j = 0; j < 1 + i % 3; j++) bad[16 + rnd() % 3000] = (uint8_t)(i % 2 ? rnd() : rnd() % 8);
        fix_crc(bad, size);
        FaceTracker* t = face_tracker_create(bad, size, 1, err, sizeof err);
        if (t) face_tracker_process(t, px, w, h, w * 4, 4, false, 1, &r);
        face_tracker_destroy(t);
    }

    for (int threads = 1; threads <= 3; threads++) {
        FaceTracker* t = face_tracker_create(blob, size, threads, err, sizeof err);
        CHECK(t != NULL);
        if (!t) break;
        double now = 0;
        CHECK(!face_tracker_process(t, NULL, w, h, w * 3, 3, false, now += 0.03, &r));
        CHECK(!face_tracker_process(t, px, 0, h, w * 3, 3, false, now += 0.03, &r));
        CHECK(!face_tracker_process(t, px, w, h, w, 3, false, now += 0.03, &r));
        CHECK(!face_tracker_process(t, px, w, h, w * 2, 2, false, now += 0.03, &r));
        const int sizes[][2] = {{1, 1}, {2, 1}, {1, 2}, {2, 2}, {3, 3}, {97, 1}, {1, 61}, {97, 61}, {40, 60}};
        for (int i = 0; i < ARRAY_LEN(sizes); i++) {
            for (int bpp = 3; bpp <= 4; bpp++) { // an exact-size copy, so any read outside is caught
                const int iw = sizes[i][0], ih = sizes[i][1];
                uint8_t* tiny = (uint8_t*)xmalloc((size_t)(iw * ih * bpp));
                memcpy(tiny, px, (size_t)(iw * ih * bpp));
                face_tracker_process(t, tiny, iw, ih, iw * bpp, bpp, i & 1, now += 0.03, &r);
                face_tracker_process(t, tiny, iw, ih, iw * bpp, bpp, i & 1, now, &r); // a repeated time
                free(tiny);
            }
        }
        face_tracker_destroy(t);
    }
    if (argc >= 6) same_everywhere(blob, size, argv[3], atoi(argv[4]), atoi(argv[5]));
    face_tracker_destroy(NULL);
    free(px);
    free(bad);
    free(blob);
    printf(failures ? "%d checks failed\n" : "self test passed\n", failures);
    return failures != 0;
}

int main(int argc, char** argv) {
    if (argc >= 3 && !strcmp(argv[1], "self")) return run_self(argc, argv);
    if (argc >= 6 && !strcmp(argv[1], "net")) return run_net(argc, argv);
    if (argc >= 3 && !strcmp(argv[1], "bench")) return run_bench(argc, argv);
    if (argc >= 9 && !strcmp(argv[1], "video")) return run_video(argc, argv);
    printf("see the top of track_test.c\n");
    return 2;
}
