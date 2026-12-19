// texture.c - Texture2D objects. Rows stay in Unity's order (bottom row first) and v stays Unity's, see import_mesh.c.
// Sphere maps are the exception: the renderer makes their coordinates itself, so those are stored top row first.
#include "unity_import.h"

enum { F_ALPHA8 = 1, F_RGB24 = 3, F_RGBA32 = 4, F_ARGB32 = 5, F_DXT1 = 10, F_DXT5 = 12, F_BGRA32 = 14, F_BC7 = 25, F_BC4 = 26, F_BC5 = 27, F_R8 = 63 };
typedef struct Source2D { // how the pixels are stored; kept between textures_describe and textures_load
    int format;
    uint8_t* inline_data;
    size_t bytes;
    const BundleFile* at;
    uint64_t off;
    bool normal;
} Source2D;
static size_t level_bytes(int format, int w, int h) {
    size_t blocks = (size_t)((w + 3) / 4) * (size_t)((h + 3) / 4), px = (size_t)w * (size_t)h;
    switch (format) {
    case F_ALPHA8: case F_R8: return px;
    case F_RGB24: return px * 3;
    case F_RGBA32: case F_ARGB32: case F_BGRA32: return px * 4;
    case F_DXT1: case F_BC4: return blocks * 8;
    case F_DXT5: case F_BC5: case F_BC7: return blocks * 16;
    }
    return 0;
}
static size_t all_bytes(int format, int w, int h, int mips) {
    size_t n = 0;
    for (int i = 0; i < mips; i++) n += level_bytes(format, maxi(w >> i, 1), maxi(h >> i, 1));
    return n;
}

int texture_request(Import* im, int64_t id, bool flip) {
    const UObject* o = u_by_id(im->file, id);
    Avatar* a = im->a;
    if (!o || o->class_id != UC_TEXTURE2D) return -1;
    for (int i = 0; i < a->texture_count; i++) if (im->tex[i].id == id && im->tex[i].flip == flip) return i;
    UVal t;
    UArena tmp = {0};
    tmp.limit = 1 << 22;
    int format = -1, w = 0, h = 0, mips = 0;
    if (u_parse(im->file, o, &tmp, &t)) {
        format = (int)u_int(&t, "m_TextureFormat", -1);
        int64_t lw = u_int(&t, "m_Width", 0), lh = u_int(&t, "m_Height", 0), lm = u_int(&t, "m_MipCount", 1);
        if (lw > 0 && lh > 0 && lw <= 16384 && lh <= 16384) { w = (int)lw; h = (int)lh; }
        mips = lm < 1 ? 1 : lm > 15 ? 15 : (int)lm;
        while (mips > 1 && !(maxi(w, h) >> (mips - 1))) mips--;
    }
    char name[96];
    str_copy(name, sizeof name, u_str(&t, "m_Name"));
    if (!w || !level_bytes(format, 4, 4)) {
        log_line("texture %s is left out: %s (format %d)", name, w ? "its format is not supported" : "it cannot be read", format);
        u_arena_free(&tmp);
        return -1;
    }
    a->textures = (AvTexture*)xrealloc(a->textures, sizeof(AvTexture) * (size_t)(a->texture_count + 1));
    im->tex = (TexRequest*)xrealloc(im->tex, sizeof(TexRequest) * (size_t)(a->texture_count + 1));
    AvTexture* x = &a->textures[a->texture_count];
    memset(x, 0, sizeof *x);
    str_copy(x->name, sizeof x->name, name);
    x->w = w;
    x->h = h;
    x->mips = mips;
    x->format = format == F_DXT1 ? AV_TEX_BC1 : format == F_DXT5 ? AV_TEX_BC3 : format == F_BC7 ? AV_TEX_BC7 : AV_TEX_RGBA8;
    x->srgb = u_int(&t, "m_ColorSpace", 1) == 1;
    x->repeat_u = u_int(&t, "m_TextureSettings.m_WrapU", 0) == 0;
    x->repeat_v = u_int(&t, "m_TextureSettings.m_WrapV", 0) == 0;
    x->linear_filter = u_int(&t, "m_TextureSettings.m_FilterMode", 1) != 0;
    im->tex[a->texture_count].id = id;
    im->tex[a->texture_count].flip = flip;
    im->tex[a->texture_count].source = NULL;
    u_arena_free(&tmp);
    return a->texture_count++;
}

void textures_describe(Import* im) {
    Avatar* a = im->a;
    for (int i = 0; i < a->texture_count; i++) {
        UVal t;
        UArena tmp = {0};
        tmp.limit = 1 << 22;
        Source2D* s = XNEW(Source2D);
        im->tex[i].source = s;
        for (int k = 0; k < a->material_count; k++) s->normal |= a->materials[k].tex_normal == i;
        if (u_parse(im->file, u_by_id(im->file, im->tex[i].id), &tmp, &t)) {
            s->format = (int)u_int(&t, "m_TextureFormat", -1);
            s->bytes = all_bytes(s->format, a->textures[i].w, a->textures[i].h, a->textures[i].mips);
            const char* path = u_str(&t, "m_StreamData.path");
            int64_t off = u_int(&t, "m_StreamData.offset", 0), size = u_int(&t, "m_StreamData.size", 0);
            int n = 0;
            if (*path && size > 0) {
                const BundleFile* f = bundle_find(im->bundle, path);
                if (f && off >= 0 && (uint64_t)off <= f->size && s->bytes <= (uint64_t)size && (uint64_t)size <= f->size - (uint64_t)off) { s->at = f; s->off = (uint64_t)off; }
            } else {
                const uint8_t* p = u_bytes(&t, "image data", 1, &n, NULL);
                if (p && (size_t)n >= s->bytes && import_spend(im, s->bytes)) { s->inline_data = (uint8_t*)xmalloc(s->bytes + 1); memcpy(s->inline_data, p, s->bytes); }
            }
        }
        u_arena_free(&tmp);
    }
}

static void to_rgba(const uint8_t* s, int format, int w, int h, uint8_t* d, bool normal) {
    if (level_bytes(format, 1, 1) >= 8) { // blocks
        size_t step = level_bytes(format, 4, 4);
        for (int y = 0; y < h; y += 4) for (int x = 0; x < w; x += 4, s += step) {
            uint8_t px[64];
            for (int i = 0; i < 16; i++) { px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = 0; px[i * 4 + 3] = 255; }
            if (format == F_DXT1) bc1_decode(s, px, false);
            else if (format == F_DXT5) bc3_decode(s, px);
            else if (format == F_BC7) bc7_decode(s, px);
            else { bc4_decode(s, px, 0); if (format == F_BC5) bc4_decode(s + 8, px, 1); }
            for (int j = 0; j < 4 && y + j < h; j++) memcpy(d + ((size_t)(y + j) * (size_t)w + (size_t)x) * 4, px + j * 16, (size_t)mini(4, w - x) * 4);
        }
    } else {
        size_t n = (size_t)w * (size_t)h;
        for (size_t i = 0; i < n; i++) {
            uint8_t* q = d + i * 4;
            switch (format) {
            case F_ALPHA8: q[0] = q[1] = q[2] = 255; q[3] = s[i]; break;
            case F_R8: q[0] = s[i]; q[1] = q[2] = 0; q[3] = 255; break;
            case F_RGB24: memcpy(q, s + i * 3, 3); q[3] = 255; break;
            case F_ARGB32: q[0] = s[i * 4 + 1]; q[1] = s[i * 4 + 2]; q[2] = s[i * 4 + 3]; q[3] = s[i * 4]; break;
            case F_BGRA32: q[0] = s[i * 4 + 2]; q[1] = s[i * 4 + 1]; q[2] = s[i * 4]; q[3] = s[i * 4 + 3]; break;
            default: memcpy(q, s + i * 4, 4);
            }
        }
    }
    if (!normal) return;
    // Unity keeps x in red or, for BC3, in alpha (the other one is 1) and drops z
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
        uint8_t* q = d + i * 4;
        float x = (float)q[0] * (float)q[3] / 65025.0f * 2 - 1, y = (float)q[1] / 255.0f * 2 - 1, z = sqrtf(maxf(1 - x * x - y * y, 0));
        q[0] = (uint8_t)((x * 0.5f + 0.5f) * 255 + 0.5f);
        q[2] = (uint8_t)((z * 0.5f + 0.5f) * 255 + 0.5f);
        q[3] = 255;
    }
}
static void swap_bytes(uint8_t* a, uint8_t* b, size_t n) { for (size_t i = 0; i < n; i++) { uint8_t t = a[i]; a[i] = b[i]; b[i] = t; } }
static bool can_flip(const AvTexture* t) { // a block can be turned over in place when the rows fill it
    if (t->format == AV_TEX_BC7) return false;
    for (int i = 0; t->format != AV_TEX_RGBA8 && i < t->mips; i++) { int h = maxi(t->h >> i, 1); if (h > 4 && h % 4) return false; }
    return true;
}
static void flip_rows(AvTexture* t) {
    uint8_t* p = t->data;
    int bs = t->format == AV_TEX_BC1 ? 8 : 16;
    for (int i = 0; i < t->mips; i++) {
        int w = maxi(t->w >> i, 1), h = maxi(t->h >> i, 1);
        bool raw = t->format == AV_TEX_RGBA8;
        int rows = raw ? h : (h + 3) / 4;
        size_t row = raw ? (size_t)w * 4 : (size_t)((w + 3) / 4) * (size_t)bs;
        for (int y = 0; y < rows / 2; y++) swap_bytes(p + (size_t)y * row, p + (size_t)(rows - 1 - y) * row, row);
        int in = mini(h, 4);
        for (uint8_t* b = p; !raw && b < p + row * (size_t)rows; b += bs) {
            uint8_t* c = b + bs - 4; // colour: a byte per row
            for (int y = 0; y < in / 2; y++) { uint8_t q = c[y]; c[y] = c[in - 1 - y]; c[in - 1 - y] = q; }
            if (bs == 8) continue;
            uint64_t v = 0, o = 0; // alpha: 12 bits per row
            for (int k = 0; k < 6; k++) v |= (uint64_t)b[2 + k] << (8 * k);
            for (int y = 0; y < 4; y++) o |= (v >> (12 * (y < in ? in - 1 - y : y)) & 0xFFF) << (12 * y);
            for (int k = 0; k < 6; k++) b[2 + k] = (uint8_t)(o >> (8 * k));
        }
        p += row * (size_t)rows;
    }
}

typedef struct Order { uint64_t at; int tex; } Order;
static int cmp_order(const void* a, const void* b) {
    const Order *x = (const Order*)a, *y = (const Order*)b;
    return x->at != y->at ? (x->at < y->at ? -1 : 1) : x->tex - y->tex;
}
bool textures_load(Import* im) {
    Avatar* a = im->a;
    Order* order = XNEW_N(Order, a->texture_count); // the stream only moves forward when they are read in file order
    for (int i = 0; i < a->texture_count; i++) {
        const Source2D* s = (const Source2D*)im->tex[i].source;
        order[i].tex = i;
        order[i].at = s->at ? s->at->off + s->off : 0;
    }
    if (a->texture_count) qsort(order, (size_t)a->texture_count, sizeof(Order), cmp_order);
    bool all = true;
    for (int k = 0; k < a->texture_count; k++) {
        AvTexture* t = &a->textures[order[k].tex];
        TexRequest* r = &im->tex[order[k].tex];
        Source2D* s = (Source2D*)r->source;
        uint8_t* raw = s->inline_data;
        s->inline_data = NULL;
        if (!raw && s->at && import_spend(im, s->bytes)) {
            const Source2D* prev = k ? (const Source2D*)im->tex[order[k - 1].tex].source : NULL;
            const AvTexture* p = k ? &a->textures[order[k - 1].tex] : NULL;
            raw = (uint8_t*)xmalloc(s->bytes + 1);
            // the same picture asked for in both row orders: the first copy is still as stored unless it was changed
            bool copy = prev && prev->at == s->at && prev->off == s->off && p->data && p->size == s->bytes && !im->tex[order[k - 1].tex].flip && !prev->normal && (p->format != AV_TEX_RGBA8 || s->format == F_RGBA32);
            if (copy) memcpy(raw, p->data, s->bytes);
            else if (!bundle_read(im->bundle, s->at, s->off, raw, s->bytes)) { free(raw); raw = NULL; }
        }
        bool blocks = s->format == F_DXT1 || s->format == F_DXT5 || s->format == F_BC7;
        size_t rgba = all_bytes(F_RGBA32, t->w, t->h, t->mips);
        if (raw && s->format != F_RGBA32 && (!blocks || s->normal || (r->flip && !can_flip(t))) && import_spend(im, rgba)) {
            uint8_t *d = (uint8_t*)xmalloc(rgba + 1), *q = d, *p = raw;
            for (int i = 0; i < t->mips; i++) {
                int w = maxi(t->w >> i, 1), h = maxi(t->h >> i, 1);
                to_rgba(p, s->format, w, h, q, s->normal);
                p += level_bytes(s->format, w, h);
                q += (size_t)w * (size_t)h * 4;
            }
            free(raw);
            raw = d;
            s->bytes = rgba;
            t->format = AV_TEX_RGBA8;
        } else if (raw && s->format != F_RGBA32 && !blocks) { free(raw); raw = NULL; }
        if (!raw) { // one grey-white pixel keeps every index valid
            log_line("texture %s could not be read", t->name);
            raw = (uint8_t*)xmalloc(4);
            memset(raw, 255, 4);
            t->w = t->h = t->mips = 1;
            t->format = AV_TEX_RGBA8;
            s->bytes = 4;
            all = false;
        }
        t->data = raw;
        t->size = s->bytes;
        if (r->flip) flip_rows(t);
    }
    free(order);
    return all;
}

void texture_forget(Import* im, int i) {
    Source2D* s = (Source2D*)im->tex[i].source;
    if (s) free(s->inline_data);
    free(s);
}
vec3 texture_average(const AvTexture* t) {
    size_t last = level_bytes(t->format == AV_TEX_BC1 ? F_DXT1 : t->format == AV_TEX_RGBA8 ? F_RGBA32 : F_BC7, maxi(t->w >> (t->mips - 1), 1), maxi(t->h >> (t->mips - 1), 1));
    if (!t->data || last > t->size) return v3(1, 1, 1);
    const uint8_t* p = t->data + t->size - last;
    uint8_t px[64];
    if (t->format == AV_TEX_BC1) bc1_decode(p, px, true);
    else if (t->format == AV_TEX_BC3) bc3_decode(p, px);
    else if (t->format == AV_TEX_BC7) bc7_decode(p, px);
    else memcpy(px, p, 4);
    float c[3];
    for (int i = 0; i < 3; i++) { c[i] = (float)px[i] / 255.0f; if (t->srgb) c[i] = srgb_linear(c[i]); }
    return v3(c[0], c[1], c[2]);
}
