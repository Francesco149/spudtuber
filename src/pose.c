// pose.c - see pose.h
#include "pose.h"

Pose* pose_create(const Avatar* a) {
    Pose* p = XNEW(Pose);
    int n = a->node_count;
    p->avatar = a;
    p->t = XNEW_N(vec3, n);
    p->r = XNEW_N(quat, n);
    p->s = XNEW_N(vec3, n);
    p->world = XNEW_N(mat4, n);
    p->world_r = XNEW_N(quat, n);
    p->morph = XNEW_N(float*, a->mesh_count);
    p->morph_rev = XNEW_N(uint32_t, a->mesh_count);
    p->sim = XNEW_N(MeshSim, a->mesh_count);
    for (int i = 0; i < a->mesh_count; i++) p->morph[i] = XNEW_N(float, a->meshes[i].morph_count);
    p->root_r = q_id();
    p->root_scale = 1;
    pose_reset(p);
    return p;
}
void pose_free(Pose* p) {
    if (!p) return;
    for (int i = 0; i < p->avatar->mesh_count; i++) { free(p->morph[i]); free(p->sim[i].pos); free(p->sim[i].nrm); }
    free(p->t); free(p->r); free(p->s); free(p->world); free(p->world_r); free(p->morph); free(p->morph_rev); free(p->sim);
    free(p);
}
void pose_reset(Pose* p) {
    const Avatar* a = p->avatar;
    for (int i = 0; i < a->node_count; i++) { p->t[i] = a->nodes[i].t; p->r[i] = a->nodes[i].r; p->s[i] = a->nodes[i].s; }
    for (int i = 0; i < a->mesh_count; i++)
        for (int k = 0; k < a->meshes[i].morph_count; k++) pose_set_morph(p, i, k, a->meshes[i].morph_default[k]);
    pose_update_world(p, 0);
}
static void update_one(Pose* p, int i) {
    int q = p->avatar->nodes[i].parent;
    mat4 l = m4_trs(p->t[i], p->r[i], p->s[i]);
    if (q >= 0) {
        p->world[i] = m4_mul(p->world[q], l);
        p->world_r[i] = q_mul(p->world_r[q], p->r[i]);
    } else {
        float s = p->root_scale;
        p->world[i] = m4_mul(m4_trs(p->root_t, p->root_r, v3(s, s, s)), l);
        p->world_r[i] = q_mul(p->root_r, p->r[i]);
    }
}
void pose_update_world(Pose* p, int first) { // parents always come before children
    for (int i = first; i < p->avatar->node_count; i++) update_one(p, i);
}
void pose_update_subtree(Pose* p, int node) {
    const AvNode* n = p->avatar->nodes;
    update_one(p, node);
    for (int i = node + 1; i < p->avatar->node_count; i++) { // importers store subtrees contiguously; stop at the first outsider
        int q = n[i].parent;
        while (q > node) q = n[q].parent;
        if (q != node) break;
        update_one(p, i);
    }
}
void pose_apply_constraints(Pose* p) {
    const Avatar* a = p->avatar;
    for (int i = 0; i < a->constraint_count; i++) {
        const AvConstraint* c = &a->constraints[i];
        const AvNode *dst = &a->nodes[c->node], *src = &a->nodes[c->source];
        quat rest = dst->r, want = rest;
        if (c->type == AV_CONSTRAINT_AIM) { // point the axis at the source
            quat pr = dst->parent >= 0 ? p->world_r[dst->parent] : p->root_r;
            vec3 at = m4_point(&p->world[c->node], v3(0, 0, 0)), to = m4_point(&p->world[c->source], v3(0, 0, 0));
            vec3 from = q_rot(q_mul(pr, rest), c->axis);
            want = q_mul(q_conj(pr), q_mul(q_from_to(from, v3_sub(to, at)), q_mul(pr, rest)));
        } else {
            quat d = q_mul(q_conj(src->r), p->r[c->source]); // what the source did since rest, in its own frame
            if (c->type == AV_CONSTRAINT_ROLL) { // only the part around the axis
                quat in_parent = q_mul(src->r, q_mul(d, q_conj(src->r))), in_dst = q_mul(q_conj(rest), q_mul(in_parent, rest));
                vec3 turned = q_rot(in_dst, c->axis);
                d = q_mul(q_conj(q_from_to(c->axis, turned)), in_dst);
            }
            want = q_mul(rest, d);
        }
        p->r[c->node] = q_slerp(rest, want, c->weight);
        pose_update_subtree(p, c->node);
    }
}
void pose_set_morph(Pose* p, int mesh, int morph, float w) {
    float* f = &p->morph[mesh][morph];
    if (fabsf(*f - w) < 1e-4f && !(w == 0 && *f != 0)) return;
    *f = w;
    p->morph_rev[mesh]++;
}
