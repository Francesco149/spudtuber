// import_warudo.c - Warudo character mods (.warudo). The file is a small header, then a zip with the mod's name
// (modinfo.dat) and a Unity asset bundle (sharedassets.bin); scenes have a second bundle (sceneassets.bin).
// Only data is read: nothing in the file is ever executed. Space, units and bone numbers are Unity's, as in the app.
#include "unity_import.h"

// ---- modinfo.dat ------------------------------------------------------------------------------------
static bool next_string(const uint8_t** p, const uint8_t* end, char* out, size_t cap) { // length in 7-bit groups, then bytes
    size_t n = 0;
    for (int shift = 0;; shift += 7) {
        if (*p >= end || shift > 21) return false;
        uint8_t b = *(*p)++;
        n |= (size_t)(b & 127) << shift;
        if (b < 128) break;
    }
    if (n > (size_t)(end - *p)) return false;
    size_t k = n < cap ? n : cap - 1;
    while (k < n && k && ((*p)[k] & 0xC0) == 0x80) k--; // never cut a character in half
    memcpy(out, *p, k);
    out[k] = 0;
    *p += n;
    return true;
}
static void read_info(const Zip* z, Avatar* a) {
    const ZipEntry* e = zip_find(z, "modinfo.dat");
    Source* s = e ? source_open(e) : NULL;
    if (!s) return;
    uint8_t buf[8192];
    size_t n = source_size(s) < sizeof buf ? source_size(s) : sizeof buf;
    if (n > 24 && source_read(s, 0, buf, n) && !memcmp(buf, "UMOD", 4)) {
        const uint8_t *p = buf + 24, *end = buf + n;
        char t[4096] = "", skip[64];
        // versions of the mod tool, Unity and Warudo, then name, version, description, author
        if (next_string(&p, end, skip, sizeof skip) && next_string(&p, end, skip, sizeof skip) && next_string(&p, end, skip, sizeof skip) &&
            next_string(&p, end, a->name, sizeof a->name) && next_string(&p, end, skip, sizeof skip) && next_string(&p, end, t, sizeof t))
            next_string(&p, end, a->author, sizeof a->author);
        const char* url = strstr(t, "licenseUrl=");
        if (url) { url += 11; str_copy(a->license, sizeof a->license, url); a->license[strcspn(a->license, ";\r\n")] = 0; }
    }
    source_close(s);
}

// ---- hierarchy --------------------------------------------------------------------------------------
static int64_t find_prefab(Import* im, bool* other) { // the GameObject of the character
    int64_t best = 0;
    int rank = 0;
    for (int i = 0; i < u_object_count(im->file); i++) {
        const UObject* o = u_object(im->file, i);
        if (o->class_id != UC_ASSET_BUNDLE) continue;
        UVal b, list;
        UArena mem = {0};
        mem.limit = 256u << 20;
        u_parse(im->file, o, &mem, &b);
        u_get(&b, "m_Container", &list);
        for (int k = 0; k < u_len(&list, NULL); k++) {
            UVal e = u_at(&list, k);
            const UObject* t = u_by_id(im->file, u_ref(&e, "second.asset"));
            if (!t || t->class_id != UC_GAME_OBJECT) continue;
            *other = true;
            const char* name = path_base(u_str(&e, "first"));
            int r = str_ieq(name, "character.prefab") ? 3 : str_iends(name, ".prefab") ? 2 : 1;
            if (r > rank) { rank = r; best = t->id; }
        }
        u_arena_free(&mem);
    }
    return best;
}
static int count_kind(const Import* im, int class_id) {
    int n = 0;
    for (int i = 0; i < u_object_count(im->file); i++) n += u_object(im->file, i)->class_id == class_id;
    return n;
}
static const char* keep(Import* im, const char* s) {
    char* p = (char*)u_alloc(&im->mem, strlen(s) + 1);
    return p ? strcpy(p, s) : "";
}
static const char* class_name(Import* im, const UVal* script) { // of a MonoBehaviour
    UArena tmp = {0};
    UVal s;
    tmp.limit = 1 << 20;
    const UObject* o = u_by_id(im->file, u_ref(script, "m_Script"));
    const char* r = "";
    if (o && o->class_id == UC_MONO_SCRIPT && u_parse(im->file, o, &tmp, &s)) r = keep(im, u_str(&s, "m_ClassName"));
    u_arena_free(&tmp);
    return r;
}

static bool walk(Import* im, int64_t prefab) {
    Avatar* a = im->a;
    typedef struct Todo { int64_t transform; int parent; } Todo;
    int max_nodes = count_kind(im, UC_TRANSFORM) + count_kind(im, UC_RECT_TRANSFORM), todo_count = 0, todo_cap = 64, script_cap = 0;
    Todo* todo = XNEW_N(Todo, todo_cap);
    int64_t* links = NULL; // link scripts found on the way: converted once all link tables are known
    UmodLinks tables = {0};
    UArena tmp = {0};
    a->nodes = XNEW_N(AvNode, max_nodes);
    im->full_name = XNEW_N(const char*, max_nodes);
    im->node_object = XNEW_N(int64_t, max_nodes);
    im->active = XNEW_N(bool, max_nodes);
    im->rest = XNEW_N(mat4, max_nodes);
    im->root = -1;
    tmp.limit = 64u << 20;

    UVal go, list;
    u_parse(im->file, u_by_id(im->file, prefab), &tmp, &go);
    u_get(&go, "m_Component", &list);
    for (int i = 0; i < u_len(&list, NULL); i++) { // the prefab's own Transform starts the walk
        UVal e = u_at(&list, i);
        const UObject* o = u_by_id(im->file, u_ref(&e, "component"));
        if (o && (o->class_id == UC_TRANSFORM || o->class_id == UC_RECT_TRANSFORM)) { todo[0].transform = o->id; todo[0].parent = -1; todo_count = 1; break; }
    }
    while (todo_count) {
        Todo t = todo[--todo_count];
        const UObject* o = u_by_id(im->file, t.transform);
        int at = u_index(im->file, t.transform);
        if (!o || (o->class_id != UC_TRANSFORM && o->class_id != UC_RECT_TRANSFORM) || im->node_of[at] >= 0) continue;
        UVal tf;
        u_arena_free(&tmp);
        if (!u_parse(im->file, o, &tmp, &tf)) continue;
        int64_t gid = u_ref(&tf, "m_GameObject");
        const UObject* g = u_by_id(im->file, gid);
        if (!g || g->class_id != UC_GAME_OBJECT || !u_parse(im->file, g, &tmp, &go)) continue;
        int n = a->node_count++;
        AvNode* node = &a->nodes[n];
        im->node_of[at] = im->node_of[u_index(im->file, gid)] = n;
        im->node_object[n] = gid;
        im->full_name[n] = keep(im, u_str(&go, "m_Name"));
        str_copy(node->name, sizeof node->name, im->full_name[n]);
        node->parent = t.parent;
        node->t = u_vec3(&tf, "m_LocalPosition", v3(0, 0, 0));
        node->r = u_quat(&tf, "m_LocalRotation");
        node->s = u_vec3(&tf, "m_LocalScale", v3(1, 1, 1));
        im->active[n] = u_int(&go, "m_IsActive", 1) && (t.parent < 0 || im->active[t.parent]);
        u_get(&tf, "m_Children", &list);
        for (int i = u_len(&list, NULL) - 1; i >= 0; i--) { // pushed backwards, so they come out in order
            UVal e = u_at(&list, i);
            if (todo_count == todo_cap) { if (todo_cap > max_nodes * 4 + 64) break; todo_cap *= 2; todo = (Todo*)xrealloc(todo, sizeof(Todo) * (size_t)todo_cap); }
            todo[todo_count].transform = u_ref(&e, NULL);
            todo[todo_count++].parent = n;
        }
        u_get(&go, "m_Component", &list);
        for (int i = 0; i < u_len(&list, NULL); i++) {
            UVal e = u_at(&list, i), v;
            const UObject* c = u_by_id(im->file, u_ref(&e, "component"));
            if (!c) continue;
            if (c->class_id == UC_ANIMATOR && !im->animator_avatar && u_parse(im->file, c, &tmp, &v)) {
                im->animator_avatar = u_ref(&v, "m_Avatar");
                if (im->root < 0 || im->animator_avatar) im->root = n;
            }
            int ci = u_index(im->file, c->id);
            if (c->class_id != UC_MONO_BEHAVIOUR || im->script_of[ci] >= 0 || !u_parse(im->file, c, &im->mem, &v)) continue;
            if (im->script_count == script_cap) {
                script_cap = script_cap ? script_cap * 2 : 64;
                im->scripts = (Script*)xrealloc(im->scripts, sizeof(Script) * (size_t)script_cap);
                links = (int64_t*)xrealloc(links, sizeof(int64_t) * (size_t)script_cap);
            }
            Script* s = &im->scripts[im->script_count];
            s->node = n;
            s->id = c->id;
            s->cls = class_name(im, &v);
            s->enabled = u_int(&v, "m_Enabled", 1);
            s->val = v;
            links[im->script_count] = starts_with(s->cls, "LinkBehaviourV");
            if (starts_with(s->cls, "LinkBehaviourCache")) umod_collect(&tables, gid, &v);
            im->script_of[ci] = im->script_count++;
        }
    }
    umod_links_sort(&tables);
    for (int i = 0; i < im->script_count; i++) {
        if (!links[i]) continue;
        Script* s = &im->scripts[i];
        UVal v;
        const char *full = u_str(&s->val, "typeReference.scriptName"), *dot = strrchr(full, '.');
        s->cls = dot ? dot + 1 : full;
        if (umod_convert(&im->mem, &tables, &s->val, &v)) s->val = v;
        else log_line("script %s on %s cannot be read", s->cls, a->nodes[s->node].name);
    }
    u_arena_free(&tmp);
    free(tables.items);
    free(links);
    free(todo);
    if (im->root < 0) im->root = 0;
    return a->node_count > 0 && !im->mem.full;
}
static void update_rest(Import* im) {
    for (int i = 0; i < im->a->node_count; i++) {
        const AvNode* n = &im->a->nodes[i];
        mat4 l = m4_trs(n->t, n->r, n->s);
        im->rest[i] = n->parent < 0 ? l : m4_mul(im->rest[n->parent], l);
    }
}
static vec3 place(const Import* im, int node) { const float* m = im->rest[node].m; return v3(m[12], m[13], m[14]); }

// ---- humanoid ---------------------------------------------------------------------------------------
static uint32_t crc_add(uint32_t c, const char* s) {
    for (; *s; s++) { c ^= (uint8_t)*s; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1))); }
    return c;
}
typedef struct PathHash { uint32_t hash; int node; } PathHash;
static int cmp_path(const void* a, const void* b) {
    const PathHash *x = (const PathHash*)a, *y = (const PathHash*)b;
    return x->hash != y->hash ? (x->hash < y->hash ? -1 : 1) : x->node - y->node;
}
// Avatars name a bone by the CRC-32 of its path below the Animator ("Armature/Hips/Spine").
static PathHash* path_hashes(const Import* im, int* count) {
    const Avatar* a = im->a;
    PathHash* h = XNEW_N(PathHash, a->node_count);
    uint32_t* open = XNEW_N(uint32_t, a->node_count); // running value per node, 0 = outside the Animator
    bool* in = XNEW_N(bool, a->node_count);
    *count = 0;
    for (int i = im->root; i < a->node_count; i++) {
        int p = a->nodes[i].parent;
        if (i == im->root) { in[i] = true; open[i] = 0xFFFFFFFFu; }
        else if (p >= 0 && in[p]) { in[i] = true; open[i] = crc_add(p == im->root ? open[p] : crc_add(open[p], "/"), im->full_name[i]); }
        else continue;
        h[*count].hash = ~open[i];
        h[(*count)++].node = i;
    }
    qsort(h, (size_t)*count, sizeof(PathHash), cmp_path);
    free(open);
    free(in);
    return h;
}
static int by_hash(const Import* im, const PathHash* h, int count, uint32_t hash, const UVal* names) {
    int lo = 0, hi = count;
    while (lo < hi) { int m = (lo + hi) / 2; if (h[m].hash < hash) lo = m + 1; else hi = m; }
    if (lo < count && h[lo].hash == hash) return h[lo].node;
    for (int i = 0; i < u_len(names, NULL); i++) { // the bone was moved in the prefab: go by its name alone
        UVal e = u_at(names, i);
        if ((uint32_t)u_int(&e, "first", 0) != hash) continue;
        const char* leaf = path_base(u_str(&e, "second"));
        for (int k = im->root; *leaf && k < im->a->node_count; k++) if (!strcmp(im->full_name[k], leaf)) return k;
    }
    return -1;
}

// The engine's own order of body bones; fingers follow HumanBodyBones within each hand.
static const uint8_t BODY[25] = {HB_HIPS, HB_L_UPPER_LEG, HB_R_UPPER_LEG, HB_L_LOWER_LEG, HB_R_LOWER_LEG, HB_L_FOOT, HB_R_FOOT, HB_SPINE, HB_CHEST, HB_UPPER_CHEST, HB_NECK, HB_HEAD,
                                 HB_L_SHOULDER, HB_R_SHOULDER, HB_L_UPPER_ARM, HB_R_UPPER_ARM, HB_L_LOWER_ARM, HB_R_LOWER_ARM, HB_L_HAND, HB_R_HAND, HB_L_TOES, HB_R_TOES, HB_L_EYE, HB_R_EYE, HB_JAW};
static void map_bones(Import* im, const UVal* avatar, const PathHash* h, int hashes, const UVal* names) {
    static const struct { const char* list; int count; } PARTS[3] = {
        {"m_Avatar.m_Human.data.m_HumanBoneIndex", 25}, {"m_Avatar.m_Human.data.m_LeftHand.data.m_HandBoneIndex", 15}, {"m_Avatar.m_Human.data.m_RightHand.data.m_HandBoneIndex", 15}};
    UVal ids, index;
    u_get(avatar, "m_Avatar.m_Human.data.m_Skeleton.data.m_ID", &ids);
    for (int p = 0; p < 3; p++) {
        u_get(avatar, PARTS[p].list, &index);
        for (int i = 0; i < PARTS[p].count; i++) {
            UVal e = u_at(&index, i);
            int64_t at = u_int(&e, NULL, -1);
            if (at < 0 || at >= u_len(&ids, NULL)) continue;
            UVal id = u_at(&ids, (int)at);
            im->a->human[p == 0 ? BODY[i] : (p == 1 ? HB_L_THUMB1 : HB_R_THUMB1) + i] = by_hash(im, h, hashes, (uint32_t)u_int(&id, NULL, 0), names);
        }
    }
}

// Without an avatar asset: common bone names.
static int bone_from_name(const char* full) {
    char s[96], w[96];
    int n = 0, side = 0, digit = 0;
    for (const char* p = full; *p && n < 95; p++) s[n++] = *p >= 'A' && *p <= 'Z' ? (char)(*p + 32) : *p;
    s[n] = 0;
    char* p = strrchr(s, ':'); // "mixamorig:LeftArm"
    const char* q = p ? p + 1 : s;
    if (strstr(q, "left")) side = 1; else if (strstr(q, "right")) side = 2;
    size_t len = strlen(q);
    for (int k = 0; k < 2 && !side; k++) {
        char c = k ? 'r' : 'l';
        for (size_t i = 0; i < len; i++) // a single letter between separators
            if (q[i] == c && (i == 0 || strchr("._- ", q[i - 1])) && (i + 1 == len || strchr("._- ", q[i + 1]))) side = k + 1;
    }
    n = 0;
    for (size_t i = 0; i < len; i++) {
        if (q[i] >= '0' && q[i] <= '9') { if (q[i] != '0') digit = q[i] - '0'; }
        else if (q[i] >= 'a' && q[i] <= 'z') w[n++] = q[i];
    }
    w[n] = 0;
    static const char* FINGER[5][2] = {{"thumb", "thumb"}, {"index", "index"}, {"middle", "middle"}, {"ring", "ring"}, {"little", "pinky"}};
    for (int i = 0; i < 5 && side; i++) {
        if (!strstr(w, FINGER[i][0]) && !strstr(w, FINGER[i][1])) continue;
        int joint = strstr(w, "proximal") ? 1 : strstr(w, "intermediate") ? 2 : strstr(w, "distal") ? 3 : digit;
        return joint >= 1 && joint <= 3 ? (side == 1 ? HB_L_THUMB1 : HB_R_THUMB1) + i * 3 + joint - 1 : -1;
    }
    if (strstr(w, "twist") || strstr(w, "end") || strstr(w, "ik")) return -1;
    if (!side) {
        static const struct { const char* name; int bone; } MID[] = {{"hips", HB_HIPS}, {"pelvis", HB_HIPS}, {"hip", HB_HIPS}, {"upperchest", HB_UPPER_CHEST}, {"chest", HB_CHEST}, {"neck", HB_NECK}, {"head", HB_HEAD}, {"jaw", HB_JAW}};
        if (!strcmp(w, "spine")) return digit <= 1 ? (digit ? HB_CHEST : HB_SPINE) : digit == 2 ? HB_UPPER_CHEST : -1;
        for (int i = 0; i < ARRAY_LEN(MID); i++) if (!strcmp(w, MID[i].name) && (digit == 0 || (MID[i].bone != HB_CHEST && MID[i].bone != HB_NECK))) return MID[i].bone;
        return -1;
    }
    static const struct { const char* name; int bone; } PAIRS[] = { // the longer names first
        {"upperleg", HB_L_UPPER_LEG}, {"upleg", HB_L_UPPER_LEG}, {"thigh", HB_L_UPPER_LEG}, {"lowerleg", HB_L_LOWER_LEG}, {"calf", HB_L_LOWER_LEG}, {"shin", HB_L_LOWER_LEG}, {"knee", HB_L_LOWER_LEG}, {"toe", HB_L_TOES},
        {"foot", HB_L_FOOT}, {"ankle", HB_L_FOOT}, {"leg", HB_L_LOWER_LEG}, {"shoulder", HB_L_SHOULDER}, {"clavicle", HB_L_SHOULDER}, {"upperarm", HB_L_UPPER_ARM}, {"lowerarm", HB_L_LOWER_ARM},
        {"forearm", HB_L_LOWER_ARM}, {"elbow", HB_L_LOWER_ARM}, {"hand", HB_L_HAND}, {"wrist", HB_L_HAND}, {"arm", HB_L_UPPER_ARM}, {"eye", HB_L_EYE}};
    for (int i = 0; i < ARRAY_LEN(PAIRS); i++) {
        const char* at = strstr(w, PAIRS[i].name);
        if (!at || strlen(w) > strlen(PAIRS[i].name) + 9) continue; // "eyelash", "hand accessory"
        return PAIRS[i].bone == HB_L_EYE || PAIRS[i].bone == HB_L_TOES || PAIRS[i].bone <= HB_R_HAND ? PAIRS[i].bone + (side == 2) : -1;
    }
    return -1;
}
static bool human_enough(const Avatar* a) {
    return a->human[HB_HIPS] >= 0 && a->human[HB_HEAD] >= 0 && a->human[HB_L_UPPER_ARM] >= 0 && a->human[HB_R_UPPER_ARM] >= 0;
}

// How far the arms are from pointing straight to the sides, in degrees; -1 when there are no arms.
static float t_pose_error(const Import* im) {
    static const int SEG[4][2] = {{HB_L_UPPER_ARM, HB_L_LOWER_ARM}, {HB_L_LOWER_ARM, HB_L_HAND}, {HB_R_UPPER_ARM, HB_R_LOWER_ARM}, {HB_R_LOWER_ARM, HB_R_HAND}};
    float worst = -1;
    vec3 right = v3_norm(m4_dir(&im->rest[im->root], v3(1, 0, 0)));
    for (int i = 0; i < 4; i++) {
        int a = im->a->human[SEG[i][0]], b = im->a->human[SEG[i][1]];
        if (a < 0 || b < 0) continue;
        vec3 d = v3_norm(v3_sub(place(im, b), place(im, a)));
        worst = maxf(worst, acosf(clampf(v3_dot(d, right) * (i < 2 ? -1.0f : 1.0f), -1, 1)) * RAD2DEG);
    }
    return worst;
}
static void fix_pose(Import* im, const UVal* avatar, const PathHash* h, int hashes, const UVal* names) {
    float before = t_pose_error(im);
    if (before < 12) { log_line("rest pose: the character file's own (T-pose, arms within %.0f degrees)", before < 0 ? 0 : before); return; }
    UVal ids, pose;
    u_get(avatar, "m_Avatar.m_AvatarSkeleton.data.m_ID", &ids);
    u_get(avatar, "m_Avatar.m_AvatarSkeletonPose.data.m_X", &pose);
    AvNode* saved = XNEW_N(AvNode, im->a->node_count);
    memcpy(saved, im->a->nodes, sizeof(AvNode) * (size_t)im->a->node_count);
    for (int i = 0; i < mini(u_len(&ids, NULL), u_len(&pose, NULL)); i++) {
        UVal id = u_at(&ids, i), x = u_at(&pose, i);
        int n = by_hash(im, h, hashes, (uint32_t)u_int(&id, NULL, 0), names);
        if (n < 0 || n == im->root) continue;
        im->a->nodes[n].t = u_vec3(&x, "t", im->a->nodes[n].t);
        im->a->nodes[n].r = u_quat(&x, "q");
        im->a->nodes[n].s = u_vec3(&x, "s", im->a->nodes[n].s);
    }
    update_rest(im);
    float after = t_pose_error(im);
    if (after < before - 1) log_line("rest pose: the avatar's saved T-pose (the file's own pose is %.0f degrees off)", before);
    else {
        memcpy(im->a->nodes, saved, sizeof(AvNode) * (size_t)im->a->node_count);
        update_rest(im);
        log_line("rest pose: the character file's own; it is %.0f degrees from a T-pose and no better one is saved", before);
    }
    free(saved);
}

// ---- VRM expressions --------------------------------------------------------------------------------
static int node_by_path(const Import* im, const char* path) {
    int cur = im->root;
    while (*path) {
        size_t n = strcspn(path, "/");
        int next = -1;
        for (int i = cur + 1; i < im->a->node_count; i++)
            if (im->a->nodes[i].parent == cur && !strncmp(im->full_name[i], path, n) && !im->full_name[i][n]) { next = i; break; }
        if (next < 0) return -1;
        cur = next;
        path += n;
        if (*path) path++;
    }
    return cur;
}
static void import_expressions(Import* im) {
    static const char* PRESET[] = {"", "neutral", "a", "i", "u", "e", "o", "blink", "joy", "angry", "sorrow", "fun", "lookup", "lookdown", "lookleft", "lookright", "blink_l", "blink_r"};
    Avatar* a = im->a;
    UArena mem = {0};
    mem.limit = 64u << 20;
    for (int s = 0; s < im->script_count && !a->expression_count; s++) {
        UVal set, clips, clip, values;
        if (strcmp(im->scripts[s].cls, "VRMBlendShapeProxy") || !u_parse(im->file, u_by_id(im->file, u_ref(&im->scripts[s].val, "BlendShapeAvatar")), &mem, &set)) continue;
        u_get(&set, "Clips", &clips);
        int n = mini(u_len(&clips, NULL), 1000);
        a->expressions = XNEW_N(AvExpression, n);
        for (int i = 0; i < n; i++) {
            UVal c = u_at(&clips, i);
            if (!u_parse(im->file, u_by_id(im->file, u_ref(&c, NULL)), &mem, &clip)) continue;
            AvExpression* e = &a->expressions[a->expression_count++];
            int64_t preset = u_int(&clip, "Preset", 0);
            str_copy(e->name, sizeof e->name, preset > 0 && preset < ARRAY_LEN(PRESET) ? PRESET[preset] : u_str(&clip, "BlendShapeName"));
            char* options = strstr(e->name, "---"); // Warudo reads "Name---option=value;..." here
            if (options && options != e->name) *options = 0;
            e->binary = u_int(&clip, "IsBinary", 0);
            u_get(&clip, "Values", &values);
            int vn = u_len(&values, NULL);
            e->binds = XNEW_N(AvExprBind, vn);
            for (int k = 0; k < vn; k++) {
                UVal v = u_at(&values, k);
                int node = node_by_path(im, u_str(&v, "RelativePath"));
                int64_t morph = u_int(&v, "Index", -1);
                for (int m = 0; m < a->mesh_count && node >= 0; m++) {
                    if (a->meshes[m].node != node || morph < 0 || morph >= a->meshes[m].morph_count) continue;
                    AvExprBind b = {m, (int)morph, clamp01((float)u_float(&v, "Weight", 0) / 100.0f)};
                    e->binds[e->count++] = b;
                    break;
                }
            }
        }
    }
    u_arena_free(&mem);
}

// ---- everything together ----------------------------------------------------------------------------
static bool open_assets(Import* im, int64_t* prefab, char* err, size_t cap) { // the asset file that holds the character
    bool any = false, other = false;
    for (int i = 0; i < bundle_count(im->bundle); i++) {
        const BundleFile* f = bundle_file(im->bundle, i);
        if (!(f->flags & 4) || str_iends(f->name, ".resS") || str_iends(f->name, ".resource") || f->size > (uint64_t)1 << 30) continue;
        uint8_t* d = (uint8_t*)xmalloc((size_t)f->size + 1);
        if (!bundle_read(im->bundle, f, 0, d, (size_t)f->size)) { free(d); str_copy(err, cap, "this file is damaged: the model data inside it stops too early"); return false; }
        im->file = u_open(d, (size_t)f->size, err, cap);
        if (!im->file) return false;
        any = true;
        *prefab = find_prefab(im, &other);
        if (*prefab) return true;
        u_close(im->file);
        im->file = NULL;
    }
    str_copy(err, cap, any ? "" : "this file is damaged: there are no assets in it"); // "" = the caller knows better
    return false;
}

Avatar* import_warudo(const uint8_t* data, size_t size, const char* path, char* err, size_t cap) {
    Zip zip = {0};
    const ZipEntry* entry;
    Import im;
    memset(&im, 0, sizeof im);
    im.mem.limit = 512u << 20;
    if (err && cap) err[0] = 0;
    if (size < 16 || memcmp(data, "UMOD", 4)) { str_format(err, cap, "%s is not a .warudo file", path_base(path)); return NULL; }
    size_t at = 4;
    while (at < 64 && at + 4 < size && memcmp(data + at, "PK\3\4", 4)) at++;
    if (at >= 64 || !zip_open(&zip, data + at, size - at)) { str_format(err, cap, "%s is damaged or incomplete", path_base(path)); return NULL; }
    bool scene = zip_find(&zip, "sceneassets.bin") != NULL;
    const char* not_character = scene ? "this .warudo file is an environment, not a character" : "this .warudo file has no humanoid character in it";
    Avatar* a = im.a = XNEW(Avatar);
    str_copy(a->source, sizeof a->source, "warudo");
    read_info(&zip, a);
    if (!a->name[0]) str_copy(a->name, sizeof a->name, path_base(path));
    for (int i = 0; i < HB_COUNT; i++) a->human[i] = -1;

    int64_t prefab = 0;
    bool ok = false;
    entry = zip_find(&zip, "sharedassets.bin");
    if (!entry) { str_copy(err, cap, not_character); goto done; }
    im.bundle = bundle_open(source_open(entry), err, cap);
    if (!im.bundle) goto done;
    if (!open_assets(&im, &prefab, err, cap)) { if (!err || !err[0]) str_copy(err, cap, not_character); goto done; }

    int n = u_object_count(im.file);
    int** maps[5] = {&im.node_of, &im.mesh_of, &im.material_of, &im.script_of, NULL};
    for (int k = 0; maps[k]; k++) { *maps[k] = XNEW_N(int, n); for (int i = 0; i < n; i++) (*maps[k])[i] = -1; }
    if (!walk(&im, prefab)) { str_copy(err, cap, "this file is damaged: the character's bones cannot be read"); goto done; }
    update_rest(&im);
    {
        UArena mem = {0};
        UVal avatar, names;
        int hashes = 0;
        mem.limit = 64u << 20;
        const UObject* o = u_by_id(im.file, im.animator_avatar);
        bool asset = o && o->class_id == UC_AVATAR && u_parse(im.file, o, &mem, &avatar);
        if (asset) {
            PathHash* h = path_hashes(&im, &hashes);
            u_get(&avatar, "m_TOS", &names);
            map_bones(&im, &avatar, h, hashes, &names);
            if (human_enough(a)) fix_pose(&im, &avatar, h, hashes, &names);
            free(h);
        }
        u_arena_free(&mem);
    }
    if (!human_enough(a)) {
        for (int i = 0; i < a->node_count; i++) { int b = bone_from_name(im.full_name[i]); if (b >= 0 && a->human[b] < 0) a->human[b] = i; }
        if (!human_enough(a)) { str_copy(err, cap, not_character); goto done; }
        log_line("the character has no humanoid setup; its bones were recognised by their names");
        log_line("rest pose: the character file's own, %.0f degrees from a T-pose", maxf(t_pose_error(&im), 0));
    }
    int le = a->human[HB_L_EYE], re = a->human[HB_R_EYE];
    if (le >= 0 && re >= 0) a->eye_offset = v3_sub(v3_mul(v3_add(place(&im, le), place(&im, re)), 0.5f), place(&im, a->human[HB_HEAD]));

    if (!import_meshes(&im, err, cap)) goto done;
    import_cloth(&im);
    import_expressions(&im);
    textures_describe(&im);
    // the assets are done with before the pixels come in, so the two are never in memory together
    u_close(im.file);
    im.file = NULL;
    textures_load(&im);
    materials_finish(&im);
    ok = true;
done:
    for (int i = 0; i < a->texture_count; i++) texture_forget(&im, i);
    u_close(im.file);
    bundle_close(im.bundle);
    u_arena_free(&im.mem);
    zip_close(&zip);
    free(im.full_name); free(im.node_object); free(im.active); free(im.rest);
    free(im.node_of); free(im.mesh_of); free(im.material_of); free(im.script_of);
    free(im.scripts); free(im.tex); free(im.extra);
    if (ok) return a;
    avatar_free(a);
    return NULL;
}
