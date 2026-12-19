// warudo_tool - loads a .warudo file through the app's importer, prints what came in and checks that it is sound.
//   warudo_tool FILE          exit code 0 = a character that passes the checks, 1 = refused, 2 = a check failed
#include "../../src/avatar.h"
#if defined(__APPLE__) || defined(__linux__)
#include <sys/resource.h>
#endif

static int failed;
#define CHECK(cond, ...) do { if (!(cond)) { failed++; printf("FAIL "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const char* HUMAN[HB_COUNT] = {"Hips", "LUpperLeg", "RUpperLeg", "LLowerLeg", "RLowerLeg", "LFoot", "RFoot", "Spine", "Chest", "Neck", "Head", "LShoulder", "RShoulder", "LUpperArm", "RUpperArm",
    "LLowerArm", "RLowerArm", "LHand", "RHand", "LToes", "RToes", "LEye", "REye", "Jaw", "LThumb1", "LThumb2", "LThumb3", "LIndex1", "LIndex2", "LIndex3", "LMiddle1", "LMiddle2", "LMiddle3", "LRing1", "LRing2",
    "LRing3", "LLittle1", "LLittle2", "LLittle3", "RThumb1", "RThumb2", "RThumb3", "RIndex1", "RIndex2", "RIndex3", "RMiddle1", "RMiddle2", "RMiddle3", "RRing1", "RRing2", "RRing3", "RLittle1", "RLittle2", "RLittle3", "UpperChest"};

static int chain_bones(const Avatar* a, int root) { // the bones below and including root
    int n = 0;
    for (int i = root; i < a->node_count; i++) { int p = i; while (p > root) p = a->nodes[p].parent; n += p == root; }
    return n;
}
static const char* tex_name(const Avatar* a, int i) { return i < 0 ? "-" : a->textures[i].name; }

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: warudo_tool FILE\n"); return 64; }
    FileMap f;
    if (!file_map(argv[1], &f)) { fprintf(stderr, "cannot open the file\n"); return 64; }
    char err[256] = "";
    double t = time_now();
    Avatar* a = import_warudo(f.data, f.size, argv[1], err, sizeof err);
    t = time_now() - t;
    file_unmap(&f);
    if (!a) { printf("refused in %.0f ms: %s\n", t * 1000, err); return 1; }
    printf("%s by %s, license \"%s\"\nloaded in %.0f ms\n", a->name, a->author, a->license, t * 1000);
    mat4* w = XNEW_N(mat4, a->node_count);
    for (int i = 0; i < a->node_count; i++) {
        const AvNode* n = &a->nodes[i];
        CHECK(n->parent < i, "node %d comes before its parent", i);
        mat4 l = m4_trs(n->t, n->r, n->s);
        w[i] = n->parent < 0 ? l : m4_mul(w[n->parent], l);
    }
    printf("\n%d nodes, %d textures, %d materials, %d meshes, %d colliders, %d cloths, %d expressions, eye offset %.4f %.4f %.4f\nhumanoid:", a->node_count, a->texture_count, a->material_count,
           a->mesh_count, a->collider_count, a->cloth_count, a->expression_count, a->eye_offset.x, a->eye_offset.y, a->eye_offset.z);
    for (int i = 0; i < HB_COUNT; i++) { CHECK(a->human[i] >= -1 && a->human[i] < a->node_count, "bone %d", i); if (a->human[i] >= 0) printf(" %s=%s", HUMAN[i], a->nodes[a->human[i]].name); }
    printf("\n\ntextures\n");
    static const char* FMT[] = {"RGBA8", "BC1", "BC3", "BC7"};
    size_t tex_bytes = 0, geo_bytes = 0;
    for (int i = 0; i < a->texture_count; i++) {
        const AvTexture* x = &a->textures[i];
        size_t need = 0;
        for (int m = 0; m < x->mips; m++) {
            size_t mw = (size_t)maxi(x->w >> m, 1), mh = (size_t)maxi(x->h >> m, 1);
            need += x->format == AV_TEX_RGBA8 ? mw * mh * 4 : (mw + 3) / 4 * ((mh + 3) / 4) * (x->format == AV_TEX_BC1 ? 8 : 16);
        }
        CHECK(need == x->size && x->data, "texture %s: %zu bytes, %zu needed", x->name, x->size, need);
        tex_bytes += x->size;
        printf("  %2d %-28s %4dx%-4d %-5s %2d mips %s\n", i, x->name, x->w, x->h, FMT[x->format], x->mips, x->srgb ? "sRGB" : "linear");
    }
    printf("\nmaterials\n");
    static const char* ALPHA[] = {"opaque", "cutout", "blend"};
    for (int i = 0; i < a->material_count; i++) {
        const AvMaterial* m = &a->materials[i];
        int refs[5] = {m->tex_base, m->tex_shade, m->tex_emission, m->tex_matcap, m->tex_normal};
        for (int k = 0; k < 5; k++) CHECK(refs[k] >= -1 && refs[k] < a->texture_count, "material %s: texture %d", m->name, refs[k]);
        printf("  %2d %s <- %s\n       base %s (%.2f %.2f %.2f %.2f) %s cutoff %.2f cull %d queue %d zwrite %d unlit %d\n", i, m->name, m->source_shader, tex_name(a, m->tex_base), m->base_color.x, m->base_color.y,
               m->base_color.z, m->base_color.w, ALPHA[m->alpha_mode], m->cutoff, m->cull, m->render_order, m->zwrite, m->unlit);
        printf("       shade %s (%.2f %.2f %.2f) border %.3f soft %.3f strength %.2f | emission %s (%.2f %.2f %.2f)\n", tex_name(a, m->tex_shade), m->shade_color.x, m->shade_color.y, m->shade_color.z, m->shade_border,
               m->shade_softness, m->shade_strength, tex_name(a, m->tex_emission), m->emission.x, m->emission.y, m->emission.z);
        printf("       rim (%.3f %.3f %.3f) power %.2f strength %.2f | matcap %s %.2f | outline %.2f mm (%.2f %.2f %.2f)\n", m->rim_color.x, m->rim_color.y, m->rim_color.z, m->rim_power, m->rim_strength,
               tex_name(a, m->tex_matcap), m->matcap_strength, m->outline_width * 1000, m->outline_color.x, m->outline_color.y, m->outline_color.z);
    }
    printf("\nmeshes\n");
    float worst = 0;
    for (int i = 0; i < a->mesh_count; i++) {
        const AvMesh* m = &a->meshes[i];
        float err_max = 0, sum_err = 0;
        bool idx_ok = true, joints_ok = true;
        for (int k = 0; k < m->index_count; k++) idx_ok &= m->indices[k] < (uint32_t)m->vertex_count;
        for (int k = 0; k < m->submesh_count; k++) {
            const AvSubmesh* s = &m->submeshes[k];
            CHECK(s->first >= 0 && s->count >= 0 && s->count % 3 == 0 && s->first <= m->index_count - s->count && s->material >= 0 && s->material < a->material_count, "mesh %s part %d", m->name, k);
        }
        for (int k = 0; k < m->joint_count; k++) CHECK(m->joints[k] >= 0 && m->joints[k] < a->node_count, "mesh %s joint %d", m->name, k);
        mat4* pal = XNEW_N(mat4, m->joint_count);
        for (int k = 0; k < m->joint_count; k++) pal[k] = m4_mul(w[m->joints[k]], m->inv_bind[k]);
        for (int v = 0; v < m->vertex_count && m->joint_count; v++) { // at rest, skinning must leave the mesh where it is
            const AvVertex* q = &m->vertices[v];
            vec3 p = v3(0, 0, 0);
            float sum = 0;
            for (int k = 0; k < 4; k++) {
                if (q->joint[k] >= m->joint_count) { joints_ok = false; continue; }
                p = v3_add(p, v3_mul(m4_point(&pal[q->joint[k]], q->pos), q->weight[k]));
                sum += q->weight[k];
            }
            sum_err = maxf(sum_err, fabsf(sum - 1));
            err_max = maxf(err_max, v3_len(v3_sub(p, m4_point(&w[m->node], q->pos))));
        }
        free(pal);
        size_t moved = 0;
        for (int k = 0; k < m->morph_count; k++) {
            moved += (size_t)m->morphs[k].count;
            for (int q = 0; q < m->morphs[k].count; q++) if (m->morphs[k].index[q] >= (uint32_t)m->vertex_count) { CHECK(0, "mesh %s shape %s", m->name, m->morphs[k].name); break; }
        }
        CHECK(idx_ok && joints_ok && sum_err < 1e-4f, "mesh %s: bad index, joint or weight sum (%g)", m->name, sum_err);
        worst = maxf(worst, err_max);
        geo_bytes += (size_t)m->vertex_count * sizeof(AvVertex) + (size_t)m->index_count * 4 + moved * 28;
        printf("  %2d %-26s %s %6d vertices %6d triangles %2d parts %3d joints %3d shapes (%zu entries), skinned at rest within %.2g m\n", i, m->name, m->visible ? "shown " : "hidden", m->vertex_count, m->index_count / 3,
               m->submesh_count, m->joint_count, m->morph_count, moved, err_max);
    }
    printf("largest rest pose error %.3g m\n\ncloth\n", worst);
    static const char* KIND[] = {"bone", "spring", "mesh", "vrm spring"};
    for (int i = 0; i < a->cloth_count; i++) {
        const AvCloth* c = &a->cloths[i];
        int fixed = 0, move = 0, bones = 0;
        for (int k = 0; k < c->paint_count; k++) { fixed += c->paint_attr[k] == AV_PAINT_FIXED; move += c->paint_attr[k] == AV_PAINT_MOVE; }
        for (int k = 0; k < c->root_count; k++) { CHECK(c->roots[k] >= 0 && c->roots[k] < a->node_count, "cloth root"); bones += chain_bones(a, c->roots[k]); }
        for (int k = 0; k < c->collider_count; k++) CHECK(c->colliders[k] >= 0 && c->colliders[k] < a->collider_count, "cloth collider");
        printf("  %2d %-28s %s%s, %d chains with %d bones, %d meshes, %d colliders, painted %d (%d fixed, %d moving)\n", i, c->name, KIND[c->type], c->enabled ? "" : " (off)", c->root_count, bones, c->mesh_count,
               c->collider_count, c->paint_count, fixed, move);
        printf("     gravity %.2f falloff %.2f damping %.3f..%.3f radius %.4f..%.4f restore %d %.3f..%.3f spring %.3f limit %.3f move limit %.1f\n", c->gravity, c->gravity_falloff, c->damping.v[0], c->damping.v[AV_CURVE_N - 1],
               c->radius.v[0], c->radius.v[AV_CURVE_N - 1], c->use_angle_restore, c->angle_restore.v[0], c->angle_restore.v[AV_CURVE_N - 1], c->spring_power, c->spring_limit, c->move_speed_limit);
        if (c->mesh_count && c->paint_count) { // painted points must lie on the mesh
            float far = 0;
            const AvMesh* m = &a->meshes[c->meshes[0]];
            for (int k = 0; k < c->paint_count; k++) {
                float best = 1e9f;
                for (int v = 0; v < m->vertex_count; v++) best = minf(best, v3_len2(v3_sub(m4_point(&w[m->node], m->vertices[v].pos), c->paint_pos[k])));
                far = maxf(far, sqrtf(best));
            }
            printf("     painted points are within %.4f m of a vertex of %s\n", far, m->name);
        }
    }
    static const char* SHAPE[] = {"sphere", "capsule", "plane"};
    for (int i = 0; i < a->collider_count; i++) {
        const AvCollider* c = &a->colliders[i];
        CHECK(c->node >= 0 && c->node < a->node_count, "collider node");
        printf("  collider %2d %s on %s, radius %.4f %.4f, length %.4f%s\n", i, SHAPE[c->shape], a->nodes[c->node].name, c->ra, c->rb, c->shape == AV_COL_CAPSULE ? v3_len(v3_sub(c->a, c->b)) : 0, c->inside ? ", inside" : "");
    }
    printf("\nexpressions:");
    for (int i = 0; i < a->expression_count; i++) printf(" %s(%d)", a->expressions[i].name, a->expressions[i].count);
    printf("\n\npixels %.1f MB, geometry %.1f MB", (double)tex_bytes / 1e6, (double)geo_bytes / 1e6);
#if defined(__APPLE__)
    struct rusage u;
    getrusage(RUSAGE_SELF, &u);
    printf(", peak memory with the mapped file %.1f MB", (double)u.ru_maxrss / 1e6);
#endif
    printf("\n%s\n", failed ? "CHECKS FAILED" : "all checks passed");
    avatar_free(a);
    free(w);
    return failed ? 2 : 0;
}
