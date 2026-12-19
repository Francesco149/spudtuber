#include "container.h"
#include "inflate.h"
#include "lz.h"

static uint32_t le16(const uint8_t* p) { return (uint32_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t be32(const uint8_t* p) { return (uint32_t)p[3] | (uint32_t)p[2] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 24; }
static uint64_t be64(const uint8_t* p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }

// ---- zip --------------------------------------------------------------------------------------------
bool zip_open(Zip* z, const uint8_t* d, size_t size) {
    memset(z, 0, sizeof *z);
    if (size < 22) return false;
    size_t e = size - 22, low = e > 65535 ? e - 65535 : 0;
    while (le32(d + e) != 0x06054b50) { if (e == low) return false; e--; }
    size_t n = le16(d + e + 10), len = le32(d + e + 12), off = le32(d + e + 16);
    if (off > e || len > e - off || n > len / 46) return false; // also refuses zip64, which a mod never needs
    z->entries = XNEW_N(ZipEntry, n);
    const uint8_t *p = d + off, *end = p + len;
    for (size_t i = 0; i < n; i++) {
        if (end - p < 46 || le32(p) != 0x02014b50) break;
        size_t nl = le16(p + 28), skip = 46 + nl + le16(p + 30) + le16(p + 32), at = le32(p + 42), packed = le32(p + 20);
        if (skip > (size_t)(end - p)) break;
        if (at < size && size - at >= 30 && le32(d + at) == 0x04034b50 && !(le16(p + 8) & 1)) {
            size_t body = at + 30 + le16(d + at + 26) + le16(d + at + 28);
            if (body <= size && packed <= size - body) {
                ZipEntry* q = &z->entries[z->count++];
                size_t k = nl < sizeof q->name - 1 ? nl : sizeof q->name - 1;
                memcpy(q->name, p + 46, k);
                q->data = d + body;
                q->packed = packed;
                q->size = le32(p + 24);
                q->method = (int)le16(p + 10);
            }
        }
        p += skip;
    }
    return z->count > 0;
}
void zip_close(Zip* z) { free(z->entries); memset(z, 0, sizeof *z); }
const ZipEntry* zip_find(const Zip* z, const char* name) {
    for (int i = 0; i < z->count; i++) if (str_ieq(path_base(z->entries[i].name), name)) return &z->entries[i];
    return NULL;
}

// ---- source -----------------------------------------------------------------------------------------
struct Source {
    const uint8_t* data;
    size_t packed, size, pos;
    Inflate* z; // NULL: plain memory
};
Source* source_open_memory(const uint8_t* data, size_t size) {
    Source* s = XNEW(Source);
    s->data = data;
    s->packed = s->size = size;
    return s;
}
Source* source_open(const ZipEntry* e) {
    if (e->method == 0) return source_open_memory(e->data, e->packed);
    if (e->method != 8) return NULL;
    // DEFLATE never packs better than 1032:1; a larger claim is a broken file
    if (e->size / 1032 > e->packed) return NULL;
    Source* s = source_open_memory(e->data, e->packed);
    s->size = e->size;
    s->z = inflate_open(e->data, e->packed);
    return s;
}
void source_close(Source* s) {
    if (!s) return;
    if (s->z) inflate_close(s->z);
    free(s);
}
size_t source_size(const Source* s) { return s->size; }
bool source_read(Source* s, size_t off, void* dst, size_t n) {
    if (off > s->size || n > s->size - off) return false;
    if (!s->z) { if (n) memcpy(dst, s->data + off, n); return true; }
    if (off < s->pos) {
        inflate_close(s->z);
        s->z = inflate_open(s->data, s->packed);
        s->pos = 0;
    }
    s->pos += inflate_read(s->z, NULL, off - s->pos);
    if (s->pos != off) return false;
    size_t k = inflate_read(s->z, (uint8_t*)dst, n);
    s->pos += k;
    return k == n;
}

// ---- UnityFS ----------------------------------------------------------------------------------------
enum { PACK_NONE, PACK_LZMA, PACK_LZ4, PACK_LZ4HC };
typedef struct Block { uint64_t uoff, coff; uint32_t usize, csize; int pack; } Block;
struct Bundle {
    Source* src;
    int block_count, file_count, cached; // cached: index of the block in `buf`
    Block* blocks;
    BundleFile* files;
    uint8_t* buf;
};
static uint8_t* unpack(int pack, const uint8_t* src, size_t csize, size_t usize) { // malloc'd
    if (pack == PACK_LZMA) return lzma_decode(src, csize, usize);
    if ((pack != PACK_LZ4 && pack != PACK_LZ4HC) || usize / 256 > csize) return NULL; // LZ4 stays under 255:1
    uint8_t* out = (uint8_t*)xmalloc(usize + 1);
    if (lz4_decode(src, csize, out, usize)) return out;
    free(out);
    return NULL;
}
static bool parse_info(Bundle* b, const uint8_t* p, size_t n, uint64_t data_at) {
    if (n < 24) return false;
    uint32_t blocks = be32(p + 16);
    size_t at = 20;
    if (blocks > (n - at) / 10) return false;
    b->blocks = XNEW_N(Block, blocks);
    uint64_t uoff = 0;
    for (uint32_t i = 0; i < blocks; i++, at += 10) {
        Block* k = &b->blocks[i];
        k->usize = be32(p + at);
        k->csize = be32(p + at + 4);
        k->pack = p[at + 9] & 0x3F;
        k->uoff = uoff;
        k->coff = data_at;
        uoff += k->usize;
        data_at += k->csize;
        if (data_at > source_size(b->src)) return false;
        // no more than the method can really pack, so a claimed size can be trusted for an allocation
        if (k->pack == PACK_NONE ? k->usize != k->csize : k->usize / (k->pack == PACK_LZMA ? 16384 : 256) > k->csize) return false;
    }
    b->block_count = (int)blocks;
    if (n - at < 4) return false;
    uint32_t files = be32(p + at);
    at += 4;
    if (files > (n - at) / 21) return false;
    b->files = XNEW_N(BundleFile, files);
    for (uint32_t i = 0; i < files; i++) {
        BundleFile* f = &b->files[i];
        if (n - at < 21) return false;
        f->off = be64(p + at);
        f->size = be64(p + at + 8);
        f->flags = be32(p + at + 16);
        at += 20;
        const uint8_t* z = (const uint8_t*)memchr(p + at, 0, n - at);
        if (!z || f->off > uoff || f->size > uoff - f->off) return false;
        str_copy(f->name, sizeof f->name, (const char*)p + at);
        at = (size_t)(z - p) + 1;
        b->file_count++;
    }
    return true;
}
Bundle* bundle_open(Source* s, char* err, size_t cap) {
    Bundle* b = XNEW(Bundle);
    uint8_t h[256], *info = NULL, *raw = NULL;
    b->src = s;
    b->cached = -1;
    size_t n = s ? source_size(s) : 0, p = 12;
    if (n > sizeof h) n = sizeof h;
    if (!s || !source_read(s, 0, h, n)) goto broken;
    if (n < 64 || memcmp(h, "UnityFS", 8)) { str_copy(err, cap, "the model data inside this file is not in a format this app knows"); goto fail; }
    uint32_t ver = be32(h + 8);
    for (int i = 0; i < 2; i++) { // two version strings
        const uint8_t* z = (const uint8_t*)memchr(h + p, 0, n - p);
        if (!z) goto broken;
        p = (size_t)(z - h) + 1;
    }
    if (p + 20 > n) goto broken;
    uint32_t csize = be32(h + p + 8), usize = be32(h + p + 12), flags = be32(h + p + 16);
    p += 20;
    if (ver < 6 || ver > 8) { str_format(err, cap, "this file was made with an unsupported Unity version (bundle format %u)", ver); goto fail; }
    if (ver >= 7) p = (p + 15) & ~(size_t)15;
    if (csize > source_size(s) || usize > 64u << 20) goto broken;
    bool at_end = flags & 0x80;
    size_t at = at_end ? source_size(s) - csize : p;
    if (!at_end) p += csize;
    if (flags & 0x200) p = (p + 15) & ~(size_t)15;
    raw = (uint8_t*)xmalloc((size_t)csize + 1);
    if (!source_read(s, at, raw, csize)) goto broken;
    int pack = (int)(flags & 0x3F);
    if (pack == PACK_NONE) { info = raw; raw = NULL; usize = csize; }
    else info = unpack(pack, raw, csize, usize);
    if (!info || !parse_info(b, info, usize, p)) goto broken;
    free(raw);
    free(info);
    return b;
broken:
    str_copy(err, cap, "this file is damaged: the model data inside it cannot be read");
fail:
    free(raw);
    free(info);
    bundle_close(b);
    return NULL;
}
void bundle_close(Bundle* b) {
    if (!b) return;
    source_close(b->src);
    free(b->blocks);
    free(b->files);
    free(b->buf);
    free(b);
}
int bundle_count(const Bundle* b) { return b->file_count; }
const BundleFile* bundle_file(const Bundle* b, int i) { return &b->files[i]; }
const BundleFile* bundle_find(const Bundle* b, const char* path) {
    for (int i = 0; i < b->file_count; i++) if (!strcmp(path_base(b->files[i].name), path_base(path))) return &b->files[i];
    return NULL;
}
bool bundle_read(Bundle* b, const BundleFile* f, uint64_t off, void* dst, size_t n) {
    if (off > f->size || n > f->size - off) return false;
    uint64_t at = f->off + off;
    uint8_t* out = (uint8_t*)dst;
    int lo = 0, hi = b->block_count;
    while (lo < hi) { // first block that ends after `at`
        int mid = (lo + hi) / 2;
        if (b->blocks[mid].uoff + b->blocks[mid].usize > at) hi = mid; else lo = mid + 1;
    }
    for (; n && lo < b->block_count; lo++) {
        const Block* k = &b->blocks[lo];
        size_t skip = (size_t)(at - k->uoff), take = k->usize - skip;
        if (take > n) take = n;
        if (k->pack == PACK_NONE) {
            if (!source_read(b->src, (size_t)k->coff + skip, out, take)) return false;
        } else {
            if (b->cached != lo) {
                free(b->buf);
                b->buf = NULL;
                b->cached = -1;
                uint8_t* raw = (uint8_t*)xmalloc((size_t)k->csize + 1);
                bool ok = source_read(b->src, (size_t)k->coff, raw, k->csize);
                // a whole LZ4 block can go straight to where it is wanted
                if (ok && k->pack != PACK_LZMA && !skip && take == k->usize) {
                    ok = (k->pack == PACK_LZ4 || k->pack == PACK_LZ4HC) && lz4_decode(raw, k->csize, out, take);
                    free(raw);
                    if (!ok) return false;
                    goto next;
                }
                if (ok) b->buf = unpack(k->pack, raw, k->csize, k->usize);
                free(raw);
                if (!b->buf) return false;
                b->cached = lo;
            }
            memcpy(out, b->buf + skip, take);
        }
    next:
        at += take;
        out += take;
        n -= take;
    }
    return n == 0;
}
