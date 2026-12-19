// nn_avx2.c - the kernels again for CPUs with AVX2 and FMA. Build only this file with -mavx2 -mfma (MSVC: /arch:AVX2);
// nothing here runs before nn_kernels_pick() has checked the CPU and the OS.
#if defined(__AVX2__)
#define NN_USE_AVX2
#include "nn_kernels.h"
static const NnKernels kernels = {"avx2", NR, VW, nn_gemm, nn_dw3, nn_max2, nn_norm, nn_crop};
const NnKernels* const nn_kernels_avx2 = &kernels;
#else
#include "nn.h"
const NnKernels* const nn_kernels_avx2 = NULL;
#endif
