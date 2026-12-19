// nn_avx.c - the kernels for CPUs with AVX but not AVX2 or FMA (2011 to 2013, Sandy and Ivy Bridge). Build only this
// file with -mavx (MSVC: /arch:AVX).
#if defined(__AVX__)
#define NN_USE_AVX
#include "nn_kernels.h"
static const NnKernels kernels = {"avx", NR, VW, nn_gemm, nn_dw3, nn_max2, nn_norm, nn_crop};
const NnKernels* const nn_kernels_avx = &kernels;
#else
#include "nn.h"
const NnKernels* const nn_kernels_avx = NULL;
#endif
