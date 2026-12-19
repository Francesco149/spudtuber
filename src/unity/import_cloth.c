// import_cloth.c - jiggle settings: MagicaCloth2, VRM spring bones, DynamicBone, VRCPhysBone. Values are kept as the
// user set them; how strong a "damping of 0.1" acts is the solver's business.
#include "unity_import.h"

typedef struct Range { int first, count; } Range; // the AvColliders made from one script

void push_int(int** list, int* count, int v) {
    if (!(*count & (*count - 1))) *list = (int*)xrealloc(*list, sizeof(int) * (size_t)(*count ? *count * 2 : 1));
    (*list)[(*count)++] = v;
}

// ---- curves -----------------------------------------------------------------------------------------
static float bezier(float a, float b, float c, float d, float s) {
    float r = 1 - s;
    return r * r * r * a + 3 * r * r * s * b + 3 * r * s * s * c + s * s * s * d;
}
static float curve_at(const UVal* keys, float x) {
    int n = u_len(keys, NULL);
    if (!n) return 1;
    UVal a = u_at(keys, 0), b = a;
    float ta = (float)u_float(&a, "time", 0), tb = ta;
    if (x <= ta) return (float)u_float(&a, "value", 1);
    for (int i = 1; i < n; i++, a = b, ta = tb) {
        b = u_at(keys, i);
        tb = (float)u_float(&b, "time", 0);
        if (x > tb) continue;
        float dt = tb - ta, va = (float)u_float(&a, "value", 1), vb = (float)u_float(&b, "value", 1);
        // a slope that is not a number means a step
        float ma = (float)u_float(&a, "outSlope", 1e9), mb = (float)u_float(&b, "inSlope", 1e9);
        if (dt <= 0) return vb;
        if (fabsf(ma) > 1e8f || fabsf(mb) > 1e8f) return va;
        float wa = u_int(&a, "weightedMode", 0) & 2 ? (float)u_float(&a, "outWeight", 1.0 / 3) : 1.0f / 3;
        float wb = u_int(&b, "weightedMode", 0) & 1 ? (float)u_float(&b, "inWeight", 1.0 / 3) : 1.0f / 3;
        float t = (x - ta) / dt, lo = 0, hi = 1;
        if (wa != 1.0f / 3 || wb != 1.0f / 3) {
            for (int k = 0; k < 24; k++) { float s = (lo + hi) * 0.5f; if (bezier(0, wa, 1 - wb, 1, s) < t) lo = s; else hi = s; }
            t = (lo + hi) * 0.5f;
        }
        return bezier(va, va + ma * wa * dt, vb - mb * wb * dt, vb, t);
    }
    return (float)u_float(&b, "value", 1);
}
static AvCurve baked(float value, const UVal* curve, bool use) {
    AvCurve c = av_curve_const(value);
    UVal keys;
    if (!use || !u_get(curve, "m_Curve", &keys) || !u_len(&keys, NULL)) return c;
    for (int i = 0; i < AV_CURVE_N; i++) c.v[i] = value * curve_at(&keys, (float)i / (AV_CURVE_N - 1));
    return c;
}
static AvCurve setting(const UVal* v, const char* path, float missing) { // MagicaCloth2: { value, useCurve, curve }
    UVal s, c;
    if (!u_get(v, path, &s)) return av_curve_const(missing);
    u_get(&s, "curve", &c);
    return baked((float)u_float(&s, "value", missing), &c, u_int(&s, "useCurve", 0));
}
static AvCurve beside(const UVal* v, const char* value, const char* curve, float missing) { // others: two fields
    UVal c;
    u_get(v, curve, &c);
    return baked((float)u_float(v, value, missing), &c, true);
}
static float limit(const UVal* v, const char* path) { // { value, use }
    UVal s;
    return u_get(v, path, &s) && u_int(&s, "use", 0) ? (float)u_float(&s, "value", -1) : -1;
}

// ---- colliders --------------------------------------------------------------------------------------
static void add_collider(Import* im, Range* r, int node, AvColliderShape shape, vec3 a, vec3 b, float ra, float rb, bool inside) {
    Avatar* v = im->a;
    if (!(v->collider_count & (v->collider_count - 1)))
        v->colliders = (AvCollider*)xrealloc(v->colliders, sizeof(AvCollider) * (size_t)(v->collider_count ? v->collider_count * 2 : 1));
    AvCollider* c = &v->colliders[v->collider_count];
    memset(c, 0, sizeof *c);
    str_copy(c->name, sizeof c->name, v->nodes[node].name);
    c->node = node;
    c->shape = shape;
    c->a = a;
    c->b = b;
    c->ra = maxf(ra, 0);
    c->rb = maxf(rb, 0);
    c->inside = inside;
    if (!r->count++) r->first = v->collider_count;
    v->collider_count++;
}
static vec3 axis(int i, float s) { return v3(i == 0 ? s : 0, i == 1 ? s : 0, i == 2 ? s : 0); }
static int opposite(const Avatar* a, int node) { // the same human bone on the other side
    static const int PAIR[][2] = {{HB_L_UPPER_LEG, HB_R_UPPER_LEG}, {HB_L_LOWER_LEG, HB_R_LOWER_LEG}, {HB_L_FOOT, HB_R_FOOT}, {HB_L_TOES, HB_R_TOES}, {HB_L_SHOULDER, HB_R_SHOULDER},
                                  {HB_L_UPPER_ARM, HB_R_UPPER_ARM}, {HB_L_LOWER_ARM, HB_R_LOWER_ARM}, {HB_L_HAND, HB_R_HAND}};
    for (int i = 0; i < ARRAY_LEN(PAIR); i++) for (int k = 0; k < 2; k++) if (a->human[PAIR[i][k]] == node) return a->human[PAIR[i][1 - k]];
    return node;
}
// MagicaCloth2 can mirror a collider to the other side; that becomes a second collider on the other bone.
static void mirrored(Import* im, Range* r, const Script* s, AvColliderShape shape, vec3 a, vec3 b, float ra, float rb) {
    int mode = (int)u_int(&s->val, "symmetryMode", 0), parent = im->a->nodes[s->node].parent;
    if (!mode || parent < 0) return;
    int target = import_node(im, u_ref(&s->val, "symmetryTarget"));
    if (mode == 1 || target < 0) target = mode == 1 ? opposite(im->a, parent) : parent;
    const mat4 *self = &im->rest[s->node], to_parent = m4_inv_affine(im->rest[parent]);
    vec3 p[2] = {a, shape == AV_COL_PLANE ? v3_add(a, b) : b};
    if (mode >= 100) { // given axes of the parent
        for (int i = 0; i < 2; i++) {
            vec3 q = m4_point(&to_parent, m4_point(self, p[i]));
            p[i] = v3(mode == 100 || mode == 200 ? -q.x : q.x, mode == 101 || mode == 200 ? -q.y : q.y, mode == 102 || mode == 200 ? -q.z : q.z);
        }
    } else { // automatic: left and right of the character
        mat4 root = im->rest[im->root], to_root = m4_inv_affine(root), to_target = m4_inv_affine(im->rest[target]);
        for (int i = 0; i < 2; i++) {
            vec3 q = m4_point(&to_root, m4_point(self, p[i]));
            q.x = -q.x;
            p[i] = m4_point(&to_target, m4_point(&root, q));
        }
    }
    if (shape == AV_COL_PLANE) p[1] = v3_norm(v3_sub(p[1], p[0]));
    add_collider(im, r, target, shape, p[0], p[1], ra, rb, false);
}
static void read_collider(Import* im, const Script* s, Range* r) {
    const UVal* v = &s->val;
    if (starts_with(s->cls, "Magica")) {
        vec3 c = u_vec3(v, "center", v3(0, 0, 0)), size = u_vec3(v, "size", v3(0, 0, 0));
        AvColliderShape shape = AV_COL_SPHERE;
        vec3 a = c, b = c;
        float ra = maxf(size.x, 0.001f), rb = ra;
        if (!strcmp(s->cls, "MagicaPlaneCollider")) { shape = AV_COL_PLANE; b = v3(0, 1, 0); ra = rb = 0; }
        else if (!strcmp(s->cls, "MagicaCapsuleCollider")) {
            shape = AV_COL_CAPSULE;
            if (u_int(v, "radiusSeparation", 0)) rb = maxf(size.y, 0.001f);
            float len = size.z, flip = u_int(v, "reverseDirection", 0) ? -1.0f : 1.0f;
            bool centred = u_int(v, "alignedOnCenter", 1);
            // the length is measured over the round ends
            float up = centred ? maxf(len * 0.5f - ra, 0) : 0, down = maxf(centred ? len * 0.5f - rb : len - ra - rb, 0);
            int d = (int)u_int(v, "direction", 0);
            a = v3_add(c, axis(d, up * flip));
            b = v3_sub(c, axis(d, down * flip));
        }
        add_collider(im, r, s->node, shape, a, b, ra, rb, false);
        mirrored(im, r, s, shape, a, b, ra, rb);
    } else if (!strcmp(s->cls, "VRMSpringBoneColliderGroup")) {
        UVal list;
        u_get(v, "Colliders", &list);
        for (int i = 0; i < u_len(&list, NULL); i++) {
            UVal e = u_at(&list, i);
            vec3 p = u_vec3(&e, "Offset", v3(0, 0, 0));
            float rad = (float)u_float(&e, "Radius", 0);
            add_collider(im, r, s->node, AV_COL_SPHERE, p, p, rad, rad, false);
        }
    } else if (!strcmp(s->cls, "DynamicBoneCollider")) {
        vec3 c = u_vec3(v, "m_Center", v3(0, 0, 0));
        float rad = (float)u_float(v, "m_Radius", 0.5), half = maxf((float)u_float(v, "m_Height", 0) * 0.5f - rad, 0);
        vec3 d = axis((int)u_int(v, "m_Direction", 1), half);
        add_collider(im, r, s->node, half > 0 ? AV_COL_CAPSULE : AV_COL_SPHERE, v3_add(c, d), v3_sub(c, d), rad, rad, u_int(v, "m_Bound", 0) == 1);
    } else if (!strcmp(s->cls, "VRCPhysBoneCollider")) {
        int node = import_node(im, u_ref(v, "rootTransform")), shape = (int)u_int(v, "shapeType", 0);
        vec3 c = u_vec3(v, "position", v3(0, 0, 0));
        quat q = u_quat(v, "rotation");
        float rad = (float)u_float(v, "radius", 0), half = maxf((float)u_float(v, "height", 0) * 0.5f - rad, 0);
        if (node < 0) node = s->node;
        if (shape == 2) add_collider(im, r, node, AV_COL_PLANE, c, q_rot(q, v3(0, 1, 0)), 0, 0, false);
        else {
            vec3 d = q_rot(q, v3(0, shape == 1 ? half : 0, 0));
            add_collider(im, r, node, shape == 1 && half > 0 ? AV_COL_CAPSULE : AV_COL_SPHERE, v3_add(c, d), v3_sub(c, d), rad, rad, u_int(v, "insideBounds", 0));
        }
    }
}

// ---- cloth ------------------------------------------------------------------------------------------
static AvCloth* add_cloth(Import* im, const Script* s, AvClothType type) {
    Avatar* a = im->a;
    if (!(a->cloth_count & (a->cloth_count - 1))) a->cloths = (AvCloth*)xrealloc(a->cloths, sizeof(AvCloth) * (size_t)(a->cloth_count ? a->cloth_count * 2 : 1));
    AvCloth* c = &a->cloths[a->cloth_count++];
    memset(c, 0, sizeof *c);
    str_copy(c->name, sizeof c->name, a->nodes[s->node].name);
    c->enabled = s->enabled && im->active[s->node];
    c->type = type;
    // a calm default for the kinds that know fewer settings
    c->blend = c->world_inertia = c->local_inertia = c->motion_stiffness = c->angle_limit_stiffness = c->wind_influence = 1;
    c->gravity_dir = v3(0, -1, 0);
    c->move_speed_limit = 5;
    c->rot_speed_limit = 720;
    c->local_move_limit = c->local_rot_limit = -1;
    c->particle_speed_limit = 4;
    c->distance_stiffness = av_curve_const(1);
    c->tether_compression = 0.4f;
    c->rotational_interpolation = c->root_rotation = 0.5f;
    c->collision_mode = 1;
    c->friction = 0.05f;
    c->normal_axis = 1;
    c->node = -1;
    return c;
}
static void add_colliders(Import* im, AvCloth* c, const UVal* v, const char* path, const Range* ranges) {
    UVal list;
    u_get(v, path, &list);
    for (int i = 0; i < u_len(&list, NULL); i++) {
        UVal e = u_at(&list, i);
        int at = u_index(im->file, u_ref(&e, NULL)), s = at < 0 ? -1 : im->script_of[at];
        if (s < 0) continue;
        for (int k = 0; k < ranges[s].count; k++) push_int(&c->colliders, &c->collider_count, ranges[s].first + k);
    }
}
static void add_root(AvCloth* c, int node) {
    for (int i = 0; i < c->root_count; i++) if (c->roots[i] == node) return;
    if (node >= 0) push_int(&c->roots, &c->root_count, node);
}
static void add_roots(Import* im, AvCloth* c, const UVal* v, const char* path) {
    UVal list;
    u_get(v, path, &list);
    int n = u_len(&list, NULL);
    for (int i = 0; i < n && i < 10000; i++) { UVal e = u_at(&list, i); add_root(c, import_node(im, u_ref(&e, NULL))); }
}

static void add_skips(Import* im, AvCloth* c, const UVal* v, const char* path) {
    UVal list;
    u_get(v, path, &list);
    int n = u_len(&list, NULL);
    for (int i = 0; i < n && i < 10000; i++) {
        UVal e = u_at(&list, i);
        int node = import_node(im, u_ref(&e, NULL));
        if (node >= 0) push_int(&c->skip, &c->skip_count, node);
    }
}

static void magica2(Import* im, const Script* s, const Range* ranges) {
    UVal d, v;
    if (!u_get(&s->val, "serializeData", &d)) { log_line("cloth %s: its settings cannot be read", im->a->nodes[s->node].name); return; }
    int type = (int)u_int(&d, "clothType", 0);
    AvCloth* c = add_cloth(im, s, type == 0 ? AV_CLOTH_MESH : type == 10 ? AV_CLOTH_BONE_SPRING : AV_CLOTH_BONE);
#define F(path, missing) ((float)u_float(&d, path, missing))
    c->connection = (int)u_int(&d, "connectionMode", 0);
    c->common_depth = true;
    c->node = s->node;
    if (type) add_roots(im, c, &d, "rootBones");
    else {
        u_get(&d, "sourceRenderers", &v);
        for (int i = 0; i < u_len(&v, NULL); i++) {
            UVal e = u_at(&v, i);
            int at = u_index(im->file, u_ref(&e, NULL));
            if (at >= 0 && im->mesh_of[at] >= 0) push_int(&c->meshes, &c->mesh_count, im->mesh_of[at]);
        }
        c->reduce_simple = F("reductionSetting.simpleDistance", 0);
        c->reduce_shape = F("reductionSetting.shapeDistance", 0);
        if (u_int(&d, "paintMode", 0)) log_line("cloth %s: painted with a picture, which is not supported; the points saved beside it are used", c->name);
    }
    add_colliders(im, c, &d, "colliderCollisionConstraint.colliderList", ranges);
    c->collision_mode = (int)u_int(&d, "colliderCollisionConstraint.mode", 1);
    c->friction = F("colliderCollisionConstraint.friction", 0.05);

    // painted points are saved in the space of the component's own node
    UVal pos, at;
    u_get(&s->val, "serializeData2.selectionData.positions", &pos);
    u_get(&s->val, "serializeData2.selectionData.attributes", &at);
    int n = mini(u_len(&pos, NULL), u_len(&at, NULL));
    c->paint_pos = XNEW_N(vec3, n);
    c->paint_attr = XNEW_N(uint8_t, n);
    c->paint_count = n;
    for (int i = 0; i < n; i++) {
        UVal p = u_at(&pos, i), q = u_at(&at, i);
        int64_t bits = u_int(&q, "Value", 0);
        c->paint_pos[i] = m4_point(&im->rest[s->node], u_vec3(&p, NULL, v3(0, 0, 0)));
        c->paint_attr[i] = (uint8_t)((bits & 1 ? AV_PAINT_FIXED : bits & 2 ? AV_PAINT_MOVE : AV_PAINT_NONE) | (bits & (AV_PAINT_NO_LIMITS | AV_PAINT_NO_COLLISION)));
    }

    c->blend = F("blendWeight", 1);
    c->gravity = type == 10 ? 0 : F("gravity", 5); // springs know no gravity, the saved number is a leftover
    c->gravity_dir = u_vec3(&d, "gravityDirection", v3(0, -1, 0));
    c->gravity_falloff = F("gravityFalloff", 0);
    c->damping = setting(&d, "damping", 0.05f);
    c->radius = setting(&d, "radius", 0.02f);
    c->world_inertia = F("inertiaConstraint.worldInertia", 1);
    c->move_smoothing = F("inertiaConstraint.movementInertiaSmoothing", 0.4);
    c->move_speed_limit = limit(&d, "inertiaConstraint.movementSpeedLimit");
    c->rot_speed_limit = limit(&d, "inertiaConstraint.rotationSpeedLimit");
    c->local_inertia = F("inertiaConstraint.localInertia", 1);
    c->local_move_limit = limit(&d, "inertiaConstraint.localMovementSpeedLimit");
    c->local_rot_limit = limit(&d, "inertiaConstraint.localRotationSpeedLimit");
    c->depth_inertia = F("inertiaConstraint.depthInertia", 0);
    c->centrifugal = F("inertiaConstraint.centrifualAcceleration", 0); // spelled like this in the data
    c->particle_speed_limit = limit(&d, "inertiaConstraint.particleSpeedLimit");
    c->distance_stiffness = setting(&d, "distanceConstraint.stiffness", 1);
    c->tether_compression = F("tetherConstraint.distanceCompression", 0.4);
    c->bend_stiffness = F("triangleBendingConstraint.stiffness", 1);
    c->use_angle_restore = u_int(&d, "angleRestorationConstraint.useAngleRestoration", 0);
    c->angle_restore = setting(&d, "angleRestorationConstraint.stiffness", 0.2f);
    c->angle_velocity_attenuation = F("angleRestorationConstraint.velocityAttenuation", 0.8);
    c->angle_gravity_falloff = F("angleRestorationConstraint.gravityFalloff", 0);
    c->use_angle_limit = u_int(&d, "angleLimitConstraint.useAngleLimit", 0);
    c->angle_limit = setting(&d, "angleLimitConstraint.limitAngle", 60);
    c->angle_limit_stiffness = F("angleLimitConstraint.stiffness", 1);
    c->use_max_distance = u_int(&d, "motionConstraint.useMaxDistance", 0);
    c->max_distance = setting(&d, "motionConstraint.maxDistance", 0.3f);
    c->use_backstop = u_int(&d, "motionConstraint.useBackstop", 0);
    c->backstop_radius = F("motionConstraint.backstopRadius", 10);
    c->backstop_distance = setting(&d, "motionConstraint.backstopDistance", 0);
    c->motion_stiffness = F("motionConstraint.stiffness", 1);
    c->spring_power = F("springConstraint.springPower", 0.01);
    c->spring_limit = F("springConstraint.limitDistance", 0.1);
    c->spring_normal_ratio = F("springConstraint.normalLimitRatio", 1);
    c->spring_noise = F("springConstraint.springNoise", 0);
    c->wind_influence = F("wind.influence", 1);
    c->rotational_interpolation = F("rotationalInterpolation", 0.5);
    c->root_rotation = F("rootRotation", 0.5);
    c->anim_pose_ratio = F("animationPoseRatio", 0);
    c->normal_axis = (int)u_int(&d, "normalAxis", 1);
    c->radial_normals = u_int(&d, "normalAlignmentSetting.alignmentMode", 0) != 0;
#undef F
}
static void vrm_spring(Import* im, const Script* s, const Range* ranges) {
    const UVal* v = &s->val;
    AvCloth* c = add_cloth(im, s, AV_CLOTH_VRM_SPRING);
    const char* comment = u_str(v, "m_comment");
    if (*comment) str_copy(c->name, sizeof c->name, comment);
    add_roots(im, c, v, "RootBones");
    add_colliders(im, c, v, "ColliderGroups", ranges);
    c->use_angle_restore = true;
    c->angle_restore = av_curve_const((float)u_float(v, "m_stiffnessForce", 1));
    c->gravity = (float)u_float(v, "m_gravityPower", 0);
    c->gravity_dir = u_vec3(v, "m_gravityDir", v3(0, -1, 0));
    c->damping = av_curve_const((float)u_float(v, "m_dragForce", 0.4));
    c->radius = av_curve_const((float)u_float(v, "m_hitRadius", 0.02));
}
static void drop_claimed(AvCloth* c, const bool* claimed) { // a bone already swings with a better setup
    int n = 0;
    for (int i = 0; i < c->root_count; i++) if (!claimed[c->roots[i]]) c->roots[n++] = c->roots[i];
    c->root_count = n;
}
static float node_scale(const Import* im, int node) { return v3_len(m4_dir(&im->rest[node], v3(1, 0, 0))); }
static void phys_bone(Import* im, const Script* s, const Range* ranges, const bool* claimed) {
    const UVal* v = &s->val;
    int root = import_node(im, u_ref(v, "rootTransform"));
    if (root < 0) root = s->node;
    AvCloth* c = add_cloth(im, s, AV_CLOTH_BONE);
    str_copy(c->name, sizeof c->name, im->a->nodes[root].name);
    add_root(c, root);
    drop_claimed(c, claimed);
    add_colliders(im, c, v, "colliders", ranges);
    // "pull" brings a bone back to its rest direction, "spring" is how much it overshoots, "immobile" how little it
    // follows movement: the closest settings of the cloth solver
    float spring = clamp01((float)u_float(v, "spring", 0.2)), still = clamp01((float)u_float(v, "immobile", 0));
    AvCurve pull = beside(v, "pull", "pullCurve", 0.2f), stiff = beside(v, "stiffness", "stiffnessCurve", 0);
    for (int i = 0; i < AV_CURVE_N; i++) pull.v[i] = clamp01(pull.v[i] + 0.5f * stiff.v[i]);
    c->use_angle_restore = true;
    c->angle_restore = pull;
    c->angle_velocity_attenuation = 0.8f * (1 - spring);
    c->damping = av_curve_const(lerpf(0.3f, 0.03f, spring));
    float g = (float)u_float(v, "gravity", 0);
    c->gravity = minf(fabsf(g) * 9.8f, 10);
    c->gravity_dir = v3(0, g < 0 ? 1.0f : -1.0f, 0);
    c->gravity_falloff = clamp01((float)u_float(v, "gravityFalloff", 0));
    if (u_int(v, "immobileType", 0)) c->world_inertia = 1 - still; // only for walking through the world
    else c->world_inertia = c->local_inertia = 1 - still;
    c->radius = beside(v, "radius", "radiusCurve", 0);
    for (int i = 0; i < AV_CURVE_N; i++) c->radius.v[i] *= node_scale(im, root);
    int lim = (int)u_int(v, "limitType", 0);
    c->use_angle_limit = lim != 0;
    c->angle_limit = beside(v, "maxAngleX", "maxAngleXCurve", 45);
    add_skips(im, c, v, "ignoreTransforms");
}
static void dynamic_bone(Import* im, const Script* s, const Range* ranges, const bool* claimed) {
    const UVal* v = &s->val;
    AvCloth* c = add_cloth(im, s, AV_CLOTH_BONE);
    add_root(c, import_node(im, u_ref(v, "m_Root")));
    add_roots(im, c, v, "m_Roots");
    add_skips(im, c, v, "m_Exclusions");
    drop_claimed(c, claimed);
    if (c->root_count) str_copy(c->name, sizeof c->name, im->a->nodes[c->roots[0]].name);
    add_colliders(im, c, v, "m_Colliders", ranges);
    c->damping = beside(v, "m_Damping", "m_DampingDistrib", 0.1f);
    c->use_angle_restore = true;
    c->angle_restore = beside(v, "m_Elasticity", "m_ElasticityDistrib", 0.1f);
    float stiff = clamp01((float)u_float(v, "m_Stiffness", 0.1));
    c->use_angle_limit = stiff > 0.01f;
    c->angle_limit = av_curve_const(lerpf(120, 0, stiff)); // stiffness there caps how far a bone may leave its rest pose
    c->world_inertia = c->local_inertia = 1 - clamp01((float)u_float(v, "m_Inert", 0));
    c->radius = beside(v, "m_Radius", "m_RadiusDistrib", 0);
    for (int i = 0; i < AV_CURVE_N && c->root_count; i++) c->radius.v[i] *= node_scale(im, s->node);
    vec3 g = u_vec3(v, "m_Gravity", v3(0, 0, 0));
    if (v3_len(g) > 0) { c->gravity_dir = v3_norm(g); c->gravity = minf(v3_len(g) * 3600, 10); } // metres per frame, per frame, at 60 Hz
}

void import_cloth(Import* im) {
    static const char* COLLIDERS[] = {"MagicaSphereCollider", "MagicaCapsuleCollider", "MagicaPlaneCollider", "VRMSpringBoneColliderGroup", "DynamicBoneCollider", "VRCPhysBoneCollider"};
    Range* ranges = XNEW_N(Range, im->script_count);
    bool* claimed = XNEW_N(bool, im->a->node_count);
    int old = 0;
    for (int i = 0; i < im->script_count; i++) {
        const Script* s = &im->scripts[i];
        for (int k = 0; k < ARRAY_LEN(COLLIDERS); k++) {
            if (strcmp(s->cls, COLLIDERS[k])) continue;
            bool by_object = starts_with(s->cls, "Magica") || starts_with(s->cls, "VRC"); // these also stop when their object is switched off
            if (s->enabled && (im->active[s->node] || !by_object)) read_collider(im, s, &ranges[i]);
            break;
        }
    }
    for (int pass = 0; pass < 2; pass++) for (int i = 0; i < im->script_count; i++) {
        const Script* s = &im->scripts[i];
        if (pass == 0) {
            if (!strcmp(s->cls, "MagicaCloth")) magica2(im, s, ranges);
            else if (!strcmp(s->cls, "VRMSpringBone")) vrm_spring(im, s, ranges);
            else if (!strcmp(s->cls, "MagicaBoneCloth") || !strcmp(s->cls, "MagicaBoneSpring") || !strcmp(s->cls, "MagicaMeshCloth") || !strcmp(s->cls, "VRM10SpringBoneJoint")) old++;
            for (int c = 0; c < im->a->cloth_count; c++) for (int r = 0; r < im->a->cloths[c].root_count; r++) claimed[im->a->cloths[c].roots[r]] = true;
        } else if (!strcmp(s->cls, "VRCPhysBone")) phys_bone(im, s, ranges, claimed);
        else if (!strcmp(s->cls, "DynamicBone")) dynamic_bone(im, s, ranges, claimed);
    }
    if (old) log_line("%d jiggle components are of a kind this app cannot read yet (MagicaCloth 1 or VRM 1.0 springs)", old);
    free(ranges);
    free(claimed);
}
