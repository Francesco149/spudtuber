// fuzz FILE SECONDS [SEED] - damages a .warudo file in memory over and over and loads it. Run with the sanitizers on
// (build.sh fuzz). In a file whose zip and bundle are stored uncompressed the damage reaches the assets themselves;
// compressed files exercise the decoders. Every changed place is put back, so each round starts from the good file.
#include "../../src/unity/unity_import.h"
#include <signal.h>
#include <unistd.h>

static uint64_t state;
static uint32_t rnd(void) { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return (uint32_t)(state >> 16); }
static size_t pick(size_t n) { return n ? (((size_t)rnd() << 24) ^ rnd()) % n : 0; }
static char note[128];
static void too_slow(int s) { (void)s; if (write(2, "HANG ", 5) < 0 || write(2, note, strlen(note)) < 0) _exit(98); abort(); }

// Places of the parts of the asset file inside the whole file, when it is stored as it is.
typedef struct Span { size_t at, size; } Span;
static Span* spans;
static int span_count;
static void find_spans(const uint8_t* d, size_t size) {
    Zip z;
    char err[200];
    if (size < 16 || !zip_open(&z, d + 12, size - 12)) return;
    const ZipEntry* e = zip_find(&z, "sharedassets.bin");
    Bundle* b = e ? bundle_open(source_open(e), err, sizeof err) : NULL;
    if (b && bundle_count(b)) {
        const BundleFile* f = bundle_file(b, 0);
        uint8_t* a = (uint8_t*)xmalloc((size_t)f->size + 1);
        if (bundle_read(b, f, 0, a, (size_t)f->size)) {
            size_t base = 0;
            for (size_t i = 12; i + 4096 < size && !base; i++) if (d[i] == a[8] && !memcmp(d + i - 8, a, 4096)) base = i - 8;
            USerialized* s = base ? u_open(a, (size_t)f->size, err, sizeof err) : (free(a), NULL);
            if (s) {
                spans = XNEW_N(Span, u_object_count(s) + 1);
                size_t first = size;
                for (int i = 0; i < u_object_count(s); i++) {
                    spans[++span_count - 1].at = base + (size_t)u_object(s, i)->off;
                    spans[span_count - 1].size = u_object(s, i)->size;
                    if (spans[span_count - 1].at < first) first = spans[span_count - 1].at;
                }
                spans[span_count].at = base; // the type trees and the object list
                spans[span_count++].size = first - base;
                u_close(s);
            }
        } else free(a);
    }
    bundle_close(b);
    zip_close(&z);
}
int main(int argc, char** argv) {
    if (argc < 3) return 64;
    size_t size;
    uint8_t* d = file_read(argv[1], &size);
    if (!d) return 64;
    double stop = time_now() + atof(argv[2]);
    state = (argc > 3 ? (uint64_t)atoi(argv[3]) : 1) * 0x9E3779B97F4A7C15u + 1;
    find_spans(d, size);
    signal(SIGALRM, too_slow);
    int rounds = 0, loaded = 0;
    double slowest = 0;
    if (freopen("/dev/null", "w", stderr) == NULL) return 64; // the log; the sanitizers write to log_path
    while (time_now() < stop) {
        struct { size_t at; uint8_t old; } undo[64];
        int n = 0, hits = 1 + (int)pick(4);
        str_format(note, sizeof note, "round %d seed %s\n", rounds, argc > 3 ? argv[3] : "1");
        for (int h = 0; h < hits; h++) {
            size_t at;
            unsigned where = rnd() % 10;
            if (span_count && where < 7) { const Span* s = where < 2 ? &spans[span_count - 1] : &spans[pick((size_t)span_count)]; at = s->at + pick(where < 5 && s->size > 400 ? 400 : s->size); }
            else if (where == 7) at = pick(size < 1500 ? size : 1500);
            else if (where == 8) at = size - 1 - pick(size < 400 ? size : 400);
            else at = pick(size);
            static const uint32_t ODD[] = {0, 0xFFFFFFFF, 0x7FFFFFFF, 0x80000000, 0x10000, 0xFFFF, 1, 0x3FFFFFFF, 0x7F800000, 0x00FFFFFF};
            uint32_t v = rnd() % 2 ? ODD[rnd() % 10] : rnd();
            int len = rnd() % 2 ? 4 : 1;
            for (int k = 0; k < len && at + (size_t)k < size && n < 64; k++) { undo[n].at = at + (size_t)k; undo[n++].old = d[at + (size_t)k]; d[at + (size_t)k] = (uint8_t)(v >> (8 * k)); }
        }
        size_t use = rnd() % 12 ? size : pick(size);
        uint8_t* exact = use == size ? d : (uint8_t*)xmalloc(use + 1); // a cut file gets its own block, so reading past it shows
        if (exact != d) memcpy(exact, d, use);
        char err[200] = "";
        alarm(60);
        double t = time_now();
        Avatar* a = import_warudo(exact, use, "fuzz", err, sizeof err);
        t = time_now() - t;
        alarm(0);
        if (t > slowest) slowest = t;
        if (a) { loaded++; avatar_free(a); }
        else if (!err[0]) { printf("no reason given, %s", note); return 3; }
        if (exact != d) free(exact);
        while (n--) d[undo[n].at] = undo[n].old;
        rounds++;
    }
    printf("%d rounds over %d objects, %d still loaded, slowest %.2f s\n", rounds, span_count, loaded, slowest);
    free(d);
    free(spans);
    return 0;
}
