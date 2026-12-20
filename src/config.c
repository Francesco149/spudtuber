// config.c - see config.h. Plain fields are listed once in a table; nested lists have their own code.
#include "config.h"
#include "json.h"

typedef enum FieldType { F_F, F_I, F_B, F_S, F_V3, F_V2 } FieldType;
typedef struct Field { const char *group, *name; FieldType type; int offset, cap; float lo, hi; int since; } Field;
// since: the default changed in that version of the file. Older files hold the old default, not a choice, so it is skipped.
#define VERSION 2
#define OFF(m) (int)offsetof(Config, m)
#define STR(g, n, m) {g, n, F_S, OFF(m), (int)sizeof(((Config*)0)->m), 0, 0}
static const Field fields[] = {
    STR("", "avatar", avatar), STR("", "camera", camera), STR("", "mic", mic), STR("", "background", background),
    {"", "quality", F_I, OFF(quality), 0, 0, 4}, {"", "quality_auto", F_B, OFF(quality_auto), 0, 0, 0}, {"", "fps", F_I, OFF(fps), 0, 10, 240},
    {"", "track_fps", F_I, OFF(track_fps), 0, 5, 60}, {"", "track_quality", F_I, OFF(track_quality), 0, 0, 2}, {"", "track_threads", F_I, OFF(track_threads), 0, 1, 4}, {"", "priority", F_I, OFF(priority), 0, 0, 2},
    {"", "preview", F_B, OFF(preview), 0, 0, 0, 2}, {"", "spout", F_B, OFF(spout), 0, 0, 0},
    {"", "on_top", F_B, OFF(on_top), 0, 0, 0}, {"", "hide_hint", F_B, OFF(hide_hint), 0, 0, 0}, {"", "warudo_asked", F_B, OFF(warudo_asked), 0, 0, 0},
    {"", "window_w", F_I, OFF(window_w), 0, 320, 7680}, {"", "window_h", F_I, OFF(window_h), 0, 240, 4320},
    {"view", "yaw", F_F, OFF(view.yaw), 0, -360, 360}, {"view", "pitch", F_F, OFF(view.pitch), 0, -89, 89}, {"view", "distance", F_F, OFF(view.distance), 0, 0.02f, 100},
    {"view", "fov", F_F, OFF(view.fov), 0, 5, 120}, {"view", "focus", F_V3, OFF(view.focus), 0, -100, 100}, {"view", "framed", F_B, OFF(view.framed), 0, 0, 0},
    {"motion", "mirror", F_B, OFF(rig.mirror), 0, 0, 0, 2}, {"motion", "head_turn", F_V3, OFF(rig.head_turn), 0, -4, 4}, {"motion", "head_offset", F_V3, OFF(rig.head_offset), 0, -90, 90},
    {"motion", "head_move", F_V3, OFF(rig.head_move), 0, -10, 10}, {"motion", "head_move_limit", F_F, OFF(rig.head_move_limit), 0, 0, 5},
    {"motion", "body_move", F_F, OFF(rig.body_move), 0, 0, 2}, {"motion", "slide", F_F, OFF(rig.slide), 0, 0, 3}, {"motion", "plant_feet", F_B, OFF(rig.plant_feet), 0, 0, 0}, {"motion", "leg_trail", F_F, OFF(rig.leg_trail), 0, 0, 3}, {"motion", "body_turn", F_F, OFF(rig.body_turn), 0, 0, 2},
    {"motion", "neck_comp", F_F, OFF(rig.neck_comp), 0, -2, 2}, {"motion", "chest_turn", F_F, OFF(rig.chest_turn), 0, -2, 2}, {"motion", "spine_turn", F_F, OFF(rig.spine_turn), 0, -2, 2},
    {"motion", "body_turn_axes", F_V3, OFF(rig.body_turn_axes), 0, -2, 2}, {"motion", "eye_move", F_V2, OFF(rig.eye_move), 0, -4, 4},
    {"motion", "eyes_together", F_B, OFF(rig.eyes_together), 0, 0, 0}, {"motion", "blink_together", F_B, OFF(rig.blink_together), 0, 0, 0}, {"motion", "limit_squint", F_B, OFF(rig.limit_squint), 0, 0, 0},
    {"motion", "blink_gain", F_F, OFF(rig.blink_gain), 0, 0, 10}, {"motion", "shape_gain", F_F, OFF(rig.shape_gain), 0, 0, 10}, {"motion", "clamp_shapes", F_B, OFF(rig.clamp_shapes), 0, 0, 0},
    {"motion", "look_head", F_F, OFF(rig.look_head), 0, 0, 1}, {"motion", "look_eyes", F_F, OFF(rig.look_eyes), 0, 0, 1},
    {"motion", "smooth_turn", F_F, OFF(rig.smooth_turn), 0, 0, 2}, {"motion", "smooth_move", F_F, OFF(rig.smooth_move), 0, 0, 2}, {"motion", "smooth_shape", F_F, OFF(rig.smooth_shape), 0, 0, 2}, {"motion", "smooth_eyes", F_F, OFF(rig.smooth_eyes), 0, 0, 2}, {"motion", "smooth_blink", F_F, OFF(rig.smooth_blink), 0, 0, 2}, {"motion", "steady", F_F, OFF(rig.steady), 0, 0, 2},
    {"motion", "idle", F_F, OFF(rig.idle), 0, 0, 3}, {"motion", "auto_blink", F_B, OFF(rig.auto_blink), 0, 0, 0}, {"motion", "pendulum_amount", F_F, OFF(rig.pendulum_amount), 0, 0, 2},
    {"motion", "mouth_source", F_I, OFF(rig.mouth_source), 0, 0, 2}, {"motion", "mic_gain", F_F, OFF(rig.mic_gain), 0, 0, 10},
    {"motion", "position", F_V3, OFF(rig.position), 0, -100, 100}, {"motion", "turn", F_F, OFF(rig.turn), 0, -360, 360}, {"motion", "scale", F_F, OFF(rig.scale), 0, 0.01f, 100},
#define POSE(n, lo, hi) {"pose", #n, F_F, OFF(rig.pose.n), 0, lo, hi}
    POSE(arm_angle, -90, 90), POSE(arm_forward, -90, 90), POSE(elbow_bend, 0, 120), {"pose", "arm_clear", F_B, OFF(rig.pose.arm_clear), 0, 0, 0}, POSE(elbow_in, -90, 120), POSE(hand_turn, -180, 180), POSE(hand_lift, -90, 90),
    POSE(fingers, 0, 4), POSE(shoulders, -40, 40), POSE(uneven, 0, 2), POSE(stance, -15, 40), POSE(toes, -60, 60), POSE(weight, -1, 1), POSE(back, -40, 40),
    {"cloth", "enabled", F_B, OFF(cloth.enabled), 0, 0, 0}, {"cloth", "amount", F_F, OFF(cloth.amount), 0, 0, 1}, {"cloth", "stiffness", F_F, OFF(cloth.stiffness), 0, 0, 5},
    {"cloth", "damping", F_F, OFF(cloth.damping), 0, 0, 5}, {"cloth", "gravity", F_F, OFF(cloth.gravity), 0, -5, 5}, {"cloth", "wind", F_F, OFF(cloth.wind), 0, 0, 2}, {"cloth", "hz", F_I, OFF(cloth.hz), 0, 30, 150},
    {"picture", "scale", F_F, OFF(render.scale), 0, 0.25f, 2}, {"picture", "msaa", F_I, OFF(render.msaa), 0, 1, 8}, {"picture", "fxaa", F_B, OFF(render.fxaa), 0, 0, 0},
    {"picture", "lite", F_B, OFF(render.lite), 0, 0, 0}, {"picture", "outlines", F_B, OFF(render.outlines), 0, 0, 0}, {"picture", "bloom", F_B, OFF(render.bloom), 0, 0, 0},
    {"picture", "max_texture", F_I, OFF(render.max_texture), 0, 64, 8192}, {"picture", "bloom_strength", F_F, OFF(render.bloom_strength), 0, 0, 4}, {"picture", "bloom_threshold", F_F, OFF(render.bloom_threshold), 0, 0, 2},
    {"picture", "brightness", F_F, OFF(render.brightness), 0, 0, 3}, {"picture", "contrast", F_F, OFF(render.contrast), 0, 0, 3}, {"picture", "saturation", F_F, OFF(render.saturation), 0, 0, 3},
    {"picture", "background", F_I, OFF(render.bg_type), 0, 0, 3}, {"picture", "color", F_V3, OFF(render.bg_color), 0, 0, 1}, {"picture", "color2", F_V3, OFF(render.bg_color2), 0, 0, 1}, {"picture", "background_brightness", F_F, OFF(render.bg_brightness), 0, 0, 4},
    {"picture", "light_color", F_V3, OFF(render.light_color), 0, 0, 1}, {"picture", "ambient_color", F_V3, OFF(render.ambient_color), 0, 0, 1},
    {"picture", "light", F_F, OFF(render.light_intensity), 0, 0, 8}, {"picture", "ambient", F_F, OFF(render.ambient_intensity), 0, 0, 8},
    {"picture", "light_yaw", F_F, OFF(render.light_yaw), 0, -360, 360}, {"picture", "light_pitch", F_F, OFF(render.light_pitch), 0, -90, 90},
    {"picture", "shade", F_F, OFF(render.shade_strength), 0, 0, 2}, {"picture", "outline", F_F, OFF(render.outline_scale), 0, 0, 8},
};

void config_apply_quality(Config* c, int q) {
    RenderSettings* r = &c->render;
    c->quality = q;
    static const struct { float scale; int msaa; bool fxaa, lite, outlines; int tex, fps, hz, tfps, tq; } p[4] = {
        {0.67f, 1, true, true, false, 512, 30, 45, 24, 0}, {0.85f, 1, true, true, true, 1024, 60, 60, 30, 0},
        {1.0f, 4, false, false, true, 2048, 60, 90, 30, 2}, {1.5f, 4, false, false, true, 4096, 60, 90, 60, 2}};
    if (q < 0 || q > 3) return;
    r->scale = p[q].scale; r->msaa = p[q].msaa; r->fxaa = p[q].fxaa; r->lite = p[q].lite; r->outlines = p[q].outlines; r->max_texture = p[q].tex;
    if (q < 2) r->bloom = false;
    c->fps = p[q].fps; c->cloth.hz = p[q].hz; c->track_fps = p[q].tfps; c->track_quality = p[q].tq;
}
void config_default(Config* c) {
    memset(c, 0, sizeof *c);
    rig_settings_default(&c->rig);
    c->cloth = (ClothSettings){.enabled = true, .amount = 1, .stiffness = 1, .damping = 1, .gravity = 1, .wind = 0, .hz = 90};
    c->render = (RenderSettings){.bloom_strength = 0.35f, .bloom_threshold = 0.8f, .brightness = 1, .contrast = 1, .saturation = 1, .bg_type = BG_GRADIENT,
                                 .bg_color = {0.62f, 0.78f, 0.80f}, .bg_color2 = {0.93f, 0.90f, 0.80f}, .bg_brightness = 1, .light_color = {1, 1, 1}, .ambient_color = {1, 1, 1},
                                 .light_intensity = 0.8f, .ambient_intensity = 0.2f, .light_yaw = -25, .light_pitch = 35, .shade_strength = 1, .outline_scale = 1};
    c->view = (ViewSettings){.yaw = 0, .pitch = 2, .distance = 1.2f, .fov = 30};
    c->track_threads = 1;
    c->priority = 2; // measured: with every core busy only this one never misses a picture (platform_thread_rank())
    c->window_w = 1100;
    c->window_h = 760;
    config_apply_quality(c, 2);
    c->quality_auto = true;
}

static float num_in(const Json* j, float def, float lo, float hi) {
    float v = (float)json_num(j, def);
    return isfinite(v) ? (hi > lo ? clampf(v, lo, hi) : v) : def;
}
static void read_vec(const Json* j, float* v, int n, float lo, float hi) { for (int i = 0; i < n; i++) v[i] = num_in(json_at(j, i), v[i], lo, hi); }
static void write_vec(JsonWriter* w, const char* key, const float* v, int n) {
    jw_begin(w, key, '[');
    for (int i = 0; i < n; i++) jw_num(w, NULL, v[i]);
    jw_end(w, ']');
}
static const char* const input_names[PI_COUNT] = {"head_x", "head_y", "head_z", "head_pitch", "head_yaw", "head_roll", "shape", "voice"};
static const char* const output_names[3] = {"turn", "move", "scale"};

static void read_field(const Field* f, const Json* v, void* p) {
    if (!v) return;
    switch (f->type) {
    case F_F: *(float*)p = num_in(v, *(float*)p, f->lo, f->hi); break;
    case F_I: *(int*)p = (int)num_in(v, (float)*(int*)p, f->lo, f->hi); break;
    case F_B: *(bool*)p = json_num(v, *(bool*)p) != 0; break;
    case F_S: if (v->type == JSON_STRING) str_copy((char*)p, (size_t)f->cap, v->str); break;
    case F_V3: read_vec(v, (float*)p, 3, f->lo, f->hi); break;
    case F_V2: read_vec(v, (float*)p, 2, f->lo, f->hi); break;
    }
}
static void write_field(const Field* f, JsonWriter* w, const void* p) {
    switch (f->type) {
    case F_F: jw_num(w, f->name, *(const float*)p); break;
    case F_I: jw_int(w, f->name, *(const int*)p); break;
    case F_B: jw_bool(w, f->name, *(const bool*)p); break;
    case F_S: jw_str(w, f->name, (const char*)p); break;
    case F_V3: write_vec(w, f->name, (const float*)p, 3); break;
    case F_V2: write_vec(w, f->name, (const float*)p, 2); break;
    }
}

// ---- poses: the same fields as the group "pose", once for each avatar that is not open ---------------------------
static void read_offsets(PoseSettings* p, const Json* of) {
    for (int i = 0; i < json_len(of); i++) {
        int b = of->items[i]->key ? human_bone_find(of->items[i]->key) : -1;
        if (b >= 0) read_vec(of->items[i], &p->bone_offset[b].x, 3, -360, 360);
    }
}
static void write_offsets(const PoseSettings* p, JsonWriter* w) {
    jw_begin(w, "bone_offsets", '{');
    for (int i = 0; i < HB_COUNT; i++) if (v3_len2(p->bone_offset[i]) > 0) write_vec(w, human_bone_names[i], &p->bone_offset[i].x, 3);
    jw_end(w, '}');
}
static void default_pose(PoseSettings* p) { memset(p, 0, sizeof *p); pose_preset(p, 0); }
void config_switch_avatar(Config* c, const char* avatar) {
    if (!strcmp(c->avatar, avatar)) return;
    AvatarPose was = {.pose = c->rig.pose}, now = {0};
    str_copy(was.avatar, sizeof was.avatar, c->avatar);
    default_pose(&now.pose);
    int n = 0;
    for (int i = 0; i < c->pose_count; i++) { // take out both, then put the old one in front
        if (!strcmp(c->poses[i].avatar, avatar)) now = c->poses[i];
        else if (strcmp(c->poses[i].avatar, was.avatar)) c->poses[n++] = c->poses[i];
    }
    n = mini(n, MAX_POSES - 1);
    memmove(c->poses + 1, c->poses, sizeof c->poses[0] * (size_t)n);
    c->poses[0] = was;
    c->pose_count = n + 1;
    c->rig.pose = now.pose;
    str_copy(c->avatar, sizeof c->avatar, avatar);
}

static void read_pendulums(RigSettings* r, const Json* list) {
    r->pendulum_count = 0;
    for (int i = 0; i < mini(json_len(list), MAX_PENDULUMS); i++) {
        const Json *j = json_at(list, i), *a;
        PendDef* d = &r->pendulums[r->pendulum_count++];
        memset(d, 0, sizeof *d);
        str_copy(d->name, sizeof d->name, json_str(j, "name", "pendulum"));
        d->enabled = json_bool(j, "enabled", true);
        d->weight = num_in(json_get(j, "weight"), 1, 0, 4);
        d->smoothing = num_in(json_get(j, "smoothing"), 0.01f, 0, 2);
        a = json_get(j, "inputs");
        for (int k = 0; k < mini(json_len(a), PD_INPUTS); k++) {
            const Json* e = json_at(a, k);
            PendInput* in = &d->inputs[d->input_count++];
            const char* t = json_str(e, "type", "shape");
            for (int q = 0; q < PI_COUNT; q++) if (!strcmp(t, input_names[q])) in->type = q;
            in->shape = maxi(face_shape_find(json_str(e, "shape", "")), 0);
            in->weight = num_in(json_get(e, "weight"), 1, -10, 10);
            in->mul = num_in(json_get(e, "mul"), 1, -1000, 1000);
            in->add = num_in(json_get(e, "add"), 0, -1000, 1000);
            in->absolute = json_bool(e, "abs", false);
            const Json* c = json_get(e, "clamp");
            in->clamp = json_len(c) == 2;
            in->lo = num_in(json_at(c, 0), -1, 0, 0);
            in->hi = num_in(json_at(c, 1), 1, 0, 0);
        }
        a = json_get(j, "arms");
        for (int k = 0; k < mini(json_len(a), PEND_MAX_ARMS); k++) {
            const Json* e = json_at(a, k);
            d->arms[d->arm_count++] = (PendArm){num_in(json_get(e, "length"), 10, 0.5f, 100), num_in(json_get(e, "mass"), 0.25f, 0.01f, 100), num_in(json_get(e, "drag"), 0.25f, 0, 100),
                                                num_in(json_get(e, "spring"), 0.5f, 0, 1000), num_in(json_get(e, "damping"), 0.5f, 0, 1000), num_in(json_get(e, "gravity"), 1, -10, 10)};
        }
        a = json_get(j, "outputs");
        for (int k = 0; k < mini(json_len(a), PD_OUTPUTS); k++) {
            const Json *e = json_at(a, k), *b = json_get(e, "bones");
            PendOutput* o = &d->outputs[d->output_count++];
            const char* t = json_str(e, "type", "turn");
            for (int q = 0; q < 3; q++) if (!strcmp(t, output_names[q])) o->type = q;
            for (int q = 0; q < mini(json_len(b), PD_BONES); q++) {
                int h = json_at(b, q)->type == JSON_STRING ? human_bone_find(json_at(b, q)->str) : -1;
                if (h >= 0) o->bones[o->bone_count++] = h;
            }
            str_copy(o->node, sizeof o->node, json_str(e, "node", ""));
            read_vec(json_get(e, "gain"), &o->gain.x, 3, -1000, 1000);
            read_vec(json_get(e, "offset"), &o->offset.x, 3, -1000, 1000);
        }
        a = json_get(j, "shapes");
        for (int k = 0; k < mini(json_len(a), PD_SHAPES); k++) {
            const Json* e = json_at(a, k);
            PendShape* o = &d->shapes[d->shape_count++];
            str_copy(o->name, sizeof o->name, json_str(e, "name", ""));
            o->gain = num_in(json_get(e, "gain"), 1, -10, 10);
            o->offset = num_in(json_get(e, "offset"), 0, -10, 10);
        }
    }
}
static void write_pendulums(const RigSettings* r, JsonWriter* w) {
    jw_begin(w, "pendulums", '[');
    for (int i = 0; i < r->pendulum_count; i++) {
        const PendDef* d = &r->pendulums[i];
        jw_begin(w, NULL, '{');
        jw_str(w, "name", d->name);
        jw_bool(w, "enabled", d->enabled);
        jw_num(w, "weight", d->weight);
        jw_num(w, "smoothing", d->smoothing);
        jw_begin(w, "inputs", '[');
        for (int k = 0; k < d->input_count; k++) {
            const PendInput* in = &d->inputs[k];
            jw_begin(w, NULL, '{');
            jw_str(w, "type", input_names[in->type]);
            if (in->type == PI_SHAPE) jw_str(w, "shape", face_shape_names[in->shape]);
            jw_num(w, "weight", in->weight);
            jw_num(w, "mul", in->mul);
            jw_num(w, "add", in->add);
            if (in->absolute) jw_bool(w, "abs", true);
            if (in->clamp) { float v[2] = {in->lo, in->hi}; write_vec(w, "clamp", v, 2); }
            jw_end(w, '}');
        }
        jw_end(w, ']');
        jw_begin(w, "arms", '[');
        for (int k = 0; k < d->arm_count; k++) {
            const PendArm* a = &d->arms[k];
            jw_begin(w, NULL, '{');
            jw_num(w, "length", a->length); jw_num(w, "mass", a->mass); jw_num(w, "drag", a->drag);
            jw_num(w, "spring", a->spring); jw_num(w, "damping", a->damping); jw_num(w, "gravity", a->gravity);
            jw_end(w, '}');
        }
        jw_end(w, ']');
        jw_begin(w, "outputs", '[');
        for (int k = 0; k < d->output_count; k++) {
            const PendOutput* o = &d->outputs[k];
            jw_begin(w, NULL, '{');
            jw_str(w, "type", output_names[o->type]);
            jw_begin(w, "bones", '[');
            for (int b = 0; b < o->bone_count; b++) jw_str(w, NULL, human_bone_names[o->bones[b]]);
            jw_end(w, ']');
            if (o->node[0]) jw_str(w, "node", o->node);
            write_vec(w, "gain", &o->gain.x, 3);
            write_vec(w, "offset", &o->offset.x, 3);
            jw_end(w, '}');
        }
        jw_end(w, ']');
        jw_begin(w, "shapes", '[');
        for (int k = 0; k < d->shape_count; k++) {
            jw_begin(w, NULL, '{');
            jw_str(w, "name", d->shapes[k].name);
            jw_num(w, "gain", d->shapes[k].gain);
            jw_num(w, "offset", d->shapes[k].offset);
            jw_end(w, '}');
        }
        jw_end(w, ']');
        jw_end(w, '}');
    }
    jw_end(w, ']');
}

bool config_from_json(Config* c, const char* text, size_t len) {
    char err[128];
    Json* j = json_parse(text, len, err, sizeof err);
    if (!j) { log_line("settings: %s", err); return false; }
    int version = json_int(j, "version", 1);
    for (int i = 0; i < ARRAY_LEN(fields); i++) {
        const Field* f = &fields[i];
        const Json* v = json_get(*f->group ? json_get(j, f->group) : j, f->name);
        if (version < 2 && !strcmp(f->group, "pose")) { // the arms used to be one setting for all avatars, 72 by default
            v = json_get(json_get(j, "motion"), f->name);
            if (f->offset == OFF(rig.pose.arm_angle) && json_num(v, 72) == 72) continue;
        }
        if (f->since <= version) read_field(f, v, (char*)c + f->offset);
    }
    const Json* poses = json_get(j, "poses");
    if (poses) c->pose_count = 0;
    for (int i = 0; i < mini(json_len(poses), MAX_POSES); i++) {
        const Json* q = json_at(poses, i);
        AvatarPose* a = &c->poses[c->pose_count++];
        default_pose(&a->pose);
        str_copy(a->avatar, sizeof a->avatar, json_str(q, "avatar", ""));
        for (int k = 0; k < ARRAY_LEN(fields); k++)
            if (!strcmp(fields[k].group, "pose")) read_field(&fields[k], json_get(q, fields[k].name), (char*)&a->pose + (fields[k].offset - OFF(rig.pose)));
        read_offsets(&a->pose, json_get(q, "bone_offsets"));
    }
    const Json *cv = json_get(j, "curves"), *of = json_get(j, "bone_offsets"), *pd = json_get(j, "pendulums");
    for (int i = 0; i < json_len(cv); i++) {
        int s = cv->items[i]->key ? face_shape_find(cv->items[i]->key) : -1;
        if (s > 0) read_vec(cv->items[i], &c->rig.curve[s].in0, 4, -10, 10);
    }
    read_offsets(&c->rig.pose, of);
    if (pd) read_pendulums(&c->rig, pd);
    json_free(j);
    return true;
}
char* config_to_json(const Config* c) {
    JsonWriter w = {0};
    jw_begin(&w, NULL, '{');
    jw_int(&w, "version", VERSION);
    const char* group = "";
    for (int i = 0; i < ARRAY_LEN(fields); i++) {
        const Field* f = &fields[i];
        const void* p = (const char*)c + f->offset;
        if (strcmp(group, f->group)) { if (*group) jw_end(&w, '}'); jw_begin(&w, group = f->group, '{'); }
        write_field(f, &w, p);
    }
    if (*group) jw_end(&w, '}');
    jw_begin(&w, "curves", '{');
    for (int i = 1; i < FS_COUNT; i++) {
        const ShapeCurve* k = &c->rig.curve[i];
        if (k->in0 != 0 || k->in1 != 1 || k->out0 != 0 || k->out1 != 1) write_vec(&w, face_shape_names[i], &k->in0, 4);
    }
    jw_end(&w, '}');
    write_offsets(&c->rig.pose, &w);
    jw_begin(&w, "poses", '[');
    for (int i = 0; i < c->pose_count; i++) {
        jw_begin(&w, NULL, '{');
        jw_str(&w, "avatar", c->poses[i].avatar);
        for (int k = 0; k < ARRAY_LEN(fields); k++)
            if (!strcmp(fields[k].group, "pose")) write_field(&fields[k], &w, (const char*)&c->poses[i].pose + (fields[k].offset - OFF(rig.pose)));
        write_offsets(&c->poses[i].pose, &w);
        jw_end(&w, '}');
    }
    jw_end(&w, ']');
    write_pendulums(&c->rig, &w);
    jw_end(&w, '}');
    return w.buf;
}
bool config_load(Config* c, const char* path) {
    size_t n;
    char* t = (char*)file_read(path, &n);
    if (!t) return false;
    bool ok = config_from_json(c, t, n);
    free(t);
    return ok;
}
bool config_save(const Config* c, const char* path) {
    char* t = config_to_json(c);
    bool ok = file_write(path, t, strlen(t));
    free(t);
    return ok;
}
