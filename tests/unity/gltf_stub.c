// Lets the .warudo tests link without the other importer.
#include "../../src/avatar.h"
Avatar* import_gltf(const uint8_t* data, size_t size, const char* path, char* err, size_t err_cap) {
    (void)data; (void)size; (void)path;
    str_copy(err, err_cap, "not built into this test");
    return NULL;
}
