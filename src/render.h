// render.h - draws one avatar and the background into an offscreen target, then composites it to the window, to a
// shared texture for OBS, or to memory for a screenshot
#pragma once
#include "pose.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef enum BackgroundType { BG_TRANSPARENT, BG_COLOR, BG_GRADIENT, BG_IMAGE } BackgroundType;

typedef struct RenderSettings {
    float scale;             // render resolution / output resolution
    int msaa;                // 1, 2, 4, 8 (clamped to what the GPU does)
    bool fxaa, lite, outlines, bloom;
    int max_texture;         // longest side in pixels
    float bloom_strength, bloom_threshold;
    float brightness, contrast, saturation;
    int bg_type;             // BackgroundType
    vec3 bg_color, bg_color2; // sRGB, as a colour picker shows them
    float bg_brightness;
    vec3 light_color, ambient_color; // sRGB
    float light_intensity, ambient_intensity;
    float light_yaw, light_pitch; // degrees; 0,0 = from the camera's side, straight ahead of the avatar
    float shade_strength, outline_scale;
} RenderSettings;

typedef struct RenderCamera { vec3 eye; quat rot; float fov_y; float near_z, far_z; bool ortho; } RenderCamera; // fov in degrees

typedef struct RenderStats { int draws, triangles, vertices; float ms_cpu; int width, height, msaa; } RenderStats;

void render_init(void);
void render_shutdown(void);
void render_set_avatar(const Avatar* a, int max_texture);   // uploads; NULL clears
bool render_set_background_image(const uint8_t* rgba, int w, int h); // NULL clears
// draws the scene at w x h (output pixels); call once per frame before any composite
void render_scene(const Pose* pose, const RenderCamera* cam, const RenderSettings* s, int w, int h);
// fullscreen draw into the current pass; format/samples must match the pass
void render_composite(const RenderSettings* s, int pixel_format, bool premultiplied, bool opaque, bool checker, float pan); // pan: fraction of the width the picture moves right
const RenderStats* render_stats(void);
const char* render_gpu_name(void);

// a second copy of the output in a BGRA8 texture (for OBS, screenshots)
typedef struct RenderOutput RenderOutput;
RenderOutput* render_output_create(int w, int h);
const void* render_output_native(const RenderOutput* o);     // the ID3D11Texture2D, NULL elsewhere
void render_output_draw(RenderOutput* o, const RenderSettings* s, bool premultiplied, bool opaque, void (*over)(void)); // over: more drawing on top
bool render_output_read(RenderOutput* o, uint8_t* bgra);    // after sg_commit; slow, for screenshots and tests
void render_output_destroy(RenderOutput* o);

#ifdef __cplusplus
}
#endif
