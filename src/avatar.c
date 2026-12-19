// avatar.c - loading by content, freeing, lookups
#include "avatar.h"

Avatar* avatar_load_memory(const uint8_t* data, size_t size, const char* name, char* err, size_t err_cap) {
    if (size >= 4 && !memcmp(data, "glTF", 4)) return import_gltf(data, size, name, err, err_cap);
    if (size >= 4 && !memcmp(data, "UMOD", 4)) return import_warudo(data, size, name, err, err_cap);
    str_format(err, err_cap, "%s is not an avatar this app can open (.vrm, .glb or .warudo)", path_base(name));
    return NULL;
}
Avatar* avatar_load(const char* path, char* err, size_t err_cap) {
    FileMap m;
    if (!file_map(path, &m)) { str_format(err, err_cap, "cannot open %s", path); return NULL; }
    double t = time_now();
    Avatar* a = avatar_load_memory(m.data, m.size, path, err, err_cap);
    file_unmap(&m);
    if (!a) return NULL;
    int verts = 0, tris = 0, morphs = 0;
    for (int i = 0; i < a->mesh_count; i++) {
        verts += a->meshes[i].vertex_count;
        tris += a->meshes[i].index_count / 3;
        morphs += a->meshes[i].morph_count;
    }
    log_line("loaded %s (%s) in %.0f ms: %d bones, %d meshes, %d vertices, %d triangles, %d shapes, %d textures, %d jiggle parts, %d colliders",
             a->name, a->source, (time_now() - t) * 1000, a->node_count, a->mesh_count, verts, tris, morphs, a->texture_count, a->cloth_count, a->collider_count);
    return a;
}
void avatar_free(Avatar* a) {
    if (!a) return;
    for (int i = 0; i < a->texture_count; i++) free(a->textures[i].data);
    for (int i = 0; i < a->mesh_count; i++) {
        AvMesh* m = &a->meshes[i];
        for (int k = 0; k < m->morph_count; k++) { free(m->morphs[k].index); free(m->morphs[k].dpos); free(m->morphs[k].dnrm); }
        free(m->vertices); free(m->indices); free(m->submeshes); free(m->joints); free(m->inv_bind); free(m->morphs); free(m->morph_default);
    }
    for (int i = 0; i < a->cloth_count; i++) {
        AvCloth* c = &a->cloths[i];
        free(c->roots); free(c->joints); free(c->meshes); free(c->colliders); free(c->paint_pos); free(c->paint_attr); free(c->skip);
    }
    for (int i = 0; i < a->expression_count; i++) free(a->expressions[i].binds);
    free(a->nodes); free(a->textures); free(a->materials); free(a->meshes); free(a->colliders); free(a->cloths); free(a->expressions); free(a->constraints);
    free(a);
}
int avatar_find_node(const Avatar* a, const char* name) {
    for (int i = 0; i < a->node_count; i++) if (!strcmp(a->nodes[i].name, name)) return i;
    return -1;
}
