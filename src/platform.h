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
void platform_window_ready(void);                          // once, after the window exists
void platform_set_on_top(bool on);
bool platform_set_transparent(bool on);                    // false: not possible here
bool platform_can_be_transparent(void);
const char* platform_system_font(void);                    // a font with Japanese glyphs, or NULL
const char* platform_gpu_name(void);
float platform_cpu_percent(void);                          // of this process, 100 = one core
size_t platform_memory(void);                              // bytes of this process
bool platform_find_warudo(char* out, size_t cap);          // its StreamingAssets folder
void platform_play_nice(void);                             // priorities and timers that keep other programs smooth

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
const void* shared_output_texture(SharedOutput* s);        // native BGRA8 texture to draw into
void shared_output_publish(SharedOutput* s);               // after drawing
void shared_output_destroy(SharedOutput* s);

#ifdef __cplusplus
}
#endif
