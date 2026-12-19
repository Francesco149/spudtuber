// json.c - see json.h
#include "json.h"

// Everything of one document lives in a chain of blocks, freed together.
typedef struct Block { struct Block* next; size_t used, cap; } Block;
typedef struct Doc { Json root; Block* blocks; } Doc; // root must stay first
typedef struct Parser { const char *p, *end; Doc* doc; const char* error; } Parser;

static void* doc_alloc(Doc* d, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (!d->blocks || d->blocks->used + n > d->blocks->cap) {
        size_t cap = n > 65536 ? n : 65536;
        Block* b = (Block*)xmalloc(sizeof(Block) + 16 + cap);
        b->next = d->blocks;
        b->used = 0;
        b->cap = cap;
        d->blocks = b;
    }
    uint8_t* base = (uint8_t*)(((uintptr_t)(d->blocks + 1) + 15) & ~(uintptr_t)15);
    void* p = base + d->blocks->used;
    d->blocks->used += n;
    return memset(p, 0, n);
}

static void skip_ws(Parser* s) { while (s->p < s->end && (*s->p == ' ' || *s->p == '\t' || *s->p == '\n' || *s->p == '\r')) s->p++; }
static bool fail(Parser* s, const char* why) { if (!s->error) s->error = why; return false; }
static int hex4(Parser* s) {
    int v = 0;
    if (s->end - s->p < 4) return -1;
    for (int i = 0; i < 4; i++) {
        char c = *s->p++;
        v = v * 16 + (c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -65536);
        if (v < 0) return -1;
    }
    return v;
}
static const char* parse_string(Parser* s) {
    s->p++; // the opening quote
    const char* q = s->p;
    while (q < s->end && *q != '"') q += *q == '\\' && q + 1 < s->end ? 2 : 1;
    if (q >= s->end) { fail(s, "unterminated string"); return NULL; }
    char *out = (char*)doc_alloc(s->doc, (size_t)(q - s->p) + 1), *o = out;
    while (s->p < s->end && *s->p != '"') {
        char c = *s->p++;
        if (c != '\\') { *o++ = c; continue; }
        c = *s->p++;
        switch (c) {
        case 'n': *o++ = '\n'; break;
        case 't': *o++ = '\t'; break;
        case 'r': *o++ = '\r'; break;
        case 'b': *o++ = '\b'; break;
        case 'f': *o++ = '\f'; break;
        case 'u': {
            int u = hex4(s);
            if (u >= 0xD800 && u < 0xDC00 && s->end - s->p >= 6 && s->p[0] == '\\' && s->p[1] == 'u') {
                s->p += 2;
                int lo = hex4(s);
                u = lo >= 0xDC00 && lo < 0xE000 ? 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00) : 0xFFFD;
            }
            if (u < 0) { fail(s, "bad \\u escape"); return NULL; }
            if (u < 0x80) *o++ = (char)u;
            else if (u < 0x800) { *o++ = (char)(0xC0 | (u >> 6)); *o++ = (char)(0x80 | (u & 63)); }
            else if (u < 0x10000) { *o++ = (char)(0xE0 | (u >> 12)); *o++ = (char)(0x80 | ((u >> 6) & 63)); *o++ = (char)(0x80 | (u & 63)); }
            else { *o++ = (char)(0xF0 | (u >> 18)); *o++ = (char)(0x80 | ((u >> 12) & 63)); *o++ = (char)(0x80 | ((u >> 6) & 63)); *o++ = (char)(0x80 | (u & 63)); }
            break;
        }
        default: *o++ = c;
        }
    }
    s->p++;
    return out;
}
static double parse_number(Parser* s) { // own parser: strtod depends on the locale and needs a NUL
    const char* p = s->p;
    bool neg = p < s->end && *p == '-';
    if (neg) p++;
    double v = 0;
    int digits = 0, exp10 = 0;
    for (; p < s->end && *p >= '0' && *p <= '9'; p++, digits++) v = v * 10 + (*p - '0');
    if (p < s->end && *p == '.')
        for (p++; p < s->end && *p >= '0' && *p <= '9'; p++, digits++) { v = v * 10 + (*p - '0'); exp10--; }
    if (p < s->end && (*p == 'e' || *p == 'E')) {
        p++;
        int e = 0;
        bool en = p < s->end && *p == '-';
        if (p < s->end && (*p == '-' || *p == '+')) p++;
        for (; p < s->end && *p >= '0' && *p <= '9'; p++) if (e < 10000) e = e * 10 + (*p - '0');
        exp10 += en ? -e : e;
    }
    if (!digits) fail(s, "bad number");
    s->p = p;
    if (exp10) v *= pow(10.0, exp10);
    return neg ? -v : v;
}
static bool parse_value(Parser* s, Json* j, int depth) {
    if (depth > 128) return fail(s, "nested too deep");
    skip_ws(s);
    if (s->p >= s->end) return fail(s, "unexpected end");
    char c = *s->p;
    if (c == '"') { j->type = JSON_STRING; return (j->str = parse_string(s)) != NULL; }
    if (c == '{' || c == '[') {
        char close = c == '{' ? '}' : ']';
        Json** tmp = NULL;
        int n = 0, cap = 0;
        j->type = c == '{' ? JSON_OBJECT : JSON_ARRAY;
        s->p++;
        skip_ws(s);
        bool ok = true;
        if (s->p < s->end && *s->p == close) { s->p++; return true; }
        while (ok) {
            Json* child = (Json*)doc_alloc(s->doc, sizeof(Json));
            if (c == '{') {
                skip_ws(s);
                if (s->p >= s->end || *s->p != '"') { ok = fail(s, "expected a key"); break; }
                child->key = parse_string(s);
                skip_ws(s);
                if (!child->key || s->p >= s->end || *s->p != ':') { ok = fail(s, "expected ':'"); break; }
                s->p++;
            }
            if (!parse_value(s, child, depth + 1)) { ok = false; break; }
            if (n == cap) tmp = (Json**)xrealloc(tmp, sizeof(Json*) * (size_t)(cap = cap ? cap * 2 : 16));
            tmp[n++] = child;
            skip_ws(s);
            if (s->p < s->end && *s->p == ',') { s->p++; continue; }
            if (s->p < s->end && *s->p == close) { s->p++; break; }
            ok = fail(s, "expected ',' or a closing bracket");
        }
        if (n) {
            j->items = (Json**)doc_alloc(s->doc, sizeof(Json*) * (size_t)n);
            memcpy(j->items, tmp, sizeof(Json*) * (size_t)n);
            j->count = n;
        }
        free(tmp);
        return ok;
    }
    size_t left = (size_t)(s->end - s->p);
    if (left >= 4 && !memcmp(s->p, "true", 4)) { j->type = JSON_BOOL; j->num = 1; s->p += 4; return true; }
    if (left >= 5 && !memcmp(s->p, "false", 5)) { j->type = JSON_BOOL; s->p += 5; return true; }
    if (left >= 4 && !memcmp(s->p, "null", 4)) { s->p += 4; return true; }
    if (left >= 3 && !memcmp(s->p, "NaN", 3)) { s->p += 3; j->type = JSON_NUMBER; return true; } // C# writers emit it
    j->type = JSON_NUMBER;
    j->num = parse_number(s);
    return s->error == NULL;
}
Json* json_parse(const char* text, size_t len, char* err, size_t err_cap) {
    Doc* d = XNEW(Doc);
    Parser s = {text, text + len, d, NULL};
    if (len >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) s.p += 3;
    if (!parse_value(&s, &d->root, 0)) {
        if (err) str_format(err, err_cap, "%s at byte %d", s.error ? s.error : "bad JSON", (int)(s.p - text));
        json_free(&d->root);
        return NULL;
    }
    return &d->root;
}
void json_free(Json* root) {
    if (!root) return;
    Doc* d = (Doc*)root;
    for (Block *b = d->blocks, *n; b; b = n) { n = b->next; free(b); }
    free(d);
}
const Json* json_get(const Json* o, const char* key) {
    if (!o || o->type != JSON_OBJECT) return NULL;
    for (int i = 0; i < o->count; i++) if (!strcmp(o->items[i]->key, key)) return o->items[i];
    return NULL;
}
const Json* json_at(const Json* a, int i) { return i >= 0 && i < json_len(a) ? a->items[i] : NULL; }
double json_num(const Json* j, double def) { return j && (j->type == JSON_NUMBER || j->type == JSON_BOOL) ? j->num : def; }
int json_int(const Json* o, const char* key, int def) {
    double v = json_num(json_get(o, key), def);
    return v > 2147483647.0 || v < -2147483648.0 ? def : (int)v;
}
bool json_bool(const Json* o, const char* key, bool def) { return json_num(json_get(o, key), def) != 0; }
const char* json_str(const Json* o, const char* key, const char* def) {
    const Json* j = json_get(o, key);
    return j && j->type == JSON_STRING ? j->str : def;
}

// ---- writer -------------------------------------------------------------------------------------
static void put(JsonWriter* w, const char* s, size_t n) {
    if (w->len + n + 1 > w->cap) w->buf = (char*)xrealloc(w->buf, w->cap = (w->cap + n) * 2 + 256);
    memcpy(w->buf + w->len, s, n);
    w->buf[w->len += n] = 0;
}
static void put_quoted(JsonWriter* w, const char* s) {
    put(w, "\"", 1);
    for (; *s; s++) {
        char e[8];
        if (*s == '"' || *s == '\\') { e[0] = '\\'; e[1] = *s; put(w, e, 2); }
        else if ((uint8_t)*s < 32) { str_format(e, sizeof e, "\\u%04x", *s); put(w, e, 6); }
        else put(w, s, 1);
    }
    put(w, "\"", 1);
}
static void item(JsonWriter* w, const char* key) {
    if (w->depth && !w->first) put(w, ",", 1);
    if (w->depth) put(w, "\n", 1);
    for (int i = 0; i < w->depth; i++) put(w, "  ", 2);
    w->first = false;
    if (key) { put_quoted(w, key); put(w, ": ", 2); }
}
void jw_begin(JsonWriter* w, const char* key, char open) { item(w, key); put(w, &open, 1); w->depth++; w->first = true; }
void jw_end(JsonWriter* w, char close) {
    bool empty = w->first;
    w->depth--;
    if (!empty) { put(w, "\n", 1); for (int i = 0; i < w->depth; i++) put(w, "  ", 2); }
    put(w, &close, 1);
    w->first = false;
    if (!w->depth) put(w, "\n", 1);
}
void jw_num(JsonWriter* w, const char* key, double v) {
    char b[40];
    item(w, key);
    if (!isfinite(v)) v = 0;
    str_format(b, sizeof b, "%.7g", v);
    for (char* c = b; *c; c++) if (*c == ',') *c = '.';
    put(w, b, strlen(b));
}
void jw_int(JsonWriter* w, const char* key, int v) { char b[16]; item(w, key); str_format(b, sizeof b, "%d", v); put(w, b, strlen(b)); }
void jw_bool(JsonWriter* w, const char* key, bool v) { item(w, key); put(w, v ? "true" : "false", v ? 4 : 5); }
void jw_str(JsonWriter* w, const char* key, const char* v) { item(w, key); put_quoted(w, v); }
