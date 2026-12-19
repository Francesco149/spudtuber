// core_test.c - math, JSON, settings, pendulums, cloth and rig on the built-in avatar, and a glTF fuzzer.
// Run through tests/run.sh, which builds it with the address and undefined behaviour sanitizers.
#include "cloth.h"
#include "config.h"
#include "json.h"
#include "rig.h"

static int failed;
#define CHECK(c, ...) do { if (!(c)) { failed++; printf("FAILED %s:%d %s: ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); putchar('\n'); } } while (0)
static uint32_t seed = 1;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static float rf(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() >> 8) / 16777216.0f; }

static void test_math(void) {
    for (int i = 0; i < 2000; i++) {
        vec3 e = v3(rf(-88, 88), rf(-179, 179), rf(-179, 179)), b = q_to_euler(q_euler(e));
        quat d = q_mul(q_euler(b), q_conj(q_euler(e)));
        CHECK(fabsf(d.w) > 0.99999f, "euler %g %g %g", e.x, e.y, e.z);
        mat4 m = m4_trs(v3(rf(-5, 5), rf(-5, 5), rf(-5, 5)), q_euler(e), v3(rf(0.1f, 3), rf(0.1f, 3), rf(0.1f, 3))), u = m4_mul(m, m4_inv_affine(m));
        for (int k = 0; k < 16; k++) CHECK(fabsf(u.m[k] - (k % 5 == 0)) < 1e-3f, "inverse");
    }
    vec3 f = q_rot(q_euler(v3(90, 0, 0)), v3(0, 0, 1)); // Unity: +90 about x looks down
    CHECK(f.y < -0.999f, "x rotation %g", f.y);
    f = q_rot(q_euler(v3(0, 90, 0)), v3(0, 0, 1)); // +90 about y looks to +x
    CHECK(f.x > 0.999f, "y rotation %g", f.x);
}
static void test_json(void) {
    static const char* const bad[] = {"", "{", "[1,", "{\"a\" 1}", "\"", "{\"a\":}", "tru", "[1 2]", "\"\\u12", "-"};
    for (int i = 0; i < ARRAY_LEN(bad); i++) { Json* j = json_parse(bad[i], strlen(bad[i]), NULL, 0); CHECK(!j, "accepted %s", bad[i]); json_free(j); }
    const char* t = "{\"a\": [1, -2.5e2, true, null, \"\\u3042\\n\"], \"b\": {\"c\": 0.125}}";
    Json* j = json_parse(t, strlen(t), NULL, 0);
    CHECK(j && json_num(json_at(json_get(j, "a"), 1), 0) == -250 && json_f(json_get(j, "b"), "c", 0) == 0.125f && !strcmp(json_at(json_get(j, "a"), 4)->str, "\xE3\x81\x82\n"), "values");
    json_free(j);
    char* deep = XNEW_N(char, 100000);
    memset(deep, '[', 99999);
    CHECK(!json_parse(deep, 99999, NULL, 0), "bottomless nesting");
    free(deep);
}
static void test_config(void) {
    Config *a = XNEW(Config), *b = XNEW(Config);
    config_default(a);
    a->rig.pose.bone_offset[HB_HEAD] = v3(1, 2, 3);
    a->rig.curve[FS_JAW_OPEN] = (ShapeCurve){0.1f, 0.9f, 0, 1};
    a->rig.mirror = false;
    str_copy(a->camera, sizeof a->camera, "A \"quoted\" \\ camera \xE3\x82\xAB");
    config_default(b);
    char *t = config_to_json(a), *u;
    CHECK(config_from_json(b, t, strlen(t)), "own output");
    u = config_to_json(b);
    CHECK(!strcmp(t, u), "settings change when saved and loaded");
    CHECK(!strcmp(a->camera, b->camera), "camera name");
    free(u);
    size_t n;
    // each avatar keeps its own pose, also in the file
    a->rig.pose.arm_angle = 33;
    config_switch_avatar(a, "avatars/b.vrm");
    CHECK(a->rig.pose.arm_angle != 33 && a->rig.pose.bone_offset[HB_HEAD].x == 0, "a new avatar starts with the default pose");
    a->rig.pose.arm_angle = 44;
    free(t);
    t = config_to_json(a);
    config_default(b);
    CHECK(config_from_json(b, t, strlen(t)) && b->pose_count == 1 && b->rig.pose.arm_angle == 44, "poses in the file");
    config_switch_avatar(b, "");
    CHECK(b->rig.pose.arm_angle == 33 && b->rig.pose.bone_offset[HB_HEAD].y == 2 && b->pose_count == 1, "the first avatar's pose comes back");
    for (int i = 0; i < 100; i++) { char n[32]; str_format(n, sizeof n, "avatars/%d.vrm", i); config_switch_avatar(b, n); }
    CHECK(b->pose_count == MAX_POSES, "%d poses", b->pose_count);
    // files from before version 2 hold the old defaults, not choices
    static const char* const old = "{\"preview\": 1, \"motion\": {\"mirror\": 0, \"arm_angle\": 72, \"elbow_bend\": 40, \"idle\": 0.3}, \"bone_offsets\": {\"Head\": [1, 2, 3]}}";
    config_default(b);
    float arms = b->rig.pose.arm_angle;
    CHECK(config_from_json(b, old, strlen(old)), "old file");
    CHECK(b->rig.mirror && !b->preview && b->rig.pose.arm_angle == arms && b->rig.pose.elbow_bend == 40 && b->rig.idle == 0.3f && b->rig.pose.bone_offset[HB_HEAD].z == 3, "old file's values");
    n = strlen(t);
    for (int i = 0; i < 3000; i++) { // a damaged file may lose settings but must not break anything
        char* c = xstrdup(t);
        for (int k = 0; k < 4; k++) c[rnd() % n] = (char)(rnd() % 96 + 32);
        config_default(b);
        config_from_json(b, c, n);
        CHECK(isfinite(b->render.scale) && b->render.scale > 0 && b->rig.pendulum_count <= MAX_PENDULUMS, "bad values");
        free(c);
    }
    free(t); free(a); free(b);
}
static void test_pendulum(void) {
    PendArm arm[PEND_MAX_ARMS];
    for (int round = 0; round < 300; round++) { // any setting the sliders allow stays finite at any frame rate
        Pendulum p;
        pendulum_reset(&p, 0);
        int n = 1 + (int)(rnd() % PEND_MAX_ARMS);
        for (int i = 0; i < n; i++) arm[i] = (PendArm){rf(0.5f, 20), rf(0.01f, 10), rf(0, 10), rf(0, 100), rf(0, 100), rf(0, 2)};
        float smooth = rf(0, 0.1f);
        for (int i = 0; i < 200; i++) { float x = pendulum_step(&p, arm, n, rf(-20, 20), smooth, rf(0.001f, 0.1f)); CHECK(isfinite(x) && fabsf(x) < 60, "%g", x); }
    }
}
static void test_motion(const char* path) {
    char err[200];
    Avatar* a = avatar_load(path, err, sizeof err);
    CHECK(a, "%s", err);
    if (!a) return;
    Pose* p = pose_create(a);
    Rig* r = rig_create(a);
    ClothSim* c = cloth_create(a);
    Config* s = XNEW(Config);
    config_default(s);
    CHECK(rig_has_vowels(r), "mouth");
    TrackFrame t = {0};
    t.head_rot = q_id();
    vec3* last = XNEW_N(vec3, a->node_count);
    for (int fps = 20; fps <= 144; fps += 31) { // violent motion, then rest: everything finite, then still
        float worst = 0;
        for (int i = 0; i < fps * 6; i++) {
            bool rest = i > fps * 3;
            t.tracked = rest || i % 50 < 40;
            t.head_rot = rest ? q_id() : q_euler(v3(rf(-60, 60), rf(-80, 80), rf(-50, 50)));
            t.head_pos = rest ? v3(0, 0, -0.5f) : v3(rf(-1, 1), rf(-1, 1), rf(-2, 0));
            for (int k = 0; k < FS_COUNT; k++) t.shape[k] = rest ? 0 : rf(0, 1);
            for (int k = 0; k < 5; k++) t.vowel[k] = rest ? 0 : rf(0, 1);
            s->rig.idle = 0;
            s->rig.auto_blink = false;
            rig_update(r, &t, &s->rig, v3(0, 1, 2), 1.0f / (float)fps, p);
            cloth_update(c, p, &s->cloth, 1.0f / (float)fps);
            for (int k = 0; k < a->node_count; k++) {
                vec3 x = v3(p->world[k].m[12], p->world[k].m[13], p->world[k].m[14]);
                CHECK(isfinite(x.x + x.y + x.z) && v3_len(x) < 50, "node %s at %d fps", a->nodes[k].name, fps);
                if (i > fps * 5) worst = maxf(worst, v3_len(v3_sub(x, last[k])));
                last[k] = x;
            }
            for (int m = 0; m < a->mesh_count; m++) for (int k = 0; k < a->meshes[m].morph_count; k++) CHECK(p->morph[m][k] >= 0 && p->morph[m][k] <= 1, "shape out of range");
        }
        CHECK(worst < 0.0015f, "still moving %.2f mm a frame at rest, %d fps", worst * 1000, fps);
    }
    free(last); free(s);
    cloth_free(c); rig_free(r); pose_free(p); avatar_free(a);
}
static vec3 bone_at(const Avatar* a, const Pose* p, int b) { const float* m = p->world[a->human[b]].m; return v3(m[12], m[13], m[14]); }
static void run_rig(Rig* r, const TrackFrame* t, const RigSettings* s, Pose* p, float seconds) { for (int i = 0; i < (int)(seconds * 60); i++) rig_update(r, t, s, v3(0, 0.7f, 3), 1 / 60.0f, p); }
static void test_behaviour(const char* path) { // eyes, mirror, feet, arms
    char err[200];
    Avatar* a = avatar_load(path, err, sizeof err);
    if (!a) return;
    CHECK(a->eye_range.x > 1 && a->eye_range.y > 1 && a->eye_range.y < 12, "eye range %g %g", a->eye_range.x, a->eye_range.y);
    Config* c = XNEW(Config);
    config_default(c);
    RigSettings* s = &c->rig;
    CHECK(s->mirror && !s->plant_feet && !c->preview, "defaults");
    s->idle = s->look_head = s->look_eyes = s->pendulum_amount = 0;
    Pose* p = pose_create(a);
    for (int mirror = 0; mirror < 2; mirror++) {
        Rig* r = rig_create(a);
        TrackFrame t = {.tracked = true, .head_rot = q_id(), .head_pos = {0, 0, -0.5f}};
        s->mirror = mirror;
        t.shape[FS_LOOK_DOWN_L] = t.shape[FS_LOOK_DOWN_R] = 0.3f; // a camera above the screen
        run_rig(r, &t, s, p, 3);
        quat head = p->world_r[a->human[HB_HEAD]];
        vec3 e = q_to_euler(q_mul(q_conj(head), p->world_r[a->human[HB_L_EYE]]));
        CHECK(v3_len(e) < 0.05f, "looking at the screen is looking ahead, not %g %g", e.x, e.y);
        vec3 feet = bone_at(a, p, HB_L_FOOT), hips = bone_at(a, p, HB_HIPS);
        t.shape[FS_LOOK_OUT_R] = t.shape[FS_LOOK_IN_L] = 5; // the person looks to their right, further than anybody can
        t.head_pos.x = 0.1f;                                  // and moves there
        t.head_pos.y = 0.05f;
        run_rig(r, &t, s, p, 3);
        e = q_to_euler(q_mul(q_conj(p->world_r[a->human[HB_HEAD]]), p->world_r[a->human[HB_L_EYE]]));
        float side = mirror ? -1.0f : 1.0f;
        CHECK(e.y * side > a->eye_range.y * 0.9f && e.y * side < a->eye_range.y * 1.01f, "eyes at %g of %g degrees", e.y, a->eye_range.y);
        vec3 df = v3_sub(bone_at(a, p, HB_L_FOOT), feet), dh = v3_sub(bone_at(a, p, HB_HIPS), hips);
        CHECK(dh.x * side > 0.01f && dh.y > 0.005f && fabsf(df.x - dh.x) < 0.004f && fabsf(df.y - dh.y) < 0.004f, "loose feet go along: hips %g %g, feet %g %g", dh.x, dh.y, df.x, df.y);
        s->plant_feet = true;
        s->slide = 0;
        run_rig(r, &t, s, p, 3);
        df = v3_sub(bone_at(a, p, HB_L_FOOT), feet);
        CHECK(v3_len(df) < 0.004f, "planted feet moved %g mm", v3_len(df) * 1000);
        s->plant_feet = false;
        s->slide = 0.25f;
        t = (TrackFrame){.tracked = true, .head_rot = q_id(), .head_pos = {0, 0, -0.5f}};
        for (int i = 0; i < POSE_PRESETS; i++) { // every pose on both sides, and the arms stay out of the potato
            pose_preset(&s->pose, i);
            s->pose.uneven = s->pose.weight = 0;
            run_rig(r, &t, s, p, 0.2f);
            vec3 l = bone_at(a, p, HB_L_HAND), h = bone_at(a, p, HB_R_HAND);
            CHECK(fabsf(l.x + h.x) < 0.02f && fabsf(l.y - h.y) < 0.01f && fabsf(l.z - h.z) < 0.02f, "pose %d is not even", i);
            CHECK(rig_arm_angle(r) <= s->pose.arm_angle && h.x > 0.24f, "pose %d: a hand inside the body, %g", i, h.x);
        }
        pose_preset(&s->pose, 0);
        rig_free(r);
    }
    pose_free(p); avatar_free(a); free(c);
}
static void test_steady(const char* path) { // a tracker that loses a turned face, or finds nonsense, must not show
    char err[200];
    Avatar* a = avatar_load(path, err, sizeof err);
    if (!a) return;
    Config* c = XNEW(Config);
    config_default(c);
    RigSettings* s = &c->rig;
    s->mirror = s->auto_blink = false;
    s->idle = s->look_head = s->look_eyes = 0;
    s->blink_gain = 5; // as some people need it: a small change of the tracker's value is the whole way
    Rig* r = rig_create(a);
    Pose* p = pose_create(a);
    TrackFrame t = {.tracked = true, .head_rot = q_id(), .head_pos = {0, 0, -0.5f}}, none = {.head_rot = q_id()}, wild;
    run_rig(r, &t, s, p, 2);
    static const float lid[5] = {0.35f, 0.75f, 0.8f, 0.5f, 0.1f}; // a quick blink, five pictures
    float shut = 0;
    for (int i = 0; i < 5; i++) { t.shape[FS_BLINK_L] = t.shape[FS_BLINK_R] = lid[i]; run_rig(r, &t, s, p, 0.034f); shut = maxf(shut, rig_shapes(r)[FS_BLINK_L]); }
    run_rig(r, &t, s, p, 0.3f);
    CHECK(shut > 0.95f && rig_shapes(r)[FS_BLINK_L] < 0.05f, "a quick blink closes to %g and opens to %g", shut, rig_shapes(r)[FS_BLINK_L]);
    t.head_rot = q_euler(v3(10, 48, 0));
    t.shape[FS_BLINK_L] = t.shape[FS_BLINK_R] = 0.7f;
    run_rig(r, &t, s, p, 2);
    vec3 e = rig_head_euler(r);
    CHECK(fabsf(e.y - 48) < 1 && rig_shapes(r)[FS_BLINK_L] > 0.95f, "turned to %g, lids at %g", e.y, rig_shapes(r)[FS_BLINK_L]);
    wild = t;
    wild.head_rot = q_euler(v3(-30, -20, 0));
    wild.shape[FS_BLINK_L] = wild.shape[FS_BLINK_R] = 0;
    float moved = 0, open = 0;
    for (int i = 0; i < 90; i++) { // every third picture is lost, now and then one is nonsense
        run_rig(r, i % 3 == 1 ? &none : i % 20 == 5 ? &wild : &t, s, p, 0.034f);
        moved = maxf(moved, v3_len(v3_sub(rig_head_euler(r), e)));
        open = maxf(open, 1 - rig_shapes(r)[FS_BLINK_L]);
    }
    CHECK(moved < 0.5f && open < 0.02f, "lost pictures move the head %g degrees and the lids %g", moved, open);
    float lo = 1, hi = 0;
    for (int i = 0; i < 120; i++) { // half closed, where the gain makes the most of the noise; the far eye says something else every time
        t.shape[FS_BLINK_L] = 0.27f + rf(-0.03f, 0.03f);
        t.shape[FS_BLINK_R] = rf(0, 0.8f);
        run_rig(r, &t, s, p, 0.034f);
        if (i > 30) { lo = minf(lo, rig_shapes(r)[FS_BLINK_L]); hi = maxf(hi, rig_shapes(r)[FS_BLINK_L]); }
    }
    CHECK(hi - lo < 0.3f, "lids tremble between %g and %g", lo, hi);
    run_rig(r, &wild, s, p, 1); // it stays there: so it was true
    CHECK(fabsf(rig_head_euler(r).y + 20) < 2, "followed to %g", rig_head_euler(r).y);
    run_rig(r, &none, s, p, 5); // gone for good
    CHECK(v3_len(rig_head_euler(r)) < 0.5f && rig_presence(r) < 0.05f, "nobody there, head at %g", rig_head_euler(r).y);
    rig_free(r); pose_free(p); avatar_free(a); free(c);
}
static void test_legs(const char* path) { // loose legs trail, rigid ones never leave their place under the hips
    char err[200];
    Avatar* a = avatar_load(path, err, sizeof err);
    if (!a) return;
    Config* c = XNEW(Config);
    float lag[3];
    for (int i = 0; i < 3; i++) {
        config_default(c);
        c->rig.leg_trail = (float)i; // the sway of the resting body stays on: it must not move rigid legs either
        Rig* r = rig_create(a);
        Pose* p = pose_create(a);
        TrackFrame t = {.tracked = true, .head_rot = q_id(), .head_pos = {0, 0, -0.5f}};
        run_rig(r, &t, &c->rig, p, 3);
        float start = bone_at(a, p, HB_L_FOOT).x - bone_at(a, p, HB_HIPS).x;
        lag[i] = 0;
        for (int k = 0; k < 240; k++) {
            t.head_pos = v3(0.12f * sinf((float)k * 0.08f), 0.04f * sinf((float)k * 0.13f), -0.5f);
            rig_update(r, &t, &c->rig, v3(0, 0.7f, 3), 1 / 60.0f, p);
            lag[i] = maxf(lag[i], fabsf(bone_at(a, p, HB_L_FOOT).x - bone_at(a, p, HB_HIPS).x - start));
        }
        pose_free(p); rig_free(r);
    }
    CHECK(lag[0] < 1e-4f && lag[1] > 0.005f && lag[2] > lag[1] * 1.2f, "legs lag by %.2f, %.2f, %.2f mm", lag[0] * 1000, lag[1] * 1000, lag[2] * 1000);
    printf("legs at 0, 100 and 200%%: %.1f, %.1f and %.1f mm behind at most\n", lag[0] * 1000, lag[1] * 1000, lag[2] * 1000);
    avatar_free(a); free(c);
}
static void test_pins(const char* path) { // bones the avatar's maker pinned, switched off or left out do not swing; the others do
    char err[200];
    Avatar* a = avatar_load(path, err, sizeof err);
    if (!a || !a->cloth_count) { CHECK(false, "no cloth to test with"); return; }
    Pose* rest = pose_create(a);
    static const char* const names[] = {"sprout1", "sprout2", "leaf_l1", "leaf_l2", "leaf_l3", "leaf_r1", "leaf_r2", "leaf_r3"};
    static const uint8_t paint[] = {AV_PAINT_FIXED, AV_PAINT_FIXED, AV_PAINT_FIXED, AV_PAINT_MOVE, AV_PAINT_MOVE, AV_PAINT_MOVE, AV_PAINT_MOVE, AV_PAINT_MOVE};
    enum { N = 8, SKIPPED = 6 };                            // leaf_r2 is skipped, and leaf_r3 with it
    for (int i = 1; i < a->cloth_count; i++) a->cloths[i].enabled = false;
    AvCloth* c = &a->cloths[0];
    c->type = AV_CLOTH_BONE;
    c->joint_count = c->root_count = c->skip_count = 0;
    free(c->roots); free(c->paint_pos); free(c->paint_attr); free(c->skip);
    c->roots = XNEW_N(int, 1); c->skip = XNEW_N(int, 1); c->paint_pos = XNEW_N(vec3, N); c->paint_attr = XNEW_N(uint8_t, N);
    int node[N];
    for (int i = 0; i < N; i++) {
        node[i] = avatar_find_node(a, names[i]);
        CHECK(node[i] >= 0, "%s", names[i]);
        c->paint_pos[i] = m4_point(&rest->world[node[i]], v3(0, 0, 0));
        c->paint_attr[i] = paint[i];
    }
    c->roots[c->root_count++] = node[0];
    c->skip[c->skip_count++] = node[SKIPPED];
    c->paint_count = N;
    c->gravity = 5; c->gravity_dir = v3(0, -1, 0);
    c->distance_stiffness = av_curve_const(1); c->angle_restore = av_curve_const(0.2f); c->use_angle_restore = true; c->damping = av_curve_const(0.05f);
    c->blend = c->world_inertia = c->local_inertia = 1; c->rotational_interpolation = c->root_rotation = 0.5f; c->tether_compression = 0.4f;
    c->move_speed_limit = c->rot_speed_limit = c->local_move_limit = c->local_rot_limit = -1; c->common_depth = true; c->collision_mode = 0;
    Pose* p = pose_create(a);
    ClothSim* sim = cloth_create(a);
    ClothSettings set = {.enabled = true, .amount = 1, .stiffness = 1, .damping = 1, .gravity = 1, .hz = 90};
    float moved[N] = {0};
    for (int i = 0; i < 240; i++) {
        pose_reset(p);
        p->r[a->human[HB_HEAD]] = q_mul(p->r[a->human[HB_HEAD]], q_euler(v3(20 * sinf((float)i * 0.15f), 30 * sinf((float)i * 0.1f), 0)));
        pose_update_world(p, 0);
        vec3 want[N];
        for (int k = 0; k < N; k++) want[k] = m4_point(&p->world[node[k]], v3(0, 0, 0));
        cloth_update(sim, p, &set, 1 / 60.0f);
        for (int k = 0; k < N; k++) moved[k] = maxf(moved[k], v3_len(v3_sub(m4_point(&p->world[node[k]], v3(0, 0, 0)), want[k])));
    }
    for (int k = 0; k < N; k++) {
        if (paint[k] == AV_PAINT_FIXED) CHECK(moved[k] < 1e-4f, "%s is pinned and moved %.2f mm", names[k], moved[k] * 1000);
        else if (k < SKIPPED) CHECK(moved[k] > 1e-3f, "%s should swing, moved %.2f mm", names[k], moved[k] * 1000);
        else CHECK(v3_len(v3_sub(p->t[node[k]], rest->t[node[k]])) < 1e-6f, "%s was to be left alone", names[k]);
    }
    cloth_free(sim); pose_free(p); pose_free(rest); avatar_free(a);
}
static void fuzz_gltf(const char* path, double seconds) {
    size_t n;
    uint8_t *orig = file_read(path, &n), *d = (uint8_t*)xmalloc(n);
    double end = time_now() + seconds, slow = 0;
    int rounds = 0, opened = 0;
    uint32_t json_len;
    memcpy(&json_len, orig + 12, 4);
    while (time_now() < end) {
        memcpy(d, orig, n);
        size_t len = rnd() % 8 ? n : rnd() % n;
        int hits = 1 + (int)(rnd() % 12);
        for (int i = 0; i < hits; i++) {
            size_t at = rnd() % 10 < 8 ? 20 + rnd() % json_len : rnd() % n; // mostly the description, where the counts and offsets are
            if (rnd() % 2 && d[at] >= '0' && d[at] <= '9') d[at] = (uint8_t)('0' + rnd() % 10); else d[at] = (uint8_t)rnd();
        }
        char err[200];
        double t = time_now();
        Avatar* a = avatar_load_memory(d, len, "fuzz.vrm", err, sizeof err);
        if (a) { opened++; Pose* p = pose_create(a); Rig* r = rig_create(a); ClothSim* c = cloth_create(a); cloth_free(c); rig_free(r); pose_free(p); avatar_free(a); }
        slow = slow > time_now() - t ? slow : time_now() - t;
        rounds++;
    }
    printf("fuzzed %d files, %d still opened, slowest %.0f ms\n", rounds, opened, slow * 1000);
    CHECK(slow < 5, "a damaged file took %.1f s", slow);
    free(orig); free(d);
}
int main(int argc, char** argv) {
    const char* glb = argc > 1 ? argv[1] : "assets/spud.glb";
    test_math(); test_json(); test_config(); test_pendulum(); test_motion(glb); test_behaviour(glb); test_steady(glb); test_legs(glb); test_pins(glb);
    fuzz_gltf(glb, argc > 2 ? atof(argv[2]) : 20);
    printf(failed ? "%d checks failed\n" : "all fine\n", failed);
    return failed != 0;
}
