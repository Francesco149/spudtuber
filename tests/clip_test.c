// clip_test.c - how much of one mesh pokes through another while the avatar moves its head: hair through a hat.
// Turns, tilts and shakes the head for ten seconds at 60 frames a second, looks at every sixth frame, and counts the
// vertices that lie under the cover at rest and have come out of it, by more than a hundredth of the head's height.
//   clip_test AVATAR MESH COVER        mesh names or parts of them
#include "cloth.h"
#include "config.h"
#include "rig.h"

static vec3* skinned(const Avatar* a, const Pose* p, int mesh) {
    const AvMesh* m = &a->meshes[mesh];
    vec3* out = XNEW_N(vec3, m->vertex_count);
    if (p->sim[mesh].active) { memcpy(out, p->sim[mesh].pos, sizeof(vec3) * (size_t)m->vertex_count); return out; }
    mat4* s = XNEW_N(mat4, maxi(m->joint_count, 1));
    for (int i = 0; i < m->joint_count; i++) s[i] = m4_mul(p->world[m->joints[i]], m->inv_bind[i]);
    for (int v = 0; v < m->vertex_count; v++) {
        const AvVertex* q = &m->vertices[v];
        if (!m->joint_count) out[v] = m4_point(&p->world[m->node], q->pos);
        for (int k = 0; k < 4 && m->joint_count; k++) if (q->weight[k] > 0) out[v] = v3_madd(out[v], m4_point(&s[q->joint[k]], q->pos), q->weight[k]);
    }
    free(s);
    return out;
}
static vec3 closest(vec3 p, vec3 a, vec3 b, vec3 c) { // on a triangle (Ericson, Real-Time Collision Detection, 5.1.5)
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return a;
    vec3 bp = v3_sub(p, b);
    float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return b;
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) return v3_madd(a, ab, d1 / (d1 - d3));
    vec3 cp = v3_sub(p, c);
    float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return c;
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) return v3_madd(a, ac, d2 / (d2 - d6));
    float va = d3 * d6 - d5 * d4;
    if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) return v3_madd(b, v3_sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6)));
    float n = 1 / (va + vb + vc);
    return v3_madd(v3_madd(a, ab, vb * n), ac, vc * n);
}
static float side(const AvMesh* m, const vec3* x, vec3 p) { // distance to the cover, with the sign of its side; 0 = beside its rim
    float best = 1e9f, out = 0;
    for (int t = 0; t + 2 < m->index_count; t += 3) {
        vec3 a = x[m->indices[t]], b = x[m->indices[t + 1]], c = x[m->indices[t + 2]], d = v3_sub(p, closest(p, a, b, c));
        float l = v3_len2(d);
        if (l >= best) continue;
        best = l;
        float k = v3_dot(v3_norm(v3_cross(v3_sub(b, a), v3_sub(c, a))), v3_norm(d));
        out = fabsf(k) < 0.5f ? 0 : copysignf(sqrtf(l), k);
    }
    return out;
}
static int find(const Avatar* a, const char* name) { for (int i = 0; i < a->mesh_count; i++) if (str_ifind(a->meshes[i].name, name)) return i; return -1; }

int main(int argc, char** argv) {
    char err[200];
    Avatar* a = argc > 3 ? avatar_load(argv[1], err, sizeof err) : NULL;
    int hair = a ? find(a, argv[2]) : -1, hat = a ? find(a, argv[3]) : -1;
    if (hair < 0 || hat < 0) { printf("usage: clip_test AVATAR MESH COVER\n"); return 2; }
    Pose* p = pose_create(a);
    Rig* r = rig_create(a);
    ClothSim* c = cloth_create(a);
    Config* s = XNEW(Config);
    config_default(s);
    s->rig.idle = 0;
    const AvMesh *mh = &a->meshes[hair], *mc = &a->meshes[hat];
    float *rest = XNEW_N(float, mh->vertex_count), size = rig_head_height(r) * 0.25f, limit = size * 0.01f, worst = 0;
    TrackFrame t = {.tracked = true, .head_rot = q_id(), .head_pos = {0, 0, -0.5f}};
    int near_count = 0, frames = 0, most = 0;
    double total = 0, deep = 0;
    for (int i = 0; i < 13 * 60; i++) {
        float q = (float)i / 60 - 3; // three seconds to come to rest first
        if (q > 0) {
            float shake = fmodf(q, 3) > 2 ? 1.0f : 0.0f;
            t.head_rot = q_euler(v3(14 * sinf(q * 4.1f), 26 * sinf(q * 2.9f) + shake * 14 * sinf(q * 15), 13 * sinf(q * 2.3f)));
            t.head_pos = v3(0.07f * sinf(q * 2.6f), 0.03f * sinf(q * 5.2f), -0.5f);
        }
        rig_update(r, &t, &s->rig, v3(0, 0.5f, 2), 1 / 60.0f, p);
        cloth_update(c, p, &s->cloth, 1 / 60.0f);
        if (i != 170 && (q <= 0 || i % 6)) continue;
        vec3 *h = skinned(a, p, hair), *b = skinned(a, p, hat);
        int out = 0;
        for (int v = 0; v < mh->vertex_count; v++) {
            if (q <= 0) { rest[v] = side(mc, b, h[v]); if (rest[v] < -size * 0.35f || rest[v] > -limit) rest[v] = 0; near_count += rest[v] != 0; continue; }
            if (rest[v] == 0) continue;
            float d = side(mc, b, h[v]);
            if (d < limit) continue;
            out++;
            deep += fabsf(d);
            worst = maxf(worst, fabsf(d));
        }
        if (q > 0) { frames++; total += out; most = maxi(most, out); }
        free(h);
        free(b);
    }
    printf("%d of %d vertices lie close under the cover; out of it: %.1f on average, %d at most; %.1f mm deep on average, %.1f mm at most\n", near_count, mh->vertex_count, total / frames, most, total > 0 ? deep / total * 1000 : 0, worst * 1000);
    return 0;
}
