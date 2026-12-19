// umod.c - Warudo's mod tool does not store the fields of a mod's own scripts as Unity would. It writes a list of
// small numbered records (number, curve, array, struct, pointer) that point at each other; this turns them back into
// the plain nested object, so the rest of the importer sees one shape for both.
#include "unity_import.h"

typedef struct RidIndex { int64_t rid; int at; } RidIndex;
typedef struct Conv {
    UArena* mem;
    const UmodLinks* links;
    UVal refs;
    int count, budget; // budget: records may be shared, a broken file could make them explode
    RidIndex* index;
} Conv;

static int cmp_rid(const void* a, const void* b) {
    int64_t x = ((const RidIndex*)a)->rid, y = ((const RidIndex*)b)->rid;
    return x < y ? -1 : x > y;
}
static int cmp_link(const void* a, const void* b) {
    const UmodLink *x = (const UmodLink*)a, *y = (const UmodLink*)b;
    if (x->game_object != y->game_object) return x->game_object < y->game_object ? -1 : 1;
    return x->link_id < y->link_id ? -1 : x->link_id > y->link_id;
}
void umod_collect(UmodLinks* l, int64_t go, const UVal* cache) {
    UVal list;
    u_get(cache, "links", &list);
    int n = u_len(&list, NULL);
    if (!n) return;
    l->items = (UmodLink*)xrealloc(l->items, sizeof(UmodLink) * (size_t)(l->count + n));
    for (int i = 0; i < n; i++) {
        UVal e = u_at(&list, i);
        UmodLink k = {go, u_int(&e, "linkID", 0), u_ref(&e, "link")};
        l->items[l->count++] = k;
    }
}
void umod_links_sort(UmodLinks* l) { if (l->count) qsort(l->items, (size_t)l->count, sizeof(UmodLink), cmp_link); }

static UVal make_int(const char* name, int64_t v) { UVal o = {0}; o.kind = U_INT; o.name = name; o.v.i = v; return o; }

static bool convert(Conv* c, int64_t rid, UVal* out, int depth);
static bool convert_members(Conv* c, const UVal* instance, UVal* out, int depth) {
    UVal m;
    u_get(instance, "instanceMembers", &m);
    int n = u_len(&m, NULL);
    memset(out, 0, sizeof *out);
    out->kind = U_STRUCT;
    out->v.c = (UVal*)u_alloc(c->mem, sizeof(UVal) * (size_t)n);
    if (!out->v.c) return false;
    for (int i = 0; i < n; i++) {
        UVal e = u_at(&m, i), *k = &out->v.c[out->n];
        if (!convert(c, u_int(&e, "memberLink.rid", 0), k, depth + 1)) { if (c->budget <= 0) return false; continue; }
        k->name = u_str(&e, "memberName");
        out->n++;
    }
    return true;
}
static bool convert(Conv* c, int64_t rid, UVal* out, int depth) {
    memset(out, 0, sizeof *out);
    if (--c->budget <= 0 || depth > 40) return false;
    RidIndex key = {rid, 0}, *hit = c->count ? (RidIndex*)bsearch(&key, c->index, (size_t)c->count, sizeof key, cmp_rid) : NULL;
    if (!hit) return false;
    UVal r = u_at(&c->refs, hit->at), d;
    const char* cls = u_str(&r, "type.class");
    if (!u_get(&r, "data", &d)) return false;
    if (starts_with(cls, "LinkInstance")) return convert_members(c, &d, out, depth);
    if (starts_with(cls, "LinkArray")) {
        UVal e;
        u_get(&d, "elementLinks", &e);
        int n = u_len(&e, NULL);
        out->kind = U_ARRAY;
        out->v.c = (UVal*)u_alloc(c->mem, sizeof(UVal) * (size_t)n);
        if (!out->v.c) return false;
        out->n = n; // a null element stays in place as U_NONE
        for (int i = 0; i < n; i++) {
            UVal l = u_at(&e, i);
            if (!convert(c, u_int(&l, "rid", 0), &out->v.c[i], depth + 1) && c->budget <= 0) return false;
        }
        return true;
    }
    if (starts_with(cls, "TypeHandler_UnityObject")) {
        int64_t id = u_ref(&d, "value"), behaviour = u_int(&d, "behaviourID", -1);
        if (behaviour != -1 && c->links->count) { // a script: the pointer names its GameObject, the number which script there
            UmodLink k = {id, behaviour, 0}, *l = (UmodLink*)bsearch(&k, c->links->items, (size_t)c->links->count, sizeof k, cmp_link);
            id = l ? l->target : 0;
        }
        out->kind = U_STRUCT;
        out->v.c = (UVal*)u_alloc(c->mem, sizeof(UVal) * 2);
        if (!out->v.c) return false;
        out->n = 2;
        out->v.c[0] = make_int("m_FileID", 0);
        out->v.c[1] = make_int("m_PathID", id);
        return true;
    }
    return u_get(&d, "value", out) || u_get(&d, "enumValue", out) || u_get(&d, "curve", out);
}
bool umod_convert(UArena* mem, const UmodLinks* links, const UVal* b, UVal* out) {
    Conv c = {mem, links, {0}, 0, 0, NULL};
    UVal inst;
    memset(out, 0, sizeof *out);
    if (!u_get(b, "instance", &inst)) return false;
    u_get(b, "references.RefIds", &c.refs);
    int n = u_len(&c.refs, NULL);
    c.index = (RidIndex*)u_alloc(mem, sizeof(RidIndex) * (size_t)n);
    if (!c.index) return false;
    for (int i = 0; i < n; i++) { UVal r = u_at(&c.refs, i); c.index[i].rid = u_int(&r, "rid", 0); c.index[i].at = i; }
    c.count = n;
    c.budget = n < 1 << 28 ? n * 4 + 64 : 0;
    if (n) qsort(c.index, (size_t)n, sizeof(RidIndex), cmp_rid);
    return convert_members(&c, &inst, out, 0);
}
