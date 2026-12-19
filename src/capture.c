// capture.c - see capture.h
#include "capture.h"
#include "thread.h"

static uint8_t u8(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }
static void put_yuv(uint8_t* d, int y, int u, int v, bool full) { // BT.601, what webcams send
    int c = full ? y * 256 : (y - 16) * 298;
    d[0] = u8((c + (full ? 454 : 516) * u + 128) >> 8);
    d[1] = u8((c - (full ? 88 : 100) * u - (full ? 183 : 208) * v + 128) >> 8);
    d[2] = u8((c + (full ? 359 : 409) * v + 128) >> 8);
}
void convert_yuy2(const uint8_t* src, int w, int h, int stride, bool uyvy, uint8_t* dst) {
    for (int y = 0; y < h; y++, src += stride)
        for (int x = 0; x + 1 < w; x += 2, dst += 6) {
            const uint8_t* s = src + x * 2;
            int y0 = s[uyvy], y1 = s[2 + uyvy], u = s[1 - uyvy] - 128, v = s[3 - uyvy] - 128;
            put_yuv(dst, y0, u, v, false);
            put_yuv(dst + 3, y1, u, v, false);
        }
}
void convert_420(const uint8_t* yp, int ys, const uint8_t* up, const uint8_t* vp, int uvs, int step, int w, int h, bool full, uint8_t* dst) {
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++, dst += 3) {
            int o = (y / 2) * uvs + (x / 2) * step;
            put_yuv(dst, yp[y * ys + x], up[o] - 128, vp[o] - 128, full);
        }
}

struct Capture {
    void* cam;                 // system camera, or
    FileMap file; size_t pos, first; int w, h; double fps, next; uint8_t* rgb; // a .y4m file, looped
    char info[160];
};
static bool open_y4m(Capture* c, const char* path, char* err, size_t err_cap) {
    if (!file_map(path, &c->file)) { str_format(err, err_cap, "cannot open %s", path); return false; }
    const char* p = (const char*)c->file.data;
    size_t n = 0;
    while (n < c->file.size && n < 512 && p[n] != '\n') n++;
    char head[513];
    memcpy(head, p, n);
    head[n] = 0;
    int num = 30, den = 1;
    char *w = strstr(head, " W"), *h = strstr(head, " H"), *f = strstr(head, " F"), *cs = strstr(head, " C");
    if (strncmp(head, "YUV4MPEG2", 9) || !w || !h || (cs && strncmp(cs, " C420", 5))) { str_format(err, err_cap, "%s is not a 4:2:0 .y4m file", path_base(path)); return false; }
    c->w = atoi(w + 2);
    c->h = atoi(h + 2);
    if (f) sscanf(f, " F%d:%d", &num, &den);
    c->fps = den > 0 && num > 0 ? (double)num / den : 30;
    c->first = c->pos = n + 1;
    if (c->w < 16 || c->h < 16 || c->w > 4096 || c->h > 4096) { str_format(err, err_cap, "bad size in %s", path_base(path)); return false; }
    c->rgb = (uint8_t*)xmalloc((size_t)c->w * (size_t)c->h * 3);
    str_format(c->info, sizeof c->info, "%s, %dx%d %.0f fps", path_base(path), c->w, c->h, c->fps);
    return true;
}
static int read_y4m(Capture* c, CamFrame* f, int timeout_ms) {
    double now = time_now();
    if (c->next == 0) c->next = now;
    if (c->next > now) {
        double wait = minf((float)(c->next - now), (float)timeout_ms * 0.001f);
        sleep_ms((int)(wait * 1000) + 1);
        if (c->next > time_now()) return 0;
    }
    c->next = maxf(0, (float)(time_now() - c->next)) > 0.2f ? time_now() : c->next + 1 / c->fps;
    size_t cw = (size_t)(c->w + 1) / 2, ch = (size_t)(c->h + 1) / 2, luma = (size_t)c->w * (size_t)c->h, need = luma + cw * ch * 2;
    for (int tries = 0; tries < 2; tries++) {
        size_t p = c->pos;
        if (p + 6 <= c->file.size && !memcmp(c->file.data + p, "FRAME", 5)) {
            while (p < c->file.size && c->file.data[p] != '\n') p++;
            p++;
            if (p + need <= c->file.size) {
                const uint8_t* y = c->file.data + p;
                convert_420(y, c->w, y + luma, y + luma + cw * ch, (int)cw, 1, c->w, c->h, false, c->rgb);
                c->pos = p + need;
                *f = (CamFrame){c->rgb, c->w, c->h, c->w * 3, 3, true, time_now()};
                return 1;
            }
        }
        c->pos = c->first;
    }
    return -1;
}

int capture_list(CamDevice* out, int cap) { return cam_list(out, cap); }
Capture* capture_open(const char* name, int fps, char* err, size_t err_cap) {
    Capture* c = XNEW(Capture);
    if (!strncmp(name, "file:", 5)) {
        if (open_y4m(c, name + 5, err, err_cap)) return c;
        capture_close(c);
        return NULL;
    }
    CamDevice d[16];
    int n = cam_list(d, ARRAY_LEN(d)), pick = -1;
    for (int i = 0; i < n && pick < 0; i++) if (!strcmp(d[i].id, name) || str_ieq(d[i].name, name)) pick = i;
    if (pick < 0 && !*name) // nothing chosen: prefer a real camera over virtual ones that may only show a logo
        for (int pass = 0; pass < 2 && pick < 0; pass++)
            for (int i = 0; i < n && pick < 0; i++)
                if (pass || !(str_ifind(d[i].name, "virtual") || str_ifind(d[i].name, "WarudoCam") || str_ifind(d[i].name, "VSeeFace") || str_ifind(d[i].name, "VTubeStudio") || str_ifind(d[i].name, "screen-capture") || str_ifind(d[i].name, "NDI"))) pick = i;
    if (pick < 0) { str_format(err, err_cap, n ? "\"%s\" is not connected" : "no camera found", name); free(c); return NULL; }
    c->cam = cam_open(&d[pick], fps, err, err_cap, c->info, sizeof c->info);
    if (!c->cam) { free(c); return NULL; }
    return c;
}
int capture_read(Capture* c, CamFrame* f, int timeout_ms) { return c->cam ? cam_read(c->cam, f, timeout_ms) : read_y4m(c, f, timeout_ms); }
void capture_info(const Capture* c, char* out, size_t cap) { str_copy(out, cap, c->info); }
void capture_close(Capture* c) {
    if (!c) return;
    if (c->cam) cam_close(c->cam);
    file_unmap(&c->file);
    free(c->rgb);
    free(c);
}
