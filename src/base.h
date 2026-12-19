// base.h - small shared helpers: types, math, memory, files. No dependencies beyond libc.
// Conventions used everywhere in the app (same as Unity, so imported settings keep their meaning):
//   left-handed, +X right, +Y up, +Z forward (an avatar faces +Z), metres, quaternions xyzw,
//   mat4 column-major (m[col*4+row]), column vectors.
#pragma once
#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ARRAY_LEN(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define SPUD_PI 3.14159265358979323846f
#define DEG2RAD (SPUD_PI / 180.0f)
#define RAD2DEG (180.0f / SPUD_PI)

// ---- logging and errors -------------------------------------------------------------------------
void log_line(const char* fmt, ...);        // one line to stderr, the debugger and the ring the UI shows
int log_count(void);                        // lines kept in the ring
const char* log_get(int i);                 // 0 = oldest kept
void log_set_file(const char* path);        // also append to this file (NULL: stop)

// ---- memory: allocation failure is fatal (message, then exit), so callers never check ------------
void* xmalloc(size_t n);
void* xcalloc(size_t n, size_t size);
void* xrealloc(void* p, size_t n);
char* xstrdup(const char* s);
#define XNEW(T) ((T*)xcalloc(1, sizeof(T)))
#define XNEW_N(T, n) ((T*)xcalloc((size_t)(n) > 0 ? (size_t)(n) : 1, sizeof(T)))

// ---- strings (always NUL-terminated, truncate) ----------------------------------------------------
void str_copy(char* dst, size_t cap, const char* src);
void str_format(char* dst, size_t cap, const char* fmt, ...);
bool str_ieq(const char* a, const char* b);               // ASCII case-insensitive equality
const char* str_ifind(const char* hay, const char* needle); // ASCII case-insensitive strstr
bool str_iends(const char* s, const char* suffix);
const char* path_base(const char* path);                  // after the last / or backslash

// ---- files (paths are UTF-8 on every OS) -----------------------------------------------------------
uint8_t* file_read(const char* path, size_t* size);       // malloc'd, one extra NUL byte; NULL on failure
bool file_write(const char* path, const void* data, size_t size); // through a temp file, then a rename
bool file_exists(const char* path);
typedef struct FileMap { const uint8_t* data; size_t size; void* h0; void* h1; } FileMap;
bool file_map(const char* path, FileMap* m);              // read-only view
void file_unmap(FileMap* m);

double time_now(void);                                     // seconds, monotonic

// ---- math ------------------------------------------------------------------------------------------
typedef struct { float x, y; } vec2;
typedef struct { float x, y, z; } vec3;
typedef struct { float x, y, z, w; } vec4;
typedef struct { float x, y, z, w; } quat;
typedef struct { float m[16]; } mat4;

static inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static inline float clamp01(float v) { return clampf(v, 0.0f, 1.0f); }
static inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static inline float minf(float a, float b) { return a < b ? a : b; }
static inline float maxf(float a, float b) { return a > b ? a : b; }
static inline int mini(int a, int b) { return a < b ? a : b; }
static inline int maxi(int a, int b) { return a > b ? a : b; }

static inline vec3 v3(float x, float y, float z) { vec3 r = {x, y, z}; return r; }
static inline vec3 v3_add(vec3 a, vec3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline vec3 v3_sub(vec3 a, vec3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline vec3 v3_mul(vec3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static inline vec3 v3_scale(vec3 a, vec3 b) { return v3(a.x * b.x, a.y * b.y, a.z * b.z); }
static inline vec3 v3_madd(vec3 a, vec3 b, float s) { return v3(a.x + b.x * s, a.y + b.y * s, a.z + b.z * s); }
static inline float v3_dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline vec3 v3_cross(vec3 a, vec3 b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline float v3_len2(vec3 a) { return v3_dot(a, a); }
static inline float v3_len(vec3 a) { return sqrtf(v3_dot(a, a)); }
static inline vec3 v3_norm(vec3 a) { float l = v3_len(a); return l > 1e-12f ? v3_mul(a, 1.0f / l) : v3(0, 0, 0); }
static inline vec3 v3_lerp(vec3 a, vec3 b, float t) { return v3_madd(a, v3_sub(b, a), t); }

static inline quat q_make(float x, float y, float z, float w) { quat q = {x, y, z, w}; return q; }
static inline quat q_id(void) { return q_make(0, 0, 0, 1); }
static inline quat q_conj(quat q) { return q_make(-q.x, -q.y, -q.z, q.w); }
static inline float q_dot(quat a, quat b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
static inline quat q_norm(quat q) {
    float l = sqrtf(q_dot(q, q));
    if (l < 1e-12f) return q_id();
    l = 1.0f / l;
    return q_make(q.x * l, q.y * l, q.z * l, q.w * l);
}
static inline quat q_mul(quat a, quat b) { // apply b first, then a
    return q_make(a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                  a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z);
}
static inline vec3 q_rot(quat q, vec3 v) {
    vec3 u = v3(q.x, q.y, q.z), t = v3_mul(v3_cross(u, v), 2.0f);
    return v3_add(v3_add(v, v3_mul(t, q.w)), v3_cross(u, t));
}
quat q_axis_angle(vec3 axis, float radians);
quat q_from_to(vec3 from, vec3 to);             // shortest arc
quat q_slerp(quat a, quat b, float t);          // t is not clamped
quat q_look(vec3 forward, vec3 up);             // Unity's Quaternion.LookRotation
quat q_euler(vec3 degrees);                     // Unity's Quaternion.Euler: Z, then X, then Y
vec3 q_to_euler(quat q);                        // its inverse, degrees wrapped to [-180, 180]
quat q_from_mat(const mat4* m);                 // rotation of an orthonormalised 3x3

mat4 m4_id(void);
mat4 m4_mul(mat4 a, mat4 b);                    // a * b
mat4 m4_trs(vec3 t, quat r, vec3 s);
mat4 m4_inv_affine(mat4 m);                     // any invertible affine matrix
void m4_decompose(mat4 m, vec3* t, quat* r, vec3* s);
mat4 m4_perspective(float fovy_rad, float aspect, float zn, float zf); // left-handed, depth 0..1
mat4 m4_look(vec3 eye, quat rot);               // view matrix of a camera at eye with world rotation rot
static inline vec3 m4_point(const mat4* m, vec3 p) {
    const float* a = m->m;
    return v3(a[0] * p.x + a[4] * p.y + a[8] * p.z + a[12], a[1] * p.x + a[5] * p.y + a[9] * p.z + a[13],
              a[2] * p.x + a[6] * p.y + a[10] * p.z + a[14]);
}
static inline vec3 m4_dir(const mat4* m, vec3 p) {
    const float* a = m->m;
    return v3(a[0] * p.x + a[4] * p.y + a[8] * p.z, a[1] * p.x + a[5] * p.y + a[9] * p.z,
              a[2] * p.x + a[6] * p.y + a[10] * p.z);
}

// critically damped follow (Unity's Mathf.SmoothDamp, no speed cap)
float smooth_damp(float current, float target, float* velocity, float smooth_time, float dt);

#ifdef __cplusplus
}
#endif
