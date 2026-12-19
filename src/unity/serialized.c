#include "serialized.h"

// Names the engine keeps in a table of its own; type trees point into it by byte offset.
static const char COMMON_NAMES[] =
    "AABB\0" "AnimationClip\0" "AnimationCurve\0" "AnimationState\0" "Array\0" "Base\0" "BitField\0" "bitset\0"
    "bool\0" "char\0" "ColorRGBA\0" "Component\0" "data\0" "deque\0" "double\0" "dynamic_array\0" "FastPropertyName\0"
    "first\0" "float\0" "Font\0" "GameObject\0" "Generic Mono\0" "GradientNEW\0" "GUID\0" "GUIStyle\0" "int\0"
    "list\0" "long long\0" "map\0" "Matrix4x4f\0" "MdFour\0" "MonoBehaviour\0" "MonoScript\0" "m_ByteSize\0"
    "m_Curve\0" "m_EditorClassIdentifier\0" "m_EditorHideFlags\0" "m_Enabled\0" "m_ExtensionPtr\0" "m_GameObject\0"
    "m_Index\0" "m_IsArray\0" "m_IsStatic\0" "m_MetaFlag\0" "m_Name\0" "m_ObjectHideFlags\0" "m_PrefabInternal\0"
    "m_PrefabParentObject\0" "m_Script\0" "m_StaticEditorFlags\0" "m_Type\0" "m_Version\0" "Object\0" "pair\0"
    "PPtr<Component>\0" "PPtr<GameObject>\0" "PPtr<Material>\0" "PPtr<MonoBehaviour>\0" "PPtr<MonoScript>\0"
    "PPtr<Object>\0" "PPtr<Prefab>\0" "PPtr<Sprite>\0" "PPtr<TextAsset>\0" "PPtr<Texture>\0" "PPtr<Texture2D>\0"
    "PPtr<Transform>\0" "Prefab\0" "Quaternionf\0" "Rectf\0" "RectInt\0" "RectOffset\0" "second\0" "set\0" "short\0"
    "size\0" "SInt16\0" "SInt32\0" "SInt64\0" "SInt8\0" "staticvector\0" "string\0" "TextAsset\0" "TextMesh\0"
    "Texture\0" "Texture2D\0" "Transform\0" "TypelessData\0" "UInt16\0" "UInt32\0" "UInt64\0" "UInt8\0"
    "unsigned int\0" "unsigned long long\0" "unsigned short\0" "vector\0" "Vector2f\0" "Vector3f\0" "Vector4f\0"
    "m_ScriptingClassIdentifier\0" "Gradient\0" "Type*\0" "int2_storage\0" "int3_storage\0" "BoundsInt\0"
    "m_CorrespondingSourceObject\0" "m_PrefabInstance\0" "m_PrefabAsset\0" "FileSize\0" "Hash128\0"
    "RenderingLayerMask\0" "fixed_array\0" "EntityId\0" "LoadableObjectId\0" "LoadableSceneId\0";

// ---- arena ------------------------------------------------------------------------------------------
struct UChunk { struct UChunk* next; size_t used, cap; };
#define CHUNK_HEAD ((sizeof(struct UChunk) + 15) & ~(size_t)15)
void* u_alloc(UArena* a, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (a->full || n > a->limit - a->used) { a->full = true; return NULL; }
    a->used += n;
    if (!a->head || n > a->head->cap - a->head->used) {
        size_t cap = n > 1u << 18 ? n : 1u << 18;
        struct UChunk* c = (struct UChunk*)xmalloc(CHUNK_HEAD + cap);
        c->next = a->head;
        c->used = 0;
        c->cap = cap;
        a->head = c;
    }
    void* p = (char*)a->head + CHUNK_HEAD + a->head->used;
    a->head->used += n;
    return memset(p, 0, n);
}
void u_arena_free(UArena* a) {
    for (struct UChunk *c = a->head, *next; c; c = next) { next = c->next; free(c); }
    a->head = NULL;
    a->used = 0;
    a->full = false;
}

// ---- file -------------------------------------------------------------------------------------------
typedef enum TKind { T_STRUCT, T_INT, T_UINT, T_FLOAT, T_STRING, T_ARRAY, T_BYTES, T_REF_DATA } TKind;
typedef struct TNode {
    const char *type, *name;
    int level, next;   // next: first node after this one's children
    int size;          // bytes of one value when always the same and without padding rules, else -1
    uint8_t kind, width;
    bool align, is_array;
    int elem;          // arrays: node of the element
} TNode;
struct UTree { int count; TNode* nodes; };
typedef struct UType { int class_id; UTree tree; const char *cls, *ns, *assembly; } UType;
struct USerialized {
    uint8_t* data;
    size_t size;
    uint64_t data_off;
    int version, type_count, object_count, ref_count;
    UType *types, *refs;
    UObject* objects; // sorted by id
};
typedef struct Rd { const uint8_t* d; size_t at, end; bool bad; } Rd;

static uint32_t rd_bytes(Rd* r, int n) {
    if (r->bad || (size_t)n > r->end - r->at) { r->bad = true; return 0; }
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v |= (uint32_t)r->d[r->at + (size_t)i] << (8 * i);
    r->at += (size_t)n;
    return v;
}
static uint32_t rd32(Rd* r) { return rd_bytes(r, 4); }
static uint64_t rd64(Rd* r) { uint64_t lo = rd32(r); return lo | (uint64_t)rd32(r) << 32; }
static void rd_skip(Rd* r, size_t n) { if (r->bad || n > r->end - r->at) r->bad = true; else r->at += n; }
static void rd_align(Rd* r) { size_t a = (r->at + 3) & ~(size_t)3; if (a > r->end) r->bad = true; else r->at = a; }
static const char* rd_str(Rd* r) {
    const uint8_t* z = r->bad ? NULL : (const uint8_t*)memchr(r->d + r->at, 0, r->end - r->at);
    if (!z) { r->bad = true; return ""; }
    const char* s = (const char*)r->d + r->at;
    r->at = (size_t)(z - r->d) + 1;
    return s;
}

static void prim(TNode* t) {
    static const struct { const char* name; uint8_t kind, width; } P[] = {
        {"float", T_FLOAT, 4}, {"int", T_INT, 4}, {"UInt8", T_UINT, 1}, {"bool", T_UINT, 1}, {"SInt64", T_INT, 8}, {"unsigned int", T_UINT, 4},
        {"UInt32", T_UINT, 4}, {"SInt32", T_INT, 4}, {"UInt16", T_UINT, 2}, {"unsigned short", T_UINT, 2}, {"SInt16", T_INT, 2}, {"short", T_INT, 2},
        {"SInt8", T_INT, 1}, {"char", T_UINT, 1}, {"long long", T_INT, 8}, {"UInt64", T_UINT, 8}, {"unsigned long long", T_UINT, 8},
        {"FileSize", T_UINT, 8}, {"double", T_FLOAT, 8}, {"Type*", T_UINT, 4}};
    for (int i = 0; i < ARRAY_LEN(P); i++) if (!strcmp(t->type, P[i].name)) { t->kind = P[i].kind; t->width = P[i].width; return; }
}
static bool tree_prepare(UTree* t) {
    TNode* n = t->nodes;
    for (int i = t->count - 1; i >= 0; i--) { // children come after their parent, so they are ready first
        int k = i + 1;
        while (k < t->count && n[k].level > n[i].level) k = n[k].next;
        n[i].next = k;
        n[i].size = -1;
        int first = i + 1, kids = 0;
        for (int c = first; c < k; c = n[c].next) { if (n[c].level != n[i].level + 1) return false; kids++; }
        if (!kids) {
            prim(&n[i]);
            if (n[i].kind != T_STRUCT) n[i].size = n[i].align ? -1 : n[i].width;
            else if (!strcmp(n[i].type, "ReferencedObjectData")) n[i].kind = T_REF_DATA;
            else n[i].size = n[i].align ? -1 : 0; // a class without fields
            continue;
        }
        if (!strcmp(n[i].type, "TypelessData")) { if (kids != 2) return false; n[i].kind = T_BYTES; continue; }
        if (n[first].is_array) { // string, vector, map...: the one child "Array" holds the size and the element
            if (n[first].kind != T_ARRAY) return false;
            n[i].kind = !strcmp(n[i].type, "string") ? T_STRING : T_ARRAY;
            n[i].elem = n[first].elem;
            n[i].align |= n[first].align;
            continue;
        }
        if (n[i].is_array) {
            if (kids != 2) return false;
            n[i].kind = T_ARRAY;
            n[i].elem = n[first].next;
            continue;
        }
        int64_t size = 0;
        for (int c = first; c < k; c = n[c].next) size = size < 0 || n[c].size < 0 ? -1 : size + n[c].size;
        if (size >= 0 && size < 1 << 20 && !n[i].align) n[i].size = (int)size;
    }
    return t->count > 0 && n[0].next == t->count;
}
static bool read_tree(USerialized* f, Rd* r, UTree* t) {
    uint32_t count = rd32(r), names = rd32(r);
    size_t rec = f->version >= 19 ? 32 : 24;
    if (r->bad || count > (r->end - r->at) / rec) return false;
    const uint8_t *p = r->d + r->at, *strings = p + count * rec;
    rd_skip(r, count * rec);
    if (names > r->end - r->at) return false;
    rd_skip(r, names);
    if (names && strings[names - 1]) return false; // every name ends inside the table
    t->count = (int)count;
    t->nodes = XNEW_N(TNode, count);
    for (uint32_t i = 0; i < count; i++, p += rec) {
        TNode* n = &t->nodes[i];
        Rd q = {p, 2, rec, false};
        n->level = (int)rd_bytes(&q, 1);
        n->is_array = rd_bytes(&q, 1) & 1;
        for (int k = 0; k < 2; k++) {
            uint32_t o = rd32(&q);
            const char* s;
            if (o >> 31) { o &= 0x7FFFFFFF; s = o < sizeof COMMON_NAMES ? COMMON_NAMES + o : ""; }
            else { if (o >= names) return false; s = (const char*)strings + o; }
            if (k) n->name = s; else n->type = s;
        }
        q.at += 8;
        n->align = rd32(&q) & 0x4000;
        if (i ? n->level == 0 : n->level != 0) return false;
    }
    return tree_prepare(t);
}
static bool read_type(USerialized* f, Rd* r, UType* t, bool is_ref, bool trees) {
    t->cls = t->ns = t->assembly = "";
    t->class_id = (int32_t)rd32(r);
    rd_skip(r, 1);
    int script = (int16_t)rd_bytes(r, 2);
    if ((is_ref && script >= 0) || t->class_id == UC_MONO_BEHAVIOUR) rd_skip(r, 16);
    rd_skip(r, 16);
    if (r->bad) return false;
    if (!trees) return true;
    if (!read_tree(f, r, &t->tree)) return false;
    if (f->version >= 21) {
        if (is_ref) { t->cls = rd_str(r); t->ns = rd_str(r); t->assembly = rd_str(r); }
        else { uint32_t n = rd32(r); if (n > r->end / 4) return false; rd_skip(r, (size_t)n * 4); }
    }
    return !r->bad;
}
static int cmp_object(const void* a, const void* b) {
    int64_t x = ((const UObject*)a)->id, y = ((const UObject*)b)->id;
    return x < y ? -1 : x > y;
}
USerialized* u_open(uint8_t* d, size_t size, char* err, size_t cap) {
    USerialized* f = XNEW(USerialized);
    f->data = d;
    f->size = size;
    bool damaged = true;
    if (size < 64) goto fail;
#define BE32(o) ((uint32_t)d[o] << 24 | (uint32_t)d[(o) + 1] << 16 | (uint32_t)d[(o) + 2] << 8 | d[(o) + 3])
    f->version = (int)BE32(8);
    if (f->version < 17 || f->version > 22 || d[16]) {
        str_format(err, cap, "this file was made with an unsupported Unity version (asset format %d)", f->version);
        damaged = false;
        goto fail;
    }
    uint64_t meta = BE32(0);
    f->data_off = BE32(12);
    Rd r = {d, 20, size, false};
    if (f->version >= 22) {
        meta = BE32(20);
        f->data_off = (uint64_t)BE32(32) << 32 | BE32(36);
        r.at = 48;
    }
#undef BE32
    if (meta > size - r.at || f->data_off > size) goto fail;
    r.end = r.at + (size_t)meta;
    rd_str(&r); // engine version
    rd32(&r);   // platform
    bool trees = rd_bytes(&r, 1);
    if (!r.bad && !trees) { str_copy(err, cap, "this file has no type information, so it cannot be read"); damaged = false; goto fail; }
    uint32_t n = rd32(&r);
    if (r.bad || n > (r.end - r.at) / 23) goto fail;
    f->types = XNEW_N(UType, n);
    for (uint32_t i = 0; i < n; i++) { f->type_count++; if (!read_type(f, &r, &f->types[i], false, trees)) goto fail; }
    n = rd32(&r);
    if (r.bad || n > (r.end - r.at) / 20) goto fail;
    f->objects = XNEW_N(UObject, n);
    for (uint32_t i = 0; i < n; i++) {
        UObject* o = &f->objects[i];
        rd_align(&r);
        o->id = (int64_t)rd64(&r);
        o->off = f->version >= 22 ? rd64(&r) : rd32(&r);
        o->size = rd32(&r);
        o->type = (int)rd32(&r);
        if (r.bad || o->type < 0 || o->type >= f->type_count) goto fail;
        if (o->off > size - f->data_off || o->size > size - f->data_off - o->off) goto fail;
        o->off += f->data_off;
        o->class_id = f->types[o->type].class_id;
    }
    f->object_count = (int)n;
    qsort(f->objects, n, sizeof(UObject), cmp_object);
    n = rd32(&r); // script list
    for (uint32_t i = 0; i < n && !r.bad; i++) { rd32(&r); rd_align(&r); rd64(&r); }
    n = rd32(&r); // other files it points to
    for (uint32_t i = 0; i < n && !r.bad; i++) { rd_str(&r); rd_skip(&r, 20); rd_str(&r); }
    if (f->version >= 20) {
        n = rd32(&r);
        if (r.bad || n > (r.end - r.at) / 23) goto fail;
        f->refs = XNEW_N(UType, n);
        for (uint32_t i = 0; i < n; i++) { f->ref_count++; if (!read_type(f, &r, &f->refs[i], true, trees)) goto fail; }
    }
    if (r.bad) goto fail;
    return f;
fail:
    if (damaged) str_copy(err, cap, "this file is damaged: its list of objects cannot be read");
    u_close(f);
    return NULL;
}
void u_close(USerialized* f) {
    if (!f) return;
    for (int i = 0; i < f->type_count; i++) free(f->types[i].tree.nodes);
    for (int i = 0; i < f->ref_count; i++) free(f->refs[i].tree.nodes);
    free(f->types);
    free(f->refs);
    free(f->objects);
    free(f->data);
    free(f);
}
int u_object_count(const USerialized* f) { return f->object_count; }
const UObject* u_object(const USerialized* f, int i) { return &f->objects[i]; }
const UObject* u_by_id(const USerialized* f, int64_t id) {
    int lo = 0, hi = f->object_count;
    while (lo < hi) { int m = (lo + hi) / 2; if (f->objects[m].id < id) lo = m + 1; else hi = m; }
    return id && lo < f->object_count && f->objects[lo].id == id ? &f->objects[lo] : NULL;
}

// ---- values -----------------------------------------------------------------------------------------
typedef struct Parse { USerialized* f; UArena* a; Rd r; size_t base; bool in_registry; } Parse;

static bool read_prim(const TNode* t, const uint8_t* p, UVal* o) {
    uint64_t v = 0;
    for (int i = 0; i < t->width; i++) v |= (uint64_t)p[i] << (8 * i);
    if (t->kind == T_FLOAT) {
        o->kind = U_FLOAT;
        if (t->width == 8) memcpy(&o->v.f, &v, 8);
        else { float x; uint32_t w = (uint32_t)v; memcpy(&x, &w, 4); o->v.f = x; }
    } else {
        o->kind = t->kind == T_INT ? U_INT : U_UINT;
        if (t->kind == T_INT && t->width < 8 && v >> (8 * t->width - 1)) v |= ~(uint64_t)0 << (8 * t->width);
        memcpy(&o->v.i, &v, 8);
    }
    return true;
}
static bool parse_node(Parse* p, const UTree* t, int i, UVal* o, int depth);
static void p_align(Parse* p) { size_t a = p->base + ((p->r.at - p->base + 3) & ~(size_t)3); if (a > p->r.end) a = p->r.end; p->r.at = a; }

static bool parse_members(Parse* p, const UTree* t, int i, UVal* o, int depth) {
    const TNode* n = t->nodes;
    int kids = 0;
    for (int c = i + 1; c < n[i].next; c = n[c].next) kids++;
    o->kind = U_STRUCT;
    o->v.c = (UVal*)u_alloc(p->a, sizeof(UVal) * (size_t)kids);
    if (!o->v.c) return false;
    for (int c = i + 1; c < n[i].next; c = n[c].next) {
        UVal* k = &o->v.c[o->n++];
        k->name = n[c].name;
        if (n[c].kind == T_REF_DATA) { // the class was written just before it
            UVal type = {0};
            u_get(o, "type", &type);
            const char *cls = u_str(&type, "class"), *ns = u_str(&type, "ns"), *as = u_str(&type, "asm");
            if (!*cls) continue;
            UType* ref = NULL;
            for (int q = 0; q < p->f->ref_count && !ref; q++) {
                UType* u = &p->f->refs[q];
                if (!strcmp(u->cls, cls) && !strcmp(u->ns, ns) && !strcmp(u->assembly, as)) ref = u;
            }
            if (!ref || !parse_node(p, &ref->tree, 0, k, depth + 1)) return false;
            k->name = n[c].name;
            continue;
        }
        // only the outermost object stores the registry of referenced objects
        bool registry = !strcmp(n[c].type, "ManagedReferencesRegistry");
        if (registry && p->in_registry) continue;
        p->in_registry |= registry;
        if (!parse_node(p, t, c, k, depth + 1)) return false;
    }
    return true;
}
static bool parse_node(Parse* p, const UTree* t, int i, UVal* o, int depth) {
    const TNode* n = &t->nodes[i];
    Rd* r = &p->r;
    size_t left = r->end - r->at;
    if (depth > 100) return false;
    o->name = n->name;
    o->tree = t;
    switch (n->kind) {
    case T_INT: case T_UINT: case T_FLOAT:
        if (left < n->width) return false;
        read_prim(n, r->d + r->at, o);
        r->at += n->width;
        break;
    case T_STRING: case T_BYTES: {
        uint32_t len = rd32(r);
        if (r->bad || len > r->end - r->at) return false;
        o->n = (int)len;
        if (len > INT32_MAX) return false;
        if (n->kind == T_STRING) {
            char* s = (char*)u_alloc(p->a, (size_t)len + 1);
            if (!s) return false;
            memcpy(s, r->d + r->at, len);
            o->kind = U_STRING;
            o->v.s = s;
        } else { o->kind = U_FIXED_ARRAY; o->v.p = r->d + r->at; o->stride = 1; o->node = t->nodes[i + 1].next; }
        r->at += len;
        break;
    }
    case T_ARRAY: {
        uint32_t count = rd32(r);
        left = r->end - r->at;
        const TNode* e = &t->nodes[n->elem];
        if (r->bad || count > left) return false; // an element is at least a byte
        o->n = (int)count;
        if (e->size > 0) {
            if (count > left / (size_t)e->size) return false;
            o->kind = U_FIXED_ARRAY;
            o->v.p = r->d + r->at;
            o->stride = e->size;
            o->node = n->elem;
            r->at += (size_t)count * (size_t)e->size;
        } else {
            o->kind = U_ARRAY;
            o->v.c = (UVal*)u_alloc(p->a, sizeof(UVal) * (size_t)count);
            if (!o->v.c) return false;
            for (uint32_t k = 0; k < count; k++) if (!parse_node(p, t, n->elem, &o->v.c[k], depth + 1)) return false;
        }
        break;
    }
    case T_REF_DATA: return false;
    default:
        if (n->size > 0) {
            if (left < (size_t)n->size) return false;
            o->kind = U_FIXED;
            o->v.p = r->d + r->at;
            o->stride = n->size;
            o->node = i;
            r->at += (size_t)n->size;
        } else if (!parse_members(p, t, i, o, depth)) return false;
    }
    if (n->align) p_align(p);
    return true;
}
bool u_parse(USerialized* f, const UObject* o, UArena* a, UVal* out) {
    memset(out, 0, sizeof *out);
    if (!o) return false;
    Parse p = {f, a, {f->data, (size_t)o->off, (size_t)o->off + o->size, false}, (size_t)o->off, false};
    if (parse_node(&p, &f->types[o->type].tree, 0, out, 0)) return true;
    memset(out, 0, sizeof *out);
    return false;
}

static void from_bytes(const UTree* t, int node, const uint8_t* p, UVal* o) {
    const TNode* n = &t->nodes[node];
    memset(o, 0, sizeof *o);
    o->name = n->name;
    o->tree = t;
    if (n->kind == T_INT || n->kind == T_UINT || n->kind == T_FLOAT) { read_prim(n, p, o); return; }
    o->kind = U_FIXED;
    o->v.p = p;
    o->node = node;
    o->stride = n->size;
}
bool u_get(const UVal* v, const char* path, UVal* out) {
    UVal cur = *v;
    while (path && *path) {
        size_t n = strcspn(path, ".");
        UVal next = {0};
        if (cur.kind == U_STRUCT) {
            for (int i = 0; i < cur.n; i++) {
                const char* m = cur.v.c[i].name;
                if (m && !strncmp(m, path, n) && !m[n]) { next = cur.v.c[i]; break; }
            }
        } else if (cur.kind == U_FIXED) {
            const TNode* t = cur.tree->nodes;
            int at = 0;
            for (int c = cur.node + 1; c < t[cur.node].next; at += t[c].size, c = t[c].next)
                if (!strncmp(t[c].name, path, n) && !t[c].name[n]) { from_bytes(cur.tree, c, cur.v.p + at, &next); break; }
        }
        cur = next;
        if (cur.kind == U_NONE) break;
        path += n;
        if (*path == '.') path++;
    }
    *out = cur;
    return cur.kind != U_NONE;
}
UVal u_at(const UVal* a, int i) {
    UVal o = {0};
    if (i < 0 || i >= a->n) return o;
    if (a->kind == U_ARRAY) return a->v.c[i];
    if (a->kind == U_FIXED_ARRAY) from_bytes(a->tree, a->node, a->v.p + (size_t)i * (size_t)a->stride, &o);
    return o;
}
int u_len(const UVal* v, const char* path) {
    UVal o;
    return u_get(v, path, &o) && (o.kind == U_ARRAY || o.kind == U_FIXED_ARRAY) ? o.n : 0;
}
double u_float(const UVal* v, const char* path, double missing) {
    UVal o;
    u_get(v, path, &o);
    double x = o.kind == U_FLOAT ? o.v.f : o.kind == U_INT || o.kind == U_UINT ? (double)o.v.i : missing;
    return x == x && x < 1e30 && x > -1e30 ? x : missing; // a broken number must not travel further
}
int64_t u_int(const UVal* v, const char* path, int64_t missing) {
    UVal o;
    u_get(v, path, &o);
    if (o.kind == U_INT || o.kind == U_UINT) return o.v.i;
    if (o.kind == U_FLOAT && o.v.f > -9e15 && o.v.f < 9e15) return (int64_t)o.v.f;
    return missing;
}
const char* u_str(const UVal* v, const char* path) {
    UVal o;
    return u_get(v, path, &o) && o.kind == U_STRING ? o.v.s : "";
}
int64_t u_ref(const UVal* v, const char* path) {
    UVal o;
    return u_get(v, path, &o) && u_int(&o, "m_FileID", 1) == 0 ? u_int(&o, "m_PathID", 0) : 0;
}
vec3 u_vec3(const UVal* v, const char* path, vec3 m) {
    UVal o;
    if (!u_get(v, path, &o)) return m;
    return v3((float)u_float(&o, "x", m.x), (float)u_float(&o, "y", m.y), (float)u_float(&o, "z", m.z));
}
quat u_quat(const UVal* v, const char* path) {
    UVal o;
    quat q = {0, 0, 0, 1};
    if (!u_get(v, path, &o)) return q;
    q.x = (float)u_float(&o, "x", 0); q.y = (float)u_float(&o, "y", 0); q.z = (float)u_float(&o, "z", 0); q.w = (float)u_float(&o, "w", 1);
    float l = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!(l > 1e-6f && l < 1e6f)) { quat id = {0, 0, 0, 1}; return id; }
    if (fabsf(l - 1) > 1e-5f) { q.x /= l; q.y /= l; q.z /= l; q.w /= l; }
    return q;
}
const uint8_t* u_bytes(const UVal* v, const char* path, int min_stride, int* count, int* stride) {
    UVal o;
    *count = 0;
    if (!u_get(v, path, &o) || o.kind != U_FIXED_ARRAY || o.stride < min_stride) return NULL;
    *count = o.n;
    if (stride) *stride = o.stride;
    return o.v.p;
}
int u_index(const USerialized* f, int64_t id) {
    const UObject* o = u_by_id(f, id);
    return o ? (int)(o - f->objects) : -1;
}
