#include "inflate.h"

// Decoded bytes go through a window: the last 32 KB stay in front for back references, the rest is handed out.
#define HISTORY 32768
#define CHUNK (256 * 1024)
#define FAST_BITS 10
#define MAX_MATCH 258

typedef struct Huff {
    uint16_t fast[1 << FAST_BITS]; // symbol << 4 | length, 0 = longer code or none
    uint16_t first_sym[17];
    int first_code[17], limit[18]; // limit: first code of that length that does not exist, left-aligned to 16 bits
    uint8_t len[320];
    uint16_t sym[320];
} Huff;

struct Inflate {
    const uint8_t *in, *end;
    uint64_t bits;
    int nbits;
    enum { BLOCK_HEAD, BLOCK_STORED, BLOCK_CODES, DONE } state;
    bool last, bad;
    uint32_t stored;
    Huff lit, dist;
    size_t rd, wr; // handed out up to rd, decoded up to wr
    uint8_t win[HISTORY + CHUNK + MAX_MATCH + 8];
};

static const uint16_t LEN_BASE[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t LEN_EXTRA[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t DIST_BASE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t DIST_EXTRA[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static unsigned rev16(unsigned v) {
    v = (v & 0xAAAA) >> 1 | (v & 0x5555) << 1;
    v = (v & 0xCCCC) >> 2 | (v & 0x3333) << 2;
    v = (v & 0xF0F0) >> 4 | (v & 0x0F0F) << 4;
    return (v >> 8 | v << 8) & 0xFFFF;
}
static bool huff_build(Huff* h, const uint8_t* len, int n) {
    int count[17] = {0}, next[17];
    memset(h->fast, 0, sizeof h->fast);
    for (int i = 0; i < n; i++) count[len[i]]++;
    count[0] = 0;
    int code = 0, k = 0;
    for (int b = 1; b <= 15; b++) {
        next[b] = code;
        h->first_code[b] = code;
        h->first_sym[b] = (uint16_t)k;
        code += count[b];
        if (count[b] && code > 1 << b) return false;
        h->limit[b] = code << (16 - b);
        code <<= 1;
        k += count[b];
    }
    h->limit[16] = 0x10000;
    for (int i = 0; i < n; i++) {
        int b = len[i];
        if (!b) continue;
        int s = next[b] - h->first_code[b] + h->first_sym[b];
        h->len[s] = (uint8_t)b;
        h->sym[s] = (uint16_t)i;
        if (b <= FAST_BITS) {
            unsigned r = rev16((unsigned)next[b]) >> (16 - b);
            for (; r < 1u << FAST_BITS; r += 1u << b) h->fast[r] = (uint16_t)(i << 4 | b);
        }
        next[b]++;
    }
    return true;
}
static inline void refill(Inflate* z) {
    while (z->nbits <= 56 && z->in < z->end) { z->bits |= (uint64_t)*z->in++ << z->nbits; z->nbits += 8; }
}
static inline unsigned take(Inflate* z, int n) {
    if (z->nbits < n) refill(z);
    if (z->nbits < n) { z->bad = true; return 0; }
    unsigned v = (unsigned)(z->bits & ((1u << n) - 1));
    z->bits >>= n;
    z->nbits -= n;
    return v;
}
// -1 on a code that does not exist
static inline int decode(Inflate* z, const Huff* h) {
    if (z->nbits < 16) refill(z);
    unsigned f = h->fast[z->bits & ((1u << FAST_BITS) - 1)];
    if (f) {
        int b = (int)(f & 15);
        if (b > z->nbits) return -1;
        z->bits >>= b;
        z->nbits -= b;
        return (int)(f >> 4);
    }
    int k = (int)rev16((unsigned)(z->bits & 0xFFFF)), b = FAST_BITS + 1;
    while (b < 16 && k >= h->limit[b]) b++;
    if (b >= 16 || b > z->nbits) return -1;
    int s = (k >> (16 - b)) - h->first_code[b] + h->first_sym[b];
    if (s < 0 || s >= 320 || h->len[s] != b) return -1;
    z->bits >>= b;
    z->nbits -= b;
    return h->sym[s];
}
static bool read_tables(Inflate* z) {
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    uint8_t len[320 + 138] = {0}, cl[19] = {0};
    int nl = (int)take(z, 5) + 257, nd = (int)take(z, 5) + 1, nc = (int)take(z, 4) + 4, n = 0;
    for (int i = 0; i < nc; i++) cl[order[i]] = (uint8_t)take(z, 3);
    if (z->bad || !huff_build(&z->lit, cl, 19)) return false;
    while (n < nl + nd) {
        int c = decode(z, &z->lit), rep = 0, fill = 0;
        if (c < 0 || c > 18) return false;
        if (c < 16) { len[n++] = (uint8_t)c; continue; }
        if (c == 16) { if (!n) return false; fill = len[n - 1]; rep = 3 + (int)take(z, 2); }
        else if (c == 17) rep = 3 + (int)take(z, 3);
        else rep = 11 + (int)take(z, 7);
        if (z->bad || n + rep > nl + nd) return false;
        memset(len + n, fill, (size_t)rep);
        n += rep;
    }
    return nl <= 286 && huff_build(&z->lit, len, nl) && huff_build(&z->dist, len + nl, nd);
}
static void fixed_tables(Inflate* z) {
    uint8_t len[288];
    for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    huff_build(&z->lit, len, 288);
    memset(len, 5, 32);
    huff_build(&z->dist, len, 32);
}
static void fill(Inflate* z) { // decode until the window is full or the data ends
    const size_t stop = HISTORY + CHUNK;
    while (z->wr < stop && z->state != DONE && !z->bad) {
        if (z->state == BLOCK_HEAD) {
            if (z->last) { z->state = DONE; break; }
            z->last = take(z, 1);
            unsigned type = take(z, 2);
            if (z->bad) break;
            if (type == 0) {
                take(z, z->nbits & 7);
                unsigned a = take(z, 16), b = take(z, 16);
                if (z->bad || (a ^ b) != 0xFFFF) { z->bad = true; break; }
                z->stored = a;
                z->state = BLOCK_STORED;
            } else if (type == 3 || (type == 2 && !read_tables(z))) { z->bad = true; break; }
            else { if (type == 1) fixed_tables(z); z->state = BLOCK_CODES; }
        } else if (z->state == BLOCK_STORED) {
            while (z->stored && z->nbits >= 8 && z->wr < stop) { z->win[z->wr++] = (uint8_t)take(z, 8); z->stored--; }
            if (z->nbits < 8) { // whole bytes only from here: the bit buffer is empty
                size_t n = z->stored;
                if (n > stop - z->wr) n = stop - z->wr;
                if (n > (size_t)(z->end - z->in)) { n = (size_t)(z->end - z->in); if (!n) { z->bad = true; break; } }
                memcpy(z->win + z->wr, z->in, n);
                z->in += n;
                z->wr += n;
                z->stored -= (uint32_t)n;
            }
            if (!z->stored) z->state = BLOCK_HEAD;
        } else {
            uint8_t* w = z->win;
            size_t wr = z->wr;
            while (wr < stop) {
                int c = decode(z, &z->lit);
                if (c >= 0 && c < 256) { w[wr++] = (uint8_t)c; continue; }
                if (c == 256) { z->state = BLOCK_HEAD; break; }
                if (c < 0 || c > 285) { z->bad = true; break; }
                unsigned n = LEN_BASE[c - 257] + take(z, LEN_EXTRA[c - 257]);
                int d = decode(z, &z->dist);
                if (d < 0 || d > 29) { z->bad = true; break; }
                size_t back = DIST_BASE[d] + take(z, DIST_EXTRA[d]);
                if (z->bad || back > wr) { z->bad = true; break; }
                if (back >= n) memcpy(w + wr, w + wr - back, n);
                else for (unsigned i = 0; i < n; i++) w[wr + i] = w[wr + i - back];
                wr += n;
            }
            z->wr = wr;
        }
    }
}

Inflate* inflate_open(const uint8_t* src, size_t size) {
    Inflate* z = (Inflate*)xmalloc(sizeof(Inflate));
    memset(z, 0, offsetof(Inflate, win));
    z->in = src;
    z->end = src + size;
    return z;
}
void inflate_close(Inflate* z) { free(z); }
size_t inflate_read(Inflate* z, uint8_t* dst, size_t n) {
    size_t done = 0;
    while (done < n) {
        if (z->rd == z->wr) {
            if (z->wr > HISTORY) { // slide: keep the last 32 KB as history
                memmove(z->win, z->win + z->wr - HISTORY, HISTORY);
                z->rd = z->wr = HISTORY;
            }
            fill(z);
            if (z->rd == z->wr) break;
        }
        size_t k = z->wr - z->rd;
        if (k > n - done) k = n - done;
        if (dst) memcpy(dst + done, z->win + z->rd, k);
        z->rd += k;
        done += k;
    }
    return done;
}
