// Flat access to a loaded avatar for compare.py (ctypes), so the script does not repeat the structs of avatar.h.
#include "../../src/avatar.h"

static Avatar* A;
static mat4* W;
bool t_load(const char* path) {
    FileMap f;
    char err[256] = "";
    if (!file_map(path, &f)) return false;
    A = import_warudo(f.data, f.size, path, err, sizeof err);
    file_unmap(&f);
    if (!A) { printf("%s\n", err); return false; }
    W = XNEW_N(mat4, A->node_count);
    for (int i = 0; i < A->node_count; i++) {
        const AvNode* n = &A->nodes[i];
        mat4 l = m4_trs(n->t, n->r, n->s);
        W[i] = n->parent < 0 ? l : m4_mul(W[n->parent], l);
    }
    return true;
}
int t_count(int what) { const int c[] = {A->node_count, A->mesh_count, A->texture_count, A->material_count, A->cloth_count, A->collider_count}; return c[what]; }
const char* t_node(int i, int* parent, float trs[10]) {
    const AvNode* n = &A->nodes[i];
    *parent = n->parent;
    memcpy(trs, &n->t, 12); memcpy(trs + 3, &n->r, 16); memcpy(trs + 7, &n->s, 12);
    return n->name;
}
int t_human(int i) { return A->human[i]; }
// n: vertices, indices, parts, joints, shapes, node, visible, vertex stride
const void* t_mesh(int i, int n[8], const uint32_t** indices, const int** joints, const float** inv_bind, const int** parts) {
    const AvMesh* m = &A->meshes[i];
    const int v[8] = {m->vertex_count, m->index_count, m->submesh_count, m->joint_count, m->morph_count, m->node, m->visible, (int)sizeof(AvVertex)};
    memcpy(n, v, sizeof v);
    *indices = m->indices; *joints = m->joints; *inv_bind = (const float*)m->inv_bind; *parts = (const int*)m->submeshes;
    return m->vertices;
}
int t_morph(int i, int k, const char** name, const uint32_t** index, const float** dpos, const float** dnrm, float* initial) {
    const AvMorph* m = &A->meshes[i].morphs[k];
    *name = m->name; *index = m->index; *dpos = (const float*)m->dpos; *dnrm = (const float*)m->dnrm; *initial = A->meshes[i].morph_default[k];
    return m->count;
}
void t_skin(int i, float* out) { // at rest, model space
    const AvMesh* m = &A->meshes[i];
    for (int v = 0; v < m->vertex_count; v++) {
        const AvVertex* q = &m->vertices[v];
        vec3 p = v3(0, 0, 0);
        for (int k = 0; k < 4 && m->joint_count; k++) {
            if (q->weight[k] <= 0) continue;
            mat4 b = m4_mul(W[m->joints[q->joint[k]]], m->inv_bind[q->joint[k]]);
            p = v3_add(p, v3_mul(m4_point(&b, q->pos), q->weight[k]));
        }
        if (!m->joint_count) p = m4_point(&W[m->node], q->pos);
        memcpy(out + v * 3, &p, 12);
    }
}
const void* t_texture(int i, const char** name, int n[5], size_t* size) {
    const AvTexture* t = &A->textures[i];
    *name = t->name; n[0] = t->w; n[1] = t->h; n[2] = t->mips; n[3] = t->format; n[4] = t->srgb;
    *size = t->size;
    return t->data;
}
const char* t_cloth(int i, int n[6], const int** roots, const int** colliders, const float** paint, const uint8_t** attr, float f[24]) {
    const AvCloth* c = &A->cloths[i];
    const int v[6] = {c->type, c->root_count, c->collider_count, c->paint_count, c->mesh_count, c->enabled};
    const float g[24] = {c->gravity, c->gravity_falloff, c->damping.v[0], c->damping.v[15], c->radius.v[0], c->radius.v[15], c->angle_restore.v[0], c->angle_restore.v[15], c->world_inertia, c->move_smoothing,
                         c->move_speed_limit, c->rot_speed_limit, c->local_move_limit, c->local_rot_limit, c->distance_stiffness.v[15], c->bend_stiffness, c->spring_power, c->spring_limit, c->spring_noise, c->wind_influence,
                         c->radius.v[7], c->angle_limit.v[7], c->distance_stiffness.v[10], c->blend};
    memcpy(n, v, sizeof v); memcpy(f, g, sizeof g);
    *roots = c->roots; *colliders = c->colliders; *paint = (const float*)c->paint_pos; *attr = c->paint_attr;
    return c->name;
}
int t_collider(int i, float f[8]) {
    const AvCollider* c = &A->colliders[i];
    memcpy(f, &c->a, 12); memcpy(f + 3, &c->b, 12); f[6] = c->ra; f[7] = c->rb;
    return c->node;
}
const char* t_material(int i, const char** shader) { *shader = A->materials[i].source_shader; return A->materials[i].name; }
// the block decoders, against another implementation
void bc1_decode(const uint8_t* b, uint8_t out[64], bool opaque);
void bc3_decode(const uint8_t* b, uint8_t out[64]);
void bc7_decode(const uint8_t* b, uint8_t out[64]);
void t_decode(const uint8_t* data, int format, int w, int h, uint8_t* rgba) {
    int bs = format == AV_TEX_BC1 ? 8 : 16;
    for (int y = 0; y < h; y += 4) for (int x = 0; x < w; x += 4, data += bs) {
        uint8_t px[64];
        if (format == AV_TEX_BC1) bc1_decode(data, px, false); else if (format == AV_TEX_BC3) bc3_decode(data, px); else bc7_decode(data, px);
        for (int r = 0; r < 4 && y + r < h; r++) memcpy(rgba + ((y + r) * w + x) * 4, px + r * 16, (size_t)mini(4, w - x) * 4);
    }
}
