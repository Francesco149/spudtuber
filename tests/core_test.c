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
    a->rig.bone_offset[HB_HEAD] = v3(1, 2, 3);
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
    size_t n = strlen(t);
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
    test_math(); test_json(); test_config(); test_pendulum(); test_motion(glb);
    fuzz_gltf(glb, argc > 2 ? atof(argv[2]) : 20);
    printf(failed ? "%d checks failed\n" : "all fine\n", failed);
    return failed != 0;
}
