#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define SG_POLYADAA_SIMD(...) __VA_ARGS__
#else
#define SG_POLYADAA_SIMD(...)
#endif
#define SG_POLYADAA_CODE(...) __VA_ARGS__
#include "SGPolyADAAImpl.h"
#undef SG_POLYADAA_CODE

#undef SG_POLYADAA_SIMD
