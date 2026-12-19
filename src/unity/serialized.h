// serialized.h - reads Unity's SerializedFile with the type trees stored in it, so no class layout is hard-coded.
// An object becomes a light tree of values (UVal) addressed by path: u_float(&o, "serializeData.damping.value", 0).
// Arrays of fixed-size elements (vertices, pointers, curve keys) stay as bytes in the file and are read in place.
#pragma once
#include "../base.h"

typedef struct UTree UTree; // a prepared type tree
typedef enum UKind { U_NONE, U_INT, U_UINT, U_FLOAT, U_STRING, U_STRUCT, U_ARRAY, U_FIXED, U_FIXED_ARRAY } UKind;
typedef struct UVal {
    UKind kind;
    int n;                  // string length, struct members, array elements
    const char* name;       // member name
    union {
        int64_t i;
        double f;
        const char* s;      // NUL-terminated
        struct UVal* c;     // members or elements
        const uint8_t* p;   // U_FIXED, U_FIXED_ARRAY: bytes in the file
    } v;
    const UTree* tree;      // of the bytes
    int node, stride;       // type of the bytes (of one element for an array)
} UVal;

typedef struct UObject { int64_t id; int class_id; int type; uint64_t off; uint32_t size; } UObject;

// Memory for parsed objects: freed all at once. `full` is set when a broken file asks for too much.
typedef struct UArena { struct UChunk* head; size_t used, limit; bool full; } UArena;
void* u_alloc(UArena* a, size_t n); // zeroed, NULL past the limit
void u_arena_free(UArena* a);

typedef struct USerialized USerialized;
USerialized* u_open(uint8_t* data, size_t size, char* err, size_t err_cap); // takes data over
void u_close(USerialized* f);
int u_object_count(const USerialized* f);
const UObject* u_object(const USerialized* f, int i);
const UObject* u_by_id(const USerialized* f, int64_t id);
bool u_parse(USerialized* f, const UObject* o, UArena* a, UVal* out);

bool u_get(const UVal* v, const char* path, UVal* out);  // dotted member names; false and U_NONE if missing
UVal u_at(const UVal* array, int i);
int u_len(const UVal* v, const char* path);              // elements; path NULL = v itself
double u_float(const UVal* v, const char* path, double missing);
int64_t u_int(const UVal* v, const char* path, int64_t missing);
const char* u_str(const UVal* v, const char* path);      // "" if missing
int64_t u_ref(const UVal* v, const char* path);          // object id of a pointer inside the same file, else 0
vec3 u_vec3(const UVal* v, const char* path, vec3 missing);
quat u_quat(const UVal* v, const char* path);
// Bytes of a fixed array whose elements are at least `min_stride` long, for bulk reads. NULL if it is not one.
const uint8_t* u_bytes(const UVal* v, const char* path, int min_stride, int* count, int* stride);

enum { // class ids used here
    UC_GAME_OBJECT = 1, UC_TRANSFORM = 4, UC_MATERIAL = 21, UC_MESH_RENDERER = 23, UC_TEXTURE2D = 28, UC_MESH_FILTER = 33,
    UC_MESH = 43, UC_SHADER = 48, UC_AVATAR = 90, UC_ANIMATOR = 95, UC_MONO_BEHAVIOUR = 114, UC_MONO_SCRIPT = 115,
    UC_SKINNED_MESH_RENDERER = 137, UC_ASSET_BUNDLE = 142, UC_RECT_TRANSFORM = 224
};
int u_index(const USerialized* f, int64_t id); // position in the sorted object list, -1 if missing
