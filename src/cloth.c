// cloth.c - position-based dynamics (Mueller et al. 2007) for bone chains, springy bones and meshes.
// Every group simulates points that are pulled towards the animated pose and kept apart, together and out of colliders.
// Strengths are per step at 90 steps a second, the rate the imported settings were tuned for; `frac()` converts them to
// the step actually used, so the look does not depend on the frame rate.
#include "cloth.h"

#define REF_HZ 90.0f
#define VRM_HZ 60.0f
#define REF_FPS 60.0f      // smoothing of movement is per frame there
#define MAX_STEPS 5

typedef struct Point {
    vec3 x, ref, v;          // position, the position the next velocity is measured from, velocity
    vec3 base, base_prev, b; // animated position now, last frame, and at the current step
    quat base_r;             // animated world rotation
    vec3 rest;               // model space, mesh cloth
    int parent, root, node;  // indices into the group's points (-1: none); avatar node for bones
    float depth, len;        // 0 at the root .. 1 at the tip; distance to the parent at rest
    float tether;            // straight distance to the root at rest
    float inv_mass, radius;
    vec3 out;                // outward direction in the base frame, for the backstop
    float contact;           // friction left over from a collision
    bool fixed, no_limits, no_collision;
} Point;
typedef struct Link { int a, b; float rest, k; } Link;
typedef struct MapEntry { int p[4]; float w[4]; float moving; } MapEntry;
typedef struct Group {
    const AvCloth* c;
    int order;
    Point* p; int n;
    Link* links; int link_count;
    int *first_link, *link_of;    // bone chains: the links of point i are link_of[first_link[i]] .. up to first_link[i + 1]
    Link* bends; int bend_count;
    float* model_dist;
    // mesh cloth
    int mesh;
    int* tris; int tri_count;
    MapEntry* map; vec3* rest_v;  // per render vertex: model-space rest
    vec3* rest_n; int *skin_src;  // per point: the render vertex whose skinning a fixed point uses
    mat4* unskin;                 // per point: model space at rest -> that vertex's bind space
    quat* turn;                   // per point: rotation from the rest shape
    // motion of the whole group
    vec3 center; quat rot; vec3 vel_smooth; vec3 up0;
    vec3 place; quat facing;      // of the component's own node: where the character stands
    bool ready;
} Group;
struct ClothSim {
    const Avatar* a;
    Group* g; int n;
    vec3 *ca, *cb, *ca_prev, *cb_prev; float *ra, *rb; // colliders in world space, now and last frame
    int points; float ms; double clock;
};

static float frac(float k, float h, float ref) { return k >= 1 ? 1 : k <= 0 ? 0 : 1 - powf(1 - k, h * ref); }

// ---- building ---------------------------------------------------------------------------------------
static void finish_points(Group* g) { // depth, masses, radii once parents and lengths are known
    float* far_len = XNEW_N(float, g->n);
    float* path = XNEW_N(float, g->n);
    for (int i = 0; i < g->n; i++) { // parents come first in bone groups; mesh groups have `len` as a path length already
        Point* q = &g->p[i];
        path[i] = g->c->type == AV_CLOTH_MESH ? q->depth : q->parent >= 0 && !q->fixed ? path[q->parent] + q->len : 0;
        if (q->root >= 0) far_len[q->root] = maxf(far_len[q->root], path[i]);
    }
    float longest = 0;
    for (int i = 0; i < g->n; i++) longest = maxf(longest, far_len[i]);
    for (int i = 0; i < g->n; i++) {
        Point* q = &g->p[i];
        float l = g->c->type == AV_CLOTH_MESH || g->c->common_depth ? longest : q->root >= 0 ? far_len[q->root] : 0;
        q->depth = l > 1e-6f ? clamp01(path[i] / l) : 0;
        q->radius = av_curve_at(&g->c->radius, q->depth);
        float heavy = 1 - q->depth;
        q->inv_mass = q->fixed ? 0 : 1 / (1 + 5 * heavy * heavy); // heavier towards the root: the tip follows
    }
    free(far_len);
    free(path);
}
static bool is_collider_only(const Avatar* a, int node, const bool* weighted) { // helper objects hanging under a bone
    if (weighted[node]) return false;
    for (int i = 0; i < a->collider_count; i++) if (a->colliders[i].node == node) return true;
    return false;
}
static void add_link(Link** l, int* n, int a, int b, float rest, float k) {
    if ((*n & 63) == 0) *l = (Link*)xrealloc(*l, sizeof(Link) * (size_t)(*n + 64));
    (*l)[(*n)++] = (Link){a, b, rest, k};
}
static int paint_at(const AvCloth* c, vec3 pos, float near) { // what is painted on a bone: the point saved at its place
    float best = near * near;
    int attr = AV_PAINT_MOVE;
    for (int k = 0; k < c->paint_count; k++) {
        float d = v3_len2(v3_sub(c->paint_pos[k], pos));
        if (d < best) { best = d; attr = c->paint_attr[k]; }
    }
    return attr;
}
static int chain_top(const Group* g, int i, int* level) { // the first bone of the chain, and how far down it this one is
    *level = 0;
    while (g->p[i].parent >= 0) { i = g->p[i].parent; ++*level; }
    return i;
}
static void build_bones(Group* g, const Avatar* a, const mat4* rest, const bool* weighted) {
    const AvCloth* c = g->c;
    int* slot = XNEW_N(int, a->node_count);
    g->p = XNEW_N(Point, a->node_count + 1);
    for (int i = 0; i < a->node_count; i++) slot[i] = -1;
    for (int i = 0; i < a->node_count; i++) { // nodes are sorted parents first
        int par = a->nodes[i].parent;
        bool root = false;
        if (c->joint_count) {
            root = c->joints[0] == i;
            bool in = false;
            for (int k = 0; k < c->joint_count; k++) in |= c->joints[k] == i;
            if (!in) continue;
        } else {
            for (int k = 0; k < c->root_count; k++) root |= c->roots[k] == i;
            if (!root && (par < 0 || slot[par] < 0)) continue;
            if (!root && is_collider_only(a, i, weighted)) continue;
            bool skip = false;
            for (int k = 0; k < c->skip_count; k++) skip |= c->skip[k] == i;
            if (skip) continue;
        }
        while (c->joint_count && !root && par >= 0 && slot[par] < 0) par = a->nodes[par].parent; // VRM 1.0 may skip bones
        Point* q = &g->p[g->n];
        memset(q, 0, sizeof *q);
        q->node = i;
        q->fixed = root;
        q->parent = root || par < 0 ? -1 : slot[par];
        vec3 pos = m4_point(&rest[i], v3(0, 0, 0));
        q->rest = pos;
        if (q->parent >= 0) q->len = v3_len(v3_sub(pos, g->p[q->parent].rest));
        if (!root && c->paint_count) { // the maker can pin more than the roots, such as the hair under a hat, or leave bones out
            int paint = paint_at(c, pos, maxf(q->len * 0.5f, 1e-4f));
            if ((paint & AV_PAINT_KIND) == AV_PAINT_NONE && !g->p[q->parent].fixed) continue; // goes along with its parent
            q->fixed = (paint & AV_PAINT_KIND) != AV_PAINT_MOVE;
            q->no_limits = paint & AV_PAINT_NO_LIMITS;
            q->no_collision = paint & AV_PAINT_NO_COLLISION;
        }
        q->root = q->fixed || q->parent < 0 ? g->n : g->p[q->parent].root;
        if (q->parent >= 0) {
            q->tether = v3_len(v3_sub(pos, g->p[q->root].rest));
            if (c->type != AV_CLOTH_VRM_SPRING) add_link(&g->links, &g->link_count, q->parent, g->n, q->len, 1);
        }
        slot[i] = g->n++;
    }
    free(slot);
    if (c->type == AV_CLOTH_BONE && c->connection > 0) { // neighbouring chains hold each other: a ring of bones as a skirt
        for (int i = 0; i < g->n; i++) {
            int best[2] = {-1, -1}; float bd[2] = {1e9f, 1e9f};
            for (int k = 0; k < g->n; k++) { // the two closest points at the same level of other chains
                int li, lk;
                if (chain_top(g, k, &lk) == chain_top(g, i, &li) || li != lk) continue;
                float d = v3_len(v3_sub(g->p[k].rest, g->p[i].rest));
                if (d < bd[0]) { bd[1] = bd[0]; best[1] = best[0]; bd[0] = d; best[0] = k; }
                else if (d < bd[1]) { bd[1] = d; best[1] = k; }
            }
            for (int q = 0; q < 2; q++) if (best[q] >= 0 && (i < best[q] || q == 1)) add_link(&g->links, &g->link_count, i, best[q], bd[q], 0.5f);
        }
    }
    g->first_link = XNEW_N(int, g->n + 1);
    g->link_of = XNEW_N(int, g->link_count * 2);
    for (int i = 0, n = 0; i <= g->n; i++) {
        g->first_link[i] = n;
        for (int l = 0; l < g->link_count && i < g->n; l++) if (g->links[l].a == i || g->links[l].b == i) g->link_of[n++] = l;
    }
    vec3 lo = v3(1e9f, 1e9f, 1e9f), hi = v3(-1e9f, -1e9f, -1e9f);
    for (int i = 0; i < g->n; i++) {
        vec3 p = g->p[i].rest;
        lo = v3(minf(lo.x, p.x), minf(lo.y, p.y), minf(lo.z, p.z));
        hi = v3(maxf(hi.x, p.x), maxf(hi.y, p.y), maxf(hi.z, p.z));
    }
    static const vec3 axes[6] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {-1, 0, 0}, {0, -1, 0}, {0, 0, -1}};
    for (int i = 0; i < g->n; i++) {
        Point* q = &g->p[i];
        q->out = axes[c->normal_axis >= 0 && c->normal_axis < 6 ? c->normal_axis : 1];
        if (c->radial_normals) {
            quat r; m4_decompose(rest[q->node], NULL, &r, NULL);
            q->out = q_rot(q_conj(r), v3_norm(v3_sub(q->rest, v3_mul(v3_add(lo, hi), 0.5f))));
        }
    }
    finish_points(g);
}

static mat4 blend_skin(const AvMesh* m, const AvVertex* v, const mat4* skin) {
    mat4 r = {{0}};
    for (int k = 0; k < 4; k++) if (v->weight[k] > 0) for (int i = 0; i < 16; i++) r.m[i] += skin[v->joint[k]].m[i] * v->weight[k];
    (void)m;
    return r;
}
static mat4* skin_matrices(const AvMesh* m, const mat4* world) {
    mat4* s = XNEW_N(mat4, maxi(m->joint_count, 1));
    s[0] = world[m->node];
    for (int i = 0; i < m->joint_count; i++) s[i] = m4_mul(world[m->joints[i]], m->inv_bind[i]);
    return s;
}
// How the neighbourhood of every free point has turned since rest: the rotation that best maps the rest offsets to its
// neighbours onto the current ones (Mueller et al. 2016, "A robust method to extract the rotational part of
// deformations"). Started from the last frame's answer it needs few rounds, and it does not care which way faces point.
static void update_turns(Group* g) {
    mat4* a = XNEW_N(mat4, g->n); // only the 3x3 part
    for (int k = 0; k < g->link_count + g->bend_count; k++) {
        const Link* l = k < g->link_count ? &g->links[k] : &g->bends[k - g->link_count];
        vec3 d0 = v3_sub(g->p[l->b].rest, g->p[l->a].rest), d = v3_sub(g->p[l->b].x, g->p[l->a].x);
        float w = 1 / maxf(v3_len2(d0), 1e-12f); // the same for both ends: turning both offsets round changes nothing
        for (int e = 0; e < 2; e++) {
            float* m = a[e ? l->b : l->a].m;
            const float r0[3] = {d0.x * w, d0.y * w, d0.z * w}, c[3] = {d.x, d.y, d.z};
            for (int col = 0; col < 3; col++) for (int row = 0; row < 3; row++) m[col * 4 + row] += c[row] * r0[col];
        }
    }
    for (int i = 0; i < g->n; i++) {
        if (g->p[i].fixed) { g->turn[i] = g->p[i].base_r; continue; }
        quat q = g->turn[i];
        const float* m = a[i].m;
        vec3 a0 = v3(m[0], m[1], m[2]), a1 = v3(m[4], m[5], m[6]), a2 = v3(m[8], m[9], m[10]);
        for (int it = 0; it < 6; it++) {
            vec3 r0 = q_rot(q, v3(1, 0, 0)), r1 = q_rot(q, v3(0, 1, 0)), r2 = q_rot(q, v3(0, 0, 1));
            vec3 w = v3_add(v3_cross(r0, a0), v3_add(v3_cross(r1, a1), v3_cross(r2, a2)));
            float den = fabsf(v3_dot(r0, a0) + v3_dot(r1, a1) + v3_dot(r2, a2)) + 1e-9f;
            w = v3_mul(w, 1 / den);
            float ang = v3_len(w);
            if (ang < 1e-4f) break;
            q = q_norm(q_mul(q_axis_angle(w, minf(ang, 1.5f)), q));
        }
        g->turn[i] = q;
    }
    free(a);
}
static bool build_mesh(Group* g, const Avatar* a, const mat4* rest) {
    const AvCloth* c = g->c;
    const AvMesh* m = &a->meshes[g->mesh];
    int vn = m->vertex_count;
    if (vn < 3 || vn > 200000 || !c->paint_count) return false;
    g->rest_v = XNEW_N(vec3, vn);
    g->rest_n = XNEW_N(vec3, vn);
    uint8_t* fixed = XNEW_N(uint8_t, vn);
    mat4* skin = skin_matrices(m, rest);
    vec3 lo = v3(1e9f, 1e9f, 1e9f), hi = v3(-1e9f, -1e9f, -1e9f);
    bool any_move = false, any_fixed = false;
    for (int i = 0; i < vn; i++) {
        mat4 s = m->joint_count ? blend_skin(m, &m->vertices[i], skin) : skin[0];
        vec3 p = g->rest_v[i] = m4_point(&s, m->vertices[i].pos);
        g->rest_n[i] = v3_norm(m4_dir(&s, m->vertices[i].nrm));
        lo = v3(minf(lo.x, p.x), minf(lo.y, p.y), minf(lo.z, p.z));
        hi = v3(maxf(hi.x, p.x), maxf(hi.y, p.y), maxf(hi.z, p.z));
        float best = 1e9f; // each vertex takes the paint of the closest painted point
        int attr = AV_PAINT_FIXED;
        for (int k = 0; k < c->paint_count; k++) {
            float d = v3_len2(v3_sub(c->paint_pos[k], p));
            if (d < best) { best = d; attr = c->paint_attr[k] & AV_PAINT_KIND; }
        }
        fixed[i] = attr != AV_PAINT_MOVE;
        if (fixed[i]) any_fixed = true; else any_move = true;
    }
    free(skin);
    if (!any_move || !any_fixed) { free(fixed); return false; }
    float size = maxf(hi.x - lo.x, maxf(hi.y - lo.y, hi.z - lo.z));
    float cell = maxf(size * maxf(maxf(c->reduce_simple, c->reduce_shape), 0.02f), 1e-5f); // some thinning always: it is the cost
    int *cluster = XNEW_N(int, vn), *count = XNEW_N(int, vn);
    g->p = XNEW_N(Point, vn);
    for (int pass = 0; pass < 2; pass++) { // pick points at least a cell apart, then give every vertex to its closest one
        for (int i = 0; i < vn; i++) {
            float best = pass ? 1e9f : cell * cell;
            int at = -1;
            for (int k = 0; k < g->n; k++) {
                if (g->p[k].fixed != (bool)fixed[i]) continue;
                float d = v3_len2(v3_sub(g->p[k].rest, g->rest_v[i]));
                if (d < best) { best = d; at = k; if (!pass) break; }
            }
            if (!pass && at < 0) { g->p[g->n].rest = g->rest_v[i]; g->p[g->n].fixed = fixed[i]; at = g->n++; }
            cluster[i] = at;
        }
    }
    g->p = (Point*)xrealloc(g->p, sizeof(Point) * (size_t)g->n);
    g->skin_src = XNEW_N(int, g->n);
    vec3* sum = XNEW_N(vec3, g->n);
    for (int i = 0; i < vn; i++) { sum[cluster[i]] = v3_add(sum[cluster[i]], g->rest_v[i]); count[cluster[i]]++; }
    float* near2 = XNEW_N(float, g->n);
    for (int k = 0; k < g->n; k++) { g->p[k].rest = v3_mul(sum[k], 1.0f / (float)maxi(count[k], 1)); near2[k] = 1e9f; }
    for (int i = 0; i < vn; i++) {
        float d = v3_len2(v3_sub(g->rest_v[i], g->p[cluster[i]].rest));
        if (d < near2[cluster[i]]) { near2[cluster[i]] = d; g->skin_src[cluster[i]] = i; }
    }
    g->unskin = XNEW_N(mat4, g->n);
    skin = skin_matrices(m, rest);
    for (int k = 0; k < g->n; k++) g->unskin[k] = m4_inv_affine(m->joint_count ? blend_skin(m, &m->vertices[g->skin_src[k]], skin) : skin[0]);
    free(skin);
    free(near2);
    free(sum);
    free(count);
    // triangles between clusters, without duplicates
    g->tris = XNEW_N(int, m->index_count);
    for (int t = 0; t + 2 < m->index_count; t += 3) {
        int q[3] = {cluster[m->indices[t]], cluster[m->indices[t + 1]], cluster[m->indices[t + 2]]};
        if (q[0] == q[1] || q[1] == q[2] || q[0] == q[2]) continue;
        while (q[0] > q[1] || q[0] > q[2]) { int s = q[0]; q[0] = q[1]; q[1] = q[2]; q[2] = s; }
        bool dup = false;
        for (int k = 0; k < g->tri_count && !dup; k++) {
            int* o = g->tris + k * 3;
            dup = o[0] == q[0] && ((o[1] == q[1] && o[2] == q[2]) || (o[1] == q[2] && o[2] == q[1])); // either side of a double layer
        }
        if (!dup) { memcpy(g->tris + g->tri_count * 3, q, sizeof q); g->tri_count++; }
    }
    // edges, and for each inner edge the pair of opposite corners, which resists folding
    for (int t = 0; t < g->tri_count * 3; t++) {
        int i = g->tris[t], j = g->tris[t / 3 * 3 + (t % 3 + 1) % 3], opp = g->tris[t / 3 * 3 + (t % 3 + 2) % 3];
        bool seen = false;
        for (int k = 0; k < g->link_count && !seen; k++) seen = (g->links[k].a == i && g->links[k].b == j) || (g->links[k].a == j && g->links[k].b == i);
        if (!seen) add_link(&g->links, &g->link_count, i, j, v3_len(v3_sub(g->p[i].rest, g->p[j].rest)), 0.5f);
        for (int u = t / 3 * 3 + 3; u < g->tri_count * 3; u++) {
            int ui = g->tris[u], uj = g->tris[u / 3 * 3 + (u % 3 + 1) % 3], uo = g->tris[u / 3 * 3 + (u % 3 + 2) % 3];
            if (((ui == j && uj == i) || (ui == i && uj == j)) && uo != opp)
                add_link(&g->bends, &g->bend_count, opp, uo, v3_len(v3_sub(g->p[opp].rest, g->p[uo].rest)), 1);
        }
    }
    // every free point hangs on the neighbour that leads to the nearest fixed point along the surface (Dijkstra)
    bool* done = XNEW_N(bool, g->n);
    for (int i = 0; i < g->n; i++) { Point* p = &g->p[i]; p->parent = -1; p->root = p->fixed ? i : -1; p->depth = p->fixed ? 0 : 1e9f; p->node = -1; }
    for (;;) {
        int u = -1;
        for (int i = 0; i < g->n; i++) if (!done[i] && g->p[i].depth < 1e8f && (u < 0 || g->p[i].depth < g->p[u].depth)) u = i;
        if (u < 0) break;
        done[u] = true;
        for (int k = 0; k < g->link_count; k++) {
            int o = g->links[k].a == u ? g->links[k].b : g->links[k].b == u ? g->links[k].a : -1;
            if (o < 0 || g->p[o].fixed || g->p[u].depth + g->links[k].rest >= g->p[o].depth) continue;
            g->p[o].depth = g->p[u].depth + g->links[k].rest;
            g->p[o].parent = u;
            g->p[o].root = g->p[u].root;
            g->p[o].len = g->links[k].rest;
        }
    }
    free(done);
    for (int i = 0; i < g->n; i++) {
        Point* p = &g->p[i];
        if (p->root < 0) { p->fixed = true; p->root = i; p->depth = 0; } // an island with nothing holding it: leave it to the skinning
        p->tether = v3_len(v3_sub(p->rest, g->p[p->root].rest));
    }
    for (int k = 0; k < g->link_count; k++) { Link* l = &g->links[k]; if (g->p[l->a].parent == l->b || g->p[l->b].parent == l->a) l->k = 1; }
    finish_points(g);
    g->turn = XNEW_N(quat, g->n);
    for (int i = 0; i < g->n; i++) g->turn[i] = q_id();
    // render vertices follow their closest points
    g->map = XNEW_N(MapEntry, vn);
    for (int i = 0; i < vn; i++) {
        MapEntry* e = &g->map[i];
        float d[4] = {1e9f, 1e9f, 1e9f, 1e9f};
        for (int k = 0; k < 4; k++) e->p[k] = -1;
        for (int k = 0; k < g->n; k++) {
            float q = v3_len2(v3_sub(g->p[k].rest, g->rest_v[i]));
            if (q >= d[3]) continue;
            int s = 3;
            while (s > 0 && d[s - 1] > q) { d[s] = d[s - 1]; e->p[s] = e->p[s - 1]; s--; }
            d[s] = q;
            e->p[s] = k;
        }
        float reach = sqrtf(maxf(d[3] < 1e8f ? d[3] : d[0], 1e-12f)) * 1.05f, total = 0;
        for (int k = 0; k < 4; k++) {
            if (e->p[k] < 0) { e->p[k] = cluster[i]; continue; }
            float w = maxf(1 - sqrtf(d[k]) / reach, 0);
            e->w[k] = w * w + (k == 0 ? 1e-4f : 0);
            total += e->w[k];
        }
        for (int k = 0; k < 4; k++) { e->w[k] /= total; if (!g->p[e->p[k]].fixed) e->moving += e->w[k]; }
    }
    free(cluster);
    free(fixed);
    return true;
}

static bool under(const Avatar* a, int node, const Group* g) { // is `node` moved by this group?
    if (g->c->type == AV_CLOTH_MESH) return false;
    for (; node >= 0; node = a->nodes[node].parent) for (int i = 0; i < g->n; i++) if (g->p[i].node == node) return true;
    return false;
}
static bool depends(const Avatar* a, const Group* x, const Group* on) { // must `on` be solved before x?
    if (x == on) return false;
    if (x->c->type == AV_CLOTH_MESH) {
        const AvMesh* m = &a->meshes[x->mesh];
        for (int i = 0; i < m->joint_count; i++) if (under(a, m->joints[i], on)) return true;
    } else
        for (int i = 0; i < x->n; i++) if (x->p[i].parent < 0 && under(a, a->nodes[x->p[i].node].parent, on)) return true;
    for (int i = 0; i < x->c->collider_count; i++) if (under(a, a->colliders[x->c->colliders[i]].node, on)) return true;
    return false;
}
static void free_group(Group* g) {
    free(g->p); free(g->links); free(g->first_link); free(g->link_of); free(g->bends); free(g->tris); free(g->map); free(g->rest_v); free(g->rest_n); free(g->skin_src); free(g->unskin);
    free(g->turn);
}
ClothSim* cloth_create(const Avatar* a) {
    ClothSim* s = XNEW(ClothSim);
    s->a = a;
    Pose* rest = pose_create(a);
    bool* weighted = XNEW_N(bool, a->node_count + 1);
    for (int i = 0; i < a->mesh_count; i++) {
        const AvMesh* m = &a->meshes[i];
        for (int v = 0; v < m->vertex_count; v++) for (int k = 0; k < 4; k++)
            if (m->joint_count && m->vertices[v].weight[k] > 0) weighted[m->joints[m->vertices[v].joint[k]]] = true;
    }
    int cap = 0;
    for (int i = 0; i < a->cloth_count; i++) cap += maxi(a->cloths[i].mesh_count, 1);
    s->g = XNEW_N(Group, cap);
    for (int i = 0; i < a->cloth_count; i++) {
        const AvCloth* c = &a->cloths[i];
        if (!c->enabled) continue;
        for (int k = 0; k < (c->type == AV_CLOTH_MESH ? c->mesh_count : 1); k++) {
            Group* g = &s->g[s->n];
            memset(g, 0, sizeof *g);
            g->c = c;
            g->rot = q_id();
            if (c->type == AV_CLOTH_MESH) {
                g->mesh = c->meshes[k];
                if (!build_mesh(g, a, rest->world)) { log_line("cloth %s: nothing painted to move, skipped", c->name); free_group(g); continue; }
            } else build_bones(g, a, rest->world, weighted);
            if (g->n < (c->type == AV_CLOTH_BONE_SPRING ? 1 : 2)) { free_group(g); continue; }
            s->points += g->n;
            s->n++;
        }
    }
    for (int i = 0; i < s->n; i++) // carriers before what they carry (a hat before its feathers)
        for (int k = i + 1, guard = 0; k < s->n && guard < s->n * s->n; k++, guard++)
            if (depends(a, &s->g[i], &s->g[k]) && !depends(a, &s->g[k], &s->g[i])) { Group t = s->g[i]; s->g[i] = s->g[k]; s->g[k] = t; k = i; }
    int nc = a->collider_count;
    s->ca = XNEW_N(vec3, nc); s->cb = XNEW_N(vec3, nc); s->ca_prev = XNEW_N(vec3, nc); s->cb_prev = XNEW_N(vec3, nc);
    s->ra = XNEW_N(float, nc); s->rb = XNEW_N(float, nc);
    free(weighted);
    pose_free(rest);
    return s;
}
void cloth_free(ClothSim* s) {
    if (!s) return;
    for (int i = 0; i < s->n; i++) free_group(&s->g[i]);
    free(s->g); free(s->ca); free(s->cb); free(s->ca_prev); free(s->cb_prev); free(s->ra); free(s->rb);
    free(s);
}
void cloth_reset(ClothSim* s) { for (int i = 0; s && i < s->n; i++) s->g[i].ready = false; }
int cloth_particles(const ClothSim* s) { return s ? s->points : 0; }
float cloth_ms(const ClothSim* s) { return s ? s->ms : 0; }

// ---- solving ----------------------------------------------------------------------------------------
static void update_colliders(ClothSim* s, const Pose* p) {
    for (int i = 0; i < s->a->collider_count; i++) {
        const AvCollider* c = &s->a->colliders[i];
        const mat4* m = &p->world[c->node];
        float sc = cbrtf(fabsf(v3_dot(v3(m->m[0], m->m[1], m->m[2]), v3_cross(v3(m->m[4], m->m[5], m->m[6]), v3(m->m[8], m->m[9], m->m[10])))));
        s->ca[i] = m4_point(m, c->a);
        s->cb[i] = c->shape == AV_COL_PLANE ? v3_norm(m4_dir(m, c->b)) : m4_point(m, c->b);
        s->ra[i] = c->ra * sc;
        s->rb[i] = c->rb * sc;
    }
}
// pushes x (radius r) out of collider i at step fraction t; returns the push
static bool collide(const ClothSim* s, int i, float t, vec3 x, float r, vec3* out, vec3* normal) {
    const AvCollider* c = &s->a->colliders[i];
    vec3 a = v3_lerp(s->ca_prev[i], s->ca[i], t), b = v3_lerp(s->cb_prev[i], s->cb[i], t);
    float rad = s->ra[i];
    if (c->shape == AV_COL_PLANE) {
        float d = v3_dot(v3_sub(x, a), b) - r;
        if (d >= 0) return false;
        *normal = b;
        *out = v3_mul(b, -d);
        return true;
    }
    if (c->shape == AV_COL_CAPSULE) {
        vec3 ab = v3_sub(b, a);
        float l2 = v3_len2(ab), u = l2 > 1e-12f ? clamp01(v3_dot(v3_sub(x, a), ab) / l2) : 0;
        a = v3_madd(a, ab, u);
        rad = lerpf(s->ra[i], s->rb[i], u);
    }
    vec3 d = v3_sub(x, a);
    float l = v3_len(d), want = c->inside ? maxf(rad - r, 0) : rad + r;
    if (c->inside ? l <= want : l >= want) return false;
    *normal = l > 1e-6f ? v3_mul(d, (c->inside ? -1 : 1) / l) : v3(0, 1, 0);
    *out = l > 1e-6f ? v3_mul(d, (want - l) / l) : v3(0, want, 0);
    return true;
}
static void push(Point* p, vec3 d, float attenuation) { // move a point; `attenuation` of the move does not become speed
    p->x = v3_add(p->x, d);
    p->ref = v3_madd(p->ref, d, attenuation);
}
static void solve_links(Group* g, const Link* l, int n, float stiffness, const AvCurve* curve, float scale, float h, float att) {
    for (int i = 0; i < n; i++) {
        Point *a = &g->p[l[i].a], *b = &g->p[l[i].b];
        float w = a->inv_mass + b->inv_mass;
        if (w <= 0) continue;
        vec3 d = v3_sub(b->x, a->x);
        float len = v3_len(d);
        if (len < 1e-7f) continue;
        float k = stiffness * l[i].k * (curve ? av_curve_at(curve, (a->depth + b->depth) * 0.5f) : 1);
        float f = (len - l[i].rest * scale) / len / w * frac(clamp01(k), h, REF_HZ);
        push(a, v3_mul(d, f * a->inv_mass), att);
        push(b, v3_mul(d, -f * b->inv_mass), att);
    }
}
// In chains every bone moves itself by the average of what its links ask for, one bone after the other. With two links
// pulling against each other that is much softer than solving link by link, and soft values were tuned for it.
static void solve_chain(Group* g, float stiffness, const AvCurve* curve, bool spring, float scale, float h, float att) {
    for (int i = 0; i < g->n; i++) {
        Point* p = &g->p[i];
        if (p->fixed && !spring) continue;
        float held = spring ? 0.1f : 0.02f, mine = p->fixed ? held : p->inv_mass; // a fixed bone is heavy, not immovable
        float k = frac(clamp01(stiffness * (curve ? av_curve_at(curve, p->depth) : 1)), h, REF_HZ);
        vec3 sum = v3(0, 0, 0);
        int n = 0;
        for (int l = g->first_link[i]; l < g->first_link[i + 1]; l++) {
            const Link* e = &g->links[g->link_of[l]];
            const Point* q = &g->p[e->a == i ? e->b : e->a];
            vec3 d = v3_sub(q->x, p->x);
            float len = v3_len(d);
            if (len < 1e-7f) continue;
            sum = v3_madd(sum, d, (len - e->rest * scale) / len * k * e->k * mine / (mine + (q->fixed ? held : q->inv_mass)));
            n++;
        }
        if (n) push(p, v3_mul(sum, 1 / (float)n), att);
    }
}
static void step_group(ClothSim* s, Group* g, const ClothSettings* set, float h, float t, float scale, vec3 wind, float grav_scale) {
    const AvCloth* c = g->c;
    bool spring = c->type == AV_CLOTH_BONE_SPRING;
    float g_acc = c->gravity * set->gravity * grav_scale;
    for (int i = 0; i < g->n; i++) { // move on, then let the constraints correct
        Point* p = &g->p[i];
        p->b = v3_lerp(p->base_prev, p->base, t);
        if (p->fixed && !spring) { p->x = p->ref = p->b; p->v = v3(0, 0, 0); continue; }
        p->ref = p->x;
        float damp = frac(clamp01(av_curve_at(&c->damping, p->depth) * 0.2f * set->damping), h, REF_HZ);
        p->v = v3_mul(p->v, 1 - damp);
        p->v = v3_madd(p->v, c->gravity_dir, g_acc * h);
        p->v = v3_madd(p->v, wind, h * c->wind_influence * (0.3f + 0.7f * p->depth));
        p->x = v3_madd(p->x, p->v, h);
        if (p->fixed && spring) { // springy root: pulled home, and never further away than the limit
            vec3 d = v3_sub(p->x, p->b);
            float len = v3_len(d), lim = c->spring_limit * scale;
            if (len > lim) d = v3_mul(d, len > 1e-9f ? lim / len : 0);
            if (c->spring_normal_ratio < 0.999f) {
                vec3 n = q_rot(p->base_r, p->out);
                float along = v3_dot(d, n), side = sqrtf(maxf(v3_len2(d) - along * along, 0)), m = sqrtf(maxf(lim * lim - side * side, 0)) * c->spring_normal_ratio;
                if (fabsf(along) > m) d = v3_madd(d, n, (along > 0 ? m : -m) - along);
            }
            p->x = v3_madd(p->b, d, 1 - frac(clamp01(c->spring_power * set->stiffness), h, REF_HZ));
        }
    }
    float tight = c->tether_compression;
    for (int i = 0; i < g->n; i++) { // a point may not get much further from, or closer to, its root than the cloth allows
        Point* p = &g->p[i];
        if (p->fixed || p->tether < 1e-6f) continue;
        vec3 d = v3_sub(p->x, g->p[p->root].x);
        float len = v3_len(d), rest = p->tether * scale, lo = rest * (1 - tight), hi = rest * 1.03f;
        if (spring) lo = rest * 0.2f;
        if (len < 1e-7f || (len >= lo && len <= hi)) continue;
        float end = len < lo ? lo : hi, firm = clamp01(fabsf(len - end) / (rest * 0.3f)); // gives a little at first
        push(p, v3_mul(d, (end - len) / len * frac(firm, h, REF_HZ)), 0.7f);
    }
    const AvCurve* link_k = spring ? NULL : &c->distance_stiffness;
    if (g->first_link) solve_chain(g, spring ? 0.5f : 1, link_k, spring, scale, h, 0.3f);
    else solve_links(g, g->links, g->link_count, 1, link_k, scale, h, 0.3f);
    if (c->use_angle_restore || c->use_angle_limit) {
        for (int it = 0; it < 3; it++) { // turn each piece towards its animated direction, parents first
            for (int i = 0; i < g->n; i++) {
                Point* p = &g->p[i];
                if (p->parent < 0 || p->fixed) continue;
                Point* q = &g->p[p->parent];
                vec3 v = v3_sub(p->x, q->x), want = v3_sub(p->b, q->b);
                float lv = v3_len(v), lw = v3_len(want);
                if (lv < 1e-7f || lw < 1e-7f) continue;
                vec3 a = v3_mul(v, 1 / lv), b = v3_mul(want, 1 / lw);
                float cosang = clampf(v3_dot(a, b), -1, 1);
                for (int kind = 0; kind < 2; kind++) {
                    float k;
                    if (kind == 0) {
                        if (!c->use_angle_limit) continue;
                        float lim = av_curve_at(&c->angle_limit, p->depth) * DEG2RAD, ang = acosf(cosang);
                        if (ang <= lim) continue;
                        k = (1 - lim / ang) * c->angle_limit_stiffness;
                    } else {
                        if (!c->use_angle_restore) continue;
                        k = frac(clamp01(av_curve_at(&c->angle_restore, p->depth) * 0.2f * set->stiffness), h, REF_HZ);
                        if (c->angle_gravity_falloff > 0) k *= lerpf(1 - c->angle_gravity_falloff, 1, grav_scale);
                    }
                    vec3 nd = v3_norm(v3_lerp(a, b, k));
                    vec3 turn = v3_sub(v3_mul(nd, lv), v);
                    // the piece turns about a point on it that moves from near the parent to the middle: the parent swings back
                    float share = kind ? 0.1f + 0.2f * (float)it : 0.4f, att = kind ? c->angle_velocity_attenuation : 0.9f;
                    push(p, v3_mul(turn, 1 - share), att);
                    if (!q->fixed) push(q, v3_mul(turn, -share), att);
                    v = v3_sub(p->x, q->x);
                    lv = maxf(v3_len(v), 1e-7f);
                    a = v3_mul(v, 1 / lv);
                }
            }
        }
    }
    if (g->bend_count) solve_links(g, g->bends, g->bend_count, c->bend_stiffness, NULL, scale, h, 0.5f);
    for (int i = 0; i < g->n; i++) g->p[i].contact = 0;
    if (c->collision_mode && c->collider_count && !spring)
        for (int k = 0; k < c->collider_count; k++) {
            int ci = c->colliders[k];
            for (int i = 0; i < g->n; i++) {
                Point* p = &g->p[i];
                vec3 d, n;
                if (p->no_collision) continue;
                if (!p->fixed && collide(s, ci, t, p->x, p->radius * scale, &d, &n)) { push(p, d, 1); p->contact = 1; }
                if (c->collision_mode == 2 && p->parent >= 0 && !p->fixed && p->len > p->radius * 2) { // also the middle of each piece
                    Point* q = &g->p[p->parent];
                    if (collide(s, ci, t, v3_lerp(q->x, p->x, 0.5f), (p->radius + q->radius) * 0.5f * scale, &d, &n)) {
                        push(p, v3_mul(d, q->fixed ? 2 : 1), 1);
                        p->contact = 1;
                        if (!q->fixed) { push(q, d, 1); q->contact = 1; }
                    }
                }
            }
        }
    if (g->first_link) solve_chain(g, spring ? 0.5f : 1, link_k, spring, scale, h, 0.3f);
    else if (c->collision_mode && c->collider_count) solve_links(g, g->links, g->link_count, 0.5f, &c->distance_stiffness, scale, h, 0.3f);
    for (int i = 0; i < g->n; i++) {
        Point* p = &g->p[i];
        if (p->fixed && !spring) continue;
        if (!p->fixed && !p->no_limits && c->use_max_distance) {
            vec3 d = v3_sub(p->x, p->b);
            float len = v3_len(d), lim = av_curve_at(&c->max_distance, p->depth * p->depth) * scale;
            if (len > lim) push(p, v3_mul(d, (lim - len) / len * c->motion_stiffness), 0.95f);
        }
        if (!p->fixed && !p->no_limits && c->use_backstop && c->backstop_radius > 0) { // a big ball behind the animated place that nothing may enter
            vec3 n = q_rot(p->base_r, p->out);
            float r = c->backstop_radius * scale;
            vec3 d = v3_sub(p->x, v3_madd(p->b, n, -(av_curve_at(&c->backstop_distance, p->depth * p->depth) * scale + r)));
            float len = v3_len(d);
            if (len < r && len > 1e-6f) push(p, v3_mul(d, (r - len) / len * c->motion_stiffness), 1);
        }
        p->v = v3_mul(v3_sub(p->x, p->ref), 1 / h);
        if (p->contact > 0) p->v = v3_mul(p->v, 1 - clamp01(c->friction * 2));
        float sp = v3_len(p->v), lim = c->particle_speed_limit > 0 ? c->particle_speed_limit * maxf(scale, 0.2f) : 20;
        if (sp > lim) p->v = v3_mul(p->v, lim / sp);
        if (!isfinite(p->x.x + p->x.y + p->x.z)) { p->x = p->b; p->v = v3(0, 0, 0); }
    }
}
static void write_bones(Group* g, Pose* pose, const ClothSettings* set) {
    const AvCloth* c = g->c;
    const AvNode* nodes = pose->avatar->nodes;
    float amount = clamp01(c->blend * set->amount);
    // A bone first turns with the piece that leads to it, then part of the way towards the pieces that hang on it, so the
    // surface bends along the strand instead of shearing.
    quat *turn = XNEW_N(quat, g->n), *led = XNEW_N(quat, g->n);
    for (int i = 0; i < g->n; i++) {
        const Point* p = &g->p[i];
        if (p->fixed || p->parent < 0) led[i] = q_id();
        vec3 from = v3(0, 0, 0), to = v3(0, 0, 0), at = v3_lerp(p->base, p->x, amount);
        for (int k = i + 1; k < g->n; k++) {
            const Point* q = &g->p[k];
            if (q->parent != i) continue;
            vec3 rest = q_rot(led[i], v3_sub(q->base, p->base)), now = q->fixed ? rest : v3_sub(v3_lerp(q->base, q->x, amount), at);
            bool apart = v3_len2(rest) > 1e-14f && v3_len2(now) > 1e-14f;
            if (!q->fixed) led[k] = apart ? q_norm(q_mul(q_from_to(rest, now), led[i])) : led[i];
            from = v3_add(from, rest);
            to = v3_add(to, now);
        }
        turn[i] = led[i];
        if (v3_len2(from) > 1e-14f && v3_len2(to) > 1e-14f)
            turn[i] = q_mul(q_slerp(q_id(), q_from_to(from, to), clamp01(p->fixed ? c->root_rotation : c->rotational_interpolation)), led[i]);
    }
    free(led);
    for (int i = 0; i < g->n; i++) {
        const Point* p = &g->p[i];
        int n = p->node, par = nodes[n].parent;
        vec3 pos = v3_lerp(p->base, p->x, amount);
        quat wr = q_mul(turn[i], p->base_r);
        if (par >= 0) {
            mat4 inv = m4_inv_affine(pose->world[par]);
            pose->t[n] = m4_point(&inv, pos);
            pose->r[n] = q_norm(q_mul(q_conj(pose->world_r[par]), wr));
        }
        pose_update_subtree(pose, n);
    }
    free(turn);
}
static void write_mesh(Group* g, Pose* pose, const AvMesh* m, const mat4* skin, const ClothSettings* set, float scale) {
    MeshSim* out = &pose->sim[g->mesh];
    if (!out->pos) { out->pos = XNEW_N(vec3, m->vertex_count); out->nrm = XNEW_N(vec3, m->vertex_count); }
    update_turns(g);
    float amount = clamp01(g->c->blend * set->amount);
    for (int i = 0; i < m->vertex_count; i++) {
        const MapEntry* e = &g->map[i];
        float move = e->moving * amount;
        vec3 sp = v3(0, 0, 0), sn = v3(0, 0, 0), cp = v3(0, 0, 0), cn = v3(0, 0, 0);
        if (move < 0.999f) {
            mat4 s = m->joint_count ? blend_skin(m, &m->vertices[i], skin) : skin[0];
            sp = m4_point(&s, m->vertices[i].pos);
            sn = v3_norm(m4_dir(&s, m->vertices[i].nrm));
        }
        if (move > 0.001f) {
            for (int k = 0; k < 4; k++) {
                if (e->w[k] <= 0) continue;
                const Point* p = &g->p[e->p[k]];
                cp = v3_madd(cp, v3_add(p->x, v3_mul(q_rot(g->turn[e->p[k]], v3_sub(g->rest_v[i], p->rest)), scale)), e->w[k]);
                cn = v3_madd(cn, q_rot(g->turn[e->p[k]], g->rest_n[i]), e->w[k]);
            }
        }
        float b = move * move * (3 - 2 * move);
        out->pos[i] = v3_lerp(sp, cp, b);
        out->nrm[i] = v3_lerp(sn, cn, b);
    }
    out->active = true;
}
static void step_vrm(ClothSim* s, Group* g, const ClothSettings* set, Pose* pose, int steps, float dt, vec3 wind) {
    // the spring bone of the VRM specification: the end of every bone is a weight on a fixed-length stick
    const AvCloth* c = g->c;
    const AvNode* nodes = pose->avatar->nodes;
    float h = dt / (float)steps, amount = clamp01(set->amount);
    for (int st = 0; st < steps; st++) {
        float t = (float)(st + 1) / (float)steps;
        for (int i = 0; i < g->n; i++) {
            Point* p = &g->p[i];
            int kid = -1;
            for (int k = i + 1; k < g->n && kid < 0; k++) if (g->p[k].parent == i) kid = k;
            vec3 axis = kid >= 0 ? v3_sub(g->p[kid].rest, p->rest) : v3(0, 0, 0); // only its length is used here
            float len = v3_len(axis) * pose->root_scale;
            int n = p->node, par = nodes[n].parent;
            quat pr = par >= 0 ? pose->world_r[par] : pose->root_r;
            vec3 at = par >= 0 ? m4_point(&pose->world[par], nodes[n].t) : pose->root_t;
            vec3 local = kid >= 0 ? nodes[g->p[kid].node].t : nodes[n].t; // a chain end gets a stub in the bone's own direction
            if (kid < 0) { if (c->joint_count || v3_len2(local) < 1e-12f) continue; len = 0.07f * pose->root_scale; }
            if (len < 1e-5f) continue;
            quat rest_r = q_mul(pr, nodes[n].r);
            vec3 dir0 = v3_norm(q_rot(rest_r, local));
            if (!g->ready) { p->x = v3_madd(at, dir0, len); p->v = v3(0, 0, 0); }
            float drag = frac(clamp01(av_curve_at(&c->damping, p->depth) * set->damping), h, VRM_HZ);
            float stiff = av_curve_at(&c->angle_restore, p->depth) * set->stiffness;
            vec3 x = v3_madd(p->x, p->v, h * (1 - drag));
            x = v3_madd(x, dir0, stiff * VRM_HZ * h * h * pose->root_scale);
            x = v3_madd(x, c->gravity_dir, c->gravity * set->gravity * VRM_HZ * h * h * pose->root_scale);
            x = v3_madd(x, wind, h * h * 2);
            x = v3_madd(at, v3_norm(v3_sub(x, at)), len);
            for (int k = 0; k < c->collider_count; k++) {
                vec3 d, nn;
                if (collide(s, c->colliders[k], t, x, p->radius * pose->root_scale, &d, &nn)) x = v3_madd(at, v3_norm(v3_sub(v3_add(x, d), at)), len);
            }
            p->v = v3_mul(v3_sub(x, p->x), 1 / h);
            p->x = x;
            quat r = q_mul(q_slerp(q_id(), q_from_to(dir0, v3_sub(x, at)), amount), rest_r);
            pose->r[n] = q_norm(q_mul(q_conj(pr), r));
            pose_update_subtree(pose, n);
        }
        g->ready = true;
    }
}

static quat unfelt_turn(quat q, float inertia, float limit, float dt) { // the part of a turn that is NOT felt: limit in degrees a second, < 0 = none
    if (q.w < 0) q = q_make(-q.x, -q.y, -q.z, -q.w);
    float ang = 2 * acosf(clampf(q.w, -1, 1)), felt = ang * inertia;
    if (ang < 1e-6f) return q_id();
    if (limit >= 0) felt = minf(felt, limit * DEG2RAD * dt);
    return q_slerp(q_id(), q, 1 - clamp01(felt / ang));
}
void cloth_update(ClothSim* s, Pose* pose, const ClothSettings* set, float dt) {
    if (!s) return;
    double t0 = time_now();
    for (int i = 0; i < s->a->mesh_count; i++) pose->sim[i].active = false;
    if (!set->enabled || set->amount <= 0) { cloth_reset(s); s->ms = 0; return; }
    if (dt > 0.25f) cloth_reset(s); // a long stall: start over instead of exploding
    dt = clampf(dt, 0.0005f, 0.1f);
    s->clock += dt;
    float scale = pose->root_scale;
    int steps = mini(maxi((int)ceilf(dt * (float)maxi(set->hz, 30) - 0.35f), 1), MAX_STEPS);
    float h = dt / (float)steps, tm = (float)fmod(s->clock, 10000.0);
    vec3 wind = v3(0, 0, 0);
    if (set->wind > 0) { // slow gusts from the side
        float gust = 0.55f + 0.3f * sinf(tm * 0.9f) + 0.15f * sinf(tm * 2.3f + 1) + 0.1f * sinf(tm * 5.1f + 2);
        wind = v3_mul(v3(1, 0.1f, -0.35f + 0.3f * sinf(tm * 0.37f)), set->wind * 9 * gust);
    }
    for (int i = 0; i < s->n; i++) {
        Group* g = &s->g[i];
        const AvCloth* c = g->c;
        update_colliders(s, pose); // after earlier groups moved what carries them
        if (!g->ready && i == 0) { memcpy(s->ca_prev, s->ca, sizeof(vec3) * (size_t)s->a->collider_count); memcpy(s->cb_prev, s->cb, sizeof(vec3) * (size_t)s->a->collider_count); }
        if (c->type == AV_CLOTH_VRM_SPRING) { step_vrm(s, g, set, pose, steps, dt, wind); continue; }
        mat4* skin = NULL;
        vec3 center = v3(0, 0, 0), up = v3(0, 0, 0);
        int held = 0;
        if (c->type == AV_CLOTH_MESH) {
            const AvMesh* m = &s->a->meshes[g->mesh];
            skin = skin_matrices(m, pose->world);
            mat4* at = XNEW_N(mat4, g->n);
            for (int k = 0; k < g->n; k++) {
                Point* p = &g->p[k];
                at[k] = m4_mul(m->joint_count ? blend_skin(m, &m->vertices[g->skin_src[k]], skin) : skin[0], g->unskin[k]);
                if (!p->fixed) continue;
                p->base = m4_point(&at[k], p->rest);
                m4_decompose(at[k], NULL, &p->base_r, NULL);
                center = v3_add(center, p->base);
                up = v3_add(up, q_rot(p->base_r, v3(0, 1, 0)));
                held++;
            }
            for (int k = 0; k < g->n; k++) { // free points: the rest shape carried by the waistband, not by the legs
                Point *p = &g->p[k], *r = &g->p[p->root];
                if (p->fixed) continue;
                p->base = v3_add(r->base, v3_mul(q_rot(r->base_r, v3_sub(p->rest, r->rest)), scale));
                p->base_r = r->base_r;
                if (c->anim_pose_ratio > 0) p->base = v3_lerp(p->base, m4_point(&at[k], p->rest), c->anim_pose_ratio);
            }
            free(at);
        } else {
            for (int k = 0; k < g->n; k++) {
                Point* p = &g->p[k];
                p->base = m4_point(&pose->world[p->node], v3(0, 0, 0));
                p->base_r = pose->world_r[p->node];
                if (p->fixed) { center = v3_add(center, p->base); held++; }
            }
        }
        center = v3_mul(center, 1.0f / (float)maxi(held, 1));
        quat rot = g->p[0].base_r; // one rotation stands for the whole group: good enough to follow a turning head
        if (c->type == AV_CLOTH_MESH) rot = q_from_to(v3(0, 1, 0), v3_len2(up) > 1e-6f ? up : v3(0, 1, 0));
        bool first = !g->ready;
        if (first) {
            for (int k = 0; k < g->n; k++) { Point* p = &g->p[k]; p->x = p->ref = p->base_prev = p->base; p->v = v3(0, 0, 0); }
            g->center = center;
            g->rot = rot;
            g->vel_smooth = v3(0, 0, 0);
            g->up0 = q_rot(q_conj(rot), c->gravity_dir);
            for (int k = 0; g->turn && k < g->n; k++) g->turn[k] = g->p[k].base_r;
            g->ready = true;
        }
        // Movement comes in two kinds, each with its own settings: the character going somewhere, and its parts moving on
        // it (a turning head). What the cloth is not meant to feel of either carries it along.
        vec3 place = c->node >= 0 ? m4_point(&pose->world[c->node], v3(0, 0, 0)) : center;
        quat facing = c->node >= 0 ? pose->world_r[c->node] : rot;
        if (first) { g->place = place; g->facing = facing; }
        vec3 went = v3_sub(place, g->place), vel = v3_mul(went, 1 / dt);
        float lim = c->move_speed_limit >= 0 ? c->move_speed_limit * scale : 1e9f, sp = v3_len(vel);
        if (sp > lim) vel = v3_mul(vel, lim / sp);
        float ease = 1 - clampf(c->move_smoothing, 0, 1), keep = c->move_smoothing > 0 ? powf(0.99f * (1 - ease * ease * ease), dt * REF_FPS) : 0;
        g->vel_smooth = v3_lerp(vel, g->vel_smooth, keep);
        vec3 ride = v3_sub(went, v3_mul(g->vel_smooth, dt * c->world_inertia));
        quat ride_r = unfelt_turn(q_mul(facing, q_conj(g->facing)), c->world_inertia, c->rot_speed_limit, dt);
        // the group's centre after that ride, and what is left is local
        vec3 from = v3_add(v3_add(g->place, q_rot(ride_r, v3_sub(g->center, g->place))), ride);
        vec3 move = v3_sub(center, from), carry = v3(0, 0, 0);
        quat dq = q_mul(rot, q_conj(q_mul(ride_r, g->rot))), carry_r = q_id();
        if (dq.w < 0) dq = q_make(-dq.x, -dq.y, -dq.z, -dq.w);
        float ang = 2 * acosf(clampf(dq.w, -1, 1));
        if (c->node >= 0) {
            float local = v3_len(move) / dt * c->local_inertia;
            carry = v3_mul(move, 1 - c->local_inertia * (c->local_move_limit >= 0 && local > c->local_move_limit ? c->local_move_limit / local : 1));
            carry_r = unfelt_turn(dq, c->local_inertia, c->local_rot_limit, dt);
        }
        for (int k = 0; k < g->n; k++) {
            Point* p = &g->p[k];
            float di = c->depth_inertia * (1 - p->depth * p->depth); // near the root the cloth follows more closely
            vec3 off = q_rot(ride_r, v3_sub(p->x, g->center));
            quat r = di > 0 ? q_slerp(carry_r, dq, di) : carry_r;
            p->x = v3_add(v3_add(from, q_rot(r, off)), v3_lerp(carry, move, di));
            p->v = q_rot(q_mul(r, ride_r), p->v);
            if (c->centrifugal > 0 && ang > 1e-5f) { // flare out when spinning
                vec3 ax = v3_norm(v3(dq.x, dq.y, dq.z)), rad = v3_sub(off, v3_mul(ax, v3_dot(off, ax)));
                float w = ang / dt;
                p->v = v3_madd(p->v, rad, minf(w * w, 400) * dt * c->centrifugal * p->depth);
            }
        }
        float grav = 1;
        if (c->gravity_falloff > 0) {
            float a = acosf(clampf(v3_dot(v3_norm(q_rot(rot, g->up0)), v3_norm(c->gravity_dir)), -1, 1));
            grav = lerpf(1 - c->gravity_falloff, 1, clamp01(a / (SPUD_PI * 0.5f)));
        }
        for (int st = 0; st < steps; st++) step_group(s, g, set, h, (float)(st + 1) / (float)steps, scale, wind, grav);
        for (int k = 0; k < g->n; k++) g->p[k].base_prev = g->p[k].base;
        g->center = center;
        g->rot = rot;
        g->place = place;
        g->facing = facing;
        if (c->type == AV_CLOTH_MESH) { write_mesh(g, pose, &s->a->meshes[g->mesh], skin, set, scale); free(skin); }
        else write_bones(g, pose, set);
    }
    update_colliders(s, pose);
    memcpy(s->ca_prev, s->ca, sizeof(vec3) * (size_t)s->a->collider_count);
    memcpy(s->cb_prev, s->cb, sizeof(vec3) * (size_t)s->a->collider_count);
    s->ms = (float)((time_now() - t0) * 1000);
}
