// import_mesh.c - Mesh objects and the renderers that show them.
#include "unity_import.h"

// One per renderer: what must be known before vertex data that lives in the bundle's other file is fetched.
typedef struct Job {
    const UObject* renderer;
    int node;
    bool skinned, visible;
    UArena mem;       // the parsed renderer and mesh
    UVal r, m;
    const uint8_t* vertices; // vertex buffer
    size_t vertex_bytes;
    uint8_t* fetched; // malloc'd when it was not in the asset file
    const BundleFile* at;
    uint64_t at_off;
} Job;

typedef struct Channel { const uint8_t* p; int stride, format, dim; } Channel; // p NULL: absent

static const uint8_t FORMAT_SIZE[12] = {4, 2, 1, 1, 2, 2, 1, 1, 2, 2, 4, 4};
static float half_to_float(uint16_t h) {
    int e = h >> 10 & 31;
    float m = (float)(h & 1023), v = !e ? ldexpf(m, -24) : e == 31 ? 0 : ldexpf(m + 1024, e - 25);
    return h >> 15 ? -v : v;
}
static float channel_float(const Channel* c, int vertex, int k) {
    if (k >= c->dim) return 0;
    const uint8_t* p = c->p + (size_t)vertex * (size_t)c->stride + (size_t)k * FORMAT_SIZE[c->format];
    uint32_t u32 = 0;
    uint16_t u16 = 0;
    float f;
    switch (c->format) {
    case 0: memcpy(&f, p, 4); return f == f && fabsf(f) < 1e18f ? f : 0;
    case 1: memcpy(&u16, p, 2); return half_to_float(u16);
    case 2: return (float)p[0] / 255.0f;
    case 3: return maxf((float)(int8_t)p[0] / 127.0f, -1);
    case 4: memcpy(&u16, p, 2); return (float)u16 / 65535.0f;
    case 5: memcpy(&u16, p, 2); return maxf((float)(int16_t)u16 / 32767.0f, -1);
    case 6: return (float)p[0];
    case 7: return (float)(int8_t)p[0];
    case 8: memcpy(&u16, p, 2); return (float)u16;
    case 9: memcpy(&u16, p, 2); return (float)(int16_t)u16;
    case 10: memcpy(&u32, p, 4); return (float)u32;
    default: memcpy(&u32, p, 4); return (float)(int32_t)u32;
    }
}
// Vertex attributes are spread over up to 4 streams that follow each other, each starting at a multiple of 16.
static bool find_channels(const Job* j, int vertex_count, Channel out[14]) {
    UVal list;
    u_get(&j->m, "m_VertexData.m_Channels", &list);
    int n = u_len(&list, NULL), format[14] = {0}, offset[14] = {0}, stream[14] = {0}, dim[14] = {0};
    size_t stride[4] = {0}, start[4] = {0};
    memset(out, 0, sizeof(Channel) * 14);
    if (n > 14) n = 14;
    for (int i = 0; i < n; i++) {
        UVal c = u_at(&list, i);
        stream[i] = (int)(u_int(&c, "stream", 0) & 255);
        offset[i] = (int)(u_int(&c, "offset", 0) & 255);
        format[i] = (int)(u_int(&c, "format", 0) & 255);
        dim[i] = (int)(u_int(&c, "dimension", 0) & 15);
        if (!dim[i]) continue;
        if (dim[i] > 4 || stream[i] > 3 || format[i] > 11) return false;
        stride[stream[i]] += (size_t)dim[i] * FORMAT_SIZE[format[i]];
    }
    for (int s = 0; s < 4; s++) stride[s] = (stride[s] + 3) & ~(size_t)3;
    for (int s = 1; s < 4; s++) start[s] = (start[s - 1] + stride[s - 1] * (size_t)vertex_count + 15) & ~(size_t)15;
    for (int i = 0; i < n; i++) {
        if (!dim[i]) continue;
        size_t st = stride[stream[i]], s0 = start[stream[i]];
        if ((size_t)offset[i] + (size_t)dim[i] * FORMAT_SIZE[format[i]] > st) return false;
        if (s0 > j->vertex_bytes || st * (size_t)vertex_count > j->vertex_bytes - s0) return false;
        Channel c = {j->vertices + s0 + offset[i], (int)st, format[i], dim[i]};
        out[i] = c;
    }
    return true;
}

static bool job_open(Import* im, Job* j, size_t budget) {
    j->mem.limit = budget;
    if (!u_parse(im->file, j->renderer, &j->mem, &j->r)) return false;
    j->visible = im->active[j->node] && u_int(&j->r, "m_Enabled", 1);
    int64_t mesh = 0;
    if (j->skinned) mesh = u_ref(&j->r, "m_Mesh");
    else { // the mesh of a plain renderer is named by the MeshFilter beside it
        UVal go, list;
        UArena tmp = {0};
        tmp.limit = 1 << 22;
        u_parse(im->file, u_by_id(im->file, im->node_object[j->node]), &tmp, &go);
        u_get(&go, "m_Component", &list);
        for (int i = 0; i < u_len(&list, NULL) && !mesh; i++) {
            UVal e = u_at(&list, i), filter;
            const UObject* o = u_by_id(im->file, u_ref(&e, "component"));
            if (o && o->class_id == UC_MESH_FILTER && u_parse(im->file, o, &tmp, &filter)) mesh = u_ref(&filter, "m_Mesh");
        }
        u_arena_free(&tmp);
    }
    const UObject* o = u_by_id(im->file, mesh);
    if (!o || o->class_id != UC_MESH || !u_parse(im->file, o, &j->mem, &j->m)) return false;
    int n = 0;
    const char* path = u_str(&j->m, "m_StreamData.path");
    int64_t size = u_int(&j->m, "m_StreamData.size", 0), off = u_int(&j->m, "m_StreamData.offset", 0);
    if (*path && size > 0) {
        j->at = bundle_find(im->bundle, path);
        if (!j->at || off < 0 || (uint64_t)off > j->at->size || (uint64_t)size > j->at->size - (uint64_t)off) return false;
        j->at_off = (uint64_t)off;
        j->vertex_bytes = (size_t)size;
    } else {
        j->vertices = u_bytes(&j->m, "m_VertexData.m_DataSize", 1, &n, NULL);
        j->vertex_bytes = (size_t)n;
    }
    return true;
}

static mat4 read_bind(const uint8_t* p) { // stored row by row
    mat4 m;
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
        float f;
        memcpy(&f, p + (r * 4 + c) * 4, 4);
        m.m[c * 4 + r] = f == f && fabsf(f) < 1e18f ? f : 0;
    }
    return m;
}

static void read_weights(AvMesh* m, const Channel* cw, const Channel* ci, int bones) {
    for (int v = 0; v < m->vertex_count; v++) {
        AvVertex* q = &m->vertices[v];
        float sum = 0;
        for (int k = 0; k < 4; k++) {
            // one bone per vertex is stored without any weight
            float w = cw->p ? channel_float(cw, v, k) : k == 0, b = channel_float(ci, v, k);
            if (!(w > 0) || !(b >= 0 && b < (float)bones && b < 65535)) continue;
            q->weight[k] = w;
            q->joint[k] = (uint16_t)b;
            sum += w;
        }
        if (sum > 0) { if (fabsf(sum - 1) > 1e-6f) for (int k = 0; k < 4; k++) q->weight[k] /= sum; }
        else q->weight[0] = 1;
    }
}

// Keeps only the joints that some vertex uses: exporters list the whole skeleton for every mesh.
static void compact_joints(AvMesh* m) {
    int* to = XNEW_N(int, m->joint_count);
    for (int v = 0; v < m->vertex_count; v++) for (int k = 0; k < 4; k++) if (m->vertices[v].weight[k] > 0) to[m->vertices[v].joint[k]] = 1;
    int n = 0;
    for (int i = 0; i < m->joint_count; i++) {
        if (!to[i]) continue;
        m->joints[n] = m->joints[i];
        m->inv_bind[n] = m->inv_bind[i];
        to[i] = n++;
    }
    for (int v = 0; v < m->vertex_count; v++) for (int k = 0; k < 4; k++) {
        AvVertex* q = &m->vertices[v];
        q->joint[k] = q->weight[k] > 0 ? (uint16_t)to[q->joint[k]] : 0;
    }
    m->joint_count = n;
    free(to);
}

static bool read_triangles(Import* im, const Job* j, AvMesh* m) {
    UVal subs, mats;
    int bytes = 0;
    const uint8_t* ib = u_bytes(&j->m, "m_IndexBuffer", 1, &bytes, NULL);
    int wide = u_int(&j->m, "m_IndexFormat", 0) == 1 ? 4 : 2;
    u_get(&j->m, "m_SubMeshes", &subs);
    u_get(&j->r, "m_Materials", &mats);
    int ns = u_len(&subs, NULL), nm = u_len(&mats, NULL);
    if (ns > 4096) ns = 4096;
    if (nm > 4096) nm = 4096;
    size_t total = 0;
    for (int i = 0; i < ns; i++) {
        UVal s = u_at(&subs, i);
        int64_t n = u_int(&s, "indexCount", 0);
        if (n < 0 || n > bytes / wide) return false;
        int topo = (int)u_int(&s, "topology", 0);
        total += (size_t)n * (topo == 1 ? 3 : topo == 2 ? 2 : 1); // a strip or quads become separate triangles
    }
    if (!import_spend(im, total * 4)) return false;
    m->indices = XNEW_N(uint32_t, total);
    // a renderer with more materials than parts draws the last part again with each extra one
    int count = nm > ns && ns ? nm : ns;
    m->submeshes = XNEW_N(AvSubmesh, count);
    for (int i = 0; i < count; i++) {
        AvSubmesh* out = &m->submeshes[m->submesh_count];
        UVal mat = u_at(&mats, i);
        if (i >= nm) break; // a part without a material is not drawn
        if (i >= ns) {
            if (!m->submesh_count) break;
            *out = m->submeshes[m->submesh_count - 1];
            out->material = material_request(im, u_ref(&mat, NULL));
            m->submesh_count++;
            continue;
        }
        UVal s = u_at(&subs, i);
        int64_t first = u_int(&s, "firstByte", 0) / wide, n = u_int(&s, "indexCount", 0), base = u_int(&s, "baseVertex", 0);
        int topo = (int)u_int(&s, "topology", 0);
        if (first < 0 || first > bytes / wide || n > bytes / wide - first || base < 0 || base > m->vertex_count) return false;
        out->first = m->index_count;
        int step = topo == 0 ? 3 : topo == 2 ? 4 : topo == 1 ? 1 : 0; // triangles, quads, strip; lines and points are not drawn
        if (!step) log_line("mesh %s: a part made of lines or points is left out", m->name);
        for (int64_t k = 0; step && k + (step == 1 ? 3 : step) <= n; k += step) {
            uint32_t q[4] = {0};
            int corners = step == 4 ? 4 : 3;
            bool ok = true;
            for (int c = 0; c < corners; c++) {
                const uint8_t* p = ib + (size_t)(first + k + c) * (size_t)wide;
                uint64_t x = (wide == 4 ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24 : (uint32_t)p[0] | (uint32_t)p[1] << 8);
                x += (uint64_t)base;
                if (x >= (uint64_t)m->vertex_count) ok = false;
                q[c] = (uint32_t)x;
            }
            if (!ok) continue;
            if (step == 1 && (k & 1)) { uint32_t t = q[0]; q[0] = q[1]; q[1] = t; }
            static const uint8_t pick[6] = {0, 1, 2, 0, 2, 3};
            for (int c = 0; c < (step == 4 ? 6 : 3); c++) m->indices[m->index_count++] = q[pick[c]];
        }
        out->count = m->index_count - out->first;
        out->material = material_request(im, u_ref(&mat, NULL));
        m->submesh_count++;
    }
    return true;
}

static void read_morphs(Import* im, const Job* j, AvMesh* m) {
    UVal channels, shapes, weights, full;
    int nv = 0, stride = 0;
    u_get(&j->m, "m_Shapes.channels", &channels);
    u_get(&j->m, "m_Shapes.shapes", &shapes);
    u_get(&j->m, "m_Shapes.fullWeights", &full);
    u_get(&j->r, "m_BlendShapeWeights", &weights);
    const uint8_t* verts = u_bytes(&j->m, "m_Shapes.vertices", 40, &nv, &stride); // position, normal, tangent, index
    int n = u_len(&channels, NULL);
    if (!n) return;
    m->morphs = XNEW_N(AvMorph, n);
    m->morph_default = XNEW_N(float, n);
    m->morph_count = n; // also the empty ones: expressions name them by number
    size_t budget = (size_t)nv * 4 + 1024; // frames may overlap only in a broken file
    for (int i = 0; i < n; i++) {
        UVal c = u_at(&channels, i);
        AvMorph* o = &m->morphs[i];
        str_copy(o->name, sizeof o->name, u_str(&c, "name"));
        UVal w = u_at(&weights, i);
        m->morph_default[i] = clamp01((float)u_float(&w, NULL, 0) / 100.0f);
        int64_t frame = u_int(&c, "frameIndex", 0) + u_int(&c, "frameCount", 0) - 1; // the last frame
        if (frame < 0 || frame >= u_len(&shapes, NULL) || !verts || !u_int(&c, "frameCount", 0)) continue;
        UVal s = u_at(&shapes, (int)frame), fw = u_at(&full, (int)frame);
        int64_t first = u_int(&s, "firstVertex", 0), count = u_int(&s, "vertexCount", 0);
        bool normals = u_int(&s, "hasNormals", 0);
        if (first < 0 || count < 0 || first > nv || count > nv - first || (size_t)count > budget || !import_spend(im, (size_t)count * 28)) continue;
        budget -= (size_t)count;
        float reach = (float)u_float(&fw, NULL, 100), scale = fabsf(reach) > 1e-3f ? 100.0f / reach : 1; // 100 = fully on
        o->index = XNEW_N(uint32_t, count);
        o->dpos = XNEW_N(vec3, count);
        o->dnrm = normals ? XNEW_N(vec3, count) : NULL;
        for (int64_t k = 0; k < count; k++) {
            const uint8_t* p = verts + (size_t)(first + k) * (size_t)stride;
            float f[6];
            uint32_t at;
            memcpy(f, p, 24);
            memcpy(&at, p + 36, 4);
            vec3 dp = v3(f[0] * scale, f[1] * scale, f[2] * scale), dn = v3(f[3] * scale, f[4] * scale, f[5] * scale);
            float lp = v3_len2(dp), ln = normals ? v3_len2(dn) : 0;
            if (at >= (uint32_t)m->vertex_count || !(lp < 1e12f) || !(ln < 1e12f) || (lp < 1e-12f && ln < 1e-12f)) continue;
            o->index[o->count] = at;
            o->dpos[o->count] = dp;
            if (normals) o->dnrm[o->count] = dn;
            o->count++;
        }
        if (o->count < count) { // give back what the filter saved
            size_t k = (size_t)maxi(o->count, 1);
            o->index = (uint32_t*)xrealloc(o->index, sizeof(uint32_t) * k);
            o->dpos = (vec3*)xrealloc(o->dpos, sizeof(vec3) * k);
            if (normals) o->dnrm = (vec3*)xrealloc(o->dnrm, sizeof(vec3) * k);
        }
    }
}

static void make_normals(AvMesh* m) {
    for (int i = 0; i + 2 < m->index_count; i += 3) {
        AvVertex* v[3];
        for (int k = 0; k < 3; k++) v[k] = &m->vertices[m->indices[i + k]];
        vec3 n = v3_cross(v3_sub(v[1]->pos, v[0]->pos), v3_sub(v[2]->pos, v[0]->pos));
        for (int k = 0; k < 3; k++) v[k]->nrm = v3_add(v[k]->nrm, n);
    }
    for (int i = 0; i < m->vertex_count; i++) m->vertices[i].nrm = v3_norm(m->vertices[i].nrm);
}

static const char* job_build(Import* im, Job* j) { // a reason when it fails
    Avatar* a = im->a;
    AvMesh* m = &a->meshes[a->mesh_count];
    memset(m, 0, sizeof *m);
    a->mesh_count++; // from here avatar_free knows it
    str_copy(m->name, sizeof m->name, a->nodes[j->node].name);
    m->node = j->node;
    m->visible = j->visible;
    if (u_int(&j->m, "m_MeshCompression", 0) && u_int(&j->m, "m_CompressedMesh.m_Vertices.m_NumItems", 0)) return "it uses Unity's mesh compression, which is not supported yet";
    int64_t n = u_int(&j->m, "m_VertexData.m_VertexCount", 0);
    if (n <= 0 || n > 20000000 || (size_t)n > j->vertex_bytes) return "it has no readable vertices";
    Channel ch[14];
    if (!find_channels(j, (int)n, ch) || !ch[0].p || ch[0].dim < 3) return "its vertex layout is damaged";
    if (!import_spend(im, (size_t)n * sizeof(AvVertex))) return "the file asks for too much memory";
    m->vertex_count = (int)n;
    m->vertices = XNEW_N(AvVertex, n);
    for (int v = 0; v < m->vertex_count; v++) {
        AvVertex* q = &m->vertices[v];
        q->pos = v3(channel_float(&ch[0], v, 0), channel_float(&ch[0], v, 1), channel_float(&ch[0], v, 2));
        if (ch[1].p) q->nrm = v3(channel_float(&ch[1], v, 0), channel_float(&ch[1], v, 1), channel_float(&ch[1], v, 2));
        // Unity has v = 0 at the bottom and stores pictures bottom row first; keeping both as they are gives "v = 0 is
        // the first stored row" for every format, block-compressed ones included, without touching a pixel.
        if (ch[4].p) { q->uv.x = channel_float(&ch[4], v, 0); q->uv.y = channel_float(&ch[4], v, 1); }
    }
    if (!read_triangles(im, j, m)) return "its triangles are damaged";
    if (!ch[1].p) make_normals(m);
    if (j->skinned) {
        UVal bones;
        int binds = 0, stride = 0;
        u_get(&j->r, "m_Bones", &bones);
        const uint8_t* bp = u_bytes(&j->m, "m_BindPose", 64, &binds, &stride);
        int nb = mini(binds, u_len(&bones, NULL));
        if (nb > 65535) nb = 65535;
        if (nb && ch[13].p) {
            if (u_len(&j->m, "m_VariableBoneCountWeights.m_Data")) log_line("mesh %s: more than 4 bones per vertex, the 4 strongest are used", m->name);
            m->joint_count = nb;
            m->joints = XNEW_N(int, nb);
            m->inv_bind = XNEW_N(mat4, nb);
            for (int i = 0; i < nb; i++) {
                UVal b = u_at(&bones, i);
                int node = import_node(im, u_ref(&b, NULL));
                m->joints[i] = node >= 0 ? node : j->node; // a bone that was deleted
                m->inv_bind[i] = read_bind(bp + (size_t)i * (size_t)stride);
            }
            read_weights(m, &ch[12], &ch[13], nb);
            compact_joints(m);
        }
        read_morphs(im, j, m);
    }
    return NULL;
}
static void mesh_drop(AvMesh* m) {
    for (int k = 0; k < m->morph_count; k++) { free(m->morphs[k].index); free(m->morphs[k].dpos); free(m->morphs[k].dnrm); }
    free(m->vertices); free(m->indices); free(m->submeshes); free(m->joints); free(m->inv_bind); free(m->morphs); free(m->morph_default);
}
static int cmp_job(const void* a, const void* b) { // in file order, so the stream only moves forward
    const Job *x = *(Job* const*)a, *y = *(Job* const*)b;
    uint64_t p = x->at ? x->at->off + x->at_off : 0, q = y->at ? y->at->off + y->at_off : 0;
    return p < q ? -1 : p > q;
}

bool import_meshes(Import* im, char* err, size_t err_cap) {
    Avatar* a = im->a;
    Job* jobs = NULL;
    int n = 0, cap = 0;
    for (int node = 0; node < a->node_count; node++) {
        UVal go, list;
        UArena tmp = {0};
        tmp.limit = 1 << 24;
        u_parse(im->file, u_by_id(im->file, im->node_object[node]), &tmp, &go);
        u_get(&go, "m_Component", &list);
        for (int i = 0; i < u_len(&list, NULL); i++) {
            UVal e = u_at(&list, i);
            const UObject* o = u_by_id(im->file, u_ref(&e, "component"));
            if (!o || (o->class_id != UC_SKINNED_MESH_RENDERER && o->class_id != UC_MESH_RENDERER)) continue;
            int at = u_index(im->file, o->id);
            if (im->mesh_of[at] != -1) continue; // listed twice
            im->mesh_of[at] = -2;
            if (n == cap) { cap = cap ? cap * 2 : 64; jobs = (Job*)xrealloc(jobs, sizeof(Job) * (size_t)cap); }
            memset(&jobs[n], 0, sizeof(Job));
            jobs[n].renderer = o;
            jobs[n].node = node;
            jobs[n++].skinned = o->class_id == UC_SKINNED_MESH_RENDERER;
        }
        u_arena_free(&tmp);
    }
    Job** order = XNEW_N(Job*, n);
    int fetch = 0;
    for (int i = 0; i < n; i++) {
        if (!job_open(im, &jobs[i], 64u << 20)) { jobs[i].node = -1; u_arena_free(&jobs[i].mem); continue; } // a renderer without a mesh is normal
        if (jobs[i].at) order[fetch++] = &jobs[i];
    }
    if (fetch) qsort(order, (size_t)fetch, sizeof(Job*), cmp_job);
    size_t total = 0;
    for (int i = 0; i < fetch; i++) total += order[i]->vertex_bytes;
    for (int i = 0; i < fetch; i++) {
        Job* j = order[i];
        if (total > 1u << 30) { j->vertex_bytes = 0; continue; }
        j->fetched = (uint8_t*)xmalloc(j->vertex_bytes + 1);
        if (!bundle_read(im->bundle, j->at, j->at_off, j->fetched, j->vertex_bytes)) j->vertex_bytes = 0;
        j->vertices = j->fetched;
    }
    a->meshes = XNEW_N(AvMesh, n);
    for (int i = 0; i < n; i++) {
        if (jobs[i].node < 0) continue;
        const char* why = job_build(im, &jobs[i]);
        AvMesh* m = &a->meshes[a->mesh_count - 1];
        if (why) {
            log_line("mesh %s is left out: %s", m->name, why);
            mesh_drop(m);
            memset(m, 0, sizeof *m);
            a->mesh_count--;
        } else im->mesh_of[u_index(im->file, jobs[i].renderer->id)] = a->mesh_count - 1;
        free(jobs[i].fetched);
        u_arena_free(&jobs[i].mem);
    }
    free(order);
    free(jobs);
    if (a->mesh_count) return true;
    str_copy(err, err_cap, "this file has a character without any mesh that can be shown");
    return false;
}
