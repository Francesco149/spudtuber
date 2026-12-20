// platform.h - the few things every system does its own way
#pragma once
#include "base.h"
#ifdef __cplusplus
extern "C" {
#endif

void platform_exe_dir(char* out, size_t cap);              // no trailing separator
void platform_data_dir(char* out, size_t cap);             // where settings live: beside the program if writable, else per user
void platform_args(int argc, char** argv);                 // console output when started from one
bool platform_open_file(char* out, size_t cap, const char* title, const char* what, const char* const* exts); // the system's dialog
void platform_open_folder(const char* path);
bool platform_is_dir(const char* path);
bool platform_make_dir(const char* path);
int platform_list_dir(const char* path, void (*each)(const char* name, bool dir, void* user), void* user);
bool platform_copy_file(const char* from, const char* to);
void platform_fit_window(int* w, int* h);                  // shrink a wanted window size to what the screen has room for
void platform_window_ready(void);                          // once, after the window exists
void platform_set_on_top(bool on);
const char* platform_system_font(void);                    // a font with Japanese glyphs, or NULL
const char* platform_gpu_name(void);
void platform_thread_rank(void);                           // each thread that must be on time calls it now and then: follows the priority
double platform_thread_ms(void);                           // processor time the calling thread has had, to tell working from waiting
float platform_cpu_percent(void);                          // of this process, 100 = one core
size_t platform_memory(void);                              // bytes of this process
bool platform_find_warudo(char* out, size_t cap);          // its StreamingAssets folder
void platform_steady(void);                                // exact timers, and no slowing down while another window is in front
bool platform_in_front(void);
const char* platform_gpu_state(void);                      // graphics memory in use and allowed
void platform_set_priority(int level);                     // 0 normal, 1 above normal, 2 high. Cheap: call it again to undo what others set

// microphone: the callback gets mono floats on its own thread
typedef void (*MicCallback)(const float* samples, int count, int rate, void* user);
typedef struct MicDevice { char name[128]; char id[256]; } MicDevice;
int mic_list(MicDevice* out, int cap);
void* mic_open(const char* name, MicCallback cb, void* user, char* err, size_t err_cap); // by name or id; "" = the default
bool mic_alive(void* mic);
void mic_close(void* mic);

// sharing the picture with other programs through Spout (Windows)
typedef struct SharedOutput SharedOutput;
SharedOutput* shared_output_create(const char* name, int w, int h); // NULL where it does not exist
void shared_output_publish(SharedOutput* s, const void* native_texture); // a BGRA8 texture of that size; after sg_commit
void shared_output_destroy(SharedOutput* s);

#ifdef __cplusplus
}
#endif
