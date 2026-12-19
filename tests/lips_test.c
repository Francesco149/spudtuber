// lips_test.c - plays a mono 16 bit .wav through the lip sync and prints what the mouth does, one letter per 60 ms
//   clang -O2 -Isrc tests/lips_test.c src/lipsync.c src/base.c -o build/lips_test && build/lips_test speech.wav
#include "lipsync.h"
int main(int argc, char** argv) {
    size_t n;
    uint8_t* f = argc > 1 ? file_read(argv[1], &n) : NULL;
    if (!f || n < 44) return 1;
    uint32_t rate = 0, size = 0;
    size_t at = 0;
    for (size_t c = 12; c + 8 <= n; c += 8 + size + (size & 1)) { // walk the chunks
        memcpy(&size, f + c + 4, 4);
        if (!memcmp(f + c, "fmt ", 4) && c + 24 <= n) memcpy(&rate, f + c + 12, 4);
        if (!memcmp(f + c, "data", 4)) { at = c + 8; break; }
        if (size > n) return 1;
    }
    if (!at || rate < 8000) return 1;
    LipSync* l = lipsync_create();
    double cpu = 0;
    int step = (int)rate * 60 / 1000, count = (int)((n - at) / 2);
    for (int i = 0; i + step <= count; i += step) {
        float b[8192], v[5], loud;
        for (int k = 0; k < step; k++) { int16_t s; memcpy(&s, f + at + (size_t)(i + k) * 2, 2); b[k] = s / 32768.0f; }
        double t = time_now();
        lipsync_feed(l, b, step, (int)rate);
        cpu += time_now() - t;
        lipsync_get(l, v, &loud);
        int top = 0;
        for (int k = 1; k < 5; k++) if (v[k] > v[top]) top = k;
        putchar(v[top] < 0.12f ? '.' : v[top] > 0.45f ? "AIUEO"[top] : "aiueo"[top]);
    }
    printf("\n%.2f%% of one core\n", cpu / ((double)count / rate) * 100);
    return 0;
}
