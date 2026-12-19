// container.h - the boxes around the assets: .warudo -> zip -> entry (DEFLATE) -> UnityFS bundle -> its files.
// Everything is read through one forward stream, so only the parts that are asked for are ever in memory.
#pragma once
#include "../base.h"

typedef struct ZipEntry {
    char name[200];
    const uint8_t* data;
    size_t packed, size;
    int method; // 0 stored, 8 DEFLATE
} ZipEntry;
typedef struct Zip { int count; ZipEntry* entries; } Zip;
bool zip_open(Zip* z, const uint8_t* data, size_t size); // data starts at the first local header
void zip_close(Zip* z);
const ZipEntry* zip_find(const Zip* z, const char* name);

// A zip entry as bytes at offsets. Reading forward is cheap; reading backwards starts the decompression again.
typedef struct Source Source;
Source* source_open(const ZipEntry* e);
Source* source_open_memory(const uint8_t* data, size_t size);
void source_close(Source* s);
size_t source_size(const Source* s);
bool source_read(Source* s, size_t off, void* dst, size_t n);

typedef struct BundleFile { char name[200]; uint64_t off, size; uint32_t flags; } BundleFile; // flags & 4: assets
typedef struct Bundle Bundle;
Bundle* bundle_open(Source* s, char* err, size_t err_cap); // takes the source over, also on failure
void bundle_close(Bundle* b);
int bundle_count(const Bundle* b);
const BundleFile* bundle_file(const Bundle* b, int i);
const BundleFile* bundle_find(const Bundle* b, const char* path); // by the last part of the path
bool bundle_read(Bundle* b, const BundleFile* f, uint64_t off, void* dst, size_t n);
