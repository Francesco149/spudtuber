// json.h - a small JSON reader (DOM) and writer. Tolerates a BOM; rejects anything else that is not JSON.
#pragma once
#include "base.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef enum JsonType { JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT } JsonType;
typedef struct Json {
    JsonType type;
    const char* key;         // inside an object
    const char* str;         // string value
    double num;              // number, or 0/1 for a bool
    int count;               // children
    struct Json** items;
} Json;

// All readers accept NULL and wrong types and then return the default, so lookups can be chained without checks.
Json* json_parse(const char* text, size_t len, char* err, size_t err_cap); // NULL on error
void json_free(Json* root);
const Json* json_get(const Json* obj, const char* key);
const Json* json_at(const Json* arr, int i);
static inline int json_len(const Json* j) { return j && (j->type == JSON_ARRAY || j->type == JSON_OBJECT) ? j->count : 0; }
double json_num(const Json* j, double def);
static inline float json_f(const Json* obj, const char* key, float def) { return (float)json_num(json_get(obj, key), def); }
int json_int(const Json* obj, const char* key, int def);
bool json_bool(const Json* obj, const char* key, bool def);
const char* json_str(const Json* obj, const char* key, const char* def);

typedef struct JsonWriter { char* buf; size_t len, cap; int depth; bool first; } JsonWriter;
void jw_begin(JsonWriter* w, const char* key, char open);  // '{' or '['; key NULL inside arrays and at the root
void jw_end(JsonWriter* w, char close);
void jw_num(JsonWriter* w, const char* key, double v);
void jw_int(JsonWriter* w, const char* key, int v);
void jw_bool(JsonWriter* w, const char* key, bool v);
void jw_str(JsonWriter* w, const char* key, const char* v);

#ifdef __cplusplus
}
#endif
