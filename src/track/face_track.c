// face_track.c - the graph around the networks, ported from MediaPipe (Apache 2.0, see NOTICE.md). Each step names the
// calculator it follows, so it can be checked against the original.
#include "face_track.h"
#include "nn.h"

enum { POINTS = 478, MESH = 468, ANCHORS = 896, BOX = 16 };

const char* const face_blendshape_names[52] = {
    "_neutral", "browDownLeft", "browDownRight", "browInnerUp", "browOuterUpLeft", "browOuterUpRight", "cheekPuff",
    "cheekSquintLeft", "cheekSquintRight", "eyeBlinkLeft", "eyeBlinkRight", "eyeLookDownLeft", "eyeLookDownRight",
    "eyeLookInLeft", "eyeLookInRight", "eyeLookOutLeft", "eyeLookOutRight", "eyeLookUpLeft", "eyeLookUpRight",
    "eyeSquintLeft", "eyeSquintRight", "eyeWideLeft", "eyeWideRight", "jawForward", "jawLeft", "jawOpen", "jawRight",
    "mouthClose", "mouthDimpleLeft", "mouthDimpleRight", "mouthFrownLeft", "mouthFrownRight", "mouthFunnel",
    "mouthLeft", "mouthLowerDownLeft", "mouthLowerDownRight", "mouthPressLeft", "mouthPressRight", "mouthPucker",
    "mouthRight", "mouthRollLower", "mouthRollUpper", "mouthShrugLower", "mouthShrugUpper", "mouthSmileLeft",
    "mouthSmileRight", "mouthStretchLeft", "mouthStretchRight", "mouthUpperUpLeft", "mouthUpperUpRight",
    "noseSneerLeft", "noseSneerRight"};

// the landmarks the blendshape model looks at (face_blendshapes_graph.cc)
static const short blendshape_points[NN_MIXER_POINTS] = {
    0,   1,   4,   5,   6,   7,   8,   10,  13,  14,  17,  21,  33,  37,  39,  40,  46,  52,  53,  54,  55,
    58,  61,  63,  65,  66,  67,  70,  78,  80,  81,  82,  84,  87,  88,  91,  93,  95,  103, 105, 107, 109,
    127, 132, 133, 136, 144, 145, 146, 148, 149, 150, 152, 153, 154, 155, 157, 158, 159, 160, 161, 162, 163,
    168, 172, 173, 176, 178, 181, 185, 191, 195, 197, 234, 246, 249, 251, 263, 267, 269, 270, 276, 282, 283,
    284, 285, 288, 291, 293, 295, 296, 297, 300, 308, 310, 311, 312, 314, 317, 318, 321, 323, 324, 332, 334,
    336, 338, 356, 361, 362, 365, 373, 374, 375, 377, 378, 379, 380, 381, 382, 384, 385, 386, 387, 388, 389,
    390, 397, 398, 400, 402, 405, 409, 415, 454, 466, 468, 469, 470, 471, 472, 473, 474, 475, 476, 477};

typedef struct Rect { float x, y, w, h, angle; } Rect; // centre and size in 0..1 of the image, radians

struct FaceTracker {
    const NnKernels* k;
    NnPool* pool;
    NnNet *detector, *landmarker;
    NnMixer* mixer;
    float canonical[MESH][3], weight[MESH]; // canonical face (cm) and the weights of the pose fit

    bool has_rect;             // where to look for the face in the next frame
    Rect rect;
    bool filtering;            // one-euro filter state: last input, output and speed of every coordinate
    int filter_w, filter_h;
    double filter_t;
    float last[POINTS * 3], smooth[POINTS * 3], speed[POINTS * 3];
};

static double ms_since(double t0) { return (time_now() - t0) * 1000.0; }

// ---- image to network input ----------------------------------------------------------------------
typedef struct CropJob {
    FaceTracker* t;
    NnCrop crop;
    double x0, y0, ux, uy, vx, vy; // source position of output (0, 0), steps per output column and row
    float* out;
    int w, h, stride;
    volatile int next;
} CropJob;

static void crop_rows(void* ctx, int tid) {
    CropJob* j = (CropJob*)ctx;
    (void)tid;
    for (int c; (c = nn_next(&j->next) * 16) < j->h;)
        for (int y = c; y < mini(c + 16, j->h); y++)
            j->t->k->crop(&j->crop, j->x0 + j->vx * y, j->y0 + j->vy * y, j->ux, j->uy, j->w, j->out + (size_t)y * (size_t)j->stride);
}

// ImageToTensorCalculator (OpenCV path): the rotated rectangle (pixels) is stretched over the network's input.
static void crop_to(FaceTracker* t, NnNet* net, const NnCrop* image, double cx, double cy, double w, double h, double angle) {
    CropJob j = {0};
    j.t = t;
    j.crop = *image;
    j.out = nn_net_input(net, &j.w, &j.h, &j.stride);
    const double c = cos(angle), s = sin(angle);
    j.ux = c * w / j.w;
    j.uy = s * w / j.w;
    j.vx = -s * h / j.h;
    j.vy = c * h / j.h;
    j.x0 = cx - 0.5 * (c * w - s * h);
    j.y0 = cy - 0.5 * (s * w + c * h);
    nn_pool_run(t->pool, crop_rows, &j);
}

// ---- detector ------------------------------------------------------------------------------------
static float wrap_angle(float a) { return (float)(a - 2 * (double)SPUD_PI * floor((a + (double)SPUD_PI) / (2 * (double)SPUD_PI))); }

static float box_overlap(const float* a, const float* b) { // intersection over union of x, y (centre), w, h
    const float w = minf(a[0] + a[2] / 2, b[0] + b[2] / 2) - maxf(a[0] - a[2] / 2, b[0] - b[2] / 2);
    const float h = minf(a[1] + a[3] / 2, b[1] + b[3] / 2) - maxf(a[1] - a[3] / 2, b[1] - b[3] / 2);
    if (w <= 0 || h <= 0) return 0;
    const float both = w * h, all = a[2] * a[3] + b[2] * b[3] - both;
    return all > 0 ? both / all : 0;
}

static bool detect(FaceTracker* t, const NnCrop* image, Rect* rect) {
    const float w = (float)image->w, h = (float)image->h, side = maxf(w, h); // letterboxed into a square
    NnCrop img = *image;
    img.zero_border = true;
    img.scale = 2.0f / 255.0f;
    img.offset = -1.0f;
    crop_to(t, t->detector, &img, w * 0.5, h * 0.5, side, side, 0);
    nn_net_run(t->detector);

    // TensorsToDetectionsCalculator with the fixed-size anchors of SsdAnchorsCalculator: two per cell of the 16 x 16
    // map, then six per cell of the 8 x 8 one
    float boxes[ANCHORS][BOX], scores[ANCHORS];
    int n = 0, best = -1;
    for (int map = 0; map < 2; map++) {
        int mh, mw, c, bh, bw, bc;
        const float* s = nn_net_output(t->detector, map, &mh, &mw, &c);
        const float* b = nn_net_output(t->detector, 2 + map, &bh, &bw, &bc);
        for (int cell = 0; cell < mh * mw; cell++, s += NN_PAD_C(c), b += NN_PAD_C(bc)) {
            for (int a = 0; a < c; a++) {
                const float score = 1.0f / (1.0f + expf(-clampf(s[a], -100.0f, 100.0f)));
                const float* raw = b + a * BOX;
                if (!(score >= 0.5f) || !(raw[2] >= 0) || !(raw[3] >= 0)) continue;
                const float ax = ((float)(cell % mw) + 0.5f) / (float)mw, ay = ((float)(cell / mw) + 0.5f) / (float)mh;
                for (int i = 0; i < BOX; i += 2) {
                    boxes[n][i] = raw[i] / 128.0f + (i == 2 ? 0 : ax);
                    boxes[n][i + 1] = raw[i + 1] / 128.0f + (i == 2 ? 0 : ay);
                }
                scores[n] = score;
                if (best < 0 || score > scores[best]) best = n;
                n++;
            }
        }
    }
    if (best < 0) return false;

    // NonMaxSuppressionCalculator, WEIGHTED: the best box becomes the mean of all that overlap it
    float total = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0, eye[4] = {0, 0, 0, 0};
    for (int i = 0; i < n; i++) {
        const float *b = boxes[i], s = scores[i];
        if (i != best && box_overlap(b, boxes[best]) <= 0.5f) continue;
        total += s;
        x0 += s * (b[0] - b[2] / 2);
        x1 += s * (b[0] + b[2] / 2);
        y0 += s * (b[1] - b[3] / 2);
        y1 += s * (b[1] + b[3] / 2);
        for (int j = 0; j < 4; j++) eye[j] += s * b[4 + j];
    }
    // DetectionProjectionCalculator (out of the letterbox), DetectionsToRects (eyes level), RectTransformation (x 1.5)
    const float sx = side / w, sy = side / h;
    rect->x = ((x0 + x1) / 2 / total - 0.5f) * sx + 0.5f;
    rect->y = ((y0 + y1) / 2 / total - 0.5f) * sy + 0.5f;
    rect->w = (x1 - x0) / total * sx * 1.5f;
    rect->h = (y1 - y0) / total * sy * 1.5f;
    rect->angle = wrap_angle(-atan2f(-(eye[3] - eye[1]) * side, (eye[2] - eye[0]) * side));
    return true;
}

// ---- landmarks -----------------------------------------------------------------------------------
static bool rect_ok(const Rect* r) { // ValidateRoi; NaN fails too
    return r->w > 0 && r->h > 0 && r->w < 1e4f && r->h < 1e4f && fabsf(r->x) < 1e4f && fabsf(r->y) < 1e4f && r->angle == r->angle;
}

// Runs the mesh model on the rectangle; points come out in 0..1 of the image.
static float find_landmarks(FaceTracker* t, const NnCrop* image, const Rect* r, float* points) {
    const float w = (float)image->w, h = (float)image->h;
    NnCrop img = *image;
    img.zero_border = false;
    img.scale = 1.0f / 255.0f;
    img.offset = 0;
    crop_to(t, t->landmarker, &img, r->x * w, r->y * h, r->w * w, r->h * h, r->angle);
    nn_net_run(t->landmarker);

    int nh, nw, nc;
    const float* raw = nn_net_output(t->landmarker, 0, &nh, &nw, &nc);
    const float score = nn_net_output(t->landmarker, 1, &nh, &nw, &nc)[0];
    // TensorsToLandmarks + LandmarkProjectionCalculator
    const float pw = r->w * w, ph = r->h * h, c = cosf(r->angle), s = sinf(r->angle);
    const float zs = sqrtf(pw * c / w * (pw * c / w) + pw * s / h * (pw * s / h));
    for (int i = 0; i < POINTS; i++) {
        const float x = (raw[3 * i] / 256.0f - 0.5f) * pw, y = (raw[3 * i + 1] / 256.0f - 0.5f) * ph;
        points[3 * i] = r->x + (c * x - s * y) / w;
        points[3 * i + 1] = r->y + (s * x + c * y) / h;
        points[3 * i + 2] = raw[3 * i + 2] / 256.0f * zs;
    }
    return 1.0f / (1.0f + expf(-score));
}

// LandmarksToDetection + DetectionsToRects + RectTransformation: the square to search in the next frame.
static Rect next_rect(const float* points, float w, float h) {
    float x0 = FLT_MAX, y0 = FLT_MAX, x1 = FLT_MIN, y1 = FLT_MIN;
    for (int i = 0; i < POINTS; i++) {
        x0 = minf(x0, points[3 * i]);
        x1 = maxf(x1, points[3 * i]);
        y0 = minf(y0, points[3 * i + 1]);
        y1 = maxf(y1, points[3 * i + 1]);
    }
    const float *l = points + 3 * 33, *e = points + 3 * 263; // outer eye corners
    const float side = maxf((x1 - x0) * w, (y1 - y0) * h) * 1.5f;
    const Rect r = {(x0 + x1) / 2, (y0 + y1) / 2, side / w, side / h,
                    wrap_angle(-atan2f(-(e[1] - l[1]) * h, (e[0] - l[0]) * w))};
    return r;
}

// LandmarksSmoothingCalculator: a one-euro filter per coordinate, in pixels, with speeds relative to the face size.
static void smooth_landmarks(FaceTracker* t, float* points, int iw, int ih, double now) {
    const float scale[3] = {(float)iw, (float)ih, (float)iw};
    float lo[2] = {FLT_MAX, FLT_MAX}, hi[2] = {-FLT_MAX, -FLT_MAX};
    for (int i = 0; i < POINTS * 3; i++) {
        points[i] *= scale[i % 3];
        if (i % 3 == 2) continue;
        lo[i % 3] = minf(lo[i % 3], points[i]);
        hi[i % 3] = maxf(hi[i % 3], points[i]);
    }
    const float size = (hi[0] - lo[0] + hi[1] - lo[1]) / 2;
    if (t->filtering && (t->filter_w != iw || t->filter_h != ih)) t->filtering = false;
    if (size >= 1e-6f) {
        if (!t->filtering) {
            memcpy(t->last, points, sizeof t->last);
            memcpy(t->smooth, points, sizeof t->smooth);
            memset(t->speed, 0, sizeof t->speed);
            t->filtering = true;
            t->filter_w = iw;
            t->filter_h = ih;
            t->filter_t = now;
        } else {
            // a repeated or earlier timestamp counts as a very short frame, MediaPipe refuses it
            const double dt = now - t->filter_t > 1e-4 ? now - t->filter_t : 1e-4;
            if (now > t->filter_t) t->filter_t = now;
            const float turn = (float)(2 * (double)SPUD_PI * dt), rate = (float)(1.0 / dt) / size;
            const float a_speed = turn / (1 + turn); // cutoff 1 Hz for the speed; 0.05 Hz + 80 x speed for the value
            for (int i = 0; i < POINTS * 3; i++) {
                const float v = points[i], speed = a_speed * (v - t->last[i]) * rate + (1 - a_speed) * t->speed[i];
                const float c = turn * (0.05f + 80.0f * fabsf(speed)), a = c / (1 + c);
                t->last[i] = v;
                t->speed[i] = speed;
                t->smooth[i] = points[i] = a * v + (1 - a) * t->smooth[i];
            }
        }
    }
    for (int i = 0; i < POINTS * 3; i++) points[i] /= scale[i % 3];
}

// ---- head pose (face_geometry: geometry_pipeline.cc, procrustes_solver.cc) ------------------------
typedef struct Pose { double r[3][3], t[3], scale; } Pose; // target = scale * r * source + t

// The rotation closest to a (a = u s v', returns u v' with the weakest axis flipped if that is a mirror image).
static bool nearest_rotation(double a[3][3], double r[3][3]) {
    double s[3][3], v[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) s[i][j] = a[0][i] * a[0][j] + a[1][i] * a[1][j] + a[2][i] * a[2][j];
    for (int sweep = 0; sweep < 12; sweep++) { // Jacobi eigenvectors of a'a
        for (int p = 0; p < 2; p++) {
            for (int q = p + 1; q < 3; q++) {
                if (fabs(s[p][q]) < 1e-300) continue;
                const double th = (s[q][q] - s[p][p]) / (2 * s[p][q]);
                const double tn = (th < 0 ? -1 : 1) / (fabs(th) + sqrt(th * th + 1)), c = 1 / sqrt(tn * tn + 1), d = tn * c;
                for (int k = 0; k < 3; k++) {
                    const double x = s[k][p], y = s[k][q];
                    s[k][p] = c * x - d * y;
                    s[k][q] = d * x + c * y;
                }
                for (int k = 0; k < 3; k++) {
                    const double x = s[p][k], y = s[q][k], vx = v[k][p], vy = v[k][q];
                    s[p][k] = c * x - d * y;
                    s[q][k] = d * x + c * y;
                    v[k][p] = c * vx - d * vy;
                    v[k][q] = d * vx + c * vy;
                }
            }
        }
    }
    int i0 = 0, i2 = 0; // strongest and weakest axis
    for (int i = 1; i < 3; i++) {
        if (s[i][i] > s[i0][i0]) i0 = i;
        if (s[i][i] <= s[i2][i2]) i2 = i;
    }
    if (i0 == i2) return false;
    const int order[2] = {i0, 3 - i0 - i2};
    double u[3][3], w[3][3]; // columns as rows: two from the decomposition, the third closes a right-handed frame
    for (int n = 0; n < 2; n++) {
        for (int k = 0; k < 3; k++) {
            w[n][k] = v[k][order[n]];
            u[n][k] = a[k][0] * v[0][order[n]] + a[k][1] * v[1][order[n]] + a[k][2] * v[2][order[n]];
        }
        const double along = n ? u[0][0] * u[1][0] + u[0][1] * u[1][1] + u[0][2] * u[1][2] : 0;
        for (int k = 0; k < 3 && n; k++) u[1][k] -= along * u[0][k];
        const double len = sqrt(u[n][0] * u[n][0] + u[n][1] * u[n][1] + u[n][2] * u[n][2]);
        if (!(len > 1e-12)) return false;
        for (int k = 0; k < 3; k++) u[n][k] /= len;
    }
    for (int k = 0; k < 3; k++) {
        const int i = (k + 1) % 3, j = (k + 2) % 3;
        u[2][k] = u[0][i] * u[1][j] - u[0][j] * u[1][i];
        w[2][k] = w[0][i] * w[1][j] - w[0][j] * w[1][i];
    }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r[i][j] = u[0][i] * w[0][j] + u[1][i] * w[1][j] + u[2][i] * w[2][j];
    return true;
}

static bool fit_pose(const FaceTracker* t, const double (*target)[3], Pose* p) {
    double total = 0, sc[3] = {0, 0, 0}, tc[3] = {0, 0, 0};
    for (int i = 0; i < MESH; i++) {
        const double w = t->weight[i];
        total += w;
        for (int k = 0; k < 3; k++) {
            sc[k] += w * t->canonical[i][k];
            tc[k] += w * target[i][k];
        }
    }
    double a[3][3] = {{0}}, spread = 0, match = 0;
    for (int i = 0; i < MESH; i++) {
        const double w = t->weight[i];
        if (w == 0) continue;
        for (int k = 0; k < 3; k++) {
            const double s = t->canonical[i][k] - sc[k] / total;
            for (int j = 0; j < 3; j++) a[j][k] += w * target[i][j] * s;
            spread += w * s * t->canonical[i][k];
        }
    }
    if (!(spread > 1e-9) || !nearest_rotation(a, p->r)) return false;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) match += p->r[i][j] * a[i][j];
    p->scale = match / spread;
    if (!(p->scale > 1e-9)) return false;
    for (int i = 0; i < 3; i++)
        p->t[i] = (tc[i] - p->scale * (p->r[i][0] * sc[0] + p->r[i][1] * sc[1] + p->r[i][2] * sc[2])) / total;
    return true;
}

// Landmarks at a guessed scale in front of a camera with a 63 degree vertical field of view (near plane 1 cm).
static void place(const double (*screen)[3], double depth, double scale, double (*out)[3]) {
    for (int i = 0; i < MESH; i++) {
        const double z = (screen[i][2] - depth + 1.0) / scale;
        out[i][0] = screen[i][0] * z;
        out[i][1] = screen[i][1] * z;
        out[i][2] = -z;
    }
}

static bool head_pose(const FaceTracker* t, const float* points, double aspect, float m[16]) {
    const double top = tan(0.5 * 63.0 * (double)SPUD_PI / 180.0), right = top * aspect;
    double screen[MESH][3], metric[MESH][3], depth = 0;
    for (int i = 0; i < MESH; i++) {
        screen[i][0] = (points[3 * i] * 2.0 - 1.0) * right;
        screen[i][1] = (1.0 - points[3 * i + 1] * 2.0) * top;
        screen[i][2] = points[3 * i + 2] * 2.0 * right;
        depth += screen[i][2] / MESH;
        metric[i][0] = screen[i][0];
        metric[i][1] = screen[i][1];
        metric[i][2] = -screen[i][2];
    }
    Pose p;
    if (!fit_pose(t, (const double (*)[3])metric, &p)) return false;
    const double first = p.scale;
    place((const double (*)[3])screen, depth, first, metric);
    if (!fit_pose(t, (const double (*)[3])metric, &p)) return false;
    place((const double (*)[3])screen, depth, first * p.scale, metric);
    if (!fit_pose(t, (const double (*)[3])metric, &p)) return false;
    for (int c = 0; c < 3; c++) {
        for (int r = 0; r < 3; r++) m[c * 4 + r] = (float)(p.scale * p.r[r][c]);
        m[c * 4 + 3] = 0;
        m[12 + c] = (float)p.t[c];
    }
    m[15] = 1;
    return true;
}

// ---- interface -----------------------------------------------------------------------------------
static uint32_t crc32_of(const uint8_t* p, size_t n) {
    uint32_t table[16], c = ~0u; // by half bytes: small, and the file is read once
    for (uint32_t i = 0; i < 16; i++) {
        uint32_t v = i;
        for (int k = 0; k < 4; k++) v = v & 1 ? v >> 1 ^ 0xEDB88320u : v >> 1;
        table[i] = v;
    }
    for (size_t i = 0; i < n; i++) {
        c = c >> 4 ^ table[(c ^ p[i]) & 15];
        c = c >> 4 ^ table[(c ^ (uint32_t)(p[i] >> 4)) & 15];
    }
    return ~c;
}

static bool net_shape_is(NnNet* n, int size, int outputs, const int (*want)[3]) {
    int w, h, stride, c;
    nn_net_input(n, &w, &h, &stride);
    if (w != size || h != size || nn_net_outputs(n) != outputs) return false;
    for (int i = 0; i < outputs; i++) {
        nn_net_output(n, i, &h, &w, &c);
        if (h != want[i][0] || w != want[i][1] || c != want[i][2]) return false;
    }
    return true;
}

FaceTracker* face_tracker_create(const void* blob, size_t size, int threads, char* err, size_t err_cap) {
    static const int detector_shape[4][3] = {{16, 16, 2}, {8, 8, 6}, {16, 16, 2 * BOX}, {8, 8, 6 * BOX}};
    static const int landmark_shape[2][3] = {{1, 1, POINTS * 3}, {1, 1, 1}};
    const char* problem = NULL;
    NnReader r = {(const uint8_t*)blob, blob ? size : 0, false};
    const uint8_t* magic = nn_read(&r, 4);
    const uint32_t version = nn_read_u32(&r), total = nn_read_u32(&r), crc = nn_read_u32(&r);
    if (r.bad || memcmp(magic, "SPFT", 4) != 0) problem = "not a face model file";
    else if (version != 1) problem = "face model file of another version";
    else if (total != size) problem = "face model file is cut short";
    else if (crc32_of(r.p, r.left) != crc) problem = "face model file is damaged";
    if (problem) {
        if (err && err_cap) str_copy(err, err_cap, problem);
        return NULL;
    }
    FaceTracker* t = XNEW(FaceTracker);
    t->k = nn_kernels_pick();
    t->pool = nn_pool_create(threads);
    t->detector = nn_net_load(&r, t->k, t->pool);
    if (t->detector) t->landmarker = nn_net_load(&r, t->k, t->pool);
    if (t->landmarker) t->mixer = nn_mixer_load(&r, t->k, t->pool);
    const uint32_t n = t->mixer ? nn_read_u32(&r) : 0;
    const uint8_t* face = n == MESH ? nn_read(&r, MESH * 4 * sizeof(float)) : NULL; // every target is little endian
    if (!face || r.left || !net_shape_is(t->detector, 128, 4, detector_shape) ||
        !net_shape_is(t->landmarker, 256, 2, landmark_shape)) {
        if (err && err_cap) str_copy(err, err_cap, "face model file does not hold the expected models");
        face_tracker_destroy(t);
        return NULL;
    }
    memcpy(t->canonical, face, sizeof t->canonical);
    memcpy(t->weight, face + sizeof t->canonical, sizeof t->weight);
    return t;
}

void face_tracker_destroy(FaceTracker* t) {
    if (!t) return;
    nn_net_free(t->detector);
    nn_net_free(t->landmarker);
    nn_mixer_free(t->mixer);
    nn_pool_destroy(t->pool);
    free(t);
}

void face_tracker_reset(FaceTracker* t) { t->has_rect = t->filtering = false; }
void face_tracker_set_quality(FaceTracker* t, int level) { (void)t, (void)level; } // see face_track.h
const char* face_tracker_cpu(void) { return nn_kernels_pick()->name; }

static bool process(FaceTracker* t, const NnCrop* image, double now, FaceResult* out) {
    double t0 = time_now();
    const bool followed = t->has_rect;
    if (!followed) {
        t->has_rect = detect(t, image, &t->rect);
        out->ms_detect = (float)ms_since(t0);
        if (!t->has_rect) return false;
        t0 = time_now();
    }
    Rect rect = t->rect;
    t->has_rect = false;
    if (!rect_ok(&rect)) return false;
    out->presence = find_landmarks(t, image, &rect, out->landmarks);
    if (followed && !(out->presence > 0.5f)) { // MediaPipe looks again in the next picture; near profile that loses every other one
        const double t1 = time_now();
        if (detect(t, image, &rect) && rect_ok(&rect)) out->presence = find_landmarks(t, image, &rect, out->landmarks);
        out->ms_detect = (float)ms_since(t1);
    }
    if (!(out->presence > 0.5f)) {
        out->ms_landmarks = (float)ms_since(t0);
        return false;
    }
    t->rect = next_rect(out->landmarks, (float)image->w, (float)image->h); // from the unfiltered points
    t->has_rect = true;
    smooth_landmarks(t, out->landmarks, image->w, image->h, now);
    const bool posed = head_pose(t, out->landmarks, (double)image->w / image->h, out->matrix);
    out->ms_landmarks = (float)ms_since(t0);
    if (!posed) return false;

    t0 = time_now();
    float xy[NN_MIXER_POINTS * 2];
    for (int i = 0; i < NN_MIXER_POINTS; i++) {
        xy[2 * i] = out->landmarks[3 * blendshape_points[i]] * (float)image->w;
        xy[2 * i + 1] = out->landmarks[3 * blendshape_points[i] + 1] * (float)image->h;
    }
    nn_mixer_run(t->mixer, xy, out->blendshapes);
    out->ms_blendshapes = (float)ms_since(t0);
    return true;
}

bool face_tracker_process(FaceTracker* t, const uint8_t* pixels, int w, int h, int stride, int bytes_per_pixel, bool bgr,
                          double t_seconds, FaceResult* out) {
    memset(out, 0, sizeof *out);
    if (!pixels || w < 1 || h < 1 || w > 16384 || h > 16384 || (bytes_per_pixel != 3 && bytes_per_pixel != 4) ||
        stride < w * bytes_per_pixel) {
        face_tracker_reset(t);
        return false;
    }
    const NnCrop image = {pixels, w, h, stride, bytes_per_pixel, bgr, false, 1.0f, 0.0f};
    const unsigned mode = nn_fp_enter();
    out->detected = process(t, &image, t_seconds, out);
    nn_fp_leave(mode);
    if (!out->detected) {
        t->filtering = false;
        memset(out->blendshapes, 0, sizeof out->blendshapes);
        memset(out->matrix, 0, sizeof out->matrix);
        memset(out->landmarks, 0, sizeof out->landmarks);
    }
    return out->detected;
}
