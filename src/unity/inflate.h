// inflate.h - raw DEFLATE (RFC 1951) as a pull stream: nothing is allocated for the size a file claims.
#pragma once
#include "../base.h"

typedef struct Inflate Inflate;
Inflate* inflate_open(const uint8_t* src, size_t size);
void inflate_close(Inflate* z);
// Writes the next n bytes to dst (NULL: skip them). Less than n at the end of the data or on broken data.
size_t inflate_read(Inflate* z, uint8_t* dst, size_t n);
