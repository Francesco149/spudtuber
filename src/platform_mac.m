// platform_mac.m - enough of macOS to develop on. Cameras and microphones are not done here yet: use a file: camera.
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#include "capture.h"
#include "platform.h"
#include "sokol/sokol_app.h"
#include "sokol/sokol_gfx.h"
#include <dirent.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

void platform_exe_dir(char* out, size_t cap) {
    char raw[2048];
    uint32_t n = sizeof raw;
    if (_NSGetExecutablePath(raw, &n) != 0) { str_copy(out, cap, "."); return; }
    char* real = realpath(raw, NULL);
    str_copy(out, cap, real ? real : raw);
    free(real);
    char* s = strrchr(out, '/');
    if (s) *s = 0;
}
void platform_data_dir(char* out, size_t cap) {
    platform_exe_dir(out, cap);
    if (access(out, W_OK) == 0) return;
    str_format(out, cap, "%s/Library/Application Support/Spudtuber", getenv("HOME"));
    platform_make_dir(out);
}
void platform_args(int argc, char** argv) { (void)argc; (void)argv; }
bool platform_open_file(char* out, size_t cap, const char* title, const char* what, const char* const* exts) {
    (void)what; (void)exts;
    NSOpenPanel* p = [NSOpenPanel openPanel];
    p.message = [NSString stringWithUTF8String:title];
    if ([p runModal] != NSModalResponseOK) return false;
    str_copy(out, cap, p.URL.path.UTF8String);
    return true;
}
void platform_open_folder(const char* path) { [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:[NSString stringWithUTF8String:path]]]; }
bool platform_is_dir(const char* path) { struct stat s; return stat(path, &s) == 0 && S_ISDIR(s.st_mode); }
bool platform_make_dir(const char* path) { return mkdir(path, 0755) == 0 || platform_is_dir(path); }
int platform_list_dir(const char* path, void (*each)(const char*, bool, void*), void* user) {
    DIR* d = opendir(path);
    int n = 0;
    if (!d) return 0;
    for (struct dirent* e; (e = readdir(d));) if (e->d_name[0] != '.') { each(e->d_name, e->d_type == DT_DIR, user); n++; }
    closedir(d);
    return n;
}
bool platform_copy_file(const char* from, const char* to) {
    FileMap m;
    if (!file_map(from, &m)) return false;
    bool ok = file_write(to, m.data, m.size);
    file_unmap(&m);
    return ok;
}
void platform_fit_window(int* w, int* h) { (void)w; (void)h; }
void platform_window_ready(void) {}
void platform_set_on_top(bool on) { NSWindow* w = (__bridge NSWindow*)sapp_macos_get_window(); w.level = on ? NSFloatingWindowLevel : NSNormalWindowLevel; }
const char* platform_system_font(void) { const char* f = "/System/Library/Fonts/ヒラギノ角ゴシック W3.ttc"; return file_exists(f) ? f : NULL; }
const char* platform_gpu_name(void) {
    static char n[128];
    if (!*n) str_copy(n, sizeof n, ((__bridge id<MTLDevice>)sg_mtl_device()).name.UTF8String);
    return n;
}
double platform_thread_ms(void) { return (double)clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) * 1e-6; }
float platform_cpu_percent(void) {
    static double t0, c0;
    struct rusage u;
    getrusage(RUSAGE_SELF, &u);
    double t = time_now(), c = (double)u.ru_utime.tv_sec + u.ru_stime.tv_sec + (u.ru_utime.tv_usec + u.ru_stime.tv_usec) * 1e-6;
    float r = t0 > 0 && t > t0 ? (float)((c - c0) / (t - t0) * 100) : 0;
    t0 = t;
    c0 = c;
    return r;
}
size_t platform_memory(void) {
    task_vm_info_data_t i;
    mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    return task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&i, &n) == KERN_SUCCESS ? (size_t)i.phys_footprint : 0;
}
bool platform_find_warudo(char* out, size_t cap) { // for tests: point SPUDTUBER_WARUDO at a StreamingAssets copy
    const char* e = getenv("SPUDTUBER_WARUDO");
    if (!e || !platform_is_dir(e)) return false;
    str_copy(out, cap, e);
    return true;
}
void platform_steady(void) {}
void platform_thread_rank(void) {}
bool platform_in_front(void) { return NSApp.active; }
const char* platform_gpu_state(void) { return "unknown"; }
void platform_set_priority(int level) { (void)level; }

int mic_list(MicDevice* out, int cap) { (void)out; (void)cap; return 0; }
void* mic_open(const char* name, MicCallback cb, void* user, char* err, size_t n) { (void)name; (void)cb; (void)user; str_format(err, n, "Microphones are not supported on macOS yet"); return NULL; }
bool mic_alive(void* m) { (void)m; return false; }
void mic_close(void* m) { (void)m; }
SharedOutput* shared_output_create(const char* name, int w, int h) { (void)name; (void)w; (void)h; return NULL; }
void shared_output_publish(SharedOutput* s, const void* t) { (void)s; (void)t; }
void shared_output_destroy(SharedOutput* s) { (void)s; }
int cam_list(CamDevice* out, int cap) { (void)out; (void)cap; return 0; }
void* cam_open(const CamDevice* d, int fps, char* err, size_t n, char* info, size_t in) { (void)d; (void)fps; (void)info; (void)in; str_format(err, n, "cameras are not supported on macOS yet"); return NULL; }
int cam_read(void* c, CamFrame* f, int t) { (void)c; (void)f; (void)t; return -1; }
void cam_close(void* c) { (void)c; }

bool gpu_read_texture(sg_image img, int w, int h, uint8_t* bgra) {
    id<MTLDevice> dev = (__bridge id<MTLDevice>)sg_mtl_device();
    sg_mtl_image_info info = sg_mtl_query_image_info(img);
    id<MTLTexture> tex = (__bridge id<MTLTexture>)info.tex[info.active_slot];
    id<MTLCommandQueue> q = [dev newCommandQueue];
    id<MTLBuffer> buf = [dev newBufferWithLength:(NSUInteger)(w * h * 4) options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> cb = [q commandBuffer];
    id<MTLBlitCommandEncoder> e = [cb blitCommandEncoder];
    usleep(30000); // the frame was committed on another queue
    [e copyFromTexture:tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake((NSUInteger)w, (NSUInteger)h, 1)
                 toBuffer:buf destinationOffset:0 destinationBytesPerRow:(NSUInteger)w * 4 destinationBytesPerImage:(NSUInteger)(w * h * 4)];
    [e endEncoding];
    [cb commit];
    [cb waitUntilCompleted];
    memcpy(bgra, buf.contents, (size_t)(w * h * 4));
    return true;
}
