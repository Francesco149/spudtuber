// warudo_scene.c - reads a Warudo scene file so its users can try this app with the setup they already tuned.
// A scene is JSON whose values are JSON again, kept as strings: asset -> dataInputs -> port -> "value": "0.5".
// Assets are recognised by the settings they have, not by name or type id, so any of Warudo's trackers works.
#include "app.h"
#include "json.h"

// ---- nested values ------------------------------------------------------------------------------------
#define MAX_DOCS 4096
typedef struct Reader { Json* docs[MAX_DOCS]; int count; } Reader; // everything parsed on the way, freed at the end
static const Json* parse_kept(Reader* r, const char* text) {
    if (r->count >= MAX_DOCS) return NULL;
    Json* j = json_parse(text, strlen(text), NULL, 0);
    if (j) r->docs[r->count++] = j;
    return j;
}
static const Json* port(Reader* r, const Json* inputs, const char* name) { // the decoded value of one data input
    const Json* v = json_get(json_get(inputs, name), "value");
    return v && v->type == JSON_STRING ? parse_kept(r, v->str) : NULL;
}
static float pf(Reader* r, const Json* in, const char* name, float def) { return (float)json_num(port(r, in, name), def); }
static bool pb(Reader* r, const Json* in, const char* name, bool def) { return json_num(port(r, in, name), def) != 0; }
static int pe(Reader* r, const Json* in, const char* name, int def) { return json_int(port(r, in, name), "value", def); } // enums: {"label":..., "value": n}
static vec3 vec_of(const Json* j, vec3 d) { return j ? v3(json_f(j, "x", d.x), json_f(j, "y", d.y), json_f(j, "z", d.z)) : d; }
static vec3 pv(Reader* r, const Json* in, const char* name, vec3 def) { return vec_of(port(r, in, name), def); }
static const Json* sub(const Json* structured) { return json_get(structured, "dataInputs"); } // a nested settings object

// ---- pendulums ----------------------------------------------------------------------------------------
static int shape_by_name(const Json* v) { return v && v->type == JSON_STRING ? maxi(face_shape_find(v->str), 0) : 0; }
static vec3 on_axes(int axes, float one, const Json* two, const Json* three) { // X Y Z XY XZ YZ XYZ
    float a = json_f(two, "x", 0), b = json_f(two, "y", 0);
    switch (axes) {
    case 0: return v3(one, 0, 0);
    case 1: return v3(0, one, 0);
    case 2: return v3(0, 0, one);
    case 3: return v3(a, b, 0);
    case 4: return v3(a, 0, b);
    case 5: return v3(0, a, b);
    default: return vec_of(three, v3(0, 0, 0));
    }
}
static void read_pendulum(Reader* r, const Json* in, PendDef* d) {
    memset(d, 0, sizeof *d);
    const Json *n = port(r, in, "Name"), *list = port(r, in, "Inputs");
    str_copy(d->name, sizeof d->name, n && n->type == JSON_STRING ? n->str : "Pendulum");
    d->enabled = pb(r, in, "Enabled", true);
    d->weight = pf(r, in, "Weight", 1);
    d->smoothing = pf(r, in, "InputSmoothingDuration", 0.1f) / 10; // its sliders show ten times the real seconds
    for (int i = 0; i < mini(json_len(list), PD_INPUTS); i++) {
        const Json *e = sub(json_at(list, i)), *c = port(r, e, "Clamp");
        static const int types[] = {PI_HEAD_POS_X, PI_HEAD_POS_Y, PI_HEAD_POS_Z, PI_HEAD_ROT_X, PI_HEAD_ROT_Y, PI_HEAD_ROT_Z, PI_SHAPE};
        int t = pe(r, e, "InputType", 0);
        d->inputs[d->input_count++] = (PendInput){types[t >= 0 && t < 7 ? t : 6], shape_by_name(port(r, e, "BlendShape")), pf(r, e, "Weight", 1), pf(r, e, "Multiplier", 5), pf(r, e, "Offset", 0),
                                                  pb(r, e, "UseAbsoluteValue", false), pb(r, e, "ClampOverride", false), json_f(c, "x", -1), json_f(c, "y", 1)};
    }
    list = port(r, in, "Arms");
    for (int i = 0; i < mini(json_len(list), PEND_MAX_ARMS); i++) {
        const Json* e = sub(json_at(list, i));
        d->arms[d->arm_count++] = (PendArm){pf(r, e, "ArmLength", 10), pf(r, e, "ArmMass", 0.25f), pf(r, e, "ArmDrag", 0.25f), pf(r, e, "ArmSpring", 0.5f), pf(r, e, "ArmDamping", 0.5f), pf(r, e, "ArmGravity", 1)};
    }
    list = port(r, in, "AffectedBones");
    for (int i = 0; i < json_len(list); i++) {
        const Json *e = sub(json_at(list, i)), *bones = port(r, e, "Bones"), *nodes = port(r, e, "ChildTransforms");
        int axes = pe(r, e, "Axes", 2), type = pe(r, e, "OutputType", 1);
        PendOutput o = {0};
        o.type = type == 0 ? PO_POSITION : type == 2 ? PO_SCALE : PO_ROTATION;
        o.gain = on_axes(axes, pf(r, e, "Intensity1D", 5), port(r, e, "Intensity2D"), port(r, e, "Intensity3D"));
        o.offset = on_axes(axes, pf(r, e, "Offset1D", 0), port(r, e, "Offset2D"), port(r, e, "Offset3D"));
        for (int k = 0; k < json_len(bones) && o.bone_count < PD_BONES; k++) {
            int b = json_int(json_at(bones, k), "value", -1);
            if (b >= 0 && b < HB_COUNT) o.bones[o.bone_count++] = b;
        }
        if (o.bone_count && d->output_count < PD_OUTPUTS) d->outputs[d->output_count++] = o;
        for (int k = 0; k < json_len(nodes) && d->output_count < PD_OUTPUTS; k++) {
            const Json* s = json_at(nodes, k);
            if (s->type != JSON_STRING) continue;
            PendOutput q = o;
            q.bone_count = 0;
            str_copy(q.node, sizeof q.node, path_base(s->str));
            d->outputs[d->output_count++] = q;
        }
    }
    list = port(r, in, "AffectedBlendShapes");
    for (int i = 0; i < mini(json_len(list), PD_SHAPES); i++) {
        const Json *e = sub(json_at(list, i)), *s = port(r, e, "BlendShape");
        if (!s || s->type != JSON_STRING) continue;
        PendShape* o = &d->shapes[d->shape_count++];
        str_copy(o->name, sizeof o->name, s->str);
        o->gain = pf(r, e, "DefaultValue", 1); // "Target Value" is its strength here
        o->offset = pf(r, e, "Offset", 0);
    }
}

// ---- assets -------------------------------------------------------------------------------------------
static void read_tracker(Reader* r, const Json* in, RigSettings* g) {
    // Its MediaPipe tracker flips the picture before this setting sees it, so "not mirrored" there looks like a mirror.
    // Which way round its other trackers come is unknown: those keep the setting of this app.
    bool mediapipe = json_get(in, "GPUAcceleration") != NULL;
    if (mediapipe) g->mirror = !pb(r, in, "MirroredTracking", false);
    g->head_move = pv(r, in, "HeadMovementIntensity", v3(2, 2, 2));
    g->head_move_limit = maxf(pv(r, in, "MaximalHeadTranslation", v3(0.5f, 0.5f, 0.5f)).x, 0);
    g->head_turn = pv(r, in, "HeadRotationIntensity", v3(1, 1, 1));
    g->head_offset = pv(r, in, "HeadRotationOffset", v3(0, 0, 0));
    g->body_move = clampf(pf(r, in, "BodyMovementIntensity", 0.5f), 0, 2);
    g->slide = 0;
    int type = pe(r, in, "BodyRotationType", 1); // none, normal, inverted, custom
    g->body_turn = type == 0 ? 0 : pf(r, in, "BodyRotationIntensity", 0.5f);
    g->body_turn_axes = type == 3 ? pv(r, in, "BodyRotationDirection", v3(0.5f, 1, 0.5f)) : v3(0.5f, type == 2 ? -1.0f : 1.0f, 0.5f);
    g->neck_comp = type == 3 ? pf(r, in, "BodyRotationNeckCompensation", 0.75f) : 0.75f;
    g->chest_turn = type == 3 ? pf(r, in, "BodyRotationChestRotationIntensity", 0.25f) : 0.25f;
    g->spine_turn = type == 3 ? pf(r, in, "BodyRotationSpineRotationIntensity", 0.5f) : 0.5f;
    const Json* e = port(r, in, "EyeMovementIntensity");
    g->eye_move = (vec2){json_f(e, "x", 1), json_f(e, "y", 1)};
    if (mediapipe) g->eye_move = (vec2){g->eye_move.x * g->eye_move.x, g->eye_move.y * g->eye_move.y}; // it applies this one twice
    g->eyes_together = pb(r, in, "AverageEyeRotations", true);
    g->blink_together = pb(r, in, "LinkedEyeBlinking", false);
    g->limit_squint = pb(r, in, "LimitEyeSquint", true);
    g->clamp_shapes = pb(r, in, "ClampAllBlendShapes", true);
    g->shape_gain = pf(r, in, "BlendShapeSensitivity", 1);
    g->blink_gain = pf(r, in, "EyeBlinkSensitivity", 1.2f) * g->shape_gain;
    const Json* map = port(r, in, "BlendShapesMapping"); // either the list itself or an object around it
    const Json* list = json_len(sub(map)) ? port(r, sub(map), "BlendShapeMappings") : json_get(map, "BlendShapeMappings");
    for (int i = 0; i < json_len(list); i++) {
        const Json *q = json_at(list, i), *d = sub(q), *n = d ? port(r, d, "BlendShape") : json_get(q, "BlendShape");
        int s = shape_by_name(n);
        if (s > 0) g->curve[s] = d ? (ShapeCurve){pf(r, d, "SourceValueMin", 0), pf(r, d, "SourceValueMax", 1), pf(r, d, "TargetValueMin", 0), pf(r, d, "TargetValueMax", 1)}
                                   : (ShapeCurve){json_f(q, "SourceValueMin", 0), json_f(q, "SourceValueMax", 1), json_f(q, "TargetValueMin", 0), json_f(q, "TargetValueMax", 1)};
    }
    list = port(r, in, "PendulumPhysics");
    g->pendulum_amount = pb(r, in, "PendulumPhysicsEnabled", true) ? pf(r, in, "PendulumPhysicsIntensity", 0.5f) : 0;
    if (list) g->pendulum_count = 0;
    for (int i = 0; i < mini(json_len(list), MAX_PENDULUMS); i++) read_pendulum(r, sub(json_at(list, i)), &g->pendulums[g->pendulum_count++]);
}
static void read_graphs(Reader* r, const Json* graphs, RigSettings* g) { // the generated face tracking graph holds look-at and smoothing
    for (int i = 0; i < json_len(graphs); i++) {
        const Json *q = json_at(graphs, i), *nodes = json_get(q, "nodes");
        if (!json_bool(q, "enabled", true) || !str_ifind(json_str(q, "name", ""), "Face Tracking")) continue;
        for (int k = 0; k < json_len(nodes); k++) {
            const Json *n = json_at(nodes, k), *in = sub(n);
            const char* name = json_str(n, "name", "");
            if (json_get(in, "HeadWeight") && json_get(in, "EyesWeight")) {
                bool on = pb(r, in, "Enabled", true);
                float w = pf(r, in, "Weight", 1);
                g->look_head = on ? clamp01(pf(r, in, "HeadWeight", 0.66f) * w) : 0;
                g->look_eyes = on ? clamp01(pf(r, in, "EyesWeight", 0.33f) * w) : 0;
            } else if (json_get(in, "SmoothTime")) {
                float s = pf(r, in, "SmoothTime", 0.4f) / 10;
                if (str_ifind(name, "ROTATION")) g->smooth_turn = g->smooth_eyes = s; // eyes are bones there too
                else if (str_ifind(name, "POSITION")) g->smooth_move = s;
                else if (str_ifind(name, "BLENDSHAPE")) g->smooth_shape = s;
            }
        }
    }
}

typedef struct Place { vec3 pos, rot, scale; } Place;
static Place read_place(Reader* r, const Json* in) {
    const Json* t = port(r, in, "Transform");
    const Json* d = sub(t);
    Place p;
    p.pos = d ? pv(r, d, "Position", v3(0, 0, 0)) : vec_of(json_get(t, "Position"), v3(0, 0, 0));
    p.rot = d ? pv(r, d, "Rotation", v3(0, 0, 0)) : vec_of(json_get(t, "Rotation"), v3(0, 0, 0));
    p.scale = d ? pv(r, d, "Scale", v3(1, 1, 1)) : vec_of(json_get(t, "Scale"), v3(1, 1, 1));
    return p;
}

bool warudo_import_scene(const char* root, const char* scene, Config* cfg, WarudoScene* out, char* err, size_t err_cap) {
    char path[1400];
    size_t size;
    memset(out, 0, sizeof *out);
    str_format(path, sizeof path, "%s/Scenes/%s", root, scene);
    char* text = (char*)file_read(path, &size);
    if (!text) { str_format(err, err_cap, "cannot open %s", path); return false; }
    Json* top = json_parse(text, size, err, err_cap);
    free(text);
    if (!top) return false;
    Reader* r = XNEW(Reader);
    RigSettings* g = &cfg->rig;
    const Json* assets = json_get(top, "assets");
    const Json *ch = NULL, *tr = NULL, *cam = NULL, *light = NULL, *env = NULL;
    for (int i = 0; i < json_len(assets); i++) {
        const Json *a = json_at(assets, i), *in = sub(a);
        if (!json_bool(a, "active", true) || (json_get(in, "Enabled") && !pb(r, in, "Enabled", true))) continue;
        if (!ch && json_get(in, "AdditionalBoneOffsets") && json_get(in, "Source")) ch = in;
        else if (!tr && json_get(in, "HeadMovementIntensity") && json_get(in, "PendulumPhysics")) tr = in;
        else if (!cam && json_get(in, "FieldOfView") && json_get(in, "Transform")) cam = in;
        else if (!light && json_get(in, "ShadowBias") && json_get(in, "Intensity")) light = in;
        else if (!env && json_get(in, "EnvironmentLightingSource")) env = in;
    }
    if (!ch && !tr) { str_format(err, err_cap, "there is no character or tracker in it"); json_free(top); free(r); return false; }

    char note[512] = "";
    Place body = {{0, 0, 0}, {0, 0, 0}, {1, 1, 1}};
    if (ch) {
        const Json* src = port(r, ch, "Source");
        const char* s = src && src->type == JSON_STRING ? src->str : "";
        const char* data = strstr(s, "://data/");
        if (data) str_format(out->character, sizeof out->character, "%s/%s", root, data + 8);
        body = read_place(r, ch);
        for (int i = 0; i < HB_COUNT; i++) g->pose.bone_offset[i] = v3(0, 0, 0);
        const Json* off = port(r, ch, "AdditionalBoneOffsets");
        for (int i = 0; i < json_len(off); i++) {
            const Json* e = sub(json_at(off, i));
            int b = pe(r, e, "Bone", -1);
            if (b >= 0 && b < HB_COUNT) g->pose.bone_offset[b] = v3_add(g->pose.bone_offset[b], pv(r, e, "RotationOffset", v3(0, 0, 0)));
        }
        g->scale = clampf(body.scale.y, 0.01f, 100);
        g->position = v3(0, 0, 0); // the avatar stays at the origin, the camera is moved to match
        g->turn = 0;
        str_copy(note, sizeof note, "avatar, pose");
    }
    if (tr) {
        read_tracker(r, tr, g);
        size_t n = strlen(note);
        str_format(note + n, sizeof note - n, "%stracking curves, %d pendulums", n ? ", " : "", g->pendulum_count);
        const Json* c = port(r, tr, "InputCameraName");
        if (c && c->type == JSON_STRING && *c->str) { str_copy(cfg->camera, sizeof cfg->camera, c->str); n = strlen(note); str_format(note + n, sizeof note - n, ", camera \"%s\"", c->str); }
    }
    read_graphs(r, json_get(top, "graphs"), g);
    if (cam) {
        Place p = read_place(r, cam);
        quat inv = q_conj(q_euler(v3(0, body.rot.y, 0)));
        out->has_camera = true;
        out->cam_pos = q_rot(inv, v3_sub(p.pos, body.pos));
        out->cam_rot = q_mul(inv, q_euler(p.rot));
        out->cam_fov = clampf(pf(r, cam, "FieldOfView", 35), 5, 120);
        cfg->render.brightness = clampf(pf(r, cam, "Brightness", 1), 0.3f, 2);
        cfg->render.contrast = clampf(pf(r, cam, "Contrast", 1), 0.3f, 2);
        cfg->render.bloom = pb(r, cam, "EnableBloom", false);
        if (pb(r, cam, "TransparentBackground", false)) cfg->render.bg_type = BG_TRANSPARENT;
        else if (pb(r, cam, "UseChromaKey", false)) {
            const Json* c = port(r, cam, "ChromaKeyColor");
            cfg->render.bg_type = BG_COLOR;
            cfg->render.bg_color = v3(json_f(c, "r", 0), json_f(c, "g", 1), json_f(c, "b", 0));
        }
        if (pb(r, cam, "SpoutOutput", false)) cfg->spout = true;
        size_t n = strlen(note);
        str_format(note + n, sizeof note - n, ", view");
    }
    if (light) { // only where it comes from: its strength was tuned together with a room that is not here
        vec3 e = read_place(r, light).rot;
        vec3 d = v3_mul(q_rot(q_euler(v3_sub(e, v3(0, body.rot.y, 0))), v3(0, 0, 1)), -1);
        cfg->render.light_yaw = atan2f(d.x, d.z) * RAD2DEG;
        cfg->render.light_pitch = clampf(asinf(clampf(d.y, -1, 1)) * RAD2DEG, -80, 80);
    }
    if (env && json_get(json_get(env, "Source"), "value")) {
        const Json* s = port(r, env, "Source");
        if (s && s->type == JSON_STRING && *s->str) log_line("Warudo: the room %s stays behind, only characters are supported", path_base(s->str));
    }
    str_copy(out->note, sizeof out->note, note);
    for (int i = 0; i < r->count; i++) json_free(r->docs[i]);
    free(r);
    json_free(top);
    return true;
}

// ---- finding it ---------------------------------------------------------------------------------------
static void each_scene(const char* n, bool dir, void* user) {
    WarudoFind* f = (WarudoFind*)user;
    if (!dir && str_iends(n, ".json") && f->scene_count < ARRAY_LEN(f->scenes)) str_copy(f->scenes[f->scene_count++], sizeof f->scenes[0], n);
}
static void each_character(const char* n, bool dir, void* user) {
    WarudoFind* f = (WarudoFind*)user;
    if (!dir && (str_iends(n, ".warudo") || str_iends(n, ".vrm")) && f->character_count < ARRAY_LEN(f->characters)) str_copy(f->characters[f->character_count++], sizeof f->characters[0], n);
}
void warudo_find(WarudoFind* f) {
    char p[1400];
    memset(f, 0, sizeof *f);
    f->present = platform_find_warudo(f->root, sizeof f->root);
    if (!f->present) return;
    str_format(p, sizeof p, "%s/Scenes", f->root);
    platform_list_dir(p, each_scene, f);
    str_format(p, sizeof p, "%s/Characters", f->root);
    platform_list_dir(p, each_character, f);
    log_line("Warudo found: %d scenes, %d characters", f->scene_count, f->character_count);
}
