// base.c - see base.h
#include "base.h"
#include <ctype.h>
#include <stdarg.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// ---- logging ------------------------------------------------------------------------------------
#define LOG_LINES 256
#define LOG_WIDTH 240
static char g_log[LOG_LINES][LOG_WIDTH];
static int g_log_head, g_log_count;
static FILE* g_log_file;
#ifdef _WIN32
static SRWLOCK g_log_lock = SRWLOCK_INIT;
static void lock_log(void) { AcquireSRWLockExclusive(&g_log_lock); }
static void unlock_log(void) { ReleaseSRWLockExclusive(&g_log_lock); }
#else
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
static void lock_log(void) { pthread_mutex_lock(&g_log_lock); }
static void unlock_log(void) { pthread_mutex_unlock(&g_log_lock); }
#endif

void log_line(const char* fmt, ...) {
    char line[LOG_WIDTH];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    lock_log();
    memcpy(g_log[g_log_head], line, sizeof line);
    g_log_head = (g_log_head + 1) % LOG_LINES;
    if (g_log_count < LOG_LINES) g_log_count++;
    fprintf(stderr, "%s\n", line);
    if (g_log_file) { fprintf(g_log_file, "%s\n", line); fflush(g_log_file); }
    unlock_log();
#ifdef _WIN32
    OutputDebugStringA(line);
    OutputDebugStringA("\n");
#endif
}
int log_count(void) { return g_log_count; }
const char* log_get(int i) {
    if (i < 0 || i >= g_log_count) return "";
    return g_log[(g_log_head - g_log_count + i + LOG_LINES * 2) % LOG_LINES];
}

// ---- memory -------------------------------------------------------------------------------------
static void out_of_memory(size_t n) {
    fprintf(stderr, "out of memory (%llu bytes)\n", (unsigned long long)n);
#ifdef _WIN32
    MessageBoxA(NULL, "Out of memory. Close some other programs, or pick a smaller avatar.", "spudtuber", MB_ICONERROR);
#endif
    exit(1);
}
void* xmalloc(size_t n) {
    void* p = malloc(n ? n : 1);
    if (!p) out_of_memory(n);
    return p;
}
void* xcalloc(size_t n, size_t size) {
    void* p = calloc(n ? n : 1, size ? size : 1);
    if (!p) out_of_memory(n * size);
    return p;
}
void* xrealloc(void* p, size_t n) {
    p = realloc(p, n ? n : 1);
    if (!p) out_of_memory(n);
    return p;
}
char* xstrdup(const char* s) {
    size_t n = strlen(s) + 1;
    return (char*)memcpy(xmalloc(n), s, n);
}

// ---- strings ------------------------------------------------------------------------------------
void str_copy(char* dst, size_t cap, const char* src) {
    size_t n = src ? strlen(src) : 0;
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((uint8_t)src[n] & 0xC0) == 0x80) n--; // never cut inside a UTF-8 character
    }
    memmove(dst, src, n);
    dst[n] = 0;
}
void str_format(char* dst, size_t cap, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(dst, cap, fmt, ap);
    va_end(ap);
}
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
bool str_ieq(const char* a, const char* b) {
    while (*a && lower((uint8_t)*a) == lower((uint8_t)*b)) a++, b++;
    return lower((uint8_t)*a) == lower((uint8_t)*b);
}
const char* str_ifind(const char* hay, const char* needle) {
    if (!*needle) return hay;
    for (; *hay; hay++) {
        const char *h = hay, *n = needle;
        while (*n && lower((uint8_t)*h) == lower((uint8_t)*n)) h++, n++;
        if (!*n) return hay;
    }
    return NULL;
}
bool str_iends(const char* s, const char* suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && str_ieq(s + a - b, suffix);
}
const char* path_base(const char* path) {
    const char* r = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') r = p + 1;
    return r;
}

// ---- files --------------------------------------------------------------------------------------
#ifdef _WIN32
static wchar_t* widen(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t* w = (wchar_t*)xmalloc((size_t)n * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
static FILE* open_file(const char* path, const wchar_t* mode) {
    wchar_t* w = widen(path);
    FILE* f = _wfopen(w, mode);
    free(w);
    return f;
}
#define OPEN(path, mode) open_file(path, L##mode)
#else
#define OPEN(path, mode) fopen(path, mode)
#endif

void log_set_file(const char* path) {
    lock_log();
    if (g_log_file) fclose(g_log_file);
    g_log_file = path ? OPEN(path, "wb") : NULL;
    unlock_log();
}

uint8_t* file_read(const char* path, size_t* size) {
    FileMap m;
    if (size) *size = 0;
    if (!file_map(path, &m)) return NULL;
    uint8_t* p = (uint8_t*)xmalloc(m.size + 1);
    memcpy(p, m.data, m.size);
    p[m.size] = 0;
    if (size) *size = m.size;
    file_unmap(&m);
    return p;
}

bool file_write(const char* path, const void* data, size_t size) {
    char tmp[1024];
    str_format(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = OPEN(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, size, f) == size;
    ok = fflush(f) == 0 && ok;
    ok = fclose(f) == 0 && ok;
#ifdef _WIN32
    wchar_t *a = widen(tmp), *b = widen(path);
    if (ok) ok = MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) DeleteFileW(a);
    free(a);
    free(b);
#else
    if (ok) ok = rename(tmp, path) == 0;
    if (!ok) unlink(tmp);
#endif
    return ok;
}

bool file_exists(const char* path) {
#ifdef _WIN32
    wchar_t* w = widen(path);
    DWORD a = GetFileAttributesW(w);
    free(w);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
#endif
}

bool file_map(const char* path, FileMap* m) {
    memset(m, 0, sizeof *m);
#ifdef _WIN32
    wchar_t* w = widen(path);
    HANDLE f = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f, &sz)) { CloseHandle(f); return false; }
    if (sz.QuadPart == 0) { CloseHandle(f); m->data = (const uint8_t*)""; return true; }
    HANDLE h = CreateFileMappingW(f, NULL, PAGE_READONLY, 0, 0, NULL);
    const void* p = h ? MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0) : NULL;
    if (!p) { if (h) CloseHandle(h); CloseHandle(f); return false; }
    m->data = (const uint8_t*)p;
    m->size = (size_t)sz.QuadPart;
    m->h0 = f;
    m->h1 = h;
    return true;
#else
    int fd = open(path, O_RDONLY);
    struct stat st;
    if (fd < 0) return false;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { close(fd); return false; }
    if (st.st_size == 0) { close(fd); m->data = (const uint8_t*)""; return true; }
    void* p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (p == MAP_FAILED) return false;
    m->data = (const uint8_t*)p;
    m->size = (size_t)st.st_size;
    m->h0 = p;
    return true;
#endif
}
void file_unmap(FileMap* m) {
#ifdef _WIN32
    if (m->h1) { UnmapViewOfFile(m->data); CloseHandle((HANDLE)m->h1); CloseHandle((HANDLE)m->h0); }
#else
    if (m->h0) munmap(m->h0, m->size);
#endif
    memset(m, 0, sizeof *m);
}

double time_now(void) {
#ifdef _WIN32
    static double inv;
    LARGE_INTEGER t;
    if (inv == 0) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); inv = 1.0 / (double)f.QuadPart; }
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * inv;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
}

// ---- math ---------------------------------------------------------------------------------------
quat q_axis_angle(vec3 axis, float rad) {
    axis = v3_norm(axis);
    float s = sinf(rad * 0.5f);
    return q_make(axis.x * s, axis.y * s, axis.z * s, cosf(rad * 0.5f));
}
quat q_from_to(vec3 a, vec3 b) {
    a = v3_norm(a);
    b = v3_norm(b);
    float d = v3_dot(a, b);
    if (d < -0.999999f) { // opposite: any perpendicular axis
        vec3 axis = fabsf(a.x) < 0.9f ? v3_cross(v3(1, 0, 0), a) : v3_cross(v3(0, 1, 0), a);
        return q_axis_angle(axis, SPUD_PI);
    }
    vec3 c = v3_cross(a, b);
    return q_norm(q_make(c.x, c.y, c.z, 1.0f + d));
}
quat q_slerp(quat a, quat b, float t) {
    float d = q_dot(a, b);
    if (d < 0) { b = q_make(-b.x, -b.y, -b.z, -b.w); d = -d; }
    float wa, wb;
    if (d > 0.9995f) { wa = 1.0f - t; wb = t; }
    else {
        float th = acosf(d), s = 1.0f / sinf(th);
        wa = sinf((1.0f - t) * th) * s;
        wb = sinf(t * th) * s;
    }
    return q_norm(q_make(a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb));
}
quat q_look(vec3 f, vec3 up) {
    f = v3_norm(f);
    if (v3_len2(f) < 0.5f) return q_id();
    vec3 r = v3_cross(up, f);
    if (v3_len2(r) < 1e-10f) return q_from_to(v3(0, 0, 1), f);
    r = v3_norm(r);
    vec3 u = v3_cross(f, r);
    mat4 m = {{r.x, r.y, r.z, 0, u.x, u.y, u.z, 0, f.x, f.y, f.z, 0, 0, 0, 0, 1}};
    return q_from_mat(&m);
}
quat q_euler(vec3 e) {
    float hx = e.x * DEG2RAD * 0.5f, hy = e.y * DEG2RAD * 0.5f, hz = e.z * DEG2RAD * 0.5f;
    quat x = q_make(sinf(hx), 0, 0, cosf(hx)), y = q_make(0, sinf(hy), 0, cosf(hy)), z = q_make(0, 0, sinf(hz), cosf(hz));
    return q_mul(y, q_mul(x, z));
}
vec3 q_to_euler(quat q) {
    q = q_norm(q);
    float sx = 2.0f * (q.w * q.x - q.y * q.z); // R = Ry Rx Rz
    vec3 e;
    if (fabsf(sx) > 0.99999f) { // looking straight up or down: roll is folded into yaw
        e.x = sx > 0 ? 90.0f : -90.0f;
        e.y = 2.0f * atan2f(q.y, q.w) * RAD2DEG;
        e.z = 0;
    } else {
        e.x = asinf(sx) * RAD2DEG;
        e.y = atan2f(2.0f * (q.x * q.z + q.w * q.y), 1.0f - 2.0f * (q.x * q.x + q.y * q.y)) * RAD2DEG;
        e.z = atan2f(2.0f * (q.x * q.y + q.w * q.z), 1.0f - 2.0f * (q.x * q.x + q.z * q.z)) * RAD2DEG;
    }
    if (e.y > 180.0f) e.y -= 360.0f;
    if (e.y < -180.0f) e.y += 360.0f;
    return e;
}
quat q_from_mat(const mat4* mm) {
    const float* m = mm->m; // m[col*4+row]
    float r00 = m[0], r10 = m[1], r20 = m[2], r01 = m[4], r11 = m[5], r21 = m[6], r02 = m[8], r12 = m[9], r22 = m[10];
    float tr = r00 + r11 + r22;
    quat q;
    if (tr > 0) {
        float s = sqrtf(tr + 1.0f) * 2.0f;
        q = q_make((r21 - r12) / s, (r02 - r20) / s, (r10 - r01) / s, 0.25f * s);
    } else if (r00 > r11 && r00 > r22) {
        float s = sqrtf(1.0f + r00 - r11 - r22) * 2.0f;
        q = q_make(0.25f * s, (r01 + r10) / s, (r02 + r20) / s, (r21 - r12) / s);
    } else if (r11 > r22) {
        float s = sqrtf(1.0f + r11 - r00 - r22) * 2.0f;
        q = q_make((r01 + r10) / s, 0.25f * s, (r12 + r21) / s, (r02 - r20) / s);
    } else {
        float s = sqrtf(1.0f + r22 - r00 - r11) * 2.0f;
        q = q_make((r02 + r20) / s, (r12 + r21) / s, 0.25f * s, (r10 - r01) / s);
    }
    return q_norm(q);
}
mat4 m4_id(void) {
    mat4 r = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    return r;
}
mat4 m4_mul(mat4 a, mat4 b) {
    mat4 r;
    for (int c = 0; c < 4; c++)
        for (int i = 0; i < 4; i++)
            r.m[c * 4 + i] = a.m[i] * b.m[c * 4] + a.m[4 + i] * b.m[c * 4 + 1] + a.m[8 + i] * b.m[c * 4 + 2] +
                             a.m[12 + i] * b.m[c * 4 + 3];
    return r;
}
mat4 m4_trs(vec3 t, quat q, vec3 s) {
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z, xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    mat4 r = {{(1 - 2 * (yy + zz)) * s.x, 2 * (xy + wz) * s.x, 2 * (xz - wy) * s.x, 0,
               2 * (xy - wz) * s.y, (1 - 2 * (xx + zz)) * s.y, 2 * (yz + wx) * s.y, 0,
               2 * (xz + wy) * s.z, 2 * (yz - wx) * s.z, (1 - 2 * (xx + yy)) * s.z, 0, t.x, t.y, t.z, 1}};
    return r;
}
mat4 m4_inv_affine(mat4 a) {
    const float* m = a.m;
    vec3 c0 = v3(m[0], m[1], m[2]), c1 = v3(m[4], m[5], m[6]), c2 = v3(m[8], m[9], m[10]), t = v3(m[12], m[13], m[14]);
    vec3 r0 = v3_cross(c1, c2), r1 = v3_cross(c2, c0), r2 = v3_cross(c0, c1);
    float det = v3_dot(c0, r0);
    float inv = fabsf(det) > 1e-30f ? 1.0f / det : 0.0f;
    r0 = v3_mul(r0, inv);
    r1 = v3_mul(r1, inv);
    r2 = v3_mul(r2, inv);
    mat4 r = {{r0.x, r1.x, r2.x, 0, r0.y, r1.y, r2.y, 0, r0.z, r1.z, r2.z, 0, -v3_dot(r0, t), -v3_dot(r1, t),
               -v3_dot(r2, t), 1}};
    return r;
}
void m4_decompose(mat4 m, vec3* t, quat* r, vec3* s) {
    vec3 x = v3(m.m[0], m.m[1], m.m[2]), y = v3(m.m[4], m.m[5], m.m[6]), z = v3(m.m[8], m.m[9], m.m[10]);
    vec3 sc = v3(v3_len(x), v3_len(y), v3_len(z));
    if (v3_dot(v3_cross(x, y), z) < 0) sc.x = -sc.x; // mirrored
    if (t) *t = v3(m.m[12], m.m[13], m.m[14]);
    if (s) *s = sc;
    if (r) {
        x = v3_mul(x, fabsf(sc.x) > 1e-20f ? 1.0f / sc.x : 0);
        y = v3_mul(y, sc.y > 1e-20f ? 1.0f / sc.y : 0);
        z = v3_mul(z, sc.z > 1e-20f ? 1.0f / sc.z : 0);
        mat4 n = {{x.x, x.y, x.z, 0, y.x, y.y, y.z, 0, z.x, z.y, z.z, 0, 0, 0, 0, 1}};
        *r = q_from_mat(&n);
    }
}
mat4 m4_perspective(float fovy, float aspect, float zn, float zf) {
    float h = 1.0f / tanf(fovy * 0.5f), a = zf / (zf - zn);
    mat4 r = {{h / aspect, 0, 0, 0, 0, h, 0, 0, 0, 0, a, 1, 0, 0, -zn * a, 0}};
    return r;
}
mat4 m4_look(vec3 eye, quat rot) { return m4_inv_affine(m4_trs(eye, rot, v3(1, 1, 1))); }

float smooth_damp(float cur, float target, float* vel, float smooth_time, float dt) {
    if (dt <= 0.0f) return cur;
    smooth_time = maxf(smooth_time, 0.0001f);
    float w = 2.0f / smooth_time, x = w * dt, e = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);
    float d = cur - target, tmp = (*vel + w * d) * dt;
    *vel = (*vel - w * tmp) * e;
    float out = target + (d + tmp) * e;
    if ((target - cur > 0.0f) == (out > target)) { // never overshoot
        out = target;
        *vel = 0;
    }
    return out;
}
