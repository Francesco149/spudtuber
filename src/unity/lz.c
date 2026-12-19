#include "lz.h"

bool lz4_decode(const uint8_t* s, size_t sn, uint8_t* dst, size_t dn) {
    const uint8_t* e = s + sn;
    size_t o = 0;
    while (s < e) {
        unsigned tok = *s++;
        size_t n = tok >> 4;
        if (n == 15) { unsigned b; do { if (s >= e) return false; b = *s++; n += b; } while (b == 255); }
        if (n > (size_t)(e - s) || n > dn - o) return false;
        memcpy(dst + o, s, n);
        s += n;
        o += n;
        if (s == e) break; // the last sequence has no match
        if (e - s < 2) return false;
        size_t back = (size_t)(s[0] | s[1] << 8);
        s += 2;
        n = tok & 15;
        if (n == 15) { unsigned b; do { if (s >= e) return false; b = *s++; n += b; } while (b == 255); }
        n += 4;
        if (!back || back > o || n > dn - o) return false;
        if (back >= n) memcpy(dst + o, dst + o - back, n);
        else for (size_t i = 0; i < n; i++) dst[o + i] = dst[o + i - back];
        o += n;
    }
    return o == dn;
}

// ---- LZMA1, after the format's public description --------------------------------------------------
typedef struct LenCoder { uint16_t choice, choice2, low[16][8], mid[16][8], high[256]; } LenCoder;
typedef struct Lzma {
    const uint8_t *in, *end;
    uint32_t range, code;
    bool bad;
    uint16_t is_match[12][16], is_rep[12], is_rep0[12], is_rep1[12], is_rep2[12], is_rep0_long[12][16];
    uint16_t slot[4][64], special[128], align[16];
    LenCoder len, rep_len;
    uint16_t lit[0x300 << 4]; // lc + lp <= 4
} Lzma;

static inline void norm(Lzma* z) {
    if (z->range < 1u << 24) {
        z->range <<= 8;
        if (z->in >= z->end) { z->bad = true; z->code <<= 8; }
        else z->code = z->code << 8 | *z->in++;
    }
}
static inline unsigned bit(Lzma* z, uint16_t* p) {
    norm(z);
    uint32_t bound = (z->range >> 11) * *p;
    if (z->code < bound) { z->range = bound; *p = (uint16_t)(*p + ((2048 - *p) >> 5)); return 0; }
    z->range -= bound;
    z->code -= bound;
    *p = (uint16_t)(*p - (*p >> 5));
    return 1;
}
static unsigned tree(Lzma* z, uint16_t* p, int n) {
    unsigned m = 1;
    for (int i = 0; i < n; i++) m = m << 1 | bit(z, p + m);
    return m - (1u << n);
}
static unsigned tree_rev(Lzma* z, uint16_t* p, int n) {
    unsigned m = 1, v = 0;
    for (int i = 0; i < n; i++) { unsigned b = bit(z, p + m); m = m << 1 | b; v |= b << i; }
    return v;
}
static unsigned length(Lzma* z, LenCoder* l, unsigned ps) {
    if (!bit(z, &l->choice)) return 2 + tree(z, l->low[ps], 3);
    if (!bit(z, &l->choice2)) return 10 + tree(z, l->mid[ps], 3);
    return 18 + tree(z, l->high, 8);
}
uint8_t* lzma_decode(const uint8_t* src, size_t sn, size_t dn) {
    if (sn < 10 || src[0] >= 225) return NULL;
    int d = src[0], lc = d % 9, lp = d / 9 % 5, pb = d / 45;
    if (lc + lp > 4) return NULL;
    Lzma* z = (Lzma*)xmalloc(sizeof(Lzma));
    for (uint16_t* p = z->is_match[0]; p < (uint16_t*)(void*)(z + 1); p++) *p = 1024;
    z->in = src + 5;
    z->end = src + sn;
    z->bad = *z->in++ != 0;
    z->range = 0xFFFFFFFFu;
    z->code = 0;
    for (int i = 0; i < 4; i++) z->code = z->code << 8 | *z->in++;
    size_t cap = dn < 1u << 20 ? dn + 1 : 1u << 20, o = 0;
    uint8_t* out = (uint8_t*)xmalloc(cap);
    unsigned state = 0;
    uint32_t rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;
    while (o < dn && !z->bad) {
        if (cap - o < 300 && cap < dn) { cap = cap * 2 < dn ? cap * 2 : dn; out = (uint8_t*)xrealloc(out, cap); }
        unsigned ps = (unsigned)o & ((1u << pb) - 1), n;
        if (!bit(z, &z->is_match[state][ps])) {
            unsigned prev = o ? out[o - 1] : 0, m = 1;
            uint16_t* p = z->lit + 0x300 * (((o & ((1u << lp) - 1)) << lc) + (prev >> (8 - lc)));
            if (state >= 7) {
                unsigned mb = out[o - rep0 - 1];
                while (m < 0x100) {
                    unsigned b = mb >> 7 & 1;
                    mb <<= 1;
                    unsigned c = bit(z, p + ((1 + b) << 8) + m);
                    m = m << 1 | c;
                    if (b != c) break;
                }
            }
            while (m < 0x100) m = m << 1 | bit(z, p + m);
            out[o++] = (uint8_t)m;
            state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
            continue;
        }
        if (bit(z, &z->is_rep[state])) {
            if (!o) break;
            if (!bit(z, &z->is_rep0[state])) {
                if (!bit(z, &z->is_rep0_long[state][ps])) {
                    state = state < 7 ? 9 : 11;
                    if (rep0 >= o) break;
                    out[o] = out[o - rep0 - 1];
                    o++;
                    continue;
                }
            } else {
                uint32_t t;
                if (!bit(z, &z->is_rep1[state])) t = rep1;
                else {
                    if (!bit(z, &z->is_rep2[state])) t = rep2;
                    else { t = rep3; rep3 = rep2; }
                    rep2 = rep1;
                }
                rep1 = rep0;
                rep0 = t;
            }
            n = length(z, &z->rep_len, ps);
            state = state < 7 ? 8 : 11;
        } else {
            rep3 = rep2; rep2 = rep1; rep1 = rep0;
            n = length(z, &z->len, ps);
            state = state < 7 ? 7 : 10;
            unsigned s = tree(z, z->slot[n - 2 < 4 ? n - 2 : 3], 6);
            if (s < 4) rep0 = s;
            else {
                int k = (int)(s >> 1) - 1;
                rep0 = (2 | (s & 1)) << k;
                if (s < 14) rep0 += tree_rev(z, z->special + rep0 - s, k);
                else {
                    uint32_t v = 0;
                    for (int i = 0; i < k - 4; i++) {
                        norm(z);
                        z->range >>= 1;
                        unsigned b = z->code >= z->range;
                        if (b) z->code -= z->range;
                        v = v << 1 | b;
                    }
                    rep0 += (v << 4) + tree_rev(z, z->align, 4);
                }
            }
            if (rep0 == 0xFFFFFFFFu) break; // end marker
        }
        if (rep0 >= o) break;
        if (n > dn - o) n = (unsigned)(dn - o);
        if (n > cap - o) { while (cap - o < n) cap = cap * 2 < dn ? cap * 2 : dn; out = (uint8_t*)xrealloc(out, cap); }
        for (unsigned i = 0; i < n; i++) out[o + i] = out[o + i - rep0 - 1];
        o += n;
    }
    bool ok = o == dn;
    free(z);
    if (!ok) { free(out); return NULL; }
    return out;
}
