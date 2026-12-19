// lz.h - the two block compressions of Unity asset bundles.
#pragma once
#include "../base.h"

bool lz4_decode(const uint8_t* src, size_t src_size, uint8_t* dst, size_t dst_size); // must fill dst exactly
// Raw LZMA1 with its 5-byte properties in front. The output grows as it is produced, so a wrong size in a broken
// file costs nothing. malloc'd, NULL on failure.
uint8_t* lzma_decode(const uint8_t* src, size_t src_size, size_t dst_size);
