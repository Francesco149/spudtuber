// app.h - the program's state, shared by the main loop and the panel
#pragma once
#include "avatar.h"
#include "cloth.h"
#include "config.h"
#include "platform.h"
#include "pose.h"
#include "render.h"
#include "rig.h"
#include "tracker.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { TAB_FACE = 1 };                       // of the panel's pages the only one the main loop needs to know
typedef enum LoadState { LOAD_IDLE, LOAD_RUNNING } LoadState;
typedef struct WarudoFind {                  // what was found on this computer
    bool present;
    char root[1024];                         // StreamingAssets
    char scenes[16][128]; int scene_count;
    char characters[64][128]; int character_count;
} WarudoFind;

typedef struct App {
    Config cfg;
    char data_dir[1024], config_path[1100], avatars_dir[1100];
    Avatar* avatar; Pose* pose; Rig* rig; ClothSim* cloth;
    LoadState load; char load_name[256]; char notice[512]; double notice_until; bool notice_bad;
    char library[64][256]; int library_count; // files in avatars/
    RenderCamera cam; float frame_h; vec3 home;  // a framing that fits this avatar
    bool panel, hovered; int tab;
    WarudoFind warudo; bool offer_warudo;
    TrackFrame track; float vowel[5], voice;
    bool mic_on; char mic_message[256]; MicDevice mics[24]; int mic_count;
    bool sharing; char share_message[128];
    float fps, frame_ms, pause_ms, cpu; size_t memory;
    Preview preview;
    bool quit, no_ui, fullscreen_output;
    bool test_motion;                        // --demo: move without a camera
} App;
extern App app;

void app_load_avatar(const char* path);      // in the background; "" = the built-in one
void app_add_avatar(const char* path);       // copies it into avatars/ and loads it
void app_scan_library(void);
void app_notice(bool bad, const char* fmt, ...);
void app_frame_avatar(void);                 // camera back to the default view
void app_quality(int q);
void app_mark_dirty(void);                   // settings changed: save soon
bool app_import_warudo(const char* scene);   // a scene name from app.warudo
void app_screenshot(void);
void app_restart_mic(void);

// ui.cpp
void ui_init(void);
void ui_frame(int w, int h, double dt);
void ui_draw(void);
float ui_pan(void);                          // how far the picture moves over so the panel does not cover the avatar
bool ui_event(const void* sapp_event);       // true = the panel used it
void ui_shutdown(void);

// warudo_scene.c
typedef struct WarudoScene { char character[512]; bool has_camera; vec3 cam_pos; quat cam_rot; float cam_fov; char note[512]; } WarudoScene;
bool warudo_import_scene(const char* root, const char* scene, Config* cfg, WarudoScene* out, char* err, size_t err_cap);
void warudo_find(WarudoFind* f);

#ifdef __cplusplus
}
#endif
