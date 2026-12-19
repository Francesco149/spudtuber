// render.c - see render.h
#include "render.h"
#include "sokol/sokol_gfx.h"
#define SOKOL_SHDC_IMPL
#include "shaders/avatar.glsl.h"
#include "shaders/post.glsl.h"

float ui_pan(void); // ui.cpp

#define BONES_PER_ROW 340 // must match avatar.glsl

typedef struct GStatic { float uv[2]; uint16_t joint[4]; uint8_t weight[4]; } GStatic; // 20 bytes
typedef struct GDyn { float pos[3]; int16_t nrm[4]; } GDyn;                             // 20 bytes

typedef struct GpuMesh {
    sg_buffer vb_static, vb_dyn, ib; // vb_dyn: the rest shape, used while nothing deforms it
    bool index32;
    int bone_base, dyn_offset;       // dyn_offset: bytes into the shared transient buffer
    GDyn* dyn;                       // current shape, for meshes that can deform
    vec3 *work_p, *work_n;
    uint32_t seen_rev;
    bool deformed;
} GpuMesh;
typedef struct GpuTexture { sg_image img; sg_view view; sg_sampler smp; bool opaque; } GpuTexture;
typedef struct DrawItem { int mesh, sub, order; } DrawItem;

static struct {
    sg_shader sh_toon, sh_lite, sh_outline, sh_bg, sh_bright, sh_blur, sh_comp;
    sg_pipeline pip[2][3][3][2];     // [lite][cull][alpha][zwrite]
    sg_pipeline pip_outline[3];      // [cull]
    sg_pipeline pip_bg, pip_bright, pip_blur;
    sg_pipeline pip_comp[4]; int comp_format[4];
    sg_image color, resolve, depth, bloom[2];
    sg_view v_color, v_resolve, v_depth, v_scene, v_bloom_att[2], v_bloom[2];
    sg_sampler smp_clamp, smp_point;
    sg_image white; sg_view v_white;
    sg_image bg; sg_view v_bg; int bg_w, bg_h;
    sg_image bones; sg_view v_bones; int bone_rows;
    float* bone_data;
    int w, h, msaa, msaa_max; bool has_bloom, soften;
    const Avatar* avatar;
    GpuMesh* meshes; GpuTexture* textures;
    DrawItem* items; int item_count;
    sg_buffer dyn; int dyn_size;
    RenderStats stats;
} R;

static float to_linear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static vec3 v3_linear(vec3 c) { return v3(to_linear(c.x), to_linear(c.y), to_linear(c.z)); }
static vec4 v4_of(vec3 v, float w) { vec4 r = {v.x, v.y, v.z, w}; return r; }

void render_init(void) {
    sg_backend b = sg_query_backend();
    R.msaa_max = sg_query_pixelformat(SG_PIXELFORMAT_SRGB8A8).msaa ? 8 : 1;
    R.sh_toon = sg_make_shader(toon_shader_desc(b));
    R.sh_lite = sg_make_shader(lite_shader_desc(b));
    R.sh_outline = sg_make_shader(outline_shader_desc(b));
    R.sh_bg = sg_make_shader(background_shader_desc(b));
    R.sh_bright = sg_make_shader(bright_shader_desc(b));
    R.sh_blur = sg_make_shader(blur_shader_desc(b));
    R.sh_comp = sg_make_shader(composite_shader_desc(b));
    R.smp_clamp = sg_make_sampler(&(sg_sampler_desc){.min_filter = SG_FILTER_LINEAR, .mag_filter = SG_FILTER_LINEAR,
                                                     .wrap_u = SG_WRAP_CLAMP_TO_EDGE, .wrap_v = SG_WRAP_CLAMP_TO_EDGE});
    R.smp_point = sg_make_sampler(&(sg_sampler_desc){.min_filter = SG_FILTER_NEAREST, .mag_filter = SG_FILTER_NEAREST,
                                                     .wrap_u = SG_WRAP_CLAMP_TO_EDGE, .wrap_v = SG_WRAP_CLAMP_TO_EDGE});
    static const uint32_t w = 0xFFFFFFFF;
    R.white = sg_make_image(&(sg_image_desc){.width = 1, .height = 1, .pixel_format = SG_PIXELFORMAT_RGBA8, .data = SG_RANGE(w)});
    R.v_white = sg_make_view(&(sg_view_desc){.texture.image = R.white});
}

static void destroy_targets(void) {
    sg_view* v[] = {&R.v_color, &R.v_resolve, &R.v_depth, &R.v_scene, &R.v_bloom_att[0], &R.v_bloom_att[1], &R.v_bloom[0], &R.v_bloom[1]};
    sg_image* m[] = {&R.color, &R.resolve, &R.depth, &R.bloom[0], &R.bloom[1]};
    for (int i = 0; i < ARRAY_LEN(v); i++) { if (v[i]->id) sg_destroy_view(*v[i]); v[i]->id = 0; }
    for (int i = 0; i < ARRAY_LEN(m); i++) { if (m[i]->id) sg_destroy_image(*m[i]); m[i]->id = 0; }
    R.w = R.h = 0;
}
static void destroy_scene_pipelines(void) {
    sg_pipeline* p = &R.pip[0][0][0][0];
    for (int i = 0; i < (int)(sizeof R.pip / sizeof *p); i++) { if (p[i].id) sg_destroy_pipeline(p[i]); p[i].id = 0; }
    for (int i = 0; i < 3; i++) { if (R.pip_outline[i].id) sg_destroy_pipeline(R.pip_outline[i]); R.pip_outline[i].id = 0; }
    if (R.pip_bg.id) sg_destroy_pipeline(R.pip_bg);
    R.pip_bg.id = 0;
}
static void ensure_targets(int w, int h, int msaa, bool bloom) {
    msaa = mini(msaa, R.msaa_max); // what this GPU turned out to do for this format
    if (w == R.w && h == R.h && msaa == R.msaa && bloom == R.has_bloom) return;
    destroy_targets();
    for (;; msaa /= 2) {
        R.color = sg_make_image(&(sg_image_desc){.usage.color_attachment = true, .width = w, .height = h, .pixel_format = SG_PIXELFORMAT_SRGB8A8, .sample_count = msaa});
        if (msaa == 1 || sg_query_image_state(R.color) == SG_RESOURCESTATE_VALID) break;
        log_line("graphics: %dx multisampling is not available", msaa);
        sg_destroy_image(R.color);
        R.msaa_max = msaa / 2;
    }
    if (msaa != R.msaa) destroy_scene_pipelines();
    R.w = w; R.h = h; R.msaa = msaa; R.has_bloom = bloom;
    R.v_color = sg_make_view(&(sg_view_desc){.color_attachment.image = R.color});
    if (msaa > 1) {
        R.resolve = sg_make_image(&(sg_image_desc){.usage.resolve_attachment = true, .width = w, .height = h, .pixel_format = SG_PIXELFORMAT_SRGB8A8, .sample_count = 1});
        R.v_resolve = sg_make_view(&(sg_view_desc){.resolve_attachment.image = R.resolve});
    }
    R.depth = sg_make_image(&(sg_image_desc){.usage.depth_stencil_attachment = true, .width = w, .height = h, .pixel_format = SG_PIXELFORMAT_DEPTH, .sample_count = msaa});
    R.v_depth = sg_make_view(&(sg_view_desc){.depth_stencil_attachment.image = R.depth});
    R.v_scene = sg_make_view(&(sg_view_desc){.texture.image = msaa > 1 ? R.resolve : R.color});
    if (bloom) {
        int bw = maxi(w / 4, 1), bh = maxi(h / 4, 1);
        for (int i = 0; i < 2; i++) {
            R.bloom[i] = sg_make_image(&(sg_image_desc){.usage.color_attachment = true, .width = bw, .height = bh, .pixel_format = SG_PIXELFORMAT_RGBA8, .sample_count = 1});
            R.v_bloom_att[i] = sg_make_view(&(sg_view_desc){.color_attachment.image = R.bloom[i]});
            R.v_bloom[i] = sg_make_view(&(sg_view_desc){.texture.image = R.bloom[i]});
        }
    }
}

// ---- pipelines, made when first needed ------------------------------------------------------------
static sg_vertex_layout_state avatar_layout(void) {
    return (sg_vertex_layout_state){
        .buffers = {[0].stride = sizeof(GDyn), [1].stride = sizeof(GStatic)},
        .attrs = {[ATTR_toon_pos] = {.buffer_index = 0, .format = SG_VERTEXFORMAT_FLOAT3},
                  [ATTR_toon_nrm] = {.buffer_index = 0, .offset = 12, .format = SG_VERTEXFORMAT_SHORT4N},
                  [ATTR_toon_uv] = {.buffer_index = 1, .format = SG_VERTEXFORMAT_FLOAT2},
                  [ATTR_toon_joint] = {.buffer_index = 1, .offset = 8, .format = SG_VERTEXFORMAT_USHORT4},
                  [ATTR_toon_weight] = {.buffer_index = 1, .offset = 16, .format = SG_VERTEXFORMAT_UBYTE4N}}};
}
static const sg_blend_state blend_pma = {.enabled = true, .src_factor_rgb = SG_BLENDFACTOR_ONE, .dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
                                         .src_factor_alpha = SG_BLENDFACTOR_ONE, .dst_factor_alpha = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA};
static sg_cull_mode cull_of(int c) { return c == AV_CULL_BACK ? SG_CULLMODE_BACK : c == AV_CULL_FRONT ? SG_CULLMODE_FRONT : SG_CULLMODE_NONE; }
static sg_pipeline scene_pipeline(bool lite, int cull, int alpha, bool zwrite) {
    sg_pipeline* p = &R.pip[lite][cull][alpha][zwrite];
    if (!p->id)
        *p = sg_make_pipeline(&(sg_pipeline_desc){
            .shader = lite ? R.sh_lite : R.sh_toon, .layout = avatar_layout(), .index_type = SG_INDEXTYPE_UINT32,
            .depth = {.pixel_format = SG_PIXELFORMAT_DEPTH, .compare = SG_COMPAREFUNC_LESS_EQUAL, .write_enabled = zwrite},
            .colors[0] = {.pixel_format = SG_PIXELFORMAT_SRGB8A8, .blend = alpha == AV_BLEND ? blend_pma : (sg_blend_state){0}},
            .cull_mode = cull_of(cull), .face_winding = SG_FACEWINDING_CW, .sample_count = R.msaa,
            .alpha_to_coverage_enabled = alpha == AV_CUTOUT && R.msaa > 1, .label = "avatar"});
    return *p;
}
static sg_pipeline outline_pipeline(int cull) { // inverted hull: draw the faces the body itself does not
    sg_pipeline* p = &R.pip_outline[cull];
    if (!p->id)
        *p = sg_make_pipeline(&(sg_pipeline_desc){
            .shader = R.sh_outline, .layout = avatar_layout(), .index_type = SG_INDEXTYPE_UINT32,
            .depth = {.pixel_format = SG_PIXELFORMAT_DEPTH, .compare = SG_COMPAREFUNC_LESS_EQUAL, .write_enabled = true},
            .colors[0] = {.pixel_format = SG_PIXELFORMAT_SRGB8A8},
            .cull_mode = cull == AV_CULL_FRONT ? SG_CULLMODE_BACK : SG_CULLMODE_FRONT, .face_winding = SG_FACEWINDING_CW, .sample_count = R.msaa, .label = "outline"});
    return *p;
}
static sg_pipeline full_pipeline(sg_shader sh, sg_pixel_format color, sg_pixel_format depth, int samples, bool blend, const char* label) {
    return sg_make_pipeline(&(sg_pipeline_desc){
        .shader = sh, .depth = {.pixel_format = depth, .compare = SG_COMPAREFUNC_ALWAYS},
        .colors[0] = {.pixel_format = color, .blend = blend ? blend_pma : (sg_blend_state){0}}, .sample_count = samples, .label = label});
}

// ---- avatar upload --------------------------------------------------------------------------------
static void free_avatar(void) {
    if (!R.avatar) return;
    for (int i = 0; i < R.avatar->mesh_count; i++) {
        GpuMesh* g = &R.meshes[i];
        sg_destroy_buffer(g->vb_static);
        sg_destroy_buffer(g->vb_dyn);
        sg_destroy_buffer(g->ib);
        free(g->dyn); free(g->work_p); free(g->work_n);
    }
    for (int i = 0; i < R.avatar->texture_count; i++) {
        if (!R.textures[i].img.id) continue;
        sg_destroy_view(R.textures[i].view);
        sg_destroy_image(R.textures[i].img);
        sg_destroy_sampler(R.textures[i].smp);
    }
    if (R.dyn.id) sg_destroy_buffer(R.dyn);
    if (R.bones.id) { sg_destroy_view(R.v_bones); sg_destroy_image(R.bones); }
    free(R.meshes); free(R.textures); free(R.items); free(R.bone_data);
    R.avatar = NULL; R.meshes = NULL; R.textures = NULL; R.items = NULL; R.bone_data = NULL;
    R.item_count = 0; R.dyn.id = 0; R.bones.id = 0; R.dyn_size = 0;
}
static size_t mip_bytes(AvTexFormat f, int w, int h) {
    size_t bw = (size_t)(w + 3) / 4, bh = (size_t)(h + 3) / 4;
    return f == AV_TEX_RGBA8 ? (size_t)w * (size_t)h * 4 : bw * bh * (f == AV_TEX_BC1 ? 8 : 16);
}
static void upload_texture(const AvTexture* t, GpuTexture* g, int max_size) {
    sg_pixel_format f = t->format == AV_TEX_RGBA8 ? (t->srgb ? SG_PIXELFORMAT_SRGB8A8 : SG_PIXELFORMAT_RGBA8)
                        : t->format == AV_TEX_BC1 ? (t->srgb ? SG_PIXELFORMAT_BC1_SRGBA : SG_PIXELFORMAT_BC1_RGBA)
                        : t->format == AV_TEX_BC3 ? (t->srgb ? SG_PIXELFORMAT_BC3_SRGBA : SG_PIXELFORMAT_BC3_RGBA)
                                                  : (t->srgb ? SG_PIXELFORMAT_BC7_SRGBA : SG_PIXELFORMAT_BC7_RGBA);
    const uint8_t* p = t->data;
    int w = t->w, h = t->h, skip = 0;
    while (skip + 1 < t->mips && maxi(w, h) > max_size) { // smaller textures: start at a lower mip
        if (t->format != AV_TEX_RGBA8 && (((w / 2) & 3) || ((h / 2) & 3))) break; // block formats need multiples of 4 at the top
        p += mip_bytes(t->format, w, h);
        w = maxi(w / 2, 1);
        h = maxi(h / 2, 1);
        skip++;
    }
    int mips = mini(t->mips - skip, 16);
    g->img = sg_make_image(&(sg_image_desc){.usage.write_unsealed = true, .width = w, .height = h, .num_mipmaps = mips, .pixel_format = f, .label = t->name});
    if (sg_query_image_state(g->img) == SG_RESOURCESTATE_FAILED) { log_line("texture %s: the GPU refused it", t->name); return; }
    for (int m = 0, mw = w, mh = h; m < mips; m++, mw = maxi(mw / 2, 1), mh = maxi(mh / 2, 1)) {
        size_t n = mip_bytes(t->format, mw, mh);
        if ((size_t)(p - t->data) + n > t->size) break;
        sg_write_image_unsealed(&(sg_write_image_desc){.src.data = {p, n}, .dst = {.image = g->img, .mip_level = m}});
        p += n;
    }
    sg_seal_image(g->img);
    g->view = sg_make_view(&(sg_view_desc){.texture.image = g->img});
    sg_filter flt = t->linear_filter ? SG_FILTER_LINEAR : SG_FILTER_NEAREST;
    g->smp = sg_make_sampler(&(sg_sampler_desc){.min_filter = flt, .mag_filter = flt, .mipmap_filter = mips > 1 ? SG_FILTER_LINEAR : SG_FILTER_NEAREST,
                                                .wrap_u = t->repeat_u ? SG_WRAP_REPEAT : SG_WRAP_CLAMP_TO_EDGE, .wrap_v = t->repeat_v ? SG_WRAP_REPEAT : SG_WRAP_CLAMP_TO_EDGE,
                                                .max_anisotropy = t->linear_filter && mips > 1 ? 4 : 1});
}
static int16_t snorm(float v) { return (int16_t)(clampf(v, -1, 1) * 32767.0f); }
static void pack_dyn(GDyn* d, vec3 p, vec3 n) {
    d->pos[0] = p.x; d->pos[1] = p.y; d->pos[2] = p.z;
    float m = maxf(fabsf(n.x), maxf(fabsf(n.y), fabsf(n.z)));
    if (m > 1) n = v3_mul(n, 1 / m);
    d->nrm[0] = snorm(n.x); d->nrm[1] = snorm(n.y); d->nrm[2] = snorm(n.z); d->nrm[3] = 0;
}
static int cmp_item(const void* a, const void* b) {
    const DrawItem *x = (const DrawItem*)a, *y = (const DrawItem*)b;
    return x->order != y->order ? (x->order > y->order) - (x->order < y->order) : x->mesh != y->mesh ? x->mesh - y->mesh : x->sub - y->sub;
}
void render_set_avatar(const Avatar* a, int max_texture) {
    free_avatar();
    if (!a) return;
    R.avatar = a;
    R.meshes = XNEW_N(GpuMesh, a->mesh_count);
    R.textures = XNEW_N(GpuTexture, a->texture_count);
    bool* used = XNEW_N(bool, a->texture_count + 1);
    for (int i = 0; i < a->material_count; i++) {
        const AvMaterial* m = &a->materials[i];
        if (m->tex_base >= 0) used[m->tex_base] = true;
        if (m->tex_shade >= 0) used[m->tex_shade] = true;
        if (m->tex_emission >= 0) used[m->tex_emission] = true;
        if (m->tex_outline_mask > 0) used[m->tex_outline_mask - 1] = true;
        if (m->tex_matcap >= 0 && m->matcap_strength > 0) used[m->tex_matcap] = true;
    }
    for (int i = 0; i < a->texture_count; i++) if (used[i]) upload_texture(&a->textures[i], &R.textures[i], max_texture);
    free(used);
    int bones = 0, items = 0;
    for (int i = 0; i < a->mesh_count; i++) {
        const AvMesh* m = &a->meshes[i];
        GpuMesh* g = &R.meshes[i];
        g->bone_base = bones;
        bones += maxi(m->joint_count, 1);
        items += m->submesh_count;
        GStatic* s = XNEW_N(GStatic, m->vertex_count);
        GDyn* d = XNEW_N(GDyn, m->vertex_count);
        for (int k = 0; k < m->vertex_count; k++) {
            const AvVertex* v = &m->vertices[k];
            s[k].uv[0] = v->uv.x;
            s[k].uv[1] = v->uv.y;
            int sum = 0, big = 0;
            for (int q = 0; q < 4; q++) {
                s[k].joint[q] = v->joint[q];
                s[k].weight[q] = (uint8_t)(clamp01(v->weight[q]) * 255.0f + 0.5f);
                sum += s[k].weight[q];
                if (s[k].weight[q] > s[k].weight[big]) big = q;
            }
            if (sum == 0) s[k].weight[0] = 255;
            else s[k].weight[big] = (uint8_t)(s[k].weight[big] + 255 - sum); // weights must add up to exactly one
            pack_dyn(&d[k], v->pos, v->nrm);
        }
        size_t vn = (size_t)maxi(m->vertex_count, 1), in = (size_t)maxi(m->index_count, 1);
        g->vb_static = sg_make_buffer(&(sg_buffer_desc){.data = {s, vn * sizeof *s}});
        g->vb_dyn = sg_make_buffer(&(sg_buffer_desc){.data = {d, vn * sizeof *d}});
        g->ib = sg_make_buffer(&(sg_buffer_desc){.usage.index_buffer = true, .data = {m->indices, in * 4}});
        free(s);
        g->dyn = d;
        g->seen_rev = 0xFFFFFFFF;
        g->work_p = XNEW_N(vec3, m->vertex_count);
        g->work_n = XNEW_N(vec3, m->vertex_count);
        g->dyn_offset = R.dyn_size;
        R.dyn_size += m->vertex_count * (int)sizeof(GDyn);
    }
    R.dyn = sg_make_buffer(&(sg_buffer_desc){.usage = {.vertex_buffer = true, .write_transient = true}, .size = (size_t)maxi(R.dyn_size, 64), .label = "deformed vertices"});
    R.bone_rows = (bones + BONES_PER_ROW - 1) / BONES_PER_ROW;
    R.bone_data = XNEW_N(float, BONES_PER_ROW * 3 * R.bone_rows * 4);
    R.bones = sg_make_image(&(sg_image_desc){.usage.write_transient = true, .width = BONES_PER_ROW * 3, .height = R.bone_rows, .pixel_format = SG_PIXELFORMAT_RGBA32F, .label = "bones"});
    R.v_bones = sg_make_view(&(sg_view_desc){.texture.image = R.bones});
    R.items = XNEW_N(DrawItem, items);
    for (int i = 0; i < a->mesh_count; i++)
        for (int k = 0; k < a->meshes[i].submesh_count; k++) {
            int mi = a->meshes[i].submeshes[k].material;
            if (mi < 0 || mi >= a->material_count || a->meshes[i].submeshes[k].count < 3) continue;
            const AvMaterial* m = &a->materials[mi];
            int order = m->render_order + (m->alpha_mode == AV_BLEND ? 100000 : m->alpha_mode == AV_CUTOUT ? 50000 : 0);
            R.items[R.item_count++] = (DrawItem){i, k, order};
        }
    qsort(R.items, (size_t)R.item_count, sizeof(DrawItem), cmp_item);
}
bool render_set_background_image(const uint8_t* rgba, int w, int h) {
    if (R.bg.id) { sg_destroy_view(R.v_bg); sg_destroy_image(R.bg); R.bg.id = 0; R.v_bg.id = 0; }
    if (!rgba) return true;
    R.bg = sg_make_image(&(sg_image_desc){.width = w, .height = h, .pixel_format = SG_PIXELFORMAT_SRGB8A8, .data = {rgba, (size_t)w * (size_t)h * 4}});
    R.v_bg = sg_make_view(&(sg_view_desc){.texture.image = R.bg});
    R.bg_w = w;
    R.bg_h = h;
    return sg_query_image_state(R.bg) == SG_RESOURCESTATE_VALID;
}

// ---- per frame --------------------------------------------------------------------------------------
static void put_bone(int slot, const mat4* m) {
    float* d = R.bone_data + slot * 12;
    for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) d[r * 4 + c] = m->m[c * 4 + r];
}
static void deform(const Pose* pose) {
    for (int i = 0; i < R.avatar->mesh_count; i++) {
        const AvMesh* m = &R.avatar->meshes[i];
        GpuMesh* g = &R.meshes[i];
        if (!m->visible) continue;
        if (pose->sim[i].active) {
            for (int k = 0; k < m->vertex_count; k++) pack_dyn(&g->dyn[k], pose->sim[i].pos[k], pose->sim[i].nrm[k]);
            g->deformed = true;
            g->seen_rev = pose->morph_rev[i] - 1;
        } else if (pose->morph_rev[i] != g->seen_rev) {
            g->seen_rev = pose->morph_rev[i];
            g->deformed = false;
            const float* w = pose->morph[i];
            for (int q = 0; q < m->morph_count; q++) if (w[q] != 0 && m->morphs[q].count) g->deformed = true;
            if (g->deformed) {
                for (int k = 0; k < m->vertex_count; k++) { g->work_p[k] = m->vertices[k].pos; g->work_n[k] = m->vertices[k].nrm; }
                for (int q = 0; q < m->morph_count; q++) {
                    const AvMorph* s = &m->morphs[q];
                    if (w[q] == 0) continue;
                    for (int k = 0; k < s->count; k++) {
                        uint32_t v = s->index[k];
                        g->work_p[v] = v3_madd(g->work_p[v], s->dpos[k], w[q]);
                        if (s->dnrm) g->work_n[v] = v3_madd(g->work_n[v], s->dnrm[k], w[q]);
                    }
                }
                for (int k = 0; k < m->vertex_count; k++) pack_dyn(&g->dyn[k], g->work_p[k], g->work_n[k]);
            }
        }
        if (g->deformed)
            sg_write_buffer_transient(&(sg_write_buffer_desc){.src.data = {g->dyn, (size_t)m->vertex_count * sizeof(GDyn)}, .dst = {.buffer = R.dyn, .offset = g->dyn_offset}});
    }
}
static void upload_bones(const Pose* pose) {
    for (int i = 0; i < R.avatar->mesh_count; i++) {
        const AvMesh* m = &R.avatar->meshes[i];
        int base = R.meshes[i].bone_base;
        if (!m->joint_count) put_bone(base, &pose->world[m->node]);
        for (int k = 0; k < m->joint_count; k++) {
            mat4 s = m4_mul(pose->world[m->joints[k]], m->inv_bind[k]);
            put_bone(base + k, &s);
        }
    }
    sg_write_image_transient(&(sg_write_image_desc){.src.data = {R.bone_data, (size_t)(BONES_PER_ROW * 3 * R.bone_rows) * 16}, .dst.image = R.bones});
}
static sg_view tex_view(int i) { return i >= 0 && R.textures[i].view.id ? R.textures[i].view : R.v_white; }

void render_scene(const Pose* pose, const RenderCamera* cam, const RenderSettings* s, int out_w, int out_h) {
    double t0 = time_now();
    int w = mini(maxi((int)(out_w * s->scale + 0.5f), 16), 8192), h = mini(maxi((int)(out_h * s->scale + 0.5f), 16), 8192);
    ensure_targets(w, h, maxi(s->msaa, 1), s->bloom);
    R.soften = R.msaa == 1 && (s->fxaa || s->msaa > 1); // asked for smooth edges one way or the other
    R.stats = (RenderStats){.width = w, .height = h, .msaa = R.msaa};
    bool have = R.avatar && pose && pose->avatar == R.avatar;
    if (have) { deform(pose); upload_bones(pose); }

    vec3 c1 = v3_linear(s->bg_color), c2 = v3_linear(s->bg_color2);
    sg_pass pass = {.action = {.colors[0] = {.load_action = SG_LOADACTION_CLEAR, .store_action = R.msaa > 1 ? SG_STOREACTION_DONTCARE : SG_STOREACTION_STORE},
                               .depth = {.load_action = SG_LOADACTION_CLEAR, .clear_value = 1, .store_action = SG_STOREACTION_DONTCARE}},
                    .attachments = {.colors[0] = R.v_color, .resolves[0] = R.msaa > 1 ? R.v_resolve : (sg_view){0}, .depth_stencil = R.v_depth}};
    if (s->bg_type == BG_COLOR) pass.action.colors[0].clear_value = (sg_color){c1.x, c1.y, c1.z, 1};
    sg_begin_pass(&pass);
    if (s->bg_type == BG_GRADIENT || (s->bg_type == BG_IMAGE && R.bg.id)) {
        if (!R.pip_bg.id) R.pip_bg = full_pipeline(R.sh_bg, SG_PIXELFORMAT_SRGB8A8, SG_PIXELFORMAT_DEPTH, R.msaa, false, "background");
        bg_params_t p = {.top = v4_of(c1, 1), .bottom = v4_of(c2, 1)};
        if (s->bg_type == BG_IMAGE) { // fill the frame, keep the picture's shape
            float ra = (float)w / (float)h, ia = (float)R.bg_w / (float)R.bg_h;
            p.image = (vec4){1, ra < ia ? ra / ia : 1, ra > ia ? ia / ra : 1, s->bg_brightness};
        }
        sg_apply_pipeline(R.pip_bg);
        sg_apply_bindings(&(sg_bindings){.views[VIEW_bg_tex] = R.bg.id ? R.v_bg : R.v_white, .samplers[SMP_bg_smp] = R.smp_clamp});
        sg_apply_uniforms(UB_bg_params, &SG_RANGE(p));
        sg_draw(0, 3, 1);
    }
    if (have) {
        float aspect = (float)w / (float)h;
        mat4 view = m4_look(cam->eye, cam->rot), proj = m4_perspective(cam->fov_y * DEG2RAD, aspect, cam->near_z, cam->far_z);
        mat4 vp = m4_mul(proj, view);
        float px = 2.0f * tanf(cam->fov_y * DEG2RAD * 0.5f) / (float)h; // metres per pixel at one metre
        vec3 ld = q_rot(q_euler(v3(-s->light_pitch, s->light_yaw, 0)), v3(0, 0, 1));
        vec3 lc = v3_mul(v3_linear(s->light_color), s->light_intensity), amb = v3_mul(v3_linear(s->ambient_color), s->ambient_intensity);
        vec3 right = q_rot(cam->rot, v3(1, 0, 0)), up = q_rot(cam->rot, v3(0, 1, 0));
        for (int pass_i = 0; pass_i < 2; pass_i++) { // 0: opaque and cut-out with outlines, 1: blended
            for (int i = 0; i < R.item_count; i++) {
                const DrawItem* it = &R.items[i];
                const AvMesh* m = &R.avatar->meshes[it->mesh];
                const AvSubmesh* sub = &m->submeshes[it->sub];
                const AvMaterial* a = &R.avatar->materials[sub->material];
                const GpuMesh* g = &R.meshes[it->mesh];
                if (!m->visible || (a->alpha_mode == AV_BLEND) != (pass_i == 1)) continue;
                bool sim = pose->sim[it->mesh].active;
                vs_params_t vs = {.view_proj = vp, .eye_base = v4_of(cam->eye, (float)(sim ? -1 : g->bone_base)), .uv_st = a->uv_st};
                sg_bindings b = {.vertex_buffers = {[0] = g->deformed ? R.dyn : g->vb_dyn, [1] = g->vb_static}, .vertex_buffer_offsets[0] = g->deformed ? g->dyn_offset : 0,
                                 .index_buffer = g->ib, .samplers = {[SMP_bone_smp] = R.smp_point, [SMP_base_smp] = a->tex_base >= 0 && R.textures[a->tex_base].smp.id ? R.textures[a->tex_base].smp : R.smp_clamp}};
                b.views[VIEW_bone_tex] = R.v_bones;
                b.views[VIEW_base_tex] = tex_view(a->tex_base);
                float cutoff = a->alpha_mode == AV_CUTOUT ? a->cutoff : -1.0f;
                bool lined = a->outline_width > 0 && a->alpha_mode != AV_BLEND;
                vec3 line_light = v3_add(v3_mul(lc, 0.5f), v3_add(amb, v3(0.1f, 0.1f, 0.1f)));
                // An outline is also what one sees inside a hat or a sleeve, whose one-sided surface has no inside of its own.
                // Without outlines the surface draws its back in that colour, or the inside would be a hole.
                bool fill = lined && !s->outlines && a->cull == AV_CULL_BACK && a->tex_outline_mask <= 0;
                if (lined && s->outlines) {
                    ol_params_t op = {.color = a->outline_color, .light = v4_of(line_light, 1), .cut = {cutoff, a->tex_outline_mask > 0, 0, 0}};
                    b.views[VIEW_mask_tex] = tex_view(a->tex_outline_mask - 1);
                    vs.outline = (vec4){a->outline_width * s->outline_scale, px * 0.6f, 0, 0};
                    sg_apply_pipeline(outline_pipeline(a->cull));
                    sg_apply_bindings(&b);
                    sg_apply_uniforms(UB_vs_params, &SG_RANGE(vs));
                    sg_apply_uniforms(UB_ol_params, &SG_RANGE(op));
                    sg_draw(sub->first, sub->count, 1);
                    R.stats.draws++;
                }
                if (!s->lite) {
                    b.views[VIEW_shade_tex] = tex_view(a->tex_shade);
                    b.views[VIEW_emission_tex] = tex_view(a->tex_emission);
                    b.views[VIEW_matcap_tex] = tex_view(a->matcap_strength > 0 ? a->tex_matcap : -1);
                }
                bool matcap = a->matcap_strength > 0 && a->tex_matcap >= 0;
                fs_params_t fs = {.base_color = a->base_color, .shade_color = v4_of(a->shade_color, a->shade_strength * s->shade_strength),
                                  .emission = v4_of(a->emission, a->tex_emission >= 0), .rim = v4_of(v3_mul(a->rim_color, a->rim_strength), a->rim_power),
                                  .shade = {a->shade_border, a->shade_softness, matcap ? a->matcap_strength : 0, cutoff},
                                  .flags = {a->unlit, a->tex_shade >= 0, a->alpha_mode != AV_OPAQUE, a->alpha_mode == AV_CUTOUT && R.msaa > 1},
                                  .light_dir = v4_of(ld, 0), .light_color = v4_of(lc, 1), .ambient = v4_of(amb, 1), .eye = v4_of(cam->eye, 1),
                                  .cam_right = v4_of(right, 0), .cam_up = v4_of(up, 0),
                                  .inside = v4_of(v3_scale(v3(a->outline_color.x, a->outline_color.y, a->outline_color.z), line_light), fill ? 1 + clamp01(a->outline_color.w) : 0)};
                sg_apply_pipeline(scene_pipeline(s->lite, fill ? AV_CULL_NONE : a->cull, a->alpha_mode, a->zwrite));
                sg_apply_bindings(&b);
                sg_apply_uniforms(UB_vs_params, &SG_RANGE(vs));
                sg_apply_uniforms(UB_fs_params, &SG_RANGE(fs));
                sg_draw(sub->first, sub->count, 1);
                R.stats.draws++;
                R.stats.triangles += sub->count / 3;
            }
        }
    }
    sg_end_pass();
    if (s->bloom) {
        if (!R.pip_bright.id) {
            R.pip_bright = full_pipeline(R.sh_bright, SG_PIXELFORMAT_RGBA8, SG_PIXELFORMAT_NONE, 1, false, "bright");
            R.pip_blur = full_pipeline(R.sh_blur, SG_PIXELFORMAT_RGBA8, SG_PIXELFORMAT_NONE, 1, false, "blur");
        }
        float bw = 4.0f / (float)w, bh = 4.0f / (float)h;
        for (int i = 0; i < 3; i++) {
            int dst = i == 1 ? 1 : 0;
            sg_begin_pass(&(sg_pass){.action.colors[0].load_action = SG_LOADACTION_DONTCARE, .attachments.colors[0] = R.v_bloom_att[dst]});
            sg_apply_pipeline(i ? R.pip_blur : R.pip_bright);
            sg_apply_bindings(&(sg_bindings){.views[VIEW_src_tex] = i ? R.v_bloom[1 - dst] : R.v_scene, .samplers[SMP_src_smp] = R.smp_clamp});
            if (i == 0) { bright_params_t p = {{s->bloom_threshold, 0.25f, 1.0f / (float)w, 1.0f / (float)h}}; sg_apply_uniforms(UB_bright_params, &SG_RANGE(p)); }
            else { blur_params_t p = {{i == 1 ? bw : 0, i == 2 ? bh : 0, 0, 0}}; sg_apply_uniforms(UB_blur_params, &SG_RANGE(p)); }
            sg_draw(0, 3, 1);
            sg_end_pass();
        }
    }
    R.stats.ms_cpu = (float)((time_now() - t0) * 1000);
}

void render_composite(const RenderSettings* s, int format, bool premultiplied, bool opaque, bool checker, float pan) {
    sg_pipeline pip = {0};
    for (int i = 0; i < ARRAY_LEN(R.pip_comp); i++) {
        if (!R.pip_comp[i].id) { R.pip_comp[i] = full_pipeline(R.sh_comp, (sg_pixel_format)format, SG_PIXELFORMAT_NONE, 1, false, "composite"); R.comp_format[i] = format; }
        if (R.comp_format[i] == format) { pip = R.pip_comp[i]; break; }
    }
    comp_params_t p = {.adjust = {s->brightness, s->contrast, s->saturation, s->bloom ? s->bloom_strength : 0},
                       .texel = {1.0f / (float)R.w, 1.0f / (float)R.h, R.soften, checker}, .opts = {premultiplied, opaque, 12, pan}};
    sg_apply_pipeline(pip);
    sg_apply_bindings(&(sg_bindings){.views = {[VIEW_src_tex] = R.v_scene, [VIEW_bloom_tex] = s->bloom ? R.v_bloom[0] : R.v_white}, .samplers[SMP_src_smp] = R.smp_clamp});
    sg_apply_uniforms(UB_comp_params, &SG_RANGE(p));
    sg_draw(0, 3, 1);
}
const RenderStats* render_stats(void) { return &R.stats; }

// ---- extra outputs ----------------------------------------------------------------------------------
struct RenderOutput { sg_image img; sg_view view; int w, h; };
const void* render_output_native(const RenderOutput* o) { return sg_query_backend() == SG_BACKEND_D3D11 ? sg_d3d11_query_image_info(o->img).tex2d : NULL; }
RenderOutput* render_output_create(int w, int h) {
    RenderOutput* o = XNEW(RenderOutput);
    o->w = w;
    o->h = h;
    o->img = sg_make_image(&(sg_image_desc){.usage.color_attachment = true, .width = w, .height = h, .pixel_format = SG_PIXELFORMAT_BGRA8, .sample_count = 1, .label = "output"});
    o->view = sg_make_view(&(sg_view_desc){.color_attachment.image = o->img});
    if (sg_query_view_state(o->view) != SG_RESOURCESTATE_VALID) { render_output_destroy(o); return NULL; }
    return o;
}
void render_output_draw(RenderOutput* o, const RenderSettings* s, bool premultiplied, bool opaque, void (*over)(void)) {
    sg_begin_pass(&(sg_pass){.action.colors[0].load_action = SG_LOADACTION_DONTCARE, .attachments.colors[0] = o->view});
    render_composite(s, SG_PIXELFORMAT_BGRA8, premultiplied, opaque, false, over ? ui_pan() : 0);
    if (over) over();
    sg_end_pass();
}
bool gpu_read_texture(sg_image img, int w, int h, uint8_t* bgra); // platform file
bool render_output_read(RenderOutput* o, uint8_t* bgra) { return gpu_read_texture(o->img, o->w, o->h, bgra); }
void render_output_destroy(RenderOutput* o) {
    if (!o) return;
    sg_destroy_view(o->view);
    sg_destroy_image(o->img);
    free(o);
}
void render_shutdown(void) { free_avatar(); destroy_targets(); destroy_scene_pipelines(); }
