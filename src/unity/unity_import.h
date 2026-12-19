// unity_import.h - shared by the parts of the .warudo importer (not for the rest of the app).
#pragma once
#include "../avatar.h"
#include "container.h"
#include "serialized.h"

// A component of the prefab that is a script. Scripts that came with the mod are stored by the mod tool as a graph
// of links (umod.c); `val` already is the plain object in both cases.
typedef struct Script { int node; int64_t id; const char* cls; bool enabled; UVal val; } Script;

typedef struct TexRequest { int64_t id; bool flip; void* source; } TexRequest; // flip: top row first (see texture.c)
typedef struct MatExtra { float rim_base_mix, rim_replace, matcap_base_mix; } MatExtra;

typedef struct Import {
    Bundle* bundle;
    USerialized* file;
    UArena mem;              // lives until the end of the import
    Avatar* a;
    // per node
    const char** full_name;
    int64_t* node_object;
    bool* active;
    mat4* rest;              // the prefab's pose, node to model space
    int root;                // node of the Animator
    int64_t animator_avatar;
    // per object of the file, in its sorted order
    int* node_of;            // GameObject or Transform -> node, else -1
    int* mesh_of;            // renderer -> AvMesh, else -1
    int* material_of;        // Material -> AvMaterial, else -1
    int* script_of;          // script object -> index in scripts, else -1
    int script_count;
    Script* scripts;
    TexRequest* tex;         // one per AvTexture
    MatExtra* extra;         // one per AvMaterial
    size_t spent;            // geometry and pixels so far
} Import;

static inline int import_node(const Import* im, int64_t id) { int i = u_index(im->file, id); return i < 0 ? -1 : im->node_of[i]; }
// A small broken file can name the same big object thousands of times; this keeps the sum sane.
static inline bool import_spend(Import* im, size_t bytes) {
    if (bytes > ((size_t)3 << 30) - im->spent) return false;
    im->spent += bytes;
    return true;
}
void push_int(int** list, int* count, int v);
static inline float srgb_linear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static inline bool starts_with(const char* s, const char* p) { return !strncmp(s, p, strlen(p)); }

// umod.c
typedef struct UmodLink { int64_t game_object; int64_t link_id; int64_t target; } UmodLink;
typedef struct UmodLinks { int count; UmodLink* items; } UmodLinks;
void umod_collect(UmodLinks* l, int64_t game_object, const UVal* cache); // from the per-object link table
void umod_links_sort(UmodLinks* l);
bool umod_convert(UArena* mem, const UmodLinks* l, const UVal* behaviour, UVal* out);

// import_mesh.c: every renderer of the prefab
bool import_meshes(Import* im, char* err, size_t err_cap);
// texture.c
int texture_request(Import* im, int64_t id, bool flip);  // AvTexture index or -1
void textures_describe(Import* im);                      // while the asset file is in memory
bool textures_load(Import* im);                          // afterwards: the pixels, straight into place
void texture_forget(Import* im, int texture);          // the notes kept in between
vec3 texture_average(const AvTexture* t);                // linear, from the smallest level
// bcn.c: block decoders, 16 RGBA pixels, first row first
void bc1_decode(const uint8_t* b, uint8_t out[64], bool opaque);
void bc3_decode(const uint8_t* b, uint8_t out[64]);
void bc4_decode(const uint8_t* b, uint8_t out[64], int channel);
void bc7_decode(const uint8_t* b, uint8_t out[64]);
// material_map.c
int material_request(Import* im, int64_t id);            // AvMaterial index or -1
void materials_finish(Import* im);                       // what needs the pixels
// import_cloth.c
void import_cloth(Import* im);
