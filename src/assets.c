// assets.c - files built into the program. Needs a compiler with #embed (clang 19+, gcc 15+, zig).
#include <stddef.h>
const unsigned char asset_face[] = {
#embed "../assets/face.spud"
};
const size_t asset_face_size = sizeof asset_face;
const unsigned char asset_font[] = {
#embed "../assets/VarelaRound-Regular.ttf"
};
const size_t asset_font_size = sizeof asset_font;
const unsigned char asset_potato[] = {
#embed "../assets/spud.glb"
};
const size_t asset_potato_size = sizeof asset_potato;
