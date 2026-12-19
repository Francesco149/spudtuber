#include "app.h"
bool warudo_import_scene(const char* root, const char* scene, Config* cfg, WarudoScene* out, char* err, size_t n) { (void)root; (void)scene; (void)cfg; memset(out, 0, sizeof *out); str_format(err, n, "todo"); return false; }
void warudo_find(WarudoFind* f) { memset(f, 0, sizeof *f); }
