// The few SSE functions that the engine calls in the GameCube-alignment configuration
// (_FANGDEF_WINGC), written in plain C++ for the arm64 macOS build. Each one works on the
// lowest of the four floats only, as the SSE functions with the _ss suffix do. The reciprocal
// functions here are exact, and the SSE ones are 12-bit estimates.
#pragma once

#include <math.h>

struct __m128 { float f[4]; } __attribute__((aligned(16)));

static inline __m128 _mm_set_ss( float fValue ) { __m128 r = { { fValue, 0.0f, 0.0f, 0.0f } }; return r; }
static inline float _mm_cvtss_f32( __m128 v ) { return v.f[0]; }
static inline __m128 _mm_rsqrt_ss( __m128 v ) { v.f[0] = 1.0f / sqrtf( v.f[0] ); return v; }
static inline __m128 _mm_rcp_ss( __m128 v ) { v.f[0] = 1.0f / v.f[0]; return v; }
static inline __m128 _mm_sqrt_ss( __m128 v ) { v.f[0] = sqrtf( v.f[0] ); return v; }
static inline __m128 _mm_mul_ss( __m128 a, __m128 b ) { a.f[0] *= b.f[0]; return a; }
static inline __m128 _mm_add_ss( __m128 a, __m128 b ) { a.f[0] += b.f[0]; return a; }
static inline __m128 _mm_sub_ss( __m128 a, __m128 b ) { a.f[0] -= b.f[0]; return a; }
static inline __m128 _mm_div_ss( __m128 a, __m128 b ) { a.f[0] /= b.f[0]; return a; }
