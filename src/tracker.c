// tracker.c - see tracker.h
#include "tracker.h"
#include "platform.h"
#include "thread.h"
#include "track/face_track.h"
#include "track/nn.h"

static struct {
    Mutex lock;
    Thread thread;
    volatile bool quit;
    const void* model; size_t model_size;
    char camera[512]; int fps, quality, threads, view_mode; uint32_t revision; bool rescan;
    CamDevice cams[16]; int cam_count;
    TrackFrame frame; double frame_time; bool have;
    TrackerStatus status;
    Preview view;
} T = {.lock = MUTEX_INIT};

static void set_state(TrackerState s, const char* msg) {
    mutex_lock(&T.lock);
    bool changed = T.status.state != s || (msg && strcmp(T.status.message, msg));
    T.status.state = s;
    if (msg) str_copy(T.status.message, sizeof T.status.message, msg);
    mutex_unlock(&T.lock);
    if (changed && msg && (s == TS_NO_CAMERA || s == TS_NO_PICTURE)) log_line("camera: %s", msg);
}
static void dot(uint8_t* px, int w, int h, int x, int y, const uint8_t* c) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    uint8_t* d = px + (y * w + x) * 4;
    d[0] = c[0]; d[1] = c[1]; d[2] = c[2];
}
static void make_preview(const CamFrame* f, const FaceResult* r, bool picture) { // without the picture nothing of it is copied
    static uint8_t px[PREVIEW_W * PREVIEW_W * 4];
    int w = PREVIEW_W, h = f->h * PREVIEW_W / f->w;
    if (h > PREVIEW_W) { w = w * PREVIEW_W / h; h = PREVIEW_W; }
    for (int y = 0; y < h; y++) {
        const uint8_t* row = f->pixels + (size_t)(y * f->h / h) * (size_t)f->stride;
        for (int x = 0; x < w; x++) {
            uint8_t* d = px + (y * w + x) * 4;
            if (!picture) { d[0] = 30; d[1] = 28; d[2] = 34; d[3] = 255; continue; }
            const uint8_t* s = row + (x * f->w / w) * f->bpp;
            d[0] = s[f->bgr ? 2 : 0]; d[1] = s[1]; d[2] = s[f->bgr ? 0 : 2]; d[3] = 255;
        }
    }
    if (r->detected)
        for (int i = 0; i < 478; i++) {
            int x = (int)(r->landmarks[i * 3] * (float)w), y = (int)(r->landmarks[i * 3 + 1] * (float)h);
            static const uint8_t face[3] = {120, 255, 170}, iris[3] = {255, 200, 90};
            dot(px, w, h, x, y, i < 468 ? face : iris);
            if (i >= 468) { dot(px, w, h, x + 1, y, iris); dot(px, w, h, x, y + 1, iris); dot(px, w, h, x + 1, y + 1, iris); } // the last ten are the irises
        }
    mutex_lock(&T.lock);
    T.view.w = w;
    T.view.h = h;
    memcpy(T.view.rgba, px, (size_t)(w * h * 4));
    T.view.serial++;
    mutex_unlock(&T.lock);
}
static bool is_black(const CamFrame* f) { // covered, switched off, or a driver without a camera behind it
    int top = 0;
    for (int y = 4; y < f->h; y += 16)
        for (int x = 4; x < f->w; x += 16) top = maxi(top, f->pixels[(size_t)y * (size_t)f->stride + (size_t)(x * f->bpp) + 1]);
    return top < 14;
}
static void publish(const FaceResult* r, double t, bool black) {
    TrackFrame f;
    memset(&f, 0, sizeof f);
    f.tracked = r->detected;
    if (r->detected) { // MediaPipe's camera space is right-handed with +x to the person's left; mirror x into ours
        mat4 m;
        memcpy(m.m, r->matrix, sizeof m.m);
        quat q;
        m4_decompose(m, NULL, &q, NULL);
        f.head_rot = q_make(q.x, -q.y, -q.z, q.w);
        f.doubt = clamp01(1 - r->presence);
        f.head_pos = v3(-m.m[12] * 0.01f, m.m[13] * 0.01f, m.m[14] * 0.01f);
        memcpy(f.shape, r->blendshapes, sizeof f.shape);
        f.tracked = isfinite(f.head_pos.x + f.head_pos.y + f.head_pos.z + f.head_rot.w);
    }
    mutex_lock(&T.lock);
    T.frame = f;
    T.frame_time = t;
    T.have = true;
    T.status.state = f.tracked ? TS_TRACKING : black ? TS_BLACK : TS_NO_FACE;
    mutex_unlock(&T.lock);
}
static void worker(void* arg) {
    (void)arg;
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); // a late face shows more than a late frame
#endif
    char err[256] = "", info[160];
    FaceTracker* ft = NULL;
    Capture* cam = NULL;
    uint32_t seen = 0;
    int quality = -1, threads = 0;
    double lit_at = time_now(), next_try = 0, last_pic = 0, next_track = 0, fps_t = time_now();
    int pics = 0, tracks = 0, fails = 0;
    float ms = 0;
    FaceResult* res = XNEW(FaceResult);
    nn_worker_hook = platform_thread_rank;
    while (!T.quit) {
        char want[512];
        platform_thread_rank();
        mutex_lock(&T.lock);
        bool changed = seen != T.revision, scan = T.rescan;
        int view = T.view_mode;
        seen = T.revision;
        T.rescan = false;
        str_copy(want, sizeof want, T.camera);
        int fps = T.fps, q = T.quality, th = T.threads;
        mutex_unlock(&T.lock);
        if (scan) {
            static CamDevice list[16];
            int n = capture_list(list, ARRAY_LEN(list));
            mutex_lock(&T.lock);
            memcpy(T.cams, list, sizeof list);
            T.cam_count = n;
            mutex_unlock(&T.lock);
        }
        if (!ft || th != threads) {
            face_tracker_destroy(ft);
            ft = face_tracker_create(T.model, T.model_size, th, err, sizeof err);
            threads = th;
            quality = -1;
            if (!ft) { log_line("face tracking: %s", err); set_state(TS_NO_CAMERA, err); break; }
        }
        if (q != quality) { face_tracker_set_quality(ft, q); quality = q; }
        if (changed) { capture_close(cam); cam = NULL; next_try = 0; fails = 0; }
        if (!strcmp(want, "off")) {
            capture_close(cam);
            cam = NULL;
            set_state(TS_OFF, "");
            mutex_lock(&T.lock);
            T.frame.tracked = false;
            mutex_unlock(&T.lock);
            sleep_ms(50);
            continue;
        }
        if (!cam) {
            if (time_now() < next_try) { sleep_ms(30); continue; }
            if (changed) set_state(TS_OPENING, "");
            cam = capture_open(want, fps, err, sizeof err);
            if (!cam) { // keep trying, quietly: the camera may be plugged in or let go of later
                set_state(TS_NO_CAMERA, err);
                next_try = time_now() + (fails++ < 5 ? 1.5 : 4);
                continue;
            }
            fails = 0;
            capture_info(cam, info, sizeof info);
            log_line("camera: %s", info);
            set_state(TS_NO_FACE, info);
            face_tracker_reset(ft);
            last_pic = time_now();
        }
        CamFrame f;
        int got = capture_read(cam, &f, 100);
        double now = time_now();
        if (got < 0 || now - last_pic > 5) { // unplugged, or another program took it
            set_state(TS_NO_PICTURE, got < 0 ? "the camera was disconnected" : "the camera sends no picture (is another program using it?)");
            mutex_lock(&T.lock);
            T.frame.tracked = false;
            mutex_unlock(&T.lock);
            capture_close(cam);
            cam = NULL;
            next_try = now + 1.5;
            continue;
        }
        if (now - fps_t > 1) {
            mutex_lock(&T.lock);
            T.status.camera_fps = (float)(pics / (now - fps_t));
            T.status.track_fps = (float)(tracks / (now - fps_t));
            T.status.ms = ms;
            mutex_unlock(&T.lock);
            pics = tracks = 0;
            fps_t = now;
        }
        if (!got) continue;
        last_pic = now;
        pics++;
        if (now < next_track) continue;
        next_track = maxf(0, (float)(now - next_track)) > 0.1f ? now + 0.8 / fps : next_track + 1.0 / fps; // 0.8: a camera at the same rate must not lose every other picture
        bool black = is_black(&f);
        if (!black) lit_at = now;
        double t0 = time_now();
        if (black) { memset(res, 0, sizeof *res); face_tracker_reset(ft); } else
        face_tracker_process(ft, f.pixels, f.w, f.h, f.stride, f.bpp, f.bgr, f.time, res);
        ms = ms * 0.9f + (float)((time_now() - t0) * 1000) * 0.1f;
        tracks++;
        mutex_lock(&T.lock);
        T.status.cam_w = f.w;
        T.status.cam_h = f.h;
        mutex_unlock(&T.lock);
        publish(res, f.time, now - lit_at > 1.5);
        if (view != VIEW_NONE) make_preview(&f, res, view == VIEW_PICTURE);
    }
    capture_close(cam);
    face_tracker_destroy(ft);
    free(res);
}

void tracker_start(const void* model, size_t size) {
    T.model = model;
    T.model_size = size;
    T.rescan = true;
    if (!T.fps) { T.fps = 30; T.quality = 2; T.threads = 1; }
    thread_start(&T.thread, worker, NULL);
}
void tracker_stop(void) { T.quit = true; thread_join(&T.thread); }
void tracker_configure(const char* camera, int fps, int quality, int threads, int view) {
    mutex_lock(&T.lock);
    if (strcmp(T.camera, camera)) { str_copy(T.camera, sizeof T.camera, camera); T.revision++; }
    T.fps = maxi(fps, 5);
    T.quality = quality;
    T.threads = clampf((float)threads, 1, 4);
    T.view_mode = view;
    mutex_unlock(&T.lock);
}
void tracker_rescan(void) { mutex_lock(&T.lock); T.rescan = true; mutex_unlock(&T.lock); }
int tracker_cameras(CamDevice* out, int cap) {
    mutex_lock(&T.lock);
    int n = mini(T.cam_count, cap);
    memcpy(out, T.cams, sizeof(CamDevice) * (size_t)n);
    mutex_unlock(&T.lock);
    return n;
}
bool tracker_get(TrackFrame* f, double* age) {
    mutex_lock(&T.lock);
    bool have = T.have;
    if (have) {
        f->tracked = T.frame.tracked && time_now() - T.frame_time < 1.0;
        f->head_pos = T.frame.head_pos;
        f->head_rot = T.frame.head_rot;
        f->doubt = T.frame.doubt;
        memcpy(f->shape, T.frame.shape, sizeof f->shape);
        if (age) *age = time_now() - T.frame_time;
    }
    mutex_unlock(&T.lock);
    return have;
}
void tracker_status(TrackerStatus* s) { mutex_lock(&T.lock); *s = T.status; mutex_unlock(&T.lock); }
bool tracker_preview(Preview* p) {
    bool newer = false;
    mutex_lock(&T.lock);
    if (T.view.serial != p->serial) { *p = T.view; newer = true; }
    mutex_unlock(&T.lock);
    return newer;
}
