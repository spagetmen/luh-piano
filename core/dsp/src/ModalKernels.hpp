// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// DSP - SIMD kernels for banks of complex one-pole resonators ("phasor" modes).
//
// Every mode is z <- p * (z + x), p = e^{(-sigma + i omega) T}; the observed quantity is Im z.
// Arrays are structure-of-arrays, length a multiple of 8, 32-byte aligned where the caller can.
// (FMA and split accumulators were measured: no gain, these loops are bound by loads/stores of the states.)
#pragma once

#if defined(__AVX__)
#include <immintrin.h>
#define SIM_SIMD_AVX 1
#elif defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define SIM_SIMD_SSE 1
#endif

namespace sim::dsp::simd {

#if SIM_SIMD_AVX
inline float hsum(__m256 v)
{
    const __m128 lo = _mm256_castps256_ps128(v), hi = _mm256_extractf128_ps(v, 1);
    __m128 s = _mm_add_ps(lo, hi);
    s = _mm_add_ps(s, _mm_movehl_ps(s, s));
    s = _mm_add_ss(s, _mm_shuffle_ps(s, s, 0x55));
    return _mm_cvtss_f32(s);
}
#elif SIM_SIMD_SSE
inline float hsum(__m128 s)
{
    s = _mm_add_ps(s, _mm_movehl_ps(s, s));
    s = _mm_add_ss(s, _mm_shuffle_ps(s, s, 0x55));
    return _mm_cvtss_f32(s);
}
#endif

/** z <- p (z + drive * in); returns sum(out * Im z). drive may be 0 (in may then be null). */
inline float rotate(float* __restrict zr, float* __restrict zi, const float* __restrict pr, const float* __restrict pi,
                    const float* __restrict in, float drive, const float* __restrict out, int n)
{
#if SIM_SIMD_AVX
    __m256 acc = _mm256_setzero_ps();
    if (drive != 0.0f && in)
    {
        const __m256 d = _mm256_set1_ps(drive);
        for (int k = 0; k < n; k += 8)
        {
            const __m256 xr = _mm256_add_ps(_mm256_loadu_ps(zr + k), _mm256_mul_ps(d, _mm256_loadu_ps(in + k)));
            const __m256 xi = _mm256_loadu_ps(zi + k);
            const __m256 a = _mm256_loadu_ps(pr + k), b = _mm256_loadu_ps(pi + k);
            const __m256 nr = _mm256_sub_ps(_mm256_mul_ps(a, xr), _mm256_mul_ps(b, xi));
            const __m256 ni = _mm256_add_ps(_mm256_mul_ps(b, xr), _mm256_mul_ps(a, xi));
            _mm256_storeu_ps(zr + k, nr);
            _mm256_storeu_ps(zi + k, ni);
            acc = _mm256_add_ps(acc, _mm256_mul_ps(_mm256_loadu_ps(out + k), ni));
        }
    }
    else
        for (int k = 0; k < n; k += 8)
        {
            const __m256 xr = _mm256_loadu_ps(zr + k), xi = _mm256_loadu_ps(zi + k);
            const __m256 a = _mm256_loadu_ps(pr + k), b = _mm256_loadu_ps(pi + k);
            const __m256 nr = _mm256_sub_ps(_mm256_mul_ps(a, xr), _mm256_mul_ps(b, xi));
            const __m256 ni = _mm256_add_ps(_mm256_mul_ps(b, xr), _mm256_mul_ps(a, xi));
            _mm256_storeu_ps(zr + k, nr);
            _mm256_storeu_ps(zi + k, ni);
            acc = _mm256_add_ps(acc, _mm256_mul_ps(_mm256_loadu_ps(out + k), ni));
        }
    return hsum(acc);
#elif SIM_SIMD_SSE
    __m128 acc = _mm_setzero_ps();
    const __m128 d = _mm_set1_ps(in ? drive : 0.0f);
    const bool drv = drive != 0.0f && in;
    for (int k = 0; k < n; k += 4)
    {
        __m128 xr = _mm_loadu_ps(zr + k);
        if (drv) xr = _mm_add_ps(xr, _mm_mul_ps(d, _mm_loadu_ps(in + k)));
        const __m128 xi = _mm_loadu_ps(zi + k);
        const __m128 a = _mm_loadu_ps(pr + k), b = _mm_loadu_ps(pi + k);
        const __m128 nr = _mm_sub_ps(_mm_mul_ps(a, xr), _mm_mul_ps(b, xi));
        const __m128 ni = _mm_add_ps(_mm_mul_ps(b, xr), _mm_mul_ps(a, xi));
        _mm_storeu_ps(zr + k, nr);
        _mm_storeu_ps(zi + k, ni);
        acc = _mm_add_ps(acc, _mm_mul_ps(_mm_loadu_ps(out + k), ni));
    }
    return hsum(acc);
#else
    float acc = 0.0f;
    for (int k = 0; k < n; ++k)
    {
        const float xr = zr[k] + (in ? drive * in[k] : 0.0f), xi = zi[k];
        const float nr = pr[k] * xr - pi[k] * xi;
        const float ni = pi[k] * xr + pr[k] * xi;
        zr[k] = nr;
        zi[k] = ni;
        acc += out[k] * ni;
    }
    return acc;
#endif
}

/** A mode relative to a reference copy of itself with poles q (same input): x = w + drive * in, w <- q x,
 *  z <- p (z + x) - w. z is then (response with p) - (response with q); returns sum(out * Im z). */
inline float rotateRel(float* __restrict zr, float* __restrict zi, float* __restrict wr, float* __restrict wi,
                       const float* __restrict pr, const float* __restrict pi, const float* __restrict qr, const float* __restrict qi,
                       const float* __restrict in, float drive, const float* __restrict out, int n)
{
#if SIM_SIMD_AVX
    __m256 acc = _mm256_setzero_ps();
    const __m256 d = _mm256_set1_ps(drive);
    for (int k = 0; k < n; k += 8)
    {
        const __m256 xr = _mm256_add_ps(_mm256_loadu_ps(wr + k), _mm256_mul_ps(d, _mm256_loadu_ps(in + k)));
        const __m256 xi = _mm256_loadu_ps(wi + k);
        const __m256 c = _mm256_loadu_ps(qr + k), s = _mm256_loadu_ps(qi + k);
        const __m256 nwr = _mm256_sub_ps(_mm256_mul_ps(c, xr), _mm256_mul_ps(s, xi));
        const __m256 nwi = _mm256_add_ps(_mm256_mul_ps(s, xr), _mm256_mul_ps(c, xi));
        _mm256_storeu_ps(wr + k, nwr);
        _mm256_storeu_ps(wi + k, nwi);
        const __m256 yr = _mm256_add_ps(_mm256_loadu_ps(zr + k), xr), yi = _mm256_add_ps(_mm256_loadu_ps(zi + k), xi);
        const __m256 a = _mm256_loadu_ps(pr + k), b = _mm256_loadu_ps(pi + k);
        const __m256 nr = _mm256_sub_ps(_mm256_sub_ps(_mm256_mul_ps(a, yr), _mm256_mul_ps(b, yi)), nwr);
        const __m256 ni = _mm256_sub_ps(_mm256_add_ps(_mm256_mul_ps(b, yr), _mm256_mul_ps(a, yi)), nwi);
        _mm256_storeu_ps(zr + k, nr);
        _mm256_storeu_ps(zi + k, ni);
        acc = _mm256_add_ps(acc, _mm256_mul_ps(_mm256_loadu_ps(out + k), ni));
    }
    return hsum(acc);
#else
    float acc = 0.0f;
    for (int k = 0; k < n; ++k)
    {
        const float xr = wr[k] + drive * in[k], xi = wi[k];
        const float nwr = qr[k] * xr - qi[k] * xi, nwi = qi[k] * xr + qr[k] * xi;
        wr[k] = nwr;
        wi[k] = nwi;
        const float yr = zr[k] + xr, yi = zi[k] + xi;
        zr[k] = pr[k] * yr - pi[k] * yi - nwr;
        zi[k] = pi[k] * yr + pr[k] * yi - nwi;
        acc += out[k] * zi[k];
    }
    return acc;
#endif
}

/** rotate() with a blend of two input arrays: z <- p (z + a * in0 + b * in1); returns sum(out * Im z). */
inline float rotate2(float* __restrict zr, float* __restrict zi, const float* __restrict pr, const float* __restrict pi,
                     const float* __restrict in0, float a, const float* __restrict in1, float b, const float* __restrict out, int n)
{
#if SIM_SIMD_AVX
    __m256 acc = _mm256_setzero_ps();
    const __m256 va = _mm256_set1_ps(a), vb = _mm256_set1_ps(b);
    for (int k = 0; k < n; k += 8)
    {
        const __m256 xr = _mm256_add_ps(_mm256_loadu_ps(zr + k),
                                        _mm256_add_ps(_mm256_mul_ps(va, _mm256_loadu_ps(in0 + k)), _mm256_mul_ps(vb, _mm256_loadu_ps(in1 + k))));
        const __m256 xi = _mm256_loadu_ps(zi + k);
        const __m256 p = _mm256_loadu_ps(pr + k), q = _mm256_loadu_ps(pi + k);
        const __m256 nr = _mm256_sub_ps(_mm256_mul_ps(p, xr), _mm256_mul_ps(q, xi));
        const __m256 ni = _mm256_add_ps(_mm256_mul_ps(q, xr), _mm256_mul_ps(p, xi));
        _mm256_storeu_ps(zr + k, nr);
        _mm256_storeu_ps(zi + k, ni);
        acc = _mm256_add_ps(acc, _mm256_mul_ps(_mm256_loadu_ps(out + k), ni));
    }
    return hsum(acc);
#else
    float acc = 0.0f;
    for (int k = 0; k < n; ++k)
    {
        const float xr = zr[k] + a * in0[k] + b * in1[k], xi = zi[k];
        const float nr = pr[k] * xr - pi[k] * xi;
        const float ni = pi[k] * xr + pr[k] * xi;
        zr[k] = nr;
        zi[k] = ni;
        acc += out[k] * ni;
    }
    return acc;
#endif
}

/** Hammer contact probe over a contact patch blended between two widths (f in 0..1):
 *  y += sum(d * Im(p z)) and G += sum(d * g * Im p), d = d0 + f (d1 - d0), g = g0 + f (g1 - g0). */
inline void contactProbe(const float* __restrict zr, const float* __restrict zi, const float* __restrict pr, const float* __restrict pi,
                         const float* __restrict d0, const float* __restrict d1, const float* __restrict g0, const float* __restrict g1, float f,
                         int n, float& y, float& G)
{
#if SIM_SIMD_AVX
    __m256 ay = _mm256_setzero_ps(), aG = _mm256_setzero_ps();
    const __m256 vf = _mm256_set1_ps(f);
    for (int k = 0; k < n; k += 8)
    {
        const __m256 q = _mm256_loadu_ps(pi + k);
        const __m256 ni = _mm256_add_ps(_mm256_mul_ps(q, _mm256_loadu_ps(zr + k)), _mm256_mul_ps(_mm256_loadu_ps(pr + k), _mm256_loadu_ps(zi + k)));
        const __m256 a0 = _mm256_loadu_ps(d0 + k), b0 = _mm256_loadu_ps(g0 + k);
        const __m256 d = _mm256_add_ps(a0, _mm256_mul_ps(vf, _mm256_sub_ps(_mm256_loadu_ps(d1 + k), a0)));
        const __m256 g = _mm256_add_ps(b0, _mm256_mul_ps(vf, _mm256_sub_ps(_mm256_loadu_ps(g1 + k), b0)));
        ay = _mm256_add_ps(ay, _mm256_mul_ps(d, ni));
        aG = _mm256_add_ps(aG, _mm256_mul_ps(_mm256_mul_ps(d, g), q));
    }
    y += hsum(ay);
    G += hsum(aG);
#else
    for (int k = 0; k < n; ++k)
    {
        const float ni = pi[k] * zr[k] + pr[k] * zi[k];
        const float d = d0[k] + f * (d1[k] - d0[k]);
        const float g = g0[k] + f * (g1[k] - g0[k]);
        y += d * ni;
        G += d * g * pi[k];
    }
#endif
}

/** Same as rotate() with a per-mode input array u (z <- p (z + u)), no output. */
inline void rotateIn(float* __restrict zr, float* __restrict zi, const float* __restrict pr, const float* __restrict pi, const float* __restrict u, int n)
{
#if SIM_SIMD_AVX
    for (int k = 0; k < n; k += 8)
    {
        const __m256 xr = _mm256_add_ps(_mm256_loadu_ps(zr + k), _mm256_loadu_ps(u + k));
        const __m256 xi = _mm256_loadu_ps(zi + k);
        const __m256 a = _mm256_loadu_ps(pr + k), b = _mm256_loadu_ps(pi + k);
        _mm256_storeu_ps(zr + k, _mm256_sub_ps(_mm256_mul_ps(a, xr), _mm256_mul_ps(b, xi)));
        _mm256_storeu_ps(zi + k, _mm256_add_ps(_mm256_mul_ps(b, xr), _mm256_mul_ps(a, xi)));
    }
#else
    for (int k = 0; k < n; ++k)
    {
        const float xr = zr[k] + u[k], xi = zi[k];
        zr[k] = pr[k] * xr - pi[k] * xi;
        zi[k] = pi[k] * xr + pr[k] * xi;
    }
#endif
}

/** u += w * f */
inline void axpy(float* __restrict u, const float* __restrict w, float f, int n)
{
#if SIM_SIMD_AVX
    const __m256 s = _mm256_set1_ps(f);
    for (int k = 0; k < n; k += 8) _mm256_storeu_ps(u + k, _mm256_add_ps(_mm256_loadu_ps(u + k), _mm256_mul_ps(s, _mm256_loadu_ps(w + k))));
#else
    for (int k = 0; k < n; ++k) u[k] += w[k] * f;
#endif
}

/** sum(a * x + b * y) */
inline float dot2(const float* __restrict a, const float* __restrict x, const float* __restrict b, const float* __restrict y, int n)
{
#if SIM_SIMD_AVX
    __m256 acc = _mm256_setzero_ps();
    for (int k = 0; k < n; k += 8)
        acc = _mm256_add_ps(acc, _mm256_add_ps(_mm256_mul_ps(_mm256_loadu_ps(a + k), _mm256_loadu_ps(x + k)),
                                               _mm256_mul_ps(_mm256_loadu_ps(b + k), _mm256_loadu_ps(y + k))));
    return hsum(acc);
#else
    float acc = 0.0f;
    for (int k = 0; k < n; ++k) acc += a[k] * x[k] + b[k] * y[k];
    return acc;
#endif
}

/** sum(w * (zr^2 + zi^2)) */
inline float energy(const float* __restrict w, const float* __restrict zr, const float* __restrict zi, int n)
{
#if SIM_SIMD_AVX
    __m256 acc = _mm256_setzero_ps();
    for (int k = 0; k < n; k += 8)
    {
        const __m256 r = _mm256_loadu_ps(zr + k), i = _mm256_loadu_ps(zi + k);
        acc = _mm256_add_ps(acc, _mm256_mul_ps(_mm256_loadu_ps(w + k), _mm256_add_ps(_mm256_mul_ps(r, r), _mm256_mul_ps(i, i))));
    }
    return hsum(acc);
#else
    float acc = 0.0f;
    for (int k = 0; k < n; ++k) acc += w[k] * (zr[k] * zr[k] + zi[k] * zi[k]);
    return acc;
#endif
}

/** sum(w^2 * (zr^2 + zi^2)) */
inline float energySq(const float* __restrict w, const float* __restrict zr, const float* __restrict zi, int n)
{
#if SIM_SIMD_AVX
    __m256 acc = _mm256_setzero_ps();
    for (int k = 0; k < n; k += 8)
    {
        const __m256 ww = _mm256_loadu_ps(w + k);
        const __m256 r = _mm256_mul_ps(ww, _mm256_loadu_ps(zr + k)), i = _mm256_mul_ps(ww, _mm256_loadu_ps(zi + k));
        acc = _mm256_add_ps(acc, _mm256_add_ps(_mm256_mul_ps(r, r), _mm256_mul_ps(i, i)));
    }
    return hsum(acc);
#else
    float acc = 0.0f;
    for (int k = 0; k < n; ++k) acc += w[k] * w[k] * (zr[k] * zr[k] + zi[k] * zi[k]);
    return acc;
#endif
}

/** sum(a * x) */
inline float dot(const float* __restrict a, const float* __restrict x, int n)
{
#if SIM_SIMD_AVX
    __m256 acc = _mm256_setzero_ps();
    for (int k = 0; k < n; k += 8) acc = _mm256_add_ps(acc, _mm256_mul_ps(_mm256_loadu_ps(a + k), _mm256_loadu_ps(x + k)));
    return hsum(acc);
#else
    float acc = 0.0f;
    for (int k = 0; k < n; ++k) acc += a[k] * x[k];
    return acc;
#endif
}

} // namespace sim::dsp::simd
