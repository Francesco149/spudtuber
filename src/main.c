// main.c - window, main loop, loading, input
#include "app.h"
#include "lipsync.h"
#include "sokol/sokol_app.h"
#include "sokol/sokol_gfx.h"
#include "sokol/sokol_glue.h"
#include "sokol/sokol_log.h"
#include "thread.h"
#include "track/face_track.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb/stb_image_write.h"
#include "stb/stb_image.h"
#include <stdarg.h>

#ifndef SPUD_VERSION
#define SPUD_VERSION "dev"
#endif

App app;
extern const unsigned char asset_face[], asset_potato[]; // assets.c
extern const size_t asset_face_size, asset_potato_size;

static struct {
    Thread load_thread; volatile bool load_done; char load_path[1024]; Avatar* loaded; char load_err[256];
    bool dirty; double dirty_at;
    LipSync* lips; void* mic; double mic_retry;
    RenderOutput* share; SharedOutput* shared; int share_w, share_h;
    char bg_path[1024];
    struct { double t; float x, y; int key, step; bool done; } act[24]; int act_count; double started;
    bool minimised; int view_w, view_h; double last, next_frame, fps_t, loaded_at; int slow; int fps_n; double work;
    int drag_button; bool shot_panel; FILE* film; int film_left;
    // command line
    char shot[1024]; int shot_frame, frame; double bench; double bench_start; char cli_avatar[1024], cli_scene[256], cli_camera[512], cli_config[1024]; bool temp_config; int w, h;
    double soak_at, b_track, b_cloth, b_render, b_total, b_worst; int b_n; float b_dt[1 << 15];
    RenderOutput* shot_out; char shot_path[1100];
    float pause; double part[8], part_at, cpu_at, stall_at; int stalls; // where the time of this picture went
    WarudoScene pending_scene; bool have_pending; PoseSettings pending_pose; bool have_pose;
    float demo_yaw;
} M;

void app_notice(bool bad, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(app.notice, sizeof app.notice, fmt, ap);
    va_end(ap);
    app.notice_bad = bad;
    app.notice_until = time_now() + (bad ? 12 : 5);
    log_line("%s", app.notice);
}
void app_mark_dirty(void) { M.dirty = true; M.dirty_at = time_now(); }

// ---- avatar -----------------------------------------------------------------------------------------
static void load_worker(void* arg) {
    (void)arg;
    M.loaded = *M.load_path ? avatar_load(M.load_path, M.load_err, sizeof M.load_err)
                            : avatar_load_memory(asset_potato, asset_potato_size, "Spud", M.load_err, sizeof M.load_err);
    M.load_done = true;
}
static void resolve(char* out, size_t cap, const char* path) { // relative paths live under the data folder, so the folder can move
    bool absolute = path[0] == '/' || path[0] == '\\' || (path[0] && path[1] == ':');
    if (!*path || absolute) str_copy(out, cap, path);
    else str_format(out, cap, "%s/%s", app.data_dir, path);
}
void app_load_avatar(const char* path) {
    if (app.load == LOAD_RUNNING) return;
    resolve(M.load_path, sizeof M.load_path, path);
    str_copy(app.load_name, sizeof app.load_name, *path ? path_base(path) : "Spud");
    if (app.cfg.avatar != path) config_switch_avatar(&app.cfg, path);
    if (M.have_pose) { app.cfg.rig.pose = M.pending_pose; M.have_pose = false; } // a scene from Warudo has brought one
    M.load_done = false;
    M.loaded = NULL;
    app.load = LOAD_RUNNING;
    if (!thread_start(&M.load_thread, load_worker, NULL)) { load_worker(NULL); }
    app_mark_dirty();
}
static void measure_avatar(void) {
    const Avatar* a = app.avatar;
    float top = 0, low = 1e9f;
    for (int i = 0; i < a->mesh_count; i++) {
        const AvMesh* m = &a->meshes[i];
        if (!m->visible) continue;
        for (int v = 0; v < m->vertex_count; v += 3) {
            const AvVertex* q = &m->vertices[v];
            float y = m->joint_count ? 0 : m4_point(&app.pose->world[m->node], q->pos).y;
            for (int k = 0; k < 4 && m->joint_count; k++)
                if (q->weight[k] > 0) y += q->weight[k] * m4_point(&app.pose->world[m->joints[q->joint[k]]], m4_point(&m->inv_bind[q->joint[k]], q->pos)).y;
            top = maxf(top, y);
            low = minf(low, y);
        }
    }
    vec3 head = rig_focus(app.rig);
    if (top <= head.y) top = head.y * 1.15f + 0.05f;
    float crown = top - head.y;
    float body = low < top ? top - low : crown * 4;
    app.frame_h = maxf(minf(crown * 2.9f, body * 1.12f), 0.02f);      // head and shoulders, or all of a short avatar
    app.home = v3(head.x, top + app.frame_h * 0.05f - app.frame_h * 0.5f, head.z);
}
static void apply_pending_scene(void) { // a Warudo camera, as an orbit around this avatar
    if (!M.have_pending) return;
    M.have_pending = false;
    const WarudoScene* s = &M.pending_scene;
    if (!s->has_camera) return;
    ViewSettings* v = &app.cfg.view;
    vec3 fwd = q_rot(s->cam_rot, v3(0, 0, 1)), home = v3_add(app.cfg.rig.position, q_rot(q_euler(v3(0, app.cfg.rig.turn, 0)), v3_mul(app.home, app.cfg.rig.scale)));
    float along = maxf(v3_dot(v3_sub(home, s->cam_pos), fwd), 0.05f);
    vec3 focus = v3_madd(s->cam_pos, fwd, along), e = q_to_euler(s->cam_rot);
    v->yaw = e.y - 180 - app.cfg.rig.turn;
    while (v->yaw > 180) v->yaw -= 360;
    while (v->yaw < -180) v->yaw += 360;
    v->pitch = e.x;
    v->fov = s->cam_fov;
    v->distance = along * 2 * tanf(v->fov * DEG2RAD * 0.5f) / (app.frame_h * app.cfg.rig.scale);
    v->focus = v3_mul(q_rot(q_euler(v3(0, -app.cfg.rig.turn, 0)), v3_sub(focus, home)), 1 / (app.frame_h * app.cfg.rig.scale));
    v->framed = true;
}
static void finish_load(void) {
    thread_join(&M.load_thread);
    app.load = LOAD_IDLE;
    M.loaded_at = time_now();
    if (!M.loaded) {
        app_notice(true, "Could not open %s: %s", app.load_name, M.load_err);
        if (!app.avatar && *app.cfg.avatar) app_load_avatar("");
        return;
    }
    render_set_avatar(NULL, 0);
    cloth_free(app.cloth);
    rig_free(app.rig);
    pose_free(app.pose);
    avatar_free(app.avatar);
    app.avatar = M.loaded;
    M.loaded = NULL;
    app.pose = pose_create(app.avatar);
    app.rig = rig_create(app.avatar);
    app.cloth = cloth_create(app.avatar);
    measure_avatar();
    apply_pending_scene();
    render_set_avatar(app.avatar, app.cfg.render.max_texture);
    for (int i = 0; i < app.avatar->texture_count; i++) { free(app.avatar->textures[i].data); app.avatar->textures[i].data = NULL; app.avatar->textures[i].size = 0; } // the GPU has them now
    log_line("face shapes: %d of 51 found in the avatar, %s", rig_matched_shapes(app.rig), rig_has_vowels(app.rig) ? "mouth ok" : "no mouth shapes");
}
static void each_library(const char* name, bool dir, void* user) {
    (void)user;
    if (dir || app.library_count >= ARRAY_LEN(app.library)) return;
    if (str_iends(name, ".vrm") || str_iends(name, ".glb") || str_iends(name, ".warudo")) str_copy(app.library[app.library_count++], sizeof app.library[0], name);
}
void app_scan_library(void) { app.library_count = 0; platform_list_dir(app.avatars_dir, each_library, NULL); }
void app_add_avatar(const char* path) {
    char rel[1024], full[2200];
    if (!str_iends(path, ".vrm") && !str_iends(path, ".glb") && !str_iends(path, ".warudo")) {
        if (str_iends(path, ".png") || str_iends(path, ".jpg") || str_iends(path, ".jpeg")) { str_copy(app.cfg.background, sizeof app.cfg.background, path); app.cfg.render.bg_type = BG_IMAGE; app_mark_dirty(); return; }
        app_notice(true, "%s is not an avatar (.vrm, .glb or .warudo)", path_base(path));
        return;
    }
    str_format(rel, sizeof rel, "avatars/%s", path_base(path));
    str_format(full, sizeof full, "%s/%s", app.data_dir, rel);
    platform_make_dir(app.avatars_dir);
    if (strcmp(path, full) && !platform_copy_file(path, full)) { app_load_avatar(path); return; } // no room or no permission: use it where it is
    app_scan_library();
    app_load_avatar(rel);
}

// ---- view -------------------------------------------------------------------------------------------
void app_frame_avatar(void) {
    app.cfg.view.yaw = 0; app.cfg.view.pitch = 2; app.cfg.view.distance = 1; app.cfg.view.fov = 30;
    app.cfg.view.focus = v3(0, 0, 0);
    app_mark_dirty();
}
static void update_camera(void) {
    const ViewSettings* v = &app.cfg.view;
    const RigSettings* r = &app.cfg.rig;
    float h = app.frame_h * r->scale;
    quat base = q_euler(v3(0, r->turn, 0)), rot = q_euler(v3(v->pitch, v->yaw + r->turn + 180, 0));
    vec3 focus = v3_add(r->position, q_rot(base, v3_add(v3_mul(app.home, r->scale), v3_mul(v->focus, h))));
    float d = v->distance * h / (2 * tanf(v->fov * DEG2RAD * 0.5f));
    app.cam.rot = rot;
    app.cam.eye = v3_madd(focus, q_rot(rot, v3(0, 0, 1)), -d);
    app.cam.fov_y = v->fov;
    app.cam.near_z = maxf(d * 0.02f, 0.005f);
    app.cam.far_z = d * 20 + 20;
}
void app_quality(int q) {
    int tex = app.cfg.render.max_texture;
    app.cfg.quality_auto = false;
    config_apply_quality(&app.cfg, q);
    if (tex != app.cfg.render.max_texture && app.avatar) app_load_avatar(app.cfg.avatar); // textures are only kept on the GPU
    app_mark_dirty();
}

// ---- microphone -------------------------------------------------------------------------------------
static void on_mic(const float* s, int n, int rate, void* user) { (void)user; lipsync_feed(M.lips, s, n, rate); }
void app_restart_mic(void) {
    mic_close(M.mic);
    M.mic = NULL;
    app.mic_on = false;
    M.mic_retry = 0;
    str_copy(app.mic_message, sizeof app.mic_message, "");
}
static void update_mic(double now) {
    bool want = app.cfg.rig.mouth_source != MOUTH_CAMERA && strcmp(app.cfg.mic, "off");
    if (!want) { if (M.mic) app_restart_mic(); memset(app.vowel, 0, sizeof app.vowel); app.voice = 0; return; }
    if (M.mic && !mic_alive(M.mic)) { app_restart_mic(); M.mic_retry = now + 2; }
    if (!M.mic && now >= M.mic_retry) {
        app.mic_count = mic_list(app.mics, ARRAY_LEN(app.mics));
        char err[256] = "";
        M.mic = mic_open(app.cfg.mic, on_mic, NULL, err, sizeof err);
        app.mic_on = M.mic != NULL;
        if (!M.mic) { if (strcmp(err, app.mic_message)) log_line("microphone: %s", err); str_copy(app.mic_message, sizeof app.mic_message, err); }
        M.mic_retry = now + 4;
    }
    lipsync_get(M.lips, app.vowel, &app.voice);
}

// ---- sharing and pictures ---------------------------------------------------------------------------
static void stop_sharing(void) {
    render_output_destroy(M.share);
    shared_output_destroy(M.shared);
    M.share = NULL;
    M.shared = NULL;
    app.sharing = false;
}
static void update_share(int w, int h) {
    if (!app.cfg.spout) { stop_sharing(); app.share_message[0] = 0; return; }
    if (M.share && (M.share_w != w || M.share_h != h)) stop_sharing();
    if (!M.share && !(app.share_message[0] && M.share_w == w && M.share_h == h)) {
        M.share_w = w;
        M.share_h = h;
        M.shared = shared_output_create("Spudtuber", w, h);
        if (M.shared) M.share = render_output_create(w, h);
        if (!M.share) { stop_sharing(); str_copy(app.share_message, sizeof app.share_message, "Sharing with OBS is not available on this system"); }
        else app.share_message[0] = 0;
    }
    app.sharing = M.share != NULL;
    if (!M.share) return;
    render_output_draw(M.share, &app.cfg.render, true, app.cfg.render.bg_type != BG_TRANSPARENT, NULL);
}
static void write_png(void* user, void* data, int size) { file_write((const char*)user, data, (size_t)size); }
void app_screenshot(void) {
    for (int i = 1; i < 1000; i++) { str_format(M.shot_path, sizeof M.shot_path, "%s/picture-%03d.png", app.data_dir, i); if (!file_exists(M.shot_path)) break; }
}
static void take_shot(int w, int h) { // draw now, read back after the commit
    if (!*M.shot_path && !M.film) return;
    M.shot_out = render_output_create(w, h);
    if (M.shot_out) render_output_draw(M.shot_out, &app.cfg.render, false, app.cfg.render.bg_type != BG_TRANSPARENT, M.shot_panel ? ui_draw : NULL);
}
static void save_shot(int w, int h) {
    if (!M.shot_out) { M.shot_path[0] = 0; return; }
    uint8_t* px = (uint8_t*)xmalloc((size_t)(w * h * 4));
    if (M.film) { // raw BGRA, one frame after the other
        if (render_output_read(M.shot_out, px)) fwrite(px, 4, (size_t)(w * h), M.film);
        if (--M.film_left <= 0) { fclose(M.film); M.film = NULL; sapp_request_quit(); }
        free(px);
        render_output_destroy(M.shot_out);
        M.shot_out = NULL;
        return;
    }
    if (render_output_read(M.shot_out, px)) {
        for (int i = 0; i < w * h; i++) { uint8_t t = px[i * 4]; px[i * 4] = px[i * 4 + 2]; px[i * 4 + 2] = t; }
        stbi_write_png_to_func(write_png, M.shot_path, w, h, 4, px, w * 4);
        app_notice(false, "Saved %s", path_base(M.shot_path));
    } else app_notice(true, "Could not read the picture back");
    free(px);
    render_output_destroy(M.shot_out);
    M.shot_out = NULL;
    M.shot_path[0] = 0;
}
static void update_background(void) {
    if (app.cfg.render.bg_type != BG_IMAGE || !strcmp(M.bg_path, app.cfg.background)) return;
    str_copy(M.bg_path, sizeof M.bg_path, app.cfg.background);
    char path[2100];
    resolve(path, sizeof path, app.cfg.background);
    size_t n = 0;
    uint8_t* file = *path ? file_read(path, &n) : NULL;
    int w, h, c;
    uint8_t* px = file ? stbi_load_from_memory(file, (int)n, &w, &h, &c, 4) : NULL;
    if (px) render_set_background_image(px, w, h);
    else { render_set_background_image(NULL, 0, 0); if (*path) app_notice(true, "Could not open the background picture %s", path_base(path)); }
    stbi_image_free(px);
    free(file);
}

// ---- Warudo -----------------------------------------------------------------------------------------
bool app_import_warudo(const char* scene) {
    char err[256];
    WarudoScene s;
    Config next = app.cfg;
    if (!warudo_import_scene(app.warudo.root, scene, &next, &s, err, sizeof err)) { app_notice(true, "Could not read the Warudo scene: %s", err); return false; }
    M.pending_pose = next.rig.pose; // for the scene's avatar; the one that is open keeps its own
    M.have_pose = true;
    next.rig.pose = app.cfg.rig.pose;
    app.cfg = next;
    app.cfg.warudo_asked = true;
    app.offer_warudo = false;
    M.pending_scene = s;
    M.have_pending = true;
    app_notice(false, "Brought over from Warudo: %s", s.note);
    if (*s.character && file_exists(s.character)) app_add_avatar(s.character);
    else { if (*s.character) app_notice(true, "The scene's character file is missing: %s", path_base(s.character)); apply_pending_scene(); }
    app_mark_dirty();
    return true;
}

// ---- demo motion, for testing without a camera ------------------------------------------------------
static void demo_track(TrackFrame* t, double time) {
    float s = (float)time;
    memset(t, 0, sizeof *t);
    t->tracked = true;
    float gate = s < 2 ? 0 : 1;
    t->head_rot = q_euler(v3(10 * sinf(s * 1.1f) * gate, 28 * sinf(s * 0.9f) * gate, 10 * sinf(s * 0.7f) * gate));
    t->head_pos = v3(0.10f * sinf(s * 0.8f) * gate, 0.03f * sinf(s * 1.7f) * gate, -0.55f + 0.08f * sinf(s * 0.5f) * gate);
    float blink = fmodf(s, 2.6f) < 0.18f ? 1.0f : 0.05f;
    t->shape[FS_BLINK_L] = t->shape[FS_BLINK_R] = blink;
    t->shape[FS_JAW_OPEN] = maxf(sinf(s * 7) * 0.6f, 0) * (sinf(s * 0.6f) > 0);
    t->shape[FS_SMILE_L] = t->shape[FS_SMILE_R] = clamp01(sinf(s * 0.4f));
    t->shape[FS_BROW_INNER_UP] = clamp01(sinf(s * 0.9f) * 0.8f);
    t->shape[FS_LOOK_IN_L] = t->shape[FS_LOOK_OUT_R] = clamp01(sinf(s * 1.3f) * 0.6f);
    t->shape[FS_LOOK_OUT_L] = t->shape[FS_LOOK_IN_R] = clamp01(-sinf(s * 1.3f) * 0.6f);
}

// ---- sokol callbacks --------------------------------------------------------------------------------
static void pin_priority(void);
static void init(void) {
    sg_setup(&(sg_desc){.environment = sglue_environment(), .logger.func = slog_func, .image_pool_size = 512, .view_pool_size = 1024, .buffer_pool_size = 512, .sampler_pool_size = 512});
    if (!sg_isvalid()) { log_line("graphics could not start"); sapp_quit(); return; }
    log_line("graphics: %s", platform_gpu_name());
    render_init();
    ui_init();
    platform_window_ready();
    pin_priority();
    platform_set_on_top(app.cfg.on_top);
    M.lips = lipsync_create();
    tracker_configure(*M.cli_camera ? M.cli_camera : app.cfg.camera, app.cfg.track_fps, app.cfg.track_quality, app.cfg.track_threads, VIEW_NONE);
    tracker_start(asset_face, asset_face_size); // configured first, so a camera that is set to off is never opened
    app_scan_library();
    warudo_find(&app.warudo);
    app.offer_warudo = app.warudo.present && app.warudo.scene_count > 0 && !app.cfg.warudo_asked && (!M.temp_config || M.act_count);
    app.panel = !app.no_ui;
    if (*M.cli_avatar) str_copy(app.cfg.avatar, sizeof app.cfg.avatar, M.cli_avatar); // with the pose from the settings
    if (!*M.cli_scene || !app_import_warudo(M.cli_scene)) app_load_avatar(app.cfg.avatar);
    M.started = M.last = M.fps_t = time_now();
}
static int by_size(const void* a, const void* b) { float x = *(const float*)a, y = *(const float*)b; return (x > y) - (x < y); }
static void pin_priority(void) { // drawing without a graphics chip keeps several cores busy: that must not come before everything else
    platform_set_priority(str_ifind(platform_gpu_name(), "Basic Render") ? mini(app.cfg.priority, 1) : app.cfg.priority);
}
static void bench_tick(double dt, double work_ms) {
    if (M.bench <= 0 || app.load != LOAD_IDLE || !app.avatar) return;
    double now = time_now();
    if (M.bench_start == 0) { M.bench_start = now + 2; platform_cpu_percent(); return; } // let it settle
    if (now < M.bench_start) return;
    if (M.b_n < ARRAY_LEN(M.b_dt)) M.b_dt[M.b_n] = (float)(dt * 1000);
    M.b_n++;
    M.b_total += work_ms;
    M.b_cloth += cloth_ms(app.cloth);
    M.b_render += render_stats()->ms_cpu;
    if (dt * 1000 > M.b_worst) M.b_worst = dt * 1000;
    if (M.bench > 60 && now > M.soak_at) { log_line("soak %.0f s: %.0f MB, worst frame %.1f ms", now - M.bench_start, platform_memory() / 1048576.0, M.b_worst); M.soak_at = now + 30; M.b_worst = 0; }
    if (now - M.bench_start > M.bench) {
        TrackerStatus s;
        tracker_status(&s);
        const RenderStats* r = render_stats();
        log_line("bench: %.1f fps, main thread %.2f ms (cloth %.2f, draw calls %.2f), worst frame %.1f ms, process cpu %.0f%% of one core, %.0f MB", M.b_n / (now - M.bench_start),
                 M.b_total / M.b_n, M.b_cloth / M.b_n, M.b_render / M.b_n, M.b_worst, platform_cpu_percent(), platform_memory() / 1048576.0);
        log_line("bench: picture %dx%d msaa %d, %d draws, %d triangles, %d cloth points; tracking %s %.1f ms at %.0f/s, camera %.0f/s", r->width, r->height, r->msaa, r->draws, r->triangles,
                 cloth_particles(app.cloth), s.message, s.ms, s.track_fps, s.camera_fps);
        int n = mini(M.b_n, ARRAY_LEN(M.b_dt)), late = 0;
        qsort(M.b_dt, (size_t)n, sizeof *M.b_dt, by_size);
        for (int i = 0; i < n; i++) late += M.b_dt[i] > 1500.0f / (float)maxi(app.cfg.fps, 10);
        log_line("bench: time between frames: half under %.1f ms, 99%% under %.1f ms, %d of %d late; priority %d", M.b_dt[n / 2], M.b_dt[(int)((float)(n - 1) * 0.99f)], late, n, app.cfg.priority);
        M.bench = 0;
        if (!*M.shot) sapp_request_quit();
    }
}
static void watch_speed(double now) { // called twice a second
    if (!app.cfg.quality_auto || app.cfg.quality < 1 || app.cfg.quality > 3 || app.load != LOAD_IDLE || !app.avatar || M.film) { M.slow = 0; return; }
    if (now - M.loaded_at < 2) return;
    bool none = str_ifind(platform_gpu_name(), "Basic Render") != NULL; // no graphics driver at all
    M.slow = none || app.fps < (float)mini(app.cfg.fps, 60) * 0.75f ? M.slow + 1 : maxi(M.slow - 1, 0);
    if (M.slow < (none ? 1 : 6)) return;
    static const char* const names[] = {"Potato", "Low", "Medium"};
    int q = none ? 0 : app.cfg.quality - 1;
    log_line("only %.0f frames a second at preset %d", app.fps, app.cfg.quality);
    app_quality(q);
    app.cfg.quality_auto = true;
    M.slow = 0;
    app_notice(false, "Switched to the %s preset to keep it smooth. You can change it on the Speed page.", names[q]);
}
static void run_script(double t);
// A picture that takes far too long says in the log where it was stuck and whether the processor worked or waited.
enum { P_SCREEN, P_LIMIT, P_INPUT, P_MIC, P_MOVE, P_DRAW, P_SHARE, P_PANEL };
static void mark(int part) { double t = time_now(); M.part[part] += (t - M.part_at) * 1000; M.part_at = t; }
static void watch_stalls(double now) {
    double all = 0, cpu = platform_thread_ms();
    for (int i = 0; i < ARRAY_LEN(M.part); i++) if (i != P_LIMIT) all += M.part[i];
    double late = M.part[P_LIMIT] - 1000.0 / maxi(app.cfg.fps, 10); // slept longer than asked
    if (M.loaded_at && now - M.loaded_at > 2 && (all > 80 || late > 80)) {
        M.stalls++;
        if (now > M.stall_at) {
            const double* p = M.part;
            log_line("a picture took %.0f ms, processor busy for %.0f: screen %.0f, sleep %.0f, input %.0f, mic %.0f, motion %.0f, draw %.0f, share %.0f, panel %.0f; %d such so far; %s, graphics memory %s", all + maxf((float)late, 0), cpu - M.cpu_at,
                     p[P_SCREEN], p[P_LIMIT], p[P_INPUT], p[P_MIC], p[P_MOVE], p[P_DRAW], p[P_SHARE], p[P_PANEL], M.stalls, platform_in_front() ? "in front" : "behind another window", platform_gpu_state());
            M.stall_at = now + 1;
        }
    }
    M.cpu_at = cpu;
    memset(M.part, 0, sizeof M.part);
}
static void frame(void) {
    mark(P_SCREEN); // since the end of the last one: Present and window messages
    watch_stalls(time_now());
    // The frame limit keeps its own timetable: on a 144 Hz display 60 is reached by waiting for two or three refreshes
    // in turn, not by rounding every frame the same way.
    double want = 1.0 / maxi(app.cfg.fps, 10), now = time_now();
    if (now < M.next_frame - 0.001) { sleep_ms((int)((M.next_frame - now) * 1000)); now = time_now(); }
    mark(P_LIMIT);
    M.next_frame = now - M.next_frame > want ? now + want * 0.5 : M.next_frame + want;
    double dt = now - M.last;
    M.last = now;
    double t0 = now;
    if (M.act_count) run_script(now - M.started);
    if (app.load == LOAD_RUNNING && M.load_done) finish_load();
    tracker_configure(*M.cli_camera ? M.cli_camera : app.cfg.camera, app.cfg.track_fps, app.cfg.track_quality, app.cfg.track_threads,
                      !app.panel || app.tab % 100 != TAB_FACE ? VIEW_NONE : app.cfg.preview ? VIEW_PICTURE : VIEW_POINTS);
    if (app.test_motion) demo_track(&app.track, now - M.bench_start);
    else if (!tracker_get(&app.track, NULL)) memset(&app.track, 0, sizeof app.track), app.track.head_rot = q_id();
    mark(P_INPUT);
    update_mic(now);
    mark(P_MIC);
    memcpy(app.track.vowel, app.vowel, sizeof app.vowel);
    app.track.voice = app.voice;
    update_background();
    if (app.avatar) {
        update_camera();
        rig_update(app.rig, &app.track, &app.cfg.rig, app.cam.eye, (float)dt, app.pose);
        cloth_update(app.cloth, app.pose, &app.cfg.cloth, (float)dt);
    }
    if (!M.minimised && sapp_width() >= 32 && sapp_height() >= 32) { M.view_w = sapp_width(); M.view_h = sapp_height(); }
    mark(P_MOVE);
    int w = maxi(M.view_w, 32), h = maxi(M.view_h, 32); // a minimised window has no size, but OBS still wants the picture
    render_scene(app.pose, &app.cam, &app.cfg.render, w, h);
    mark(P_DRAW);
    update_share(w, h);
    mark(P_SHARE);
    if (*M.shot && app.avatar && app.load == LOAD_IDLE && M.bench <= 0 && ++M.frame >= M.shot_frame) { str_copy(M.shot_path, sizeof M.shot_path, M.shot); M.shot[0] = 0; M.shot_frame = -1; }
    if (!app.no_ui) ui_frame(w, h, dt);
    if (!M.film || (app.avatar && app.load == LOAD_IDLE)) take_shot(w, h);
    mark(P_PANEL);
    sg_begin_pass(&(sg_pass){.action.colors[0].load_action = SG_LOADACTION_DONTCARE, .swapchain = sglue_swapchain()});
    bool see_through = app.cfg.render.bg_type == BG_TRANSPARENT;
    render_composite(&app.cfg.render, (int)sglue_swapchain().color_format, true, !see_through, see_through && app.panel, app.no_ui ? 0 : ui_pan());
    if (!app.no_ui && !(M.shot_out && M.shot_panel)) ui_draw();
    sg_end_pass();
    sg_commit();
    mark(P_DRAW);
    if (M.share) shared_output_publish(M.shared, render_output_native(M.share));
    mark(P_SHARE);
    if (M.film && M.shot_out) save_shot(w, h);
    if (*M.shot_path) { save_shot(w, h); if (M.shot_frame < 0) sapp_request_quit(); }
    double work = (time_now() - t0) * 1000;
    M.work += work;
    M.pause = maxf(M.pause, (float)(dt * 1000));
    M.fps_n++;
    if (now - M.fps_t > 0.5) {
        app.fps = (float)(M.fps_n / (now - M.fps_t));
        app.frame_ms = (float)(M.work / M.fps_n);
        if (M.bench <= 0) app.cpu = platform_cpu_percent();
        app.memory = platform_memory();
        app.pause_ms = M.pause;
        M.pause = 0;
        M.fps_n = 0;
        M.work = 0;
        M.fps_t = now;
        pin_priority(); // again and again: game boosters and task managers change it
        watch_speed(now);
    }
    bench_tick(dt, work);
    if (M.dirty && now - M.dirty_at > 1 && !M.temp_config) { M.dirty = false; if (!config_save(&app.cfg, app.config_path)) log_line("cannot write %s", app.config_path); }
}
static void key(const sapp_event* e) {
    switch (e->key_code) {
    case SAPP_KEYCODE_TAB: app.panel = !app.panel; break;
    case SAPP_KEYCODE_C: if (app.rig) { rig_calibrate(app.rig); app_notice(false, "Look straight ahead for a second"); } break;
    case SAPP_KEYCODE_F: app_frame_avatar(); break;
    case SAPP_KEYCODE_F11: sapp_toggle_fullscreen(); break;
    case SAPP_KEYCODE_F12: app_screenshot(); break;
    default:
        if (app.rig && app.avatar && e->key_code >= SAPP_KEYCODE_1 && e->key_code <= SAPP_KEYCODE_9) { // expressions that are not driven by the face
            int n = (int)e->key_code - SAPP_KEYCODE_1;
            for (int i = 0; i < app.avatar->expression_count; i++) {
                static const char* const driven[] = {"aa", "ih", "ou", "ee", "oh", "a", "i", "u", "e", "o", "blink", "blinkLeft", "blinkRight", "blink_l", "blink_r", "lookUp", "lookDown", "lookLeft", "lookRight", "neutral"};
                bool skip = false;
                for (int k = 0; k < ARRAY_LEN(driven); k++) skip |= str_ieq(driven[k], app.avatar->expressions[i].name);
                if (!skip && n-- == 0) { rig_set_expression(app.rig, i, rig_expression(app.rig, i) > 0 ? 0 : 1); break; }
            }
        }
    }
}
static void event(const sapp_event* e) {
    if (e->type == SAPP_EVENTTYPE_ICONIFIED) { M.minimised = true; return; }
    if (e->type == SAPP_EVENTTYPE_RESTORED) M.minimised = false;
    if (e->type == SAPP_EVENTTYPE_FILES_DROPPED) { app_add_avatar(sapp_get_dropped_file_path(0)); return; }
    if (e->type == SAPP_EVENTTYPE_RESIZED && !M.minimised && e->window_width >= 200 && !M.temp_config && !sapp_is_fullscreen()) {
        app.cfg.window_w = (int)((float)e->window_width);
        app.cfg.window_h = (int)((float)e->window_height);
        app_mark_dirty();
    }
    if (!app.no_ui && ui_event(e)) { M.drag_button = 0; return; }
    ViewSettings* v = &app.cfg.view;
    switch (e->type) {
    case SAPP_EVENTTYPE_KEY_DOWN: if (!e->key_repeat && !(e->modifiers & (SAPP_MODIFIER_CTRL | SAPP_MODIFIER_ALT | SAPP_MODIFIER_SUPER))) key(e); break;
    case SAPP_EVENTTYPE_MOUSE_DOWN: M.drag_button = 1 + (int)e->mouse_button; break;
    case SAPP_EVENTTYPE_MOUSE_UP: M.drag_button = 0; break;
    case SAPP_EVENTTYPE_MOUSE_SCROLL: v->distance = clampf(v->distance * expf(-e->scroll_y * 0.1f), 0.1f, 20); v->framed = true; app_mark_dirty(); break;
    case SAPP_EVENTTYPE_MOUSE_MOVE:
        if (M.drag_button == 1 + SAPP_MOUSEBUTTON_LEFT && !(e->modifiers & SAPP_MODIFIER_SHIFT)) {
            v->yaw += e->mouse_dx * 0.3f;
            v->pitch = clampf(v->pitch + e->mouse_dy * 0.3f, -85, 85);
        } else if (M.drag_button) { // pan in the picture plane
            float k = v->distance / (float)maxi(sapp_height(), 1);
            quat rot = q_euler(v3(v->pitch, v->yaw + 180, 0));
            v->focus = v3_add(v->focus, q_rot(rot, v3(-e->mouse_dx * k, e->mouse_dy * k, 0)));
        } else break;
        v->framed = true;
        app_mark_dirty();
        break;
    default: break;
    }
}
// test script: --click SECONDS,X,Y (window points) and --key SECONDS,CODE go through the same path as real input
static void run_script(double t) {
    for (int i = 0; i < M.act_count; i++) {
        if (M.act[i].done || t < M.act[i].t) continue;
        sapp_event e = {.window_width = (int)(sapp_widthf() / sapp_dpi_scale()), .window_height = (int)(sapp_heightf() / sapp_dpi_scale()), .framebuffer_width = sapp_width(), .framebuffer_height = sapp_height(),
                        .mouse_x = M.act[i].x * sapp_dpi_scale(), .mouse_y = M.act[i].y * sapp_dpi_scale(), .key_code = (sapp_keycode)M.act[i].key};
        int step = M.act[i].step++;
        if (M.act[i].key) { e.type = SAPP_EVENTTYPE_KEY_DOWN; event(&e); e.type = SAPP_EVENTTYPE_KEY_UP; event(&e); M.act[i].done = true; continue; }
        e.type = step == 0 ? SAPP_EVENTTYPE_MOUSE_MOVE : step == 2 ? SAPP_EVENTTYPE_MOUSE_DOWN : SAPP_EVENTTYPE_MOUSE_UP; // a few frames apart, as a hand would
        if (step != 1 && step != 3) event(&e);
        if (step >= 4) M.act[i].done = true;
    }
}
static void cleanup(void) {
    if (M.dirty && !M.temp_config) config_save(&app.cfg, app.config_path);
    tracker_stop();
    mic_close(M.mic);
    lipsync_free(M.lips);
    stop_sharing();
    ui_shutdown();
    render_shutdown();
    sg_shutdown();
}

sapp_desc sokol_main(int argc, char* argv[]) {
    platform_args(argc, argv);
    platform_steady();
    config_default(&app.cfg);
    platform_data_dir(app.data_dir, sizeof app.data_dir);
    M.shot_frame = 90;
    char quality[16] = "";
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
        if (!strcmp(a, "--avatar")) { str_copy(M.cli_avatar, sizeof M.cli_avatar, v); i++; }
        else if (!strcmp(a, "--import")) { str_copy(M.cli_scene, sizeof M.cli_scene, v); i++; } // a Warudo scene, e.g. DefaultScene.json
        else if (!strcmp(a, "--camera")) { str_copy(M.cli_camera, sizeof M.cli_camera, v); i++; }
        else if (!strcmp(a, "--config")) { str_copy(M.cli_config, sizeof M.cli_config, v); i++; }
        else if (!strcmp(a, "--data")) { str_copy(app.data_dir, sizeof app.data_dir, v); i++; }
        else if (!strcmp(a, "--shot")) { str_copy(M.shot, sizeof M.shot, v); M.temp_config = true; i++; }
        else if (!strcmp(a, "--click") && M.act_count < ARRAY_LEN(M.act)) { sscanf(v, "%lf,%f,%f", &M.act[M.act_count].t, &M.act[M.act_count].x, &M.act[M.act_count].y); M.act_count++; i++; }
        else if (!strcmp(a, "--key") && M.act_count < ARRAY_LEN(M.act)) { sscanf(v, "%lf,%d", &M.act[M.act_count].t, &M.act[M.act_count].key); M.act_count++; i++; }
        else if (!strcmp(a, "--film")) { M.film = fopen(v, "wb"); M.temp_config = true; i++; } // --frames raw BGRA pictures into one file
        else if (!strcmp(a, "--frames")) { M.shot_frame = atoi(v); i++; }
        else if (!strcmp(a, "--bench")) { M.bench = atof(v); M.temp_config = true; i++; }
        else if (!strcmp(a, "--size")) { sscanf(v, "%dx%d", &M.w, &M.h); i++; }
        else if (!strcmp(a, "--quality")) { str_copy(quality, sizeof quality, v); i++; }
        else if (!strcmp(a, "--demo")) app.test_motion = true;
        else if (!strcmp(a, "--shot-panel")) { M.shot_panel = true; app.tab = 100 + atoi(v); i++; } // the picture includes the panel, at this tab
        else if (!strcmp(a, "--no-panel")) app.no_ui = true;
        else if (a[0] != '-') str_copy(M.cli_avatar, sizeof M.cli_avatar, a); // a file dropped on the program
    }
    M.film_left = M.shot_frame;
    str_format(app.config_path, sizeof app.config_path, "%s/config.json", app.data_dir);
    str_format(app.avatars_dir, sizeof app.avatars_dir, "%s/avatars", app.data_dir);
    char log_path[1100];
    str_format(log_path, sizeof log_path, "%s/spudtuber.log", app.data_dir);
    log_set_file(log_path);
    log_line("spudtuber " SPUD_VERSION ", %s", face_tracker_cpu());
    config_load(&app.cfg, *M.cli_config ? M.cli_config : app.config_path);
    if (*quality) { config_apply_quality(&app.cfg, atoi(quality)); app.cfg.quality_auto = false; }
    if (M.w < 64 || M.h < 64) {
        M.w = app.cfg.window_w;
        M.h = app.cfg.window_h;
        platform_fit_window(&M.w, &M.h);
    }
    return (sapp_desc){.init_cb = init, .frame_cb = frame, .cleanup_cb = cleanup, .event_cb = event, .width = M.w, .height = M.h, .depth_format = SAPP_PIXELFORMAT_NONE,
                       .sample_count = 1, .window_title = "Spudtuber", .high_dpi = true, .enable_dragndrop = true, .max_dropped_file_path_length = 4096,
                       .enable_clipboard = true, .clipboard_size = 8192, .icon.sokol_default = false, .logger.func = slog_func};
}
