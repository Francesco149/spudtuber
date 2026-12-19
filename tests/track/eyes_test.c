// eyes_test.c - how calm and how quick the avatar's eyes are. Plays a .y4m of a face through the tracker and the rig at
// 60 frames a second, once as it is and once with the grain of a cheap webcam, and prints for the eye bones:
//   shake   degrees (rms) around the path averaged over a quarter of a second
//   turns   changes of direction a second that are big enough to see
//   glance  milliseconds until the eyes have made 80% of a sudden look to the side
//   blink   how far the lids close in a quick blink of five camera pictures
// The "plain" line is the simple recipe other apps use (12 degrees, one 0.06 s damper), for comparison.
//   eyes_test face.spud avatar.glb face.y4m
#include "../../src/rig.h"
#include "../../src/track/face_track.h"

static uint32_t seed = 7;
static float noise(void) { // roughly normal, sigma 1
    float s = 0;
    for (int i = 0; i < 6; i++) { seed = seed * 1664525u + 1013904223u; s += (float)(seed >> 8) / 16777216.0f; }
    return (s - 3) * 1.414f;
}
static uint8_t u8(float v) { return (uint8_t)clampf(v + 0.5f, 0, 255); }

static int track(const uint8_t* blob, size_t blob_size, const uint8_t* y4m, size_t size, float grain, TrackFrame* out, int cap) {
    int w = 0, h = 0, n = 0;
    char err[200];
    sscanf((const char*)y4m, "YUV4MPEG2 W%d H%d", &w, &h);
    const uint8_t *p = memchr(y4m, '\n', size), *end = y4m + size;
    if (!p || w < 16 || h < 16) return 0;
    p++;
    FaceTracker* ft = face_tracker_create(blob, blob_size, 1, err, sizeof err);
    if (!ft) { printf("%s\n", err); return 0; }
    uint8_t* rgb = xmalloc((size_t)(w * h * 3));
    static float gauss[65536];
    for (int i = 0; i < 65536; i++) gauss[i] = noise();
    size_t luma = (size_t)(w * h), frame = luma * 3 / 2;
    while (n < cap && (size_t)(end - p) > frame + 6) {
        p = memchr(p, '\n', 64);
        if (!p) break;
        p++;
        uint32_t at = seed = seed * 1664525u + 1013904223u;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                at = at * 5 + 1;
                int c = (y / 2) * (w / 2) + x / 2;
                float l = p[y * w + x] + grain * gauss[at >> 16], cb = p[luma + (size_t)c] - 128.0f, cr = p[luma + luma / 4 + (size_t)c] - 128.0f;
                uint8_t* d = rgb + (y * w + x) * 3;
                d[0] = u8(l + 1.402f * cr); d[1] = u8(l - 0.344f * cb - 0.714f * cr); d[2] = u8(l + 1.772f * cb);
            }
        p += frame;
        static FaceResult r;
        TrackFrame* f = &out[n];
        memset(f, 0, sizeof *f);
        f->tracked = face_tracker_process(ft, rgb, w, h, w * 3, 3, false, n / 30.0, &r);
        f->head_rot = q_id(); // the head stays still here: this is about the eyes
        f->head_pos = v3(0, 0, -0.5f);
        memcpy(f->shape, r.blendshapes, sizeof f->shape);
        n++;
    }
    free(rgb);
    face_tracker_destroy(ft);
    return n;
}
typedef struct Score { float shake, turns; } Score;
static Score score(const vec2* g, int n) {
    double sum = 0;
    int turns = 0, half = 7, count = 0;
    vec2 low = g[0];
    int dir = 0;
    for (int i = half; i < n - half; i++) {
        vec2 m = {0, 0};
        for (int k = -half; k <= half; k++) { m.x += g[i + k].x; m.y += g[i + k].y; }
        m.x /= (float)(2 * half + 1); m.y /= (float)(2 * half + 1);
        sum += (g[i].x - m.x) * (g[i].x - m.x) + (g[i].y - m.y) * (g[i].y - m.y);
        count++;
        float d = g[i].y - low.y; // sideways, where it shows most
        if (dir >= 0 ? d < -0.3f : d > 0.3f) { turns++; dir = dir >= 0 ? -1 : 1; low = g[i]; }
        else if (dir >= 0 ? d > 0 : d < 0) low = g[i];
    }
    return (Score){sqrtf((float)(sum / maxi(count, 1))), (float)turns / ((float)count / 60)};
}
static vec2 eye_angles(const Avatar* a, const Pose* p) {
    int e = a->human[HB_L_EYE], h = a->human[HB_HEAD];
    vec3 v = q_to_euler(q_mul(q_conj(p->world_r[h]), p->world_r[e]));
    return (vec2){v.x, v.y};
}
int main(int argc, char** argv) {
    if (argc < 4) return 2;
    size_t bn, yn;
    uint8_t *blob = file_read(argv[1], &bn), *y4m = file_read(argv[3], &yn);
    char err[200];
    Avatar* a = avatar_load(argv[2], err, sizeof err);
    if (!blob || !y4m || !a || a->human[HB_L_EYE] < 0) { printf("cannot open the files, or the avatar has no eye bones\n"); return 2; }
    RigSettings s;
    rig_settings_default(&s);
    s.look_head = s.look_eyes = s.idle = 0;
    static TrackFrame in[2000];
    static vec2 ours[4000], plain[4000];
    for (int round = 0; round < 2; round++) {
        int n = track(blob, bn, y4m, yn, round ? 9.0f : 0.0f, in, 2000);
        Rig* r = rig_create(a);
        Pose* p = pose_create(a);
        vec2 at = {0, 0}, vel = {0, 0};
        for (int i = 0; i < n * 2; i++) {
            const TrackFrame* t = &in[i / 2];
            rig_update(r, t, &s, v3(0, 1, 2), 1 / 60.0f, p);
            ours[i] = eye_angles(a, p);
            const float* c = t->shape;
            float k = a->eye_range.y > 0 && a->eye_range.y < 12 ? a->eye_range.y / 2 : 6; // on the same scale as this avatar
            float gx = (c[FS_LOOK_DOWN_L] - c[FS_LOOK_UP_L] + c[FS_LOOK_DOWN_R] - c[FS_LOOK_UP_R]) * k, gy = (c[FS_LOOK_IN_L] - c[FS_LOOK_OUT_L] + c[FS_LOOK_OUT_R] - c[FS_LOOK_IN_R]) * k;
            at.x = smooth_damp(at.x, gx, &vel.x, 0.06f, 1 / 60.0f);
            at.y = smooth_damp(at.y, gy, &vel.y, 0.06f, 1 / 60.0f);
            plain[i] = at;
        }
        int skip = 120; // the neutral position is found in the first two seconds
        Score x = score(ours + skip, n * 2 - skip), y = score(plain + skip, n * 2 - skip);
        printf("%-12s ours: shake %.3f deg, %.1f turns a second    plain: shake %.3f deg, %.1f turns a second\n", round ? "with grain" : "clean", x.shake, x.turns, y.shake, y.turns);
        pose_free(p);
        rig_free(r);
    }
    Rig* r = rig_create(a); // a glance to the side
    Pose* p = pose_create(a);
    TrackFrame t = {.tracked = true, .head_rot = q_id()};
    for (int i = 0; i < 240; i++) rig_update(r, &t, &s, v3(0, 1, 2), 1 / 60.0f, p);
    t.shape[FS_LOOK_IN_L] = t.shape[FS_LOOK_OUT_R] = 0.6f;
    static vec2 g[120];
    for (int i = 0; i < 120; i++) { rig_update(r, &t, &s, v3(0, 1, 2), 1 / 60.0f, p); g[i] = eye_angles(a, p); }
    int k = 0;
    while (k < 119 && fabsf(g[k].y) < fabsf(g[119].y) * 0.8f) k++;
    static const float lid[5] = {0.35f, 0.75f, 0.8f, 0.5f, 0.1f};
    float shut = 0;
    for (int i = 0; i < 60; i++) { t.shape[FS_BLINK_L] = t.shape[FS_BLINK_R] = i < 10 ? lid[i / 2] : 0.1f; rig_update(r, &t, &s, v3(0, 1, 2), 1 / 60.0f, p); shut = maxf(shut, rig_shapes(r)[FS_BLINK_L]); }
    printf("glance: %.1f degrees, 80%% after %.0f ms    blink: %.0f%% closed\n", g[119].y, (k + 1) * 1000 / 60.0, shut * 100);
    return 0;
}
