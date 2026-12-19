// import_gltf.c - glTF 2.0 binary (.glb) and VRM 0.x / 1.0 avatars.
// glTF is right-handed; the app is left-handed and faces +Z. VRM 0.x faces -Z, so its Z axis is mirrored; VRM 1.0 and
// plain glTF face +Z, so X is. Triangles are turned around too: front faces are clockwise here, as in Unity.
#include "avatar.h"
#include "json.h"
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_GIF
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 16384
#define STB_IMAGE_IMPLEMENTATION
#include "stb/stb_image.h"

typedef struct View { const uint8_t* data; size_t stride; int count, comps, type; bool normalized; } View; // one accessor
typedef struct Ctx {
    const Json* j;
    const uint8_t* bin; size_t bin_size;
    vec3 flip;               // per-axis sign
    Avatar* a;
    int* node_map;           // glTF node -> AvNode
    int* mesh_of_node;       // glTF node -> AvMesh or -1
    char* err; size_t err_cap;
} Ctx;

static vec3 flip_v(const Ctx* c, vec3 v) { return v3_scale(v, c->flip); }
static quat flip_q(const Ctx* c, quat q) { // mirroring an axis negates the other two components
    return q_make(q.x * c->flip.y * c->flip.z, q.y * c->flip.x * c->flip.z, q.z * c->flip.x * c->flip.y, q.w);
}
static mat4 flip_m(const Ctx* c, mat4 m) {
    float s[4] = {c->flip.x, c->flip.y, c->flip.z, 1};
    for (int col = 0; col < 4; col++) for (int r = 0; r < 4; r++) m.m[col * 4 + r] *= s[col] * s[r];
    return m;
}
static float srgb_to_linear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

static int comp_size(int type) { return type == 5120 || type == 5121 ? 1 : type == 5122 || type == 5123 ? 2 : 4; }
static const uint8_t* buffer_view(const Ctx* c, int index, size_t* size, size_t* stride) {
    const Json* v = json_at(json_get(c->j, "bufferViews"), index);
    if (!v || json_int(v, "buffer", 0) != 0) return NULL;
    double off = json_num(json_get(v, "byteOffset"), 0), len = json_num(json_get(v, "byteLength"), 0);
    if (off < 0 || len < 0 || off + len > (double)c->bin_size) return NULL;
    *size = (size_t)len;
    if (stride) *stride = (size_t)maxi(json_int(v, "byteStride", 0), 0);
    return c->bin + (size_t)off;
}
static bool accessor(const Ctx* c, int index, View* out) {
    memset(out, 0, sizeof *out);
    const Json* a = json_at(json_get(c->j, "accessors"), index);
    if (!a) return false;
    const char* t = json_str(a, "type", "");
    out->comps = !strcmp(t, "SCALAR") ? 1 : !strcmp(t, "VEC2") ? 2 : !strcmp(t, "VEC3") ? 3 : !strcmp(t, "VEC4") ? 4 : !strcmp(t, "MAT4") ? 16 : 0;
    out->type = json_int(a, "componentType", 0);
    out->count = json_int(a, "count", 0);
    out->normalized = json_bool(a, "normalized", false);
    if (!out->comps || out->count < 0 || out->type < 5120 || out->type > 5126) return false;
    size_t elem = (size_t)(out->comps * comp_size(out->type)), size, stride;
    if (!json_get(a, "bufferView")) return true; // all zero (a sparse-only accessor)
    const uint8_t* p = buffer_view(c, json_int(a, "bufferView", -1), &size, &stride);
    double off = json_num(json_get(a, "byteOffset"), 0);
    if (!p || off < 0 || off > (double)size) return false;
    if (!stride) stride = elem;
    size_t left = size - (size_t)off;
    if (out->count && (left < elem || (left - elem) / stride < (size_t)(out->count - 1))) return false;
    out->data = p + (size_t)off;
    out->stride = stride;
    return true;
}
static void read_f(const View* v, int i, float* out, int n) {
    for (int k = 0; k < n; k++) out[k] = 0;
    if (!v->data || i >= v->count) return;
    const uint8_t* p = v->data + (size_t)i * v->stride;
    for (int k = 0; k < n && k < v->comps; k++) {
        int16_t s; uint16_t u; uint32_t w;
        switch (v->type) {
        case 5126: memcpy(&out[k], p + k * 4, 4); break;
        case 5121: out[k] = v->normalized ? p[k] / 255.0f : p[k]; break;
        case 5123: memcpy(&u, p + k * 2, 2); out[k] = v->normalized ? u / 65535.0f : u; break;
        case 5120: out[k] = v->normalized ? maxf((int8_t)p[k] / 127.0f, -1) : (int8_t)p[k]; break;
        case 5122: memcpy(&s, p + k * 2, 2); out[k] = v->normalized ? maxf(s / 32767.0f, -1) : s; break;
        default: memcpy(&w, p + k * 4, 4); out[k] = (float)w;
        }
        if (!isfinite(out[k])) out[k] = 0;
    }
}
static uint32_t read_u(const View* v, int i, int k) {
    if (!v->data || i >= v->count || k >= v->comps) return 0;
    const uint8_t* p = v->data + (size_t)i * v->stride;
    uint16_t u; uint32_t w;
    if (v->type == 5121) return p[k];
    if (v->type == 5123) { memcpy(&u, p + k * 2, 2); return u; }
    if (v->type == 5125) { memcpy(&w, p + k * 4, 4); return w; }
    return 0;
}

// ---- nodes ----------------------------------------------------------------------------------------
static void add_node(Ctx* c, int index, int parent, int depth) {
    const Json *nodes = json_get(c->j, "nodes"), *n = json_at(nodes, index);
    if (!n || c->node_map[index] >= 0 || depth > 512) return; // each node once, even in a broken file
    AvNode* o = &c->a->nodes[c->a->node_count];
    c->node_map[index] = c->a->node_count++;
    str_copy(o->name, sizeof o->name, json_str(n, "name", "node"));
    o->parent = parent;
    const Json *m = json_get(n, "matrix"), *t = json_get(n, "translation"), *r = json_get(n, "rotation"), *s = json_get(n, "scale");
    if (json_len(m) == 16) {
        mat4 x;
        for (int i = 0; i < 16; i++) x.m[i] = (float)json_num(json_at(m, i), 0);
        m4_decompose(flip_m(c, x), &o->t, &o->r, &o->s);
    } else {
        o->t = flip_v(c, v3((float)json_num(json_at(t, 0), 0), (float)json_num(json_at(t, 1), 0), (float)json_num(json_at(t, 2), 0)));
        o->r = flip_q(c, q_norm(q_make((float)json_num(json_at(r, 0), 0), (float)json_num(json_at(r, 1), 0),
                                       (float)json_num(json_at(r, 2), 0), (float)json_num(json_at(r, 3), 1))));
        o->s = v3((float)json_num(json_at(s, 0), 1), (float)json_num(json_at(s, 1), 1), (float)json_num(json_at(s, 2), 1));
    }
    int me = c->node_map[index];
    const Json* ch = json_get(n, "children");
    for (int i = 0; i < json_len(ch); i++) {
        double k = json_num(json_at(ch, i), -1);
        if (k >= 0 && k < json_len(nodes)) add_node(c, (int)k, me, depth + 1);
    }
}
static int map_node(const Ctx* c, double index) {
    return index >= 0 && index < json_len(json_get(c->j, "nodes")) ? c->node_map[(int)index] : -1;
}

// ---- textures -------------------------------------------------------------------------------------
static void build_mips(AvTexture* t, uint8_t* base) { // box filter; alpha-weighted so cut-out edges keep their colour
    int w = t->w, h = t->h;
    size_t total = 0;
    t->mips = 0;
    for (int mw = w, mh = h;; mw = maxi(mw / 2, 1), mh = maxi(mh / 2, 1)) {
        total += (size_t)mw * (size_t)mh * 4;
        t->mips++;
        if (mw == 1 && mh == 1) break;
    }
    t->data = (uint8_t*)xmalloc(total);
    t->size = total;
    memcpy(t->data, base, (size_t)w * (size_t)h * 4);
    uint8_t* src = t->data;
    for (int m = 1; m < t->mips; m++) {
        int nw = maxi(w / 2, 1), nh = maxi(h / 2, 1);
        uint8_t* dst = src + (size_t)w * (size_t)h * 4;
        for (int y = 0; y < nh; y++) {
            const uint8_t *r0 = src + (size_t)mini(y * 2, h - 1) * (size_t)w * 4, *r1 = src + (size_t)mini(y * 2 + 1, h - 1) * (size_t)w * 4;
            for (int x = 0; x < nw; x++) {
                const uint8_t* p[4] = {r0 + mini(x * 2, w - 1) * 4, r0 + mini(x * 2 + 1, w - 1) * 4, r1 + mini(x * 2, w - 1) * 4, r1 + mini(x * 2 + 1, w - 1) * 4};
                int al = p[0][3] + p[1][3] + p[2][3] + p[3][3];
                uint8_t* d = dst + ((size_t)y * (size_t)nw + (size_t)x) * 4;
                for (int k = 0; k < 3; k++)
                    d[k] = (uint8_t)(al == 1020 ? (p[0][k] + p[1][k] + p[2][k] + p[3][k] + 2) / 4
                                     : al ? (p[0][k] * p[0][3] + p[1][k] * p[1][3] + p[2][k] * p[2][3] + p[3][k] * p[3][3] + al / 2) / al
                                          : (p[0][k] + p[1][k] + p[2][k] + p[3][k]) / 4);
                d[3] = (uint8_t)((al + 2) / 4);
            }
        }
        src = dst;
        w = nw;
        h = nh;
    }
}
static void load_textures(Ctx* c) {
    const Json *tex = json_get(c->j, "textures"), *img = json_get(c->j, "images"), *smp = json_get(c->j, "samplers");
    Avatar* a = c->a;
    a->textures = XNEW_N(AvTexture, json_len(tex));
    a->texture_count = json_len(tex);
    for (int i = 0; i < a->texture_count; i++) {
        const Json *t = json_at(tex, i), *im = json_at(img, json_int(t, "source", -1)), *s = json_at(smp, json_int(t, "sampler", -1));
        AvTexture* o = &a->textures[i];
        str_copy(o->name, sizeof o->name, json_str(im, "name", json_str(t, "name", "texture")));
        o->format = AV_TEX_RGBA8;
        o->srgb = true;
        o->repeat_u = json_int(s, "wrapS", 10497) != 33071;
        o->repeat_v = json_int(s, "wrapT", 10497) != 33071;
        o->linear_filter = json_int(s, "magFilter", 9729) != 9728;
        size_t size = 0;
        const uint8_t* p = buffer_view(c, json_int(im, "bufferView", -1), &size, NULL);
        int w = 0, h = 0, n;
        uint8_t* px = p && size < 0x7fffffff ? stbi_load_from_memory(p, (int)size, &w, &h, &n, 4) : NULL;
        if (!px) {
            log_line("texture %d (%s): cannot read it, using white", i, o->name);
            static uint8_t white[4] = {255, 255, 255, 255};
            o->w = o->h = 1;
            build_mips(o, white);
            continue;
        }
        o->w = w;
        o->h = h;
        build_mips(o, px);
        stbi_image_free(px);
    }
}

// ---- materials ------------------------------------------------------------------------------------
static vec3 read_rgb(const Json* arr, vec3 def, bool srgb) {
    if (json_len(arr) < 3) return def;
    vec3 v = v3((float)json_num(json_at(arr, 0), 0), (float)json_num(json_at(arr, 1), 0), (float)json_num(json_at(arr, 2), 0));
    return srgb ? v3(srgb_to_linear(v.x), srgb_to_linear(v.y), srgb_to_linear(v.z)) : v;
}
static int tex_index(const Ctx* c, const Json* info) { // a glTF textureInfo object
    int i = json_int(info, "index", -1);
    return i < c->a->texture_count ? i : -1;
}
static int tex_prop(const Ctx* c, const Json* props, const char* key) {
    int i = json_int(props, key, -1);
    return i < c->a->texture_count ? i : -1;
}
static void material_mtoon0(Ctx* c, AvMaterial* m, const Json* p) { // VRM 0.x keeps Unity's property names
    const Json *f = json_get(p, "floatProperties"), *v = json_get(p, "vectorProperties"), *t = json_get(p, "textureProperties");
    str_copy(m->source_shader, sizeof m->source_shader, json_str(p, "shader", ""));
    if (!str_ifind(m->source_shader, "MToon")) return;
    const Json* col = json_get(v, "_Color");
    vec3 rgb = read_rgb(col, v3(1, 1, 1), true);
    m->base_color = (vec4){rgb.x, rgb.y, rgb.z, (float)json_num(json_at(col, 3), 1)};
    m->shade_color = read_rgb(json_get(v, "_ShadeColor"), v3(0.94f, 0.64f, 0.71f), true);
    m->tex_base = tex_prop(c, t, "_MainTex");
    m->tex_shade = tex_prop(c, t, "_ShadeTexture");
    m->tex_emission = tex_prop(c, t, "_EmissionMap");
    m->tex_matcap = tex_prop(c, t, "_SphereAdd");
    m->tex_normal = -1;
    m->emission = read_rgb(json_get(v, "_EmissionColor"), v3(0, 0, 0), true);
    const Json* st = json_get(v, "_MainTex"); // offset.xy, scale.xy in this old format
    if (json_len(st) == 4) {
        m->uv_st = (vec4){(float)json_num(json_at(st, 2), 1), (float)json_num(json_at(st, 3), 1), (float)json_num(json_at(st, 0), 0), (float)json_num(json_at(st, 1), 0)};
        if (m->uv_st.x == 0) m->uv_st.x = 1;
        if (m->uv_st.y == 0) m->uv_st.y = 1;
    }
    float shift = json_f(f, "_ShadeShift", 0), toony = json_f(f, "_ShadeToony", 0.9f);
    float hi = lerpf(1.0f, shift, toony); // full light above this N.L, full shade below `shift`
    m->shade_border = ((hi + shift) * 0.5f + 1) * 0.5f;
    m->shade_softness = maxf((hi - shift) * 0.5f, 0);
    m->rim_color = read_rgb(json_get(v, "_RimColor"), v3(0, 0, 0), true);
    m->rim_power = json_f(f, "_RimFresnelPower", 1);
    m->rim_strength = v3_len2(m->rim_color) > 0 ? 1.0f : 0;
    m->matcap_strength = m->tex_matcap >= 0 ? 1.0f : 0;
    int blend = (int)json_f(f, "_BlendMode", 0);
    m->alpha_mode = blend == 1 ? AV_CUTOUT : blend >= 2 ? AV_BLEND : AV_OPAQUE;
    m->zwrite = blend != 2;
    m->cutoff = json_f(f, "_Cutoff", 0.5f);
    int cull = (int)json_f(f, "_CullMode", 2);
    m->cull = cull == 0 ? AV_CULL_NONE : cull == 1 ? AV_CULL_FRONT : AV_CULL_BACK;
    m->tex_outline_mask = tex_prop(c, t, "_OutlineWidthTexture") + 1;
    int owm = (int)json_f(f, "_OutlineWidthMode", 0);
    m->outline_width = owm == 1 ? json_f(f, "_OutlineWidth", 0) * 0.01f : owm == 2 ? json_f(f, "_OutlineWidth", 0) * 0.005f : 0;
    vec3 oc = read_rgb(json_get(v, "_OutlineColor"), v3(0, 0, 0), true);
    m->outline_color = (vec4){oc.x, oc.y, oc.z, 1};
    m->render_order = json_int(p, "renderQueue", m->render_order);
    m->unlit = false;
}
static void load_materials(Ctx* c) {
    const Json *mats = json_get(c->j, "materials"), *vrm0 = json_get(json_get(json_get(c->j, "extensions"), "VRM"), "materialProperties");
    Avatar* a = c->a;
    a->materials = XNEW_N(AvMaterial, json_len(mats) + 1); // one extra default for primitives without a material
    a->material_count = json_len(mats) + 1;
    for (int i = 0; i < a->material_count; i++) {
        const Json *g = json_at(mats, i), *pbr = json_get(g, "pbrMetallicRoughness"), *ext = json_get(g, "extensions");
        AvMaterial* m = &a->materials[i];
        str_copy(m->name, sizeof m->name, json_str(g, "name", "material"));
        str_copy(m->source_shader, sizeof m->source_shader, "glTF PBR");
        const Json* bc = json_get(pbr, "baseColorFactor");
        vec3 rgb = read_rgb(bc, v3(1, 1, 1), false);
        m->base_color = (vec4){rgb.x, rgb.y, rgb.z, (float)json_num(json_at(bc, 3), 1)};
        m->shade_color = v3_mul(rgb, 0.65f);
        const Json* bt = json_get(pbr, "baseColorTexture");
        m->tex_base = tex_index(c, bt);
        m->tex_emission = tex_index(c, json_get(g, "emissiveTexture"));
        m->tex_shade = m->tex_matcap = m->tex_normal = -1;
        m->uv_st = (vec4){1, 1, 0, 0};
        const Json* tt = json_get(json_get(bt, "extensions"), "KHR_texture_transform");
        if (tt) {
            const Json *s = json_get(tt, "scale"), *o = json_get(tt, "offset");
            m->uv_st = (vec4){(float)json_num(json_at(s, 0), 1), (float)json_num(json_at(s, 1), 1), (float)json_num(json_at(o, 0), 0), (float)json_num(json_at(o, 1), 0)};
        }
        m->emission = read_rgb(json_get(g, "emissiveFactor"), v3(0, 0, 0), false);
        m->emission = v3_mul(m->emission, json_f(json_get(ext, "KHR_materials_emissive_strength"), "emissiveStrength", 1));
        const char* am = json_str(g, "alphaMode", "OPAQUE");
        m->alpha_mode = !strcmp(am, "MASK") ? AV_CUTOUT : !strcmp(am, "BLEND") ? AV_BLEND : AV_OPAQUE;
        m->cutoff = json_f(g, "alphaCutoff", 0.5f);
        m->cull = json_bool(g, "doubleSided", false) ? AV_CULL_NONE : AV_CULL_BACK;
        m->zwrite = m->alpha_mode != AV_BLEND;
        m->render_order = m->alpha_mode == AV_BLEND ? 3000 : m->alpha_mode == AV_CUTOUT ? 2450 : 2000;
        m->shade_border = 0.5f;
        m->shade_softness = 0.3f;
        m->shade_strength = 1;
        m->rim_power = 1;
        m->outline_color = (vec4){0, 0, 0, 1};
        m->unlit = json_get(ext, "KHR_materials_unlit") != NULL;
        const Json* mt = json_get(ext, "VRMC_materials_mtoon");
        if (mt) {
            str_copy(m->source_shader, sizeof m->source_shader, "MToon 1.0");
            m->unlit = false;
            m->shade_color = read_rgb(json_get(mt, "shadeColorFactor"), v3(1, 1, 1), false);
            m->tex_shade = tex_index(c, json_get(mt, "shadeMultiplyTexture"));
            float shift = json_f(mt, "shadingShiftFactor", 0), toony = json_f(mt, "shadingToonyFactor", 0.9f);
            m->shade_border = (1 - shift) * 0.5f;
            m->shade_softness = maxf(1 - toony, 0);
            m->tex_matcap = tex_index(c, json_get(mt, "matcapTexture"));
            vec3 mc = read_rgb(json_get(mt, "matcapFactor"), v3(1, 1, 1), false);
            m->matcap_strength = m->tex_matcap >= 0 ? (mc.x + mc.y + mc.z) / 3 : 0;
            m->rim_color = read_rgb(json_get(mt, "parametricRimColorFactor"), v3(0, 0, 0), false);
            m->rim_power = json_f(mt, "parametricRimFresnelPowerFactor", 5);
            m->rim_strength = v3_len2(m->rim_color) > 0 ? 1.0f : 0;
            const char* ow = json_str(mt, "outlineWidthMode", "none");
            m->tex_outline_mask = tex_index(c, json_get(mt, "outlineWidthMultiplyTexture")) + 1;
            m->outline_width = !strcmp(ow, "none") ? 0 : json_f(mt, "outlineWidthFactor", 0) * (!strcmp(ow, "screenCoordinates") ? 0.5f : 1);
            vec3 oc = read_rgb(json_get(mt, "outlineColorFactor"), v3(0, 0, 0), false);
            m->outline_color = (vec4){oc.x, oc.y, oc.z, 1};
            if (json_bool(mt, "transparentWithZWrite", false)) m->zwrite = true;
            m->render_order += json_int(mt, "renderQueueOffsetNumber", 0);
        }
        if (i < json_len(vrm0)) material_mtoon0(c, m, json_at(vrm0, i));
    }
}

// ---- meshes ---------------------------------------------------------------------------------------
static bool load_mesh(Ctx* c, int node, const Json* gn, const Json* gm, AvMesh* out) {
    Avatar* a = c->a;
    const Json *prims = json_get(gm, "primitives"), *skin = json_at(json_get(c->j, "skins"), json_int(gn, "skin", -1));
    str_copy(out->name, sizeof out->name, json_str(gm, "name", json_str(gn, "name", "mesh")));
    out->node = node;
    out->visible = true;
    int np = json_len(prims), targets = 0;
    int* base = XNEW_N(int, np);
    for (int p = 0; p < np; p++) { // primitives that share their vertices (common in VRM) are stored once
        const Json *pr = json_at(prims, p), *at = json_get(pr, "attributes");
        View pos, idx;
        base[p] = -1;
        if (json_int(pr, "mode", 4) != 4 || !accessor(c, json_int(at, "POSITION", -1), &pos) || pos.comps != 3) continue;
        if (json_get(json_get(pr, "extensions"), "KHR_draco_mesh_compression")) continue;
        for (int q = 0; q < p && base[p] < 0; q++)
            if (base[q] >= 0 && json_int(json_get(json_at(prims, q), "attributes"), "POSITION", -2) == json_int(at, "POSITION", -1)) base[p] = base[q];
        if (base[p] < 0) { base[p] = out->vertex_count; out->vertex_count += pos.count; }
        out->index_count += json_get(pr, "indices") ? (accessor(c, json_int(pr, "indices", -1), &idx) ? idx.count : 0) : pos.count;
        out->submesh_count++;
        targets = maxi(targets, json_len(json_get(pr, "targets")));
    }
    if (!out->submesh_count || out->vertex_count > 8000000 || out->index_count > 64000000) { free(base); out->submesh_count = 0; return false; }
    out->vertices = XNEW_N(AvVertex, out->vertex_count);
    out->indices = XNEW_N(uint32_t, out->index_count);
    out->submeshes = XNEW_N(AvSubmesh, out->submesh_count);
    out->morphs = XNEW_N(AvMorph, targets);
    out->morph_default = XNEW_N(float, targets);
    out->morph_count = targets;
    const Json* joints = json_get(skin, "joints");
    if (skin && json_len(joints) > 0 && json_len(joints) < 65536) {
        View ibm;
        bool has = accessor(c, json_int(skin, "inverseBindMatrices", -1), &ibm) && ibm.comps == 16;
        out->joint_count = json_len(joints);
        out->joints = XNEW_N(int, out->joint_count);
        out->inv_bind = XNEW_N(mat4, out->joint_count);
        for (int i = 0; i < out->joint_count; i++) {
            out->joints[i] = maxi(map_node(c, json_num(json_at(joints, i), -1)), 0);
            out->inv_bind[i] = m4_id();
            if (has) read_f(&ibm, i, out->inv_bind[i].m, 16);
            out->inv_bind[i] = flip_m(c, out->inv_bind[i]);
        }
    }
    const Json *names = json_get(json_get(gm, "extras"), "targetNames"), *dw = json_get(gn, "weights") ? json_get(gn, "weights") : json_get(gm, "weights");
    if (!names) names = json_get(json_get(json_at(json_get(json_at(prims, 0), "targets"), 0), "extras"), "targetNames");
    for (int t = 0; t < targets; t++) {
        const Json* n = json_at(names, t);
        if (!n) n = json_get(json_get(json_at(json_get(json_at(prims, 0), "targets"), t), "extras"), "name");
        if (n && n->type == JSON_STRING) str_copy(out->morphs[t].name, sizeof out->morphs[t].name, n->str);
        else str_format(out->morphs[t].name, sizeof out->morphs[t].name, "morph_%d", t);
        out->morph_default[t] = (float)json_num(json_at(dw, t), 0);
    }
    int vdone = 0, idone = 0, sub = 0;
    vec3 *dp = NULL, *dn = NULL;
    for (int p = 0; p < np; p++) {
        if (base[p] < 0) continue;
        const Json *pr = json_at(prims, p), *at = json_get(pr, "attributes");
        View pos, nrm, uv, jn, wt, idx;
        accessor(c, json_int(at, "POSITION", -1), &pos);
        if (base[p] == vdone) { // first use of these vertices
            accessor(c, json_int(at, "NORMAL", -1), &nrm);
            accessor(c, json_int(at, "TEXCOORD_0", -1), &uv);
            bool skinned = accessor(c, json_int(at, "JOINTS_0", -1), &jn) && accessor(c, json_int(at, "WEIGHTS_0", -1), &wt) && out->joint_count;
            for (int i = 0; i < pos.count; i++) {
                AvVertex* v = &out->vertices[vdone + i];
                float f[4];
                read_f(&pos, i, f, 3); v->pos = flip_v(c, v3(f[0], f[1], f[2]));
                read_f(&nrm, i, f, 3); v->nrm = v3_norm(flip_v(c, v3(f[0], f[1], f[2])));
                read_f(&uv, i, f, 2); v->uv = (vec2){f[0], f[1]};
                if (skinned) {
                    float sum = 0;
                    read_f(&wt, i, f, 4);
                    for (int k = 0; k < 4; k++) {
                        uint32_t j = read_u(&jn, i, k);
                        v->joint[k] = (uint16_t)(j < (uint32_t)out->joint_count ? j : 0);
                        v->weight[k] = maxf(f[k], 0);
                        sum += v->weight[k];
                    }
                    if (sum < 1e-6f) { v->weight[0] = 1; sum = 1; }
                    for (int k = 0; k < 4; k++) v->weight[k] /= sum;
                }
            }
            const Json* tg = json_get(pr, "targets");
            dp = (vec3*)xrealloc(dp, sizeof(vec3) * (size_t)(pos.count + 1));
            dn = (vec3*)xrealloc(dn, sizeof(vec3) * (size_t)(pos.count + 1));
            for (int t = 0; t < json_len(tg); t++) {
                const Json* tj = json_at(tg, t);
                int pa = json_int(tj, "POSITION", -1), na = json_int(tj, "NORMAL", -1);
                View vw[2], si, sv;
                if (!accessor(c, pa, &vw[0])) continue;
                accessor(c, na, &vw[1]);
                for (int which = 0; which < 2; which++) {
                    vec3* d = which ? dn : dp;
                    float f[3];
                    for (int i = 0; i < pos.count; i++) { read_f(&vw[which], i, f, 3); d[i] = v3(f[0], f[1], f[2]); }
                    const Json* sp = json_get(json_at(json_get(c->j, "accessors"), which ? na : pa), "sparse");
                    if (!sp) continue;
                    const Json *is = json_get(sp, "indices"), *vs = json_get(sp, "values");
                    int n = json_int(sp, "count", 0);
                    size_t is_size, vs_size;
                    memset(&si, 0, sizeof si);
                    memset(&sv, 0, sizeof sv);
                    si.type = json_int(is, "componentType", 5123); si.comps = 1; si.stride = (size_t)comp_size(si.type); si.count = n;
                    sv.type = 5126; sv.comps = 3; sv.stride = 12; sv.count = n;
                    si.data = buffer_view(c, json_int(is, "bufferView", -1), &is_size, NULL);
                    sv.data = buffer_view(c, json_int(vs, "bufferView", -1), &vs_size, NULL);
                    double io = json_num(json_get(is, "byteOffset"), 0), vo = json_num(json_get(vs, "byteOffset"), 0);
                    if (n < 0 || io < 0 || vo < 0 || !si.data || !sv.data || io + (double)n * (double)si.stride > (double)is_size || vo + (double)n * 12 > (double)vs_size) continue;
                    si.data += (size_t)io;
                    sv.data += (size_t)vo;
                    for (int i = 0; i < n; i++) {
                        uint32_t k = read_u(&si, i, 0);
                        read_f(&sv, i, f, 3);
                        if (k < (uint32_t)pos.count) d[k] = v3(f[0], f[1], f[2]);
                    }
                }
                AvMorph* m = &out->morphs[t];
                int n = 0;
                for (int i = 0; i < pos.count; i++) if (v3_len2(dp[i]) > 1e-12f || v3_len2(dn[i]) > 1e-6f) n++;
                if (!n) continue;
                m->index = (uint32_t*)xrealloc(m->index, sizeof(uint32_t) * (size_t)(m->count + n));
                m->dpos = (vec3*)xrealloc(m->dpos, sizeof(vec3) * (size_t)(m->count + n));
                m->dnrm = (vec3*)xrealloc(m->dnrm, sizeof(vec3) * (size_t)(m->count + n));
                for (int i = 0; i < pos.count; i++) {
                    if (!(v3_len2(dp[i]) > 1e-12f || v3_len2(dn[i]) > 1e-6f)) continue;
                    m->index[m->count] = (uint32_t)(vdone + i);
                    m->dpos[m->count] = flip_v(c, dp[i]);
                    m->dnrm[m->count++] = flip_v(c, dn[i]);
                }
            }
            vdone += pos.count;
        }
        int mi = json_int(pr, "material", -1), n = pos.count;
        bool indexed = accessor(c, json_int(pr, "indices", -1), &idx);
        if (indexed) n = idx.count;
        else if (json_get(pr, "indices")) n = 0; // named but unreadable: counted as nothing above, too
        AvSubmesh* s = &out->submeshes[sub++];
        s->first = idone;
        s->count = n / 3 * 3;
        s->material = mi >= 0 && mi < a->material_count - 1 ? mi : a->material_count - 1;
        for (int i = 0; i < s->count; i++) {
            int at_i = i % 3 == 1 ? i + 1 : i % 3 == 2 ? i - 1 : i;
            uint32_t k = indexed ? read_u(&idx, at_i, 0) : (uint32_t)at_i;
            out->indices[idone++] = (uint32_t)base[p] + (k < (uint32_t)pos.count ? k : 0);
        }
    }
    out->index_count = idone;
    free(dp);
    free(dn);
    free(base);
    return true;
}

// ---- humanoid, expressions, springs -----------------------------------------------------------------
static int human_bone_by_name(const char* n, bool vrm1) { // VRM's names; the thumb was renumbered in 1.0
    static const char* const names[HB_COUNT] = {
        "hips", "leftUpperLeg", "rightUpperLeg", "leftLowerLeg", "rightLowerLeg", "leftFoot", "rightFoot", "spine", "chest",
        "neck", "head", "leftShoulder", "rightShoulder", "leftUpperArm", "rightUpperArm", "leftLowerArm", "rightLowerArm",
        "leftHand", "rightHand", "leftToes", "rightToes", "leftEye", "rightEye", "jaw",
        "leftThumbProximal", "leftThumbIntermediate", "leftThumbDistal", "leftIndexProximal", "leftIndexIntermediate", "leftIndexDistal",
        "leftMiddleProximal", "leftMiddleIntermediate", "leftMiddleDistal", "leftRingProximal", "leftRingIntermediate", "leftRingDistal",
        "leftLittleProximal", "leftLittleIntermediate", "leftLittleDistal",
        "rightThumbProximal", "rightThumbIntermediate", "rightThumbDistal", "rightIndexProximal", "rightIndexIntermediate", "rightIndexDistal",
        "rightMiddleProximal", "rightMiddleIntermediate", "rightMiddleDistal", "rightRingProximal", "rightRingIntermediate", "rightRingDistal",
        "rightLittleProximal", "rightLittleIntermediate", "rightLittleDistal", "upperChest"};
    if (vrm1) {
        if (!strcmp(n, "leftThumbMetacarpal")) return HB_L_THUMB1;
        if (!strcmp(n, "leftThumbProximal")) return HB_L_THUMB2;
        if (!strcmp(n, "rightThumbMetacarpal")) return HB_R_THUMB1;
        if (!strcmp(n, "rightThumbProximal")) return HB_R_THUMB2;
    }
    for (int i = 0; i < HB_COUNT; i++) if (!strcmp(names[i], n)) return i;
    return -1;
}
static void add_bind(AvExpression* e, int mesh, int morph, float w) {
    e->binds = (AvExprBind*)xrealloc(e->binds, sizeof(AvExprBind) * (size_t)(e->count + 1));
    e->binds[e->count++] = (AvExprBind){mesh, morph, w};
}
static AvExpression* add_expression(Avatar* a, const char* name, bool binary) {
    a->expressions = (AvExpression*)xrealloc(a->expressions, sizeof(AvExpression) * (size_t)(a->expression_count + 1));
    AvExpression* e = &a->expressions[a->expression_count++];
    memset(e, 0, sizeof *e);
    str_copy(e->name, sizeof e->name, name);
    e->binary = binary;
    return e;
}
static AvCloth* add_spring(Avatar* a, const char* name) {
    a->cloths = (AvCloth*)xrealloc(a->cloths, sizeof(AvCloth) * (size_t)(a->cloth_count + 1));
    AvCloth* k = &a->cloths[a->cloth_count++];
    memset(k, 0, sizeof *k);
    k->node = -1;
    str_copy(k->name, sizeof k->name, name && *name ? name : "spring");
    k->enabled = true;
    k->type = AV_CLOTH_VRM_SPRING;
    k->collision_mode = 1;
    k->blend = 1;
    k->world_inertia = 1;
    k->move_speed_limit = k->rot_speed_limit = k->local_move_limit = k->local_rot_limit = k->particle_speed_limit = -1;
    return k;
}
static int add_collider(Avatar* a, int node, vec3 p, vec3 q, float r, bool capsule, bool inside) {
    a->colliders = (AvCollider*)xrealloc(a->colliders, sizeof(AvCollider) * (size_t)(a->collider_count + 1));
    AvCollider* k = &a->colliders[a->collider_count];
    memset(k, 0, sizeof *k);
    str_copy(k->name, sizeof k->name, a->nodes[node].name);
    k->node = node;
    k->shape = capsule ? AV_COL_CAPSULE : AV_COL_SPHERE;
    k->a = p;
    k->b = q;
    k->ra = k->rb = r;
    k->inside = inside;
    return a->collider_count++;
}
static void push_int(int** arr, int* n, int v) { *arr = (int*)xrealloc(*arr, sizeof(int) * (size_t)(*n + 1)); (*arr)[(*n)++] = v; }
static vec3 xyz(const Json* o, vec3 def) { return o ? v3(json_f(o, "x", def.x), json_f(o, "y", def.y), json_f(o, "z", def.z)) : def; }

static void load_vrm0(Ctx* c, const Json* vrm) {
    Avatar* a = c->a;
    const Json *meta = json_get(vrm, "meta"), *hb = json_get(json_get(vrm, "humanoid"), "humanBones");
    str_copy(a->source, sizeof a->source, "vrm0");
    str_copy(a->name, sizeof a->name, json_str(meta, "title", ""));
    str_copy(a->author, sizeof a->author, json_str(meta, "author", ""));
    str_copy(a->license, sizeof a->license, json_str(meta, "licenseName", ""));
    for (int i = 0; i < json_len(hb); i++) {
        int b = human_bone_by_name(json_str(json_at(hb, i), "bone", ""), false);
        if (b >= 0) a->human[b] = map_node(c, json_num(json_get(json_at(hb, i), "node"), -1));
    }
    const Json* groups = json_get(json_get(vrm, "blendShapeMaster"), "blendShapeGroups");
    for (int i = 0; i < json_len(groups); i++) {
        const Json *g = json_at(groups, i), *binds = json_get(g, "binds");
        const char* preset = json_str(g, "presetName", "unknown");
        AvExpression* e = add_expression(a, *preset && !str_ieq(preset, "unknown") ? preset : json_str(g, "name", "expression"), json_bool(g, "isBinary", false));
        for (int k = 0; k < json_len(binds); k++) { // `mesh` is a glTF mesh: every node that uses it
            const Json *b = json_at(binds, k), *nodes = json_get(c->j, "nodes");
            for (int n = 0; n < json_len(nodes); n++)
                if (c->mesh_of_node[n] >= 0 && json_int(json_at(nodes, n), "mesh", -1) == json_int(b, "mesh", -2)) {
                    int m = json_int(b, "index", -1);
                    if (m >= 0 && m < a->meshes[c->mesh_of_node[n]].morph_count) add_bind(e, c->mesh_of_node[n], m, json_f(b, "weight", 100) / 100);
                }
        }
    }
    // springs: every collider group once, then each bone group
    const Json *sec = json_get(vrm, "secondaryAnimation"), *cg = json_get(sec, "colliderGroups"), *bg = json_get(sec, "boneGroups");
    int* first = XNEW_N(int, json_len(cg) + 1);
    vec3 off_flip = v3(1, 1, 1); // VRM 0.x stores these in Unity space, which is ours: no mirroring
    for (int i = 0; i < json_len(cg); i++) {
        const Json *g = json_at(cg, i), *cs = json_get(g, "colliders");
        int node = map_node(c, json_num(json_get(g, "node"), -1));
        first[i] = a->collider_count;
        for (int k = 0; node >= 0 && k < json_len(cs); k++) {
            vec3 p = v3_scale(xyz(json_get(json_at(cs, k), "offset"), v3(0, 0, 0)), off_flip);
            add_collider(a, node, p, p, json_f(json_at(cs, k), "radius", 0), false, false);
        }
    }
    first[json_len(cg)] = a->collider_count;
    for (int i = 0; i < json_len(bg); i++) {
        const Json *g = json_at(bg, i), *bones = json_get(g, "bones"), *cgs = json_get(g, "colliderGroups");
        AvCloth* k = add_spring(a, json_str(g, "comment", ""));
        k->angle_restore = av_curve_const(json_f(g, "stiffiness", 1)); // sic, the spelling of the spec
        k->gravity = json_f(g, "gravityPower", 0);
        k->gravity_dir = v3_scale(xyz(json_get(g, "gravityDir"), v3(0, -1, 0)), off_flip);
        k->damping = av_curve_const(json_f(g, "dragForce", 0.4f));
        k->radius = av_curve_const(json_f(g, "hitRadius", 0.02f));
        for (int b = 0; b < json_len(bones); b++) {
            int n = map_node(c, json_num(json_at(bones, b), -1));
            if (n >= 0) push_int(&k->roots, &k->root_count, n);
        }
        for (int b = 0; b < json_len(cgs); b++) {
            double n = json_num(json_at(cgs, b), -1);
            if (n >= 0 && n < json_len(cg)) for (int q = first[(int)n]; q < first[(int)n + 1]; q++) push_int(&k->colliders, &k->collider_count, q);
        }
    }
    free(first);
    const Json* fp = json_get(vrm, "firstPerson");
    a->eye_offset = v3_scale(xyz(json_get(fp, "firstPersonBoneOffset"), v3(0, 0, 0)), off_flip);
    if (!str_ieq(json_str(fp, "lookAtTypeName", ""), "BlendShape"))
        a->eye_range = (vec2){maxf(json_f(json_get(fp, "lookAtVerticalUp"), "yRange", 0), json_f(json_get(fp, "lookAtVerticalDown"), "yRange", 0)),
                              maxf(json_f(json_get(fp, "lookAtHorizontalInner"), "yRange", 0), json_f(json_get(fp, "lookAtHorizontalOuter"), "yRange", 0))};
}
static void load_vrm1(Ctx* c, const Json* vrm, const Json* springs) {
    Avatar* a = c->a;
    const Json *meta = json_get(vrm, "meta"), *hb = json_get(json_get(vrm, "humanoid"), "humanBones");
    str_copy(a->source, sizeof a->source, "vrm1");
    str_copy(a->name, sizeof a->name, json_str(meta, "name", ""));
    const Json* au = json_at(json_get(meta, "authors"), 0);
    str_copy(a->author, sizeof a->author, au && au->type == JSON_STRING ? au->str : "");
    str_copy(a->license, sizeof a->license, json_str(meta, "licenseUrl", ""));
    for (int i = 0; i < json_len(hb); i++) {
        int b = human_bone_by_name(hb->items[i]->key, true);
        if (b >= 0) a->human[b] = map_node(c, json_num(json_get(hb->items[i], "node"), -1));
    }
    const Json* ex = json_get(vrm, "expressions");
    for (int pass = 0; pass < 2; pass++) {
        const Json* set = json_get(ex, pass ? "custom" : "preset");
        for (int i = 0; i < json_len(set); i++) {
            const Json *g = set->items[i], *binds = json_get(g, "morphTargetBinds");
            AvExpression* e = add_expression(a, g->key ? g->key : "expression", json_bool(g, "isBinary", false));
            for (int k = 0; k < json_len(binds); k++) {
                int n = json_int(json_at(binds, k), "node", -1), m = json_int(json_at(binds, k), "index", -1);
                if (n < 0 || n >= json_len(json_get(c->j, "nodes")) || c->mesh_of_node[n] < 0) continue;
                if (m >= 0 && m < a->meshes[c->mesh_of_node[n]].morph_count) add_bind(e, c->mesh_of_node[n], m, json_f(json_at(binds, k), "weight", 1));
            }
        }
    }
    const Json *cs = json_get(springs, "colliders"), *cg = json_get(springs, "colliderGroups"), *sp = json_get(springs, "springs");
    int* map = XNEW_N(int, json_len(cs) + 1);
    for (int i = 0; i < json_len(cs); i++) {
        const Json *k = json_at(cs, i), *shape = json_get(k, "shape"), *s = json_get(shape, "sphere"), *cap = json_get(shape, "capsule"), *o = s ? s : cap;
        int node = map_node(c, json_num(json_get(k, "node"), -1));
        const Json *of = json_get(o, "offset"), *tl = json_get(o, "tail");
        vec3 p = flip_v(c, v3((float)json_num(json_at(of, 0), 0), (float)json_num(json_at(of, 1), 0), (float)json_num(json_at(of, 2), 0)));
        vec3 q = cap ? flip_v(c, v3((float)json_num(json_at(tl, 0), 0), (float)json_num(json_at(tl, 1), 0), (float)json_num(json_at(tl, 2), 0))) : p;
        map[i] = node >= 0 && o ? add_collider(a, node, p, q, json_f(o, "radius", 0), cap != NULL, false) : -1;
    }
    for (int i = 0; i < json_len(sp); i++) {
        const Json *s = json_at(sp, i), *js = json_get(s, "joints"), *gs = json_get(s, "colliderGroups");
        int n = json_len(js);
        if (n < 2) continue;
        AvCloth* k = add_spring(a, json_str(s, "name", ""));
        for (int q = 0; q < n; q++) {
            int node = map_node(c, json_num(json_get(json_at(js, q), "node"), -1));
            if (node < 0) break;
            push_int(&k->joints, &k->joint_count, node);
        }
        for (int q = 0; q < AV_CURVE_N; q++) { // per-joint values along the chain
            const Json* e = json_at(js, (int)(((float)q / (AV_CURVE_N - 1)) * (float)(n - 2) + 0.5f));
            k->angle_restore.v[q] = json_f(e, "stiffness", 1);
            k->damping.v[q] = json_f(e, "dragForce", 0.5f);
            k->radius.v[q] = json_f(e, "hitRadius", 0);
        }
        const Json *e0 = json_at(js, 0), *gd = json_get(e0, "gravityDir");
        k->gravity = json_f(e0, "gravityPower", 0);
        k->gravity_dir = json_len(gd) == 3 ? flip_v(c, v3((float)json_num(json_at(gd, 0), 0), (float)json_num(json_at(gd, 1), -1), (float)json_num(json_at(gd, 2), 0))) : v3(0, -1, 0);
        for (int q = 0; q < json_len(gs); q++) {
            const Json* list = json_get(json_at(cg, (int)json_num(json_at(gs, q), -1)), "colliders");
            for (int r = 0; r < json_len(list); r++) {
                double ci = json_num(json_at(list, r), -1);
                if (ci >= 0 && ci < json_len(cs) && map[(int)ci] >= 0) push_int(&k->colliders, &k->collider_count, map[(int)ci]);
            }
        }
    }
    free(map);
    const Json *la = json_get(vrm, "lookAt"), *lo = json_get(la, "offsetFromHeadBone");
    if (!str_ieq(json_str(la, "type", ""), "expression"))
        a->eye_range = (vec2){maxf(json_f(json_get(la, "rangeMapVerticalUp"), "outputScale", 0), json_f(json_get(la, "rangeMapVerticalDown"), "outputScale", 0)),
                              maxf(json_f(json_get(la, "rangeMapHorizontalInner"), "outputScale", 0), json_f(json_get(la, "rangeMapHorizontalOuter"), "outputScale", 0))};
    if (json_len(lo) == 3) a->eye_offset = flip_v(c, v3((float)json_num(json_at(lo, 0), 0), (float)json_num(json_at(lo, 1), 0), (float)json_num(json_at(lo, 2), 0)));
}

Avatar* import_gltf(const uint8_t* data, size_t size, const char* path, char* err, size_t err_cap) {
    uint32_t h[5];
    if (size < 20) { str_format(err, err_cap, "the file is too short to be an avatar"); return NULL; }
    memcpy(h, data, 20);
    if (h[0] != 0x46546C67) { str_format(err, err_cap, "not a binary glTF file"); return NULL; }
    if (h[1] != 2) { str_format(err, err_cap, "glTF version %u is not supported (only 2)", h[1]); return NULL; }
    if (h[4] != 0x4E4F534A || h[3] > size - 20) { str_format(err, err_cap, "the file is damaged (bad glTF header)"); return NULL; }
    Json* j = json_parse((const char*)data + 20, h[3], err, err_cap);
    if (!j) return NULL;
    Ctx c = {0};
    c.j = j;
    c.err = err;
    c.err_cap = err_cap;
    size_t off = 20 + ((size_t)h[3] + 3) / 4 * 4;
    if (off + 8 <= size) {
        uint32_t b[2];
        memcpy(b, data + off, 8);
        if (b[1] == 0x004E4942) { c.bin = data + off + 8; c.bin_size = b[0] <= size - off - 8 ? b[0] : size - off - 8; }
    }
    const Json *ext = json_get(j, "extensions"), *vrm0 = json_get(ext, "VRM"), *vrm1 = json_get(ext, "VRMC_vrm"), *req = json_get(j, "extensionsRequired");
    for (int i = 0; i < json_len(req); i++) {
        const Json* r = json_at(req, i);
        if (r->type == JSON_STRING && (!strcmp(r->str, "KHR_draco_mesh_compression") || !strcmp(r->str, "EXT_meshopt_compression") || !strcmp(r->str, "KHR_texture_basisu"))) {
            str_format(err, err_cap, "this file uses compression the app does not read (%s); export it without", r->str);
            json_free(j);
            return NULL;
        }
    }
    c.flip = vrm0 ? v3(1, 1, -1) : v3(-1, 1, 1);
    Avatar* a = c.a = XNEW(Avatar);
    for (int i = 0; i < HB_COUNT; i++) a->human[i] = -1;
    str_copy(a->source, sizeof a->source, "gltf");
    const Json *nodes = json_get(j, "nodes"), *meshes = json_get(j, "meshes");
    int nn = json_len(nodes);
    a->nodes = XNEW_N(AvNode, nn);
    c.node_map = XNEW_N(int, nn);
    c.mesh_of_node = XNEW_N(int, nn);
    bool* child = XNEW_N(bool, nn);
    for (int i = 0; i < nn; i++) {
        c.node_map[i] = c.mesh_of_node[i] = -1;
        const Json* ch = json_get(json_at(nodes, i), "children");
        for (int k = 0; k < json_len(ch); k++) { double v = json_num(json_at(ch, k), -1); if (v >= 0 && v < nn) child[(int)v] = true; }
    }
    for (int i = 0; i < nn; i++) if (!child[i]) add_node(&c, i, -1, 0);
    for (int i = 0; i < nn; i++) add_node(&c, i, -1, 0); // whatever a cycle hid
    free(child);
    load_textures(&c);
    load_materials(&c);
    for (int i = 0; i < nn; i++) {
        const Json *n = json_at(nodes, i), *gm = json_at(meshes, json_int(n, "mesh", -1));
        if (!gm) continue;
        a->meshes = (AvMesh*)xrealloc(a->meshes, sizeof(AvMesh) * (size_t)(a->mesh_count + 1));
        memset(&a->meshes[a->mesh_count], 0, sizeof(AvMesh));
        if (load_mesh(&c, c.node_map[i], n, gm, &a->meshes[a->mesh_count])) c.mesh_of_node[i] = a->mesh_count++;
        else log_line("mesh %s: skipped (unsupported)", json_str(gm, "name", "?"));
    }
    if (vrm1) load_vrm1(&c, vrm1, json_get(ext, "VRMC_springBone"));
    else if (vrm0) load_vrm0(&c, vrm0);
    if (!*a->name) { str_copy(a->name, sizeof a->name, path_base(path)); char* dot = strrchr(a->name, '.'); if (dot && dot != a->name) *dot = 0; }
    for (int i = 0; i < nn; i++) {
        const Json* k = json_get(json_get(json_get(json_at(nodes, i), "extensions"), "VRMC_node_constraint"), "constraint");
        static const char* const kinds[3] = {"rotation", "roll", "aim"};
        for (int t = 0; t < 3; t++) {
            const Json* q = json_get(k, kinds[t]);
            int src = map_node(&c, json_num(json_get(q, "source"), -1));
            if (!q || src < 0 || c.node_map[i] < 0) continue;
            const char* ax = json_str(q, t == 1 ? "rollAxis" : "aimAxis", "X");
            vec3 axis = strstr(ax, "X") ? v3(1, 0, 0) : strstr(ax, "Y") ? v3(0, 1, 0) : v3(0, 0, 1);
            if (strstr(ax, "Negative")) axis = v3_mul(axis, -1);
            a->constraints = (AvConstraint*)xrealloc(a->constraints, sizeof(AvConstraint) * (size_t)(a->constraint_count + 1));
            a->constraints[a->constraint_count++] = (AvConstraint){(AvConstraintType)t, c.node_map[i], src, flip_v(&c, axis), clamp01(json_f(q, "weight", 1))};
        }
    }
    free(c.node_map);
    free(c.mesh_of_node);
    json_free(j);
    if (!a->mesh_count) { str_format(err, err_cap, "there is no mesh in this file"); avatar_free(a); return NULL; }
    return a;
}
