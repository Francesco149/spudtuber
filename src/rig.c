// rig.c - see rig.h.
// Rotations are worked out on a "normalised" skeleton whose bones all have the model's own axes in the T-pose, then
// carried over to the avatar's real bones, so any bone orientation works and degrees mean the same on every avatar.
#include "rig.h"

const char* const face_shape_names[FS_COUNT] = {
    "_neutral", "browDownLeft", "browDownRight", "browInnerUp", "browOuterUpLeft", "browOuterUpRight", "cheekPuff",
    "cheekSquintLeft", "cheekSquintRight", "eyeBlinkLeft", "eyeBlinkRight", "eyeLookDownLeft", "eyeLookDownRight", "eyeLookInLeft",
    "eyeLookInRight", "eyeLookOutLeft", "eyeLookOutRight", "eyeLookUpLeft", "eyeLookUpRight", "eyeSquintLeft", "eyeSquintRight",
    "eyeWideLeft", "eyeWideRight", "jawForward", "jawLeft", "jawOpen", "jawRight", "mouthClose", "mouthDimpleLeft",
    "mouthDimpleRight", "mouthFrownLeft", "mouthFrownRight", "mouthFunnel", "mouthLeft", "mouthLowerDownLeft", "mouthLowerDownRight",
    "mouthPressLeft", "mouthPressRight", "mouthPucker", "mouthRight", "mouthRollLower", "mouthRollUpper", "mouthShrugLower",
    "mouthShrugUpper", "mouthSmileLeft", "mouthSmileRight", "mouthStretchLeft", "mouthStretchRight", "mouthUpperUpLeft",
    "mouthUpperUpRight", "noseSneerLeft", "noseSneerRight"};
const char* const human_bone_names[HB_COUNT] = {
    "Hips", "Left Upper Leg", "Right Upper Leg", "Left Lower Leg", "Right Lower Leg", "Left Foot", "Right Foot", "Spine", "Chest",
    "Neck", "Head", "Left Shoulder", "Right Shoulder", "Left Upper Arm", "Right Upper Arm", "Left Lower Arm", "Right Lower Arm",
    "Left Hand", "Right Hand", "Left Toes", "Right Toes", "Left Eye", "Right Eye", "Jaw",
    "Left Thumb Proximal", "Left Thumb Intermediate", "Left Thumb Distal", "Left Index Proximal", "Left Index Intermediate", "Left Index Distal",
    "Left Middle Proximal", "Left Middle Intermediate", "Left Middle Distal", "Left Ring Proximal", "Left Ring Intermediate", "Left Ring Distal",
    "Left Little Proximal", "Left Little Intermediate", "Left Little Distal",
    "Right Thumb Proximal", "Right Thumb Intermediate", "Right Thumb Distal", "Right Index Proximal", "Right Index Intermediate", "Right Index Distal",
    "Right Middle Proximal", "Right Middle Intermediate", "Right Middle Distal", "Right Ring Proximal", "Right Ring Intermediate", "Right Ring Distal",
    "Right Little Proximal", "Right Little Intermediate", "Right Little Distal", "Upper Chest"};
int human_bone_find(const char* name) {
    for (int i = 0; i < HB_COUNT; i++) if (str_ieq(name, human_bone_names[i])) return i;
    return -1;
}

static void squash(char* out, size_t cap, const char* name) { // "blendShape1.eyeBlink_L" -> "eyeblinkleft"
    const char* dot = strrchr(name, '.');
    if (dot && dot[1] && dot[2]) name = dot + 1;
    size_t n = 0, len = strlen(name);
    char side = len > 2 && strchr("_. -", name[len - 2]) ? name[len - 1] : 0;
    if (side == 'L' || side == 'l' || side == 'R' || side == 'r') len -= 2; else side = 0;
    for (size_t i = 0; i < len && n + 8 < cap; i++) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (uint8_t)c >= 128) out[n++] = c;
    }
    const char* s = side == 'L' || side == 'l' ? "left" : side ? "right" : "";
    while (*s) out[n++] = *s++;
    out[n] = 0;
}
int face_shape_find(const char* name) {
    char a[128], b[128];
    squash(a, sizeof a, name);
    for (int i = 1; i < FS_COUNT; i++) {
        squash(b, sizeof b, face_shape_names[i]);
        if (!strcmp(a, b)) return i;
    }
    return -1;
}

// ---- settings ---------------------------------------------------------------------------------------
void rig_settings_default(RigSettings* s) {
    memset(s, 0, sizeof *s);
    s->mirror = true;
    s->head_turn = s->body_turn_axes = v3(1, 1, 1);
    s->body_turn_axes = v3(0.5f, 1, 0.5f);
    s->head_move = v3(1.5f, 1.5f, 1.5f);
    s->head_move_limit = 0.5f;
    s->body_move = 0.5f;
    s->slide = 0.25f;
    s->body_turn = 0.5f;
    s->neck_comp = 0.5f; s->chest_turn = 0.25f; s->spine_turn = 0.4f;
    s->eye_move = (vec2){1, 1};
    s->eyes_together = s->limit_squint = s->clamp_shapes = s->auto_blink = true;
    s->blink_gain = 1.2f;
    s->shape_gain = 1.2f;
    for (int i = 0; i < FS_COUNT; i++) s->curve[i] = (ShapeCurve){0, 1, 0, 1};
    s->curve[FS_BLINK_L] = s->curve[FS_BLINK_R] = (ShapeCurve){0.2f, 0.65f, 0, 1}; // half-open eyes rest at 0.1 to 0.2
    s->look_head = 0.5f;
    s->look_eyes = 0.3f;
    s->smooth_turn = 0.06f; s->smooth_move = 0.07f; s->smooth_shape = 0.02f;
    s->arm_angle = 72; s->arm_forward = 4; s->elbow_bend = 12;
    s->idle = 0.6f;
    s->pendulum_amount = 0.5f;
    s->mouth_source = MOUTH_BOTH;
    s->mic_gain = 1;
    s->scale = 1;
    rig_default_pendulums(s);
}
static PendDef* new_pend(RigSettings* s, const char* name, int arms, float smoothing) {
    PendDef* d = &s->pendulums[s->pendulum_count++];
    memset(d, 0, sizeof *d);
    str_copy(d->name, sizeof d->name, name);
    d->enabled = true;
    d->weight = 1;
    d->smoothing = smoothing;
    d->arm_count = arms;
    for (int i = 0; i < arms; i++) d->arms[i] = (PendArm){10, 0.25f, 0.25f, 0.5f, 0.5f, 1};
    return d;
}
static void head_inputs(PendDef* d) { // nodding, turning either way and coming closer all shake the arms
    d->inputs[0] = (PendInput){PI_HEAD_ROT_X, 0, 0.33f, 20, 0, false, false, -1, 1};
    d->inputs[1] = (PendInput){PI_HEAD_ROT_Y, 0, 0.33f, 20, 0, true, false, -1, 1};
    d->inputs[2] = (PendInput){PI_HEAD_POS_Z, 0, 0.5f, 20, 0, false, false, -1, 1};
    d->input_count = 3;
}
static void out_bones(PendDef* d, vec3 gain, vec3 offset, int first, int count) {
    PendOutput* o = &d->outputs[d->output_count++];
    memset(o, 0, sizeof *o);
    o->gain = gain;
    o->offset = offset;
    for (int i = 0; i < count; i++) o->bones[o->bone_count++] = first + i;
}
void rig_default_pendulums(RigSettings* s) {
    s->pendulum_count = 0;
    PendDef* d = new_pend(s, "Loose arms", 4, 0.01f);
    head_inputs(d);
    out_bones(d, v3(0, 0, 2), v3(0, 0, 3), HB_R_SHOULDER, 1);
    out_bones(d, v3(0, 0, -2), v3(0, 0, -3), HB_L_SHOULDER, 1);
    out_bones(d, v3(0, 0, 2), v3(0, 0, 0), HB_R_UPPER_ARM, 1);
    out_bones(d, v3(0, 0, -2), v3(0, 0, 0), HB_L_UPPER_ARM, 1);
    out_bones(d, v3(0, 0, 2), v3(0, 0, 0), HB_R_LOWER_ARM, 1);
    out_bones(d, v3(0, 0, -2), v3(0, 0, 0), HB_L_LOWER_ARM, 1);
    out_bones(d, v3(0, 0, 8), v3(0, 0, 0), HB_R_HAND, 1);
    out_bones(d, v3(0, 0, -8), v3(0, 0, 0), HB_L_HAND, 1);
    d = new_pend(s, "Loose fingers", 4, 0.01f);
    head_inputs(d);
    out_bones(d, v3(0, 0, 8), v3(0, 0, 0), HB_R_INDEX1, 12);
    out_bones(d, v3(0, 0, -8), v3(0, 0, 0), HB_L_INDEX1, 12);
    d = new_pend(s, "Lean in", 0, 0.04f);
    d->inputs[0] = (PendInput){PI_HEAD_POS_Z, 0, 1, 4, 0, false, true, 0, 1.2f};
    d->input_count = 1;
    out_bones(d, v3(30, 0, 0), v3(0, 0, 0), HB_SPINE, 1);
    out_bones(d, v3(-10, 0, 0), v3(0, 0, 0), HB_NECK, 1);
    out_bones(d, v3(-24, 0, 0), v3(0, 0, 0), HB_HEAD, 1);
    d = new_pend(s, "Bouncy eyes", 3, 0.04f); // only does something on avatars that have these shapes
    d->inputs[0] = (PendInput){PI_SHAPE, FS_BLINK_L, 1, 1, 0, false, false, -1, 1};
    d->inputs[1] = (PendInput){PI_SHAPE, FS_BLINK_R, 1, 1, 0, false, false, -1, 1};
    d->input_count = 2;
    static const char* const shapes[] = {"eye_location_l", "eye_location_r", "eye_rotation_l", "eye_rotation_r", "eye_scale_l", "eye_scale_r"};
    for (int i = 0; i < ARRAY_LEN(shapes); i++) { str_copy(d->shapes[i].name, sizeof d->shapes[i].name, shapes[i]); d->shapes[i].gain = 0.2f; }
    d->shape_count = ARRAY_LEN(shapes);
}

// ---- the rig ----------------------------------------------------------------------------------------
typedef struct Target { int mesh, morph; float weight; } Target;
typedef struct TargetList { Target* t; int n; } TargetList;
typedef enum Simple { SX_A, SX_I, SX_U, SX_E, SX_O, SX_BLINK, SX_BLINK_L, SX_BLINK_R, SX_UP, SX_DOWN, SX_LEFT, SX_RIGHT, SX_SMILE, SX_COUNT } Simple;

struct Rig {
    const Avatar* a;
    mat4* rest; quat* rest_r;           // model space
    quat parent_r[HB_COUNT];            // rest rotation of each human bone's parent
    quat arm_base[HB_COUNT];
    float arm_key[3];
    TargetList shape[FS_COUNT], simple[SX_COUNT], pend_shape[MAX_PENDULUMS][PD_SHAPES];
    char pend_name[MAX_PENDULUMS][PD_SHAPES][64];
    int matched;
    float** mix;                        // weights being gathered this frame
    float* expr; float* expr_target;
    // tracking state
    bool calibrated, want_calibrate;
    int cal_frames; float cal_time; vec3 cal_pos, sum_pos; quat cal_rot, sum_rot;
    float presence, presence_vel;
    vec3 pos, pos_vel; quat rot; float cur[FS_COUNT], cur_vel[FS_COUNT];
    vec2 look_h, look_h_vel, look_e, look_e_vel;
    Pendulum pend[MAX_PENDULUMS];
    vec3 head_euler;
    double clock; float blink_at, blink_t; uint32_t rnd; vec2 gaze, gaze_to; float gaze_at;
    float vowel[5];
    float head_h, size;
    vec3 foot[2];
};

static float rnd01(Rig* r) { r->rnd = r->rnd * 1664525u + 1013904223u; return (float)(r->rnd >> 8) / 16777216.0f; }
static void add_target(TargetList* l, int mesh, int morph, float w) {
    for (int i = 0; i < l->n; i++) if (l->t[i].mesh == mesh && l->t[i].morph == morph) return;
    l->t = (Target*)xrealloc(l->t, sizeof(Target) * (size_t)(l->n + 1));
    l->t[l->n++] = (Target){mesh, morph, w};
}
static void add_by_name(Rig* r, TargetList* l, const char* const* names) { // the first name that exists wins
    for (; *names; names++) {
        char want[128], have[128];
        squash(want, sizeof want, *names);
        for (int m = 0; m < r->a->mesh_count; m++)
            for (int k = 0; k < r->a->meshes[m].morph_count; k++) {
                squash(have, sizeof have, r->a->meshes[m].morphs[k].name);
                if (!strcmp(want, have)) add_target(l, m, k, 1);
            }
        if (l->n) return;
    }
}
static void find_targets(Rig* r) {
    const Avatar* a = r->a;
    for (int m = 0; m < a->mesh_count; m++)
        for (int k = 0; k < a->meshes[m].morph_count; k++) {
            int s = face_shape_find(a->meshes[m].morphs[k].name);
            if (s > 0) add_target(&r->shape[s], m, k, 1);
        }
    static const char* const expr[SX_COUNT][3] = {
        {"aa", "a"}, {"ih", "i"}, {"ou", "u"}, {"ee", "e"}, {"oh", "o"}, {"blink"}, {"blinkLeft", "blink_l"}, {"blinkRight", "blink_r"},
        {"lookUp"}, {"lookDown"}, {"lookLeft"}, {"lookRight"}, {"happy", "joy"}};
    static const char* const raw[SX_COUNT][7] = { // common names in VRoid, VRChat and MMD style models
        {"vrc.v_aa", "Fcl_MTH_A", "あ", "mouth_a", "v_aa", "MTH_A"}, {"vrc.v_ih", "Fcl_MTH_I", "い", "mouth_i", "v_ih", "MTH_I"},
        {"vrc.v_ou", "Fcl_MTH_U", "う", "mouth_u", "v_ou", "MTH_U"}, {"vrc.v_e", "Fcl_MTH_E", "え", "mouth_e", "v_e", "MTH_E"},
        {"vrc.v_oh", "Fcl_MTH_O", "お", "mouth_o", "v_oh", "MTH_O"}, {"Fcl_EYE_Close", "vrc.blink", "まばたき", "blink", "eye_close"},
        {"Fcl_EYE_Close_L", "ウィンク", "blink_l", "wink_l", "eye_close_l"}, {"Fcl_EYE_Close_R", "ウィンク右", "blink_r", "wink_r", "eye_close_r"},
        {"lookUp"}, {"lookDown"}, {"lookLeft"}, {"lookRight"}, {"Fcl_MTH_Joy", "smile", "にこり"}};
    for (int s = 0; s < SX_COUNT; s++) {
        for (int e = 0; e < a->expression_count && !r->simple[s].n; e++)
            for (int q = 0; q < 3 && expr[s][q]; q++)
                if (str_ieq(a->expressions[e].name, expr[s][q]))
                    for (int b = 0; b < a->expressions[e].count; b++) add_target(&r->simple[s], a->expressions[e].binds[b].mesh, a->expressions[e].binds[b].morph, a->expressions[e].binds[b].weight);
        if (!r->simple[s].n) add_by_name(r, &r->simple[s], raw[s]);
    }
    for (int s = 1; s < FS_COUNT; s++) r->matched += r->shape[s].n > 0;
}
static bool has_bone(const Rig* r, int b) { return r->a->human[b] >= 0; }
static vec3 rest_pos(const Rig* r, int b) { const float* m = r->rest[r->a->human[b]].m; return v3(m[12], m[13], m[14]); }

Rig* rig_create(const Avatar* a) {
    Rig* r = XNEW(Rig);
    r->a = a;
    Pose* p = pose_create(a);
    r->rest = XNEW_N(mat4, a->node_count);
    r->rest_r = XNEW_N(quat, a->node_count);
    memcpy(r->rest, p->world, sizeof(mat4) * (size_t)a->node_count);
    memcpy(r->rest_r, p->world_r, sizeof(quat) * (size_t)a->node_count);
    pose_free(p);
    for (int b = 0; b < HB_COUNT; b++) {
        int n = a->human[b], par = n >= 0 ? a->nodes[n].parent : -1;
        r->parent_r[b] = par >= 0 ? r->rest_r[par] : q_id();
    }
    r->mix = XNEW_N(float*, a->mesh_count);
    for (int i = 0; i < a->mesh_count; i++) r->mix[i] = XNEW_N(float, a->meshes[i].morph_count);
    r->expr = XNEW_N(float, a->expression_count);
    r->expr_target = XNEW_N(float, a->expression_count);
    r->rot = r->cal_rot = q_id();
    r->rnd = 12345;
    r->blink_at = 2;
    r->arm_key[0] = -1e9f;
    if (has_bone(r, HB_HEAD)) {
        r->head_h = rest_pos(r, HB_HEAD).y;
        for (int i = 0; i < 2; i++) if (has_bone(r, HB_L_FOOT + i)) r->foot[i] = rest_pos(r, HB_L_FOOT + i);
    } else { // not a humanoid: use the size of the mesh
        float hi = 0;
        for (int m = 0; m < a->mesh_count; m++) for (int v = 0; v < a->meshes[m].vertex_count; v++) hi = maxf(hi, a->meshes[m].vertices[v].pos.y);
        r->head_h = hi * 0.85f;
    }
    r->head_h = maxf(r->head_h, 0.05f);
    r->size = r->head_h / 1.4f; // small avatars take small steps
    find_targets(r);
    return r;
}
void rig_free(Rig* r) {
    if (!r) return;
    for (int i = 0; i < FS_COUNT; i++) free(r->shape[i].t);
    for (int i = 0; i < SX_COUNT; i++) free(r->simple[i].t);
    for (int i = 0; i < MAX_PENDULUMS; i++) for (int k = 0; k < PD_SHAPES; k++) free(r->pend_shape[i][k].t);
    for (int i = 0; i < r->a->mesh_count; i++) free(r->mix[i]);
    free(r->mix); free(r->rest); free(r->rest_r); free(r->expr); free(r->expr_target);
    free(r);
}
void rig_calibrate(Rig* r) { r->want_calibrate = true; r->cal_frames = 0; r->cal_time = 0; r->sum_pos = v3(0, 0, 0); r->sum_rot = q_make(0, 0, 0, 0); }
bool rig_is_calibrated(const Rig* r) { return r->calibrated; }
void rig_set_expression(Rig* r, int e, float target) { if (e >= 0 && e < r->a->expression_count) r->expr_target[e] = target; }
float rig_expression(const Rig* r, int e) { return e >= 0 && e < r->a->expression_count ? r->expr_target[e] : 0; }
int rig_matched_shapes(const Rig* r) { return r->matched; }
bool rig_has_vowels(const Rig* r) { return r->simple[SX_A].n > 0 || r->shape[FS_JAW_OPEN].n > 0; }
float rig_head_height(const Rig* r) { return r->head_h; }
float rig_presence(const Rig* r) { return r->presence; }
const float* rig_shapes(const Rig* r) { return r->cur; }
vec3 rig_head_euler(const Rig* r) { return r->head_euler; }
vec3 rig_focus(const Rig* r) { return has_bone(r, HB_HEAD) ? rest_pos(r, HB_HEAD) : v3(0, r->head_h, 0); }

static vec3 mirror_euler(vec3 e) { return v3(e.x, -e.y, -e.z); }
static int other_side(int s) { // the same shape on the other side of the face
    switch (s) {
    case FS_JAW_LEFT: return FS_JAW_RIGHT;
    case FS_JAW_RIGHT: return FS_JAW_LEFT;
    case FS_MOUTH_LEFT: return FS_MOUTH_RIGHT;
    case FS_MOUTH_RIGHT: return FS_MOUTH_LEFT;
    }
    size_t n = strlen(face_shape_names[s]);
    if (n > 4 && !strcmp(face_shape_names[s] + n - 4, "Left")) return s + 1;
    if (n > 5 && !strcmp(face_shape_names[s] + n - 5, "Right")) return s - 1;
    return s;
}
static void mix_list(Rig* r, const TargetList* l, float w) { for (int i = 0; i < l->n; i++) r->mix[l->t[i].mesh][l->t[i].morph] += l->t[i].weight * w; }
static void set_bone(const Rig* r, Pose* p, int b, quat norm) { // a rotation in the model's axes, onto the real bone
    int n = r->a->human[b];
    if (n < 0) return;
    quat pr = r->parent_r[b];
    p->r[n] = q_norm(q_mul(q_mul(q_conj(pr), q_mul(norm, pr)), r->a->nodes[n].r));
}
static void update_arms(Rig* r, const RigSettings* s) { // arms hanging down, worked out from the avatar's own T- or A-pose
    float key[3] = {s->arm_angle, s->arm_forward, s->elbow_bend};
    if (!memcmp(key, r->arm_key, sizeof key)) return;
    memcpy(r->arm_key, key, sizeof key);
    for (int b = 0; b < HB_COUNT; b++) r->arm_base[b] = q_id();
    for (int side = 0; side < 2; side++) {
        int up = HB_L_UPPER_ARM + side, lo = HB_L_LOWER_ARM + side, hand = HB_L_HAND + side;
        if (!has_bone(r, up) || !has_bone(r, lo)) continue;
        float sx = side ? 1.0f : -1.0f; // the avatar's right is +x
        vec3 d0 = v3_sub(rest_pos(r, lo), rest_pos(r, up));
        float a = s->arm_angle * DEG2RAD, f = s->arm_forward * DEG2RAD;
        vec3 want = v3(sx * cosf(a), -sinf(a) * cosf(f), sinf(a) * sinf(f));
        quat q = q_from_to(d0, want);
        r->arm_base[up] = q;
        if (has_bone(r, hand)) { // the forearm bends forward and a little inwards from wherever the upper arm now points
            vec3 d1 = v3_norm(q_rot(q, v3_sub(rest_pos(r, hand), rest_pos(r, lo))));
            float e = s->elbow_bend * DEG2RAD;
            vec3 to = v3_norm(v3_add(v3_mul(want, cosf(e)), v3_mul(v3(-sx * 0.35f, 0, 0.94f), sinf(e))));
            quat w = q_from_to(d1, to);
            r->arm_base[lo] = q_norm(q_mul(q_conj(q), q_mul(w, q)));
        }
        static const float curl[3] = {16, 22, 14};
        for (int k = 0; k < 12; k++) r->arm_base[(side ? HB_R_INDEX1 : HB_L_INDEX1) + k] = q_euler(v3(0, 0, -sx * curl[k % 3] * (0.8f + 0.13f * (float)(k / 3))));
        for (int k = 0; k < 3; k++) r->arm_base[(side ? HB_R_THUMB1 : HB_L_THUMB1) + k] = q_euler(v3(0, -sx * (k ? 8.0f : 12.0f), -sx * 4));
    }
}
static void solve_leg(const Rig* r, Pose* p, int side, vec3 target) { // two-bone reach: keeps the foot where it stood
    int up = r->a->human[HB_L_UPPER_LEG + side], lo = r->a->human[HB_L_LOWER_LEG + side], ft = r->a->human[HB_L_FOOT + side];
    if (up < 0 || lo < 0 || ft < 0) return;
    quat foot_r = p->world_r[ft];
    vec3 a = m4_point(&p->world[up], v3(0, 0, 0)), b = m4_point(&p->world[lo], v3(0, 0, 0)), c = m4_point(&p->world[ft], v3(0, 0, 0));
    float l1 = v3_len(v3_sub(b, a)), l2 = v3_len(v3_sub(c, b));
    vec3 at = v3_sub(target, a);
    float d = clampf(v3_len(at), fabsf(l1 - l2) + 1e-4f, (l1 + l2) * 0.9995f);
    if (l1 < 1e-5f || l2 < 1e-5f) return;
    vec3 dir = v3_norm(at), fwd = q_rot(p->root_r, v3(0, 0, 1)), pole = v3_sub(b, v3_lerp(a, c, 0.5f));
    pole = v3_add(v3_mul(fwd, l1 * 0.05f), pole); // knees go forward when the rest leg is straight
    pole = v3_norm(v3_sub(pole, v3_mul(dir, v3_dot(pole, dir))));
    float x = (l1 * l1 - l2 * l2 + d * d) / (2 * d), h = sqrtf(maxf(l1 * l1 - x * x, 0));
    vec3 knee = v3_add(a, v3_add(v3_mul(dir, x), v3_mul(pole, h)));
    int nodes[2] = {up, lo};
    vec3 from[2] = {v3_sub(b, a), v3(0, 0, 0)}, to[2] = {v3_sub(knee, a), v3(0, 0, 0)};
    for (int i = 0; i < 2; i++) {
        int n = nodes[i], par = r->a->nodes[n].parent;
        if (i == 1) {
            vec3 k = m4_point(&p->world[lo], v3(0, 0, 0)), f = m4_point(&p->world[ft], v3(0, 0, 0));
            from[1] = v3_sub(f, k);
            to[1] = v3_sub(v3_add(a, v3_mul(dir, d)), k);
        }
        quat w = q_mul(q_from_to(from[i], to[i]), p->world_r[n]);
        p->r[n] = q_norm(q_mul(q_conj(par >= 0 ? p->world_r[par] : p->root_r), w));
        pose_update_subtree(p, n);
    }
    p->r[ft] = q_norm(q_mul(q_conj(p->world_r[lo]), foot_r));
    pose_update_subtree(p, ft);
}

void rig_update(Rig* r, const TrackFrame* t, const RigSettings* s, vec3 camera, float dt, Pose* p) {
    const Avatar* a = r->a;
    dt = clampf(dt, 0.0005f, 0.1f);
    r->clock += dt;
    float clock = (float)fmod(r->clock, 100000.0);

    // ---- neutral position: the average of the first steady second, or on request
    if (t->tracked && (!r->calibrated || r->want_calibrate)) {
        r->cal_time += dt;
        if (r->cal_time > 0.35f) {
            quat q = t->head_rot;
            if (q_dot(q, r->sum_rot) < 0) q = q_make(-q.x, -q.y, -q.z, -q.w);
            r->sum_rot = q_make(r->sum_rot.x + q.x, r->sum_rot.y + q.y, r->sum_rot.z + q.z, r->sum_rot.w + q.w);
            r->sum_pos = v3_add(r->sum_pos, t->head_pos);
            r->cal_frames++;
        }
        if (!r->calibrated && r->cal_frames <= 1) { r->cal_pos = t->head_pos; r->cal_rot = t->head_rot; } // something sensible meanwhile
        if (r->cal_time > 1.2f && r->cal_frames > 4) {
            r->cal_pos = v3_mul(r->sum_pos, 1.0f / (float)r->cal_frames);
            r->cal_rot = q_norm(r->sum_rot);
            r->calibrated = true;
            r->want_calibrate = false;
            log_line("neutral position set");
        }
    }
    r->presence = clamp01(smooth_damp(r->presence, t->tracked ? 1.0f : 0.0f, &r->presence_vel, t->tracked ? 0.15f : 0.5f, dt));

    // ---- head
    vec3 pos = t->tracked ? v3_sub(t->head_pos, r->cal_pos) : r->pos;
    vec3 e = t->tracked ? q_to_euler(q_mul(t->head_rot, q_conj(r->cal_rot))) : v3(0, 0, 0);
    if (s->mirror) { pos.x = -pos.x; e = mirror_euler(e); }
    pos = v3_scale(pos, s->head_move);
    float lim = s->head_move_limit;
    pos = v3(clampf(pos.x, -lim, lim), clampf(pos.y, -lim, lim), clampf(pos.z, -lim, lim));
    if (!t->tracked) pos = v3(0, 0, 0);
    quat head = q_mul(q_euler(s->head_offset), q_euler(v3_scale(e, s->head_turn)));
    if (!t->tracked) head = q_id();
    float st = t->tracked ? s->smooth_turn : 0.5f, sm = t->tracked ? s->smooth_move : 0.5f;
    r->rot = q_slerp(r->rot, head, 1 - expf(-dt / maxf(st * 0.5f, 0.001f)));
    r->pos.x = smooth_damp(r->pos.x, pos.x, &r->pos_vel.x, sm, dt);
    r->pos.y = smooth_damp(r->pos.y, pos.y, &r->pos_vel.y, sm, dt);
    r->pos.z = smooth_damp(r->pos.z, pos.z, &r->pos_vel.z, sm, dt);
    vec3 he = r->head_euler = q_to_euler(r->rot);

    // ---- face shapes: curve, gains, limits
    float raw[FS_COUNT], now[FS_COUNT];
    for (int i = 0; i < FS_COUNT; i++) raw[i] = t->tracked ? t->shape[s->mirror ? other_side(i) : i] : 0;
    { // the camera often reads the two lids a little apart in one and the same blink; only a clear wink stays one-sided
        float l = raw[FS_BLINK_L], r2 = raw[FS_BLINK_R], apart = clamp01((fabsf(l - r2) - 0.25f) / 0.25f), m = (l + r2) * 0.5f;
        raw[FS_BLINK_L] = lerpf(m, l, apart);
        raw[FS_BLINK_R] = lerpf(m, r2, apart);
    }
    for (int i = 0; i < FS_COUNT; i++) {
        const ShapeCurve* c = &s->curve[i];
        float k = c->in1 - c->in0, v = fabsf(k) > 1e-5f ? clamp01((raw[i] - c->in0) / k) : raw[i] >= c->in0;
        v = lerpf(c->out0, c->out1, v);
        if (i == FS_BLINK_L || i == FS_BLINK_R) v = clamp01(v * s->blink_gain);
        else if (i < FS_LOOK_DOWN_L || i > FS_LOOK_UP_R) v *= s->shape_gain;
        now[i] = s->clamp_shapes ? clamp01(v) : v;
    }
    if (s->blink_together) now[FS_BLINK_L] = now[FS_BLINK_R] = maxf(now[FS_BLINK_L], now[FS_BLINK_R]);
    if (s->limit_squint) { // a closed eye that also squints pokes through the cheek on most models
        now[FS_SQUINT_L] = minf(now[FS_SQUINT_L], 1 - now[FS_BLINK_L]);
        now[FS_SQUINT_R] = minf(now[FS_SQUINT_R], 1 - now[FS_BLINK_R]);
        now[FS_WIDE_L] = minf(now[FS_WIDE_L], 1 - now[FS_BLINK_L]);
        now[FS_WIDE_R] = minf(now[FS_WIDE_R], 1 - now[FS_BLINK_R]);
    }
    // ---- alive while nobody is tracked: blink and look around now and then
    float away = 1 - r->presence, auto_blink = 0;
    if (s->auto_blink) {
        if (clock > r->blink_at) { r->blink_t = 0.22f; r->blink_at = clock + 1.5f + rnd01(r) * 5; if (rnd01(r) < 0.15f) r->blink_at = clock + 0.35f; }
        if (r->blink_t > 0) { r->blink_t -= dt; float x = 1 - maxf(r->blink_t, 0) / 0.22f; auto_blink = clamp01(minf(x / 0.3f, (1 - x) / 0.45f)); }
        if (clock > r->gaze_at) { r->gaze_at = clock + 1 + rnd01(r) * 4; r->gaze_to = rnd01(r) < 0.5f ? (vec2){0, 0} : (vec2){rnd01(r) * 16 - 8, rnd01(r) * 6 - 3}; }
        float k = 1 - expf(-dt * 22);
        r->gaze.x += (r->gaze_to.x - r->gaze.x) * k;
        r->gaze.y += (r->gaze_to.y - r->gaze.y) * k;
    }
    now[FS_BLINK_L] = maxf(now[FS_BLINK_L] * r->presence, auto_blink * away);
    now[FS_BLINK_R] = maxf(now[FS_BLINK_R] * r->presence, auto_blink * away);

    // ---- voice: vowels open the mouth where the camera does not see it, or instead of it
    float vol = 0;
    for (int i = 0; i < 5; i++) {
        float v = s->mouth_source == MOUTH_CAMERA ? 0 : clamp01(t->vowel[i] * s->mic_gain);
        r->vowel[i] += (v - r->vowel[i]) * (1 - expf(-dt / (v > r->vowel[i] ? 0.025f : 0.06f)));
        vol += r->vowel[i];
    }
    if (s->mouth_source == MOUTH_MIC)
        for (int i = FS_JAW_FORWARD; i <= FS_UPPER_UP_R; i++) if (i != FS_SMILE_L && i != FS_SMILE_R && i != FS_FROWN_L && i != FS_FROWN_R) now[i] = 0;
    bool own = r->shape[FS_JAW_OPEN].n > 0; // the avatar has detailed mouth shapes
    if (own && vol > 0.001f) {
        const float *v = r->vowel;
        float jaw = v[0] * 0.75f + v[1] * 0.18f + v[2] * 0.2f + v[3] * 0.42f + v[4] * 0.55f, pucker = v[2] * 0.85f + v[4] * 0.25f;
        float wide = v[1] * 0.55f + v[3] * 0.4f, low = v[0] * 0.3f + v[1] * 0.35f + v[3] * 0.4f;
        now[FS_JAW_OPEN] = maxf(now[FS_JAW_OPEN], jaw);
        now[FS_PUCKER] = maxf(now[FS_PUCKER], pucker);
        now[FS_FUNNEL] = maxf(now[FS_FUNNEL], v[4] * 0.6f);
        now[FS_STRETCH_L] = maxf(now[FS_STRETCH_L], wide);
        now[FS_STRETCH_R] = maxf(now[FS_STRETCH_R], wide);
        now[FS_LOWER_DOWN_L] = maxf(now[FS_LOWER_DOWN_L], low);
        now[FS_LOWER_DOWN_R] = maxf(now[FS_LOWER_DOWN_R], low);
    }
    for (int i = 0; i < FS_COUNT; i++) {
        float target = i == FS_BLINK_L || i == FS_BLINK_R ? now[i] : now[i] * r->presence;
        if (own && vol > 0.001f && i >= FS_JAW_FORWARD && i <= FS_UPPER_UP_R) target = maxf(target, now[i] * clamp01(vol * 3)); // the voice works without a face too
        r->cur[i] = smooth_damp(r->cur[i], target, &r->cur_vel[i], s->smooth_shape, dt);
    }

    // ---- gaze, degrees: +x down, +y towards the avatar's right (+X)
    const float *c = raw;
    vec2 gl = {(c[FS_LOOK_DOWN_L] - c[FS_LOOK_UP_L]) * 20, (c[FS_LOOK_IN_L] - c[FS_LOOK_OUT_L]) * 26};
    vec2 gr = {(c[FS_LOOK_DOWN_R] - c[FS_LOOK_UP_R]) * 20, (c[FS_LOOK_OUT_R] - c[FS_LOOK_IN_R]) * 26};
    if (s->eyes_together) { gl.x = gr.x = (gl.x + gr.x) * 0.5f; gl.y = gr.y = (gl.y + gr.y) * 0.5f; }
    vec2 ge[2] = {gl, gr};

    // ---- facing the camera, seen from where the avatar stands
    quat root_r = q_euler(v3(0, s->turn, 0));
    vec3 eye_at = v3_add(s->position, q_rot(root_r, v3_mul(rig_focus(r), s->scale)));
    vec3 to_cam = q_rot(q_conj(root_r), v3_sub(camera, eye_at));
    float yaw = atan2f(to_cam.x, to_cam.z) * RAD2DEG, pitch = -atan2f(to_cam.y, sqrtf(to_cam.x * to_cam.x + to_cam.z * to_cam.z)) * RAD2DEG;
    if (fabsf(yaw) > 120) yaw = pitch = 0; // the camera is behind
    r->look_h.x = smooth_damp(r->look_h.x, clampf(pitch * s->look_head, -30, 30), &r->look_h_vel.x, 0.35f, dt);
    r->look_h.y = smooth_damp(r->look_h.y, clampf(yaw * s->look_head, -35, 35), &r->look_h_vel.y, 0.35f, dt);
    r->look_e.x = smooth_damp(r->look_e.x, clampf(pitch * s->look_eyes, -6, 6), &r->look_e_vel.x, 0.2f, dt);
    r->look_e.y = smooth_damp(r->look_e.y, clampf(yaw * s->look_eyes, -12, 12), &r->look_e_vel.y, 0.2f, dt);

    // ---- gather bone rotations
    quat track[HB_COUNT];
    vec3 extra[HB_COUNT], hips_move = v3(0, 0, 0);
    for (int b = 0; b < HB_COUNT; b++) { track[b] = q_id(); extra[b] = s->bone_offset[b]; }
    update_arms(r, s);
    track[HB_HEAD] = q_mul(q_euler(v3(r->look_h.x * 0.7f, r->look_h.y * 0.7f, 0)), r->rot);
    quat neck_look = q_euler(v3(r->look_h.x * 0.3f, r->look_h.y * 0.3f, 0));
    float bt = s->body_turn * 2;
    vec3 ax = s->body_turn_axes;
    track[HB_NECK] = q_mul(neck_look, q_euler(v3_scale(he, v3_mul(ax, -bt * s->neck_comp))));
    bool has_chest = has_bone(r, HB_CHEST);
    track[HB_SPINE] = q_euler(v3_scale(he, v3_mul(ax, bt * (s->spine_turn + (has_chest ? 0 : s->chest_turn)))));
    if (has_chest) track[HB_CHEST] = q_euler(v3_scale(he, v3_mul(ax, bt * s->chest_turn)));

    vec3 mv = v3_mul(r->pos, r->size);
    float bm = s->body_move;
    if (bm > 0 && has_bone(r, HB_HIPS) && has_bone(r, HB_HEAD)) { // half by shifting the hips over planted feet, half by leaning
        float torso = maxf(r->head_h - rest_pos(r, HB_HIPS).y, 0.05f);
        hips_move = v3(mv.x * 0.5f * bm, clampf(mv.y * 0.6f * bm, -r->head_h * 0.15f, r->head_h * 0.012f), mv.z * 0.35f * bm);
        float side = clampf(atanf(mv.x * 0.5f * bm / torso) * RAD2DEG, -22, 22), fwd = clampf(atanf(mv.z * 0.35f * bm / torso) * RAD2DEG, -15, 22);
        fwd += clampf(-mv.y * bm / torso * 18, -4, 12); // ducking bends the back
        quat lean = q_euler(v3(fwd * 0.5f, 0, -side * 0.5f));
        track[HB_SPINE] = q_mul(lean, track[HB_SPINE]);
        if (has_chest) track[HB_CHEST] = q_mul(lean, track[HB_CHEST]);
        track[HB_NECK] = q_mul(q_euler(v3(-fwd * 0.8f, 0, side * 0.8f)), track[HB_NECK]); // the head itself stays level
    }

    // ---- pendulums
    for (int i = 0; i < s->pendulum_count; i++) {
        const PendDef* d = &s->pendulums[i];
        if (!d->enabled || s->pendulum_amount <= 0) { r->pend[i].n = -1; continue; }
        float in = 0;
        for (int k = 0; k < d->input_count; k++) {
            const PendInput* q = &d->inputs[k];
            float v = 0;
            switch (q->type) {
            case PI_HEAD_POS_X: v = r->pos.x; break;
            case PI_HEAD_POS_Y: v = r->pos.y; break;
            case PI_HEAD_POS_Z: v = r->pos.z; break;
            case PI_HEAD_ROT_X: v = he.x / 180; break;
            case PI_HEAD_ROT_Y: v = he.y / 180; break;
            case PI_HEAD_ROT_Z: v = he.z / 180; break;
            case PI_SHAPE: v = q->shape == FS_BLINK_L || q->shape == FS_BLINK_R ? maxf(raw[q->shape] * r->presence, auto_blink * away) : q->shape > 0 ? raw[q->shape] : 0; break;
            case PI_VOICE: v = t->voice; break;
            }
            if (q->absolute) v = fabsf(v);
            v = (v * q->mul + q->add) * q->weight;
            in += q->clamp ? clampf(v, q->lo, q->hi) : v;
        }
        float out = pendulum_step(&r->pend[i], d->arms, d->arm_count, in, d->smoothing, dt), w = d->weight * s->pendulum_amount;
        for (int k = 0; k < d->output_count; k++) {
            const PendOutput* o = &d->outputs[k];
            vec3 v = v3_mul(v3_madd(o->offset, o->gain, out), w);
            for (int b = 0; b < o->bone_count; b++)
                if (o->type == PO_ROTATION && o->bones[b] >= 0 && o->bones[b] < HB_COUNT) extra[o->bones[b]] = v3_add(extra[o->bones[b]], v);
        }
    }

    // ---- idle: breathing and a slow sway, so the body never stands dead still
    if (s->idle > 0) {
        float br = sinf(clock * 1.55f), sw = sinf(clock * 0.43f) * 0.6f + sinf(clock * 0.71f + 1.3f) * 0.4f, sw2 = sinf(clock * 0.37f + 2) * 0.6f + sinf(clock * 0.83f) * 0.4f;
        float k = s->idle;
        extra[HB_SPINE] = v3_add(extra[HB_SPINE], v3(0.5f * br * k, 0.9f * sw2 * k, 0.8f * sw * k));
        extra[HB_CHEST] = v3_add(extra[HB_CHEST], v3(-0.9f * br * k, 0, 0));
        extra[HB_NECK] = v3_add(extra[HB_NECK], v3(0.4f * br * k, -0.5f * sw2 * k, -0.5f * sw * k));
        extra[HB_L_SHOULDER] = v3_add(extra[HB_L_SHOULDER], v3(0, 0, -0.9f * br * k));
        extra[HB_R_SHOULDER] = v3_add(extra[HB_R_SHOULDER], v3(0, 0, 0.9f * br * k));
        extra[HB_L_UPPER_ARM] = v3_add(extra[HB_L_UPPER_ARM], v3(0, 0, (0.8f * br + 0.6f * sw) * k));
        extra[HB_R_UPPER_ARM] = v3_add(extra[HB_R_UPPER_ARM], v3(0, 0, (-0.8f * br + 0.6f * sw) * k));
        hips_move.x += 0.006f * sw * k * r->size;
        hips_move.y -= 0.0022f * (1 + br) * k * r->size;
        if (away > 0.01f) { // look around when nobody drives it
            track[HB_HEAD] = q_mul(track[HB_HEAD], q_euler(v3(1.8f * sw2 * away * k, 5 * sw * away * k, 2.2f * sw2 * away * k)));
        }
    }

    // ---- write the pose
    for (int i = 0; i < a->node_count; i++) { p->t[i] = a->nodes[i].t; p->r[i] = a->nodes[i].r; p->s[i] = a->nodes[i].s; }
    p->root_r = root_r;
    p->root_scale = s->scale;
    vec3 sl = v3_mul(v3(mv.x, mv.y * 0.5f, mv.z), s->slide);
    p->root_t = v3_add(s->position, q_rot(root_r, v3_mul(sl, s->scale)));
    for (int b = 0; b < HB_COUNT; b++) {
        if (b == HB_L_EYE || b == HB_R_EYE || a->human[b] < 0) continue;
        set_bone(r, p, b, q_mul(q_mul(r->arm_base[b], track[b]), q_euler(extra[b])));
    }
    for (int side = 0; side < 2; side++) {
        vec3 g = v3(ge[side].x * s->eye_move.y * r->presence + r->look_e.x + r->gaze.y * away, ge[side].y * s->eye_move.x * r->presence + r->look_e.y + r->gaze.x * away, 0);
        g = v3_add(v3(clampf(g.x, -20, 20), clampf(g.y, -28, 28), 0), extra[HB_L_EYE + side]);
        set_bone(r, p, HB_L_EYE + side, q_euler(g));
        ge[side] = (vec2){g.x, g.y};
    }
    if (a->human[HB_HIPS] >= 0 && v3_len2(hips_move) > 0) {
        int n = a->human[HB_HIPS], par = a->nodes[n].parent;
        mat4 inv = par >= 0 ? m4_inv_affine(r->rest[par]) : m4_id();
        p->t[n] = v3_add(p->t[n], m4_dir(&inv, hips_move));
    }
    // pendulums that move other nodes, or move and scale bones
    for (int i = 0; i < s->pendulum_count; i++) {
        const PendDef* d = &s->pendulums[i];
        if (!d->enabled || r->pend[i].n < 0) continue;
        float out = r->pend[i].root, w = d->weight * s->pendulum_amount;
        for (int k = 0; k < mini(d->arm_count, PEND_MAX_ARMS); k++) out += maxf(d->arms[k].length, 0.5f) * 0.1f * sinf(r->pend[i].th[k]);
        for (int k = 0; k < d->output_count; k++) {
            const PendOutput* o = &d->outputs[k];
            vec3 v = v3_mul(v3_madd(o->offset, o->gain, out), w);
            int own_node = o->node[0] ? avatar_find_node(a, path_base(o->node)) : -1;
            for (int b = -1; b < o->bone_count; b++) {
                int n = b < 0 ? own_node : o->bones[b] >= 0 && o->bones[b] < HB_COUNT ? a->human[o->bones[b]] : -1;
                if (n < 0 || (b >= 0 && o->type == PO_ROTATION)) continue;
                if (o->type == PO_ROTATION) p->r[n] = q_mul(p->r[n], q_euler(v));
                else if (o->type == PO_POSITION) p->t[n] = v3_add(p->t[n], v);
                else p->s[n] = v3_add(p->s[n], v);
            }
        }
    }
    pose_update_world(p, 0);
    if (v3_len2(hips_move) > 0 && s->body_move + s->idle > 0)
        for (int side = 0; side < 2; side++)
            if (has_bone(r, HB_L_FOOT + side)) solve_leg(r, p, side, v3_add(p->root_t, q_rot(root_r, v3_mul(r->foot[side], s->scale))));

    if (a->constraint_count) pose_apply_constraints(p);

    // ---- shapes
    for (int i = 0; i < a->mesh_count; i++) memcpy(r->mix[i], a->meshes[i].morph_default, sizeof(float) * (size_t)a->meshes[i].morph_count);
    bool own_blink = r->shape[FS_BLINK_L].n > 0, eye_bones = has_bone(r, HB_L_EYE);
    for (int i = 1; i < FS_COUNT; i++) {
        if (i >= FS_LOOK_DOWN_L && i <= FS_LOOK_UP_R) continue;
        mix_list(r, &r->shape[i], r->cur[i]);
    }
    if (!eye_bones) { // gaze through shapes when there are no eye bones
        float x = (ge[0].y + ge[1].y) / 52, y = -(ge[0].x + ge[1].x) / 40;
        if (r->shape[FS_LOOK_UP_L].n) {
            mix_list(r, &r->shape[FS_LOOK_UP_L], maxf(y, 0)); mix_list(r, &r->shape[FS_LOOK_UP_R], maxf(y, 0));
            mix_list(r, &r->shape[FS_LOOK_DOWN_L], maxf(-y, 0)); mix_list(r, &r->shape[FS_LOOK_DOWN_R], maxf(-y, 0));
            mix_list(r, &r->shape[FS_LOOK_IN_L], maxf(x, 0)); mix_list(r, &r->shape[FS_LOOK_OUT_R], maxf(x, 0));
            mix_list(r, &r->shape[FS_LOOK_OUT_L], maxf(-x, 0)); mix_list(r, &r->shape[FS_LOOK_IN_R], maxf(-x, 0));
        } else {
            mix_list(r, &r->simple[SX_UP], maxf(y, 0)); mix_list(r, &r->simple[SX_DOWN], maxf(-y, 0));
            mix_list(r, &r->simple[SX_RIGHT], maxf(x, 0)); mix_list(r, &r->simple[SX_LEFT], maxf(-x, 0));
        }
    }
    float expr_sum = 0;
    for (int i = 0; i < a->expression_count; i++) {
        r->expr[i] += clampf(r->expr_target[i] - r->expr[i], -dt * 6, dt * 6);
        expr_sum = maxf(expr_sum, r->expr[i]);
        for (int b = 0; b < a->expressions[i].count; b++) r->mix[a->expressions[i].binds[b].mesh][a->expressions[i].binds[b].morph] += r->expr[i] * a->expressions[i].binds[b].weight;
    }
    if (!own_blink) {
        float l = r->cur[FS_BLINK_L], rr = r->cur[FS_BLINK_R], k = 1 - expr_sum * 0.8f; // an expression that closes the eyes plus a blink would overshoot
        if (r->simple[SX_BLINK_L].n && r->simple[SX_BLINK_R].n) { mix_list(r, &r->simple[SX_BLINK_L], l * k); mix_list(r, &r->simple[SX_BLINK_R], rr * k); }
        else mix_list(r, &r->simple[SX_BLINK], (l + rr) * 0.5f * k);
    }
    if (!own) { // five mouth shapes only: fold the 52 camera shapes into them, then add the voice
        const float* f = r->cur;
        float jaw = clamp01(f[FS_JAW_OPEN] * 1.4f), pk = clamp01(f[FS_PUCKER] * 1.1f - 0.15f), fn = clamp01(f[FS_FUNNEL] * 1.6f);
        float wide = clamp01((f[FS_STRETCH_L] + f[FS_STRETCH_R] + f[FS_SMILE_L] + f[FS_SMILE_R]) * 0.4f);
        float cam[5];
        cam[4] = clamp01(fn) * clamp01(jaw * 1.5f);
        cam[2] = clamp01(pk - cam[4]) * clamp01(0.35f + jaw);
        cam[0] = jaw * (1 - maxf(cam[4], cam[2])) * (1 - wide * 0.4f);
        cam[3] = jaw * wide * 0.5f;
        cam[1] = clamp01((f[FS_LOWER_DOWN_L] + f[FS_LOWER_DOWN_R]) * 0.5f) * wide * (1 - jaw) * 0.8f;
        for (int i = 0; i < 5; i++) mix_list(r, &r->simple[SX_A + i], clamp01(maxf(cam[i], r->vowel[i])));
        if (!r->shape[FS_SMILE_L].n && expr_sum < 0.01f) mix_list(r, &r->simple[SX_SMILE], clamp01((f[FS_SMILE_L] + f[FS_SMILE_R]) * 0.5f - 0.25f) * 0.5f * (1 - jaw));
    }
    for (int i = 0; i < s->pendulum_count; i++) {
        const PendDef* d = &s->pendulums[i];
        if (!d->enabled || r->pend[i].n < 0) continue;
        float out = r->pend[i].root;
        for (int k = 0; k < mini(d->arm_count, PEND_MAX_ARMS); k++) out += maxf(d->arms[k].length, 0.5f) * 0.1f * sinf(r->pend[i].th[k]);
        for (int k = 0; k < d->shape_count; k++) {
            if (strcmp(r->pend_name[i][k], d->shapes[k].name)) { // resolve a new name once
                str_copy(r->pend_name[i][k], 64, d->shapes[k].name);
                r->pend_shape[i][k].n = 0;
                const char* names[2] = {d->shapes[k].name, NULL};
                if (d->shapes[k].name[0]) add_by_name(r, &r->pend_shape[i][k], names);
            }
            TargetList* l = &r->pend_shape[i][k];
            for (int q = 0; q < l->n; q++) r->mix[l->t[q].mesh][l->t[q].morph] = clamp01(out * d->shapes[k].gain * d->weight + d->shapes[k].offset);
        }
    }
    for (int i = 0; i < a->mesh_count; i++)
        for (int k = 0; k < a->meshes[i].morph_count; k++) pose_set_morph(p, i, k, s->clamp_shapes ? clamp01(r->mix[i][k]) : r->mix[i][k]);
}
