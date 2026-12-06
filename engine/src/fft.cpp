#include "glide/fft.h"
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
#include <emmintrin.h>
#endif
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace glide {

// Iterative radix-2 decimation-in-time. Twiddles are stored per stage and per
// direction in contiguous tables (stage with half-length h uses h entries
// e^{-+2 pi i j / 2h}), so the inner loop reads them sequentially; the first
// two stages (multiplications by 1 and -+i) are done without multiplies.
void FFT::prepare(int n) {
    if (n < 4 || (n & (n - 1)) != 0) throw std::invalid_argument("FFT size must be a power of two >= 4");
    n_ = n;
    rev_.assign(n, 0);
    int bits = 0;
    while ((1 << bits) < n) ++bits;
    for (int i = 0; i < n; ++i) {
        int r = 0;
        for (int b = 0; b < bits; ++b) r |= ((i >> b) & 1) << (bits - 1 - b);
        rev_[i] = r;
    }
    swaps_.clear();
    for (int i = 0; i < n; ++i)
        if (i < rev_[i]) swaps_.emplace_back(i, rev_[i]);
    // layout: stage h = 4, 8, ..., n/2 occupies complex entries [h - 4, 2h - 4): n - 4 in total
    twf_.assign(2 * n, 0.0);
    twi_.assign(2 * n, 0.0);
    for (int h = 4; h <= n / 2; h <<= 1) {
        for (int j = 0; j < h; ++j) {
            const double a = -std::numbers::pi_v<double> * j / h;   // -2 pi j / (2h)
            const double c = std::cos(a), s = std::sin(a);
            const int o = 2 * (h - 4 + j);
            twf_[o] = c; twf_[o + 1] = s;
            twi_[o] = c; twi_[o + 1] = -s;
        }
    }
}

void FFT::transform(cd* data, bool inv) const noexcept {
    const int n = n_;
    for (const auto& [i, j] : swaps_) std::swap(data[i], data[j]);
    double* a = reinterpret_cast<double*>(data);
    // stage len 2
    for (int i = 0; i < 2 * n; i += 4) {
        const double ur = a[i], ui = a[i + 1], vr = a[i + 2], vi = a[i + 3];
        a[i] = ur + vr; a[i + 1] = ui + vi;
        a[i + 2] = ur - vr; a[i + 3] = ui - vi;
    }
    // stage len 4: twiddles 1 and -i (forward) / +i (inverse)
    const double sgn = inv ? 1.0 : -1.0;
    for (int i = 0; i < 2 * n; i += 8) {
        double ur = a[i], ui = a[i + 1], vr = a[i + 4], vi = a[i + 5];
        a[i] = ur + vr; a[i + 1] = ui + vi;
        a[i + 4] = ur - vr; a[i + 5] = ui - vi;
        // w = sgn*i: (vr + i vi) * (i sgn) = -sgn vi + i sgn vr
        ur = a[i + 2]; ui = a[i + 3];
        const double tr = -sgn * a[i + 7], ti = sgn * a[i + 6];
        a[i + 2] = ur + tr; a[i + 3] = ui + ti;
        a[i + 6] = ur - tr; a[i + 7] = ui - ti;
    }
    const double* tw = inv ? twi_.data() : twf_.data();
    // Remaining stages h = 4, 8, ..., n/2 (butterfly span h), two at a time:
    // spans h and 2h fused into one radix-4 pass over blocks of 4h, which
    // halves the passes over memory.  The span-2h twiddle of the odd pair is
    // W_{4h}^{j+h} = W_{4h}^j * W_4^1, i.e. a multiplication by -/+ i.
    int h = 4;
    for (; 2 * h < n; h <<= 2) {
        const double* w1t = tw + 2 * (h - 4);        // W_{2h}^j, j < h
        const double* w2t = tw + 2 * (2 * h - 4);    // W_{4h}^j, j < 2h
        const int blk = 8 * h;                       // 4h complex = 8h doubles
        for (int i = 0; i < 2 * n; i += blk) {
            double* p0 = a + i;
            double* p1 = p0 + 2 * h;
            double* p2 = p1 + 2 * h;
            double* p3 = p2 + 2 * h;
            for (int j = 0; j < 2 * h; j += 2) {
                const double w1r = w1t[j], w1i = w1t[j + 1];
                const double w2r = w2t[j], w2i = w2t[j + 1];
                // span h: (p0,p1) and (p2,p3) with w1
                const double t1r = p1[j] * w1r - p1[j + 1] * w1i, t1i = p1[j] * w1i + p1[j + 1] * w1r;
                const double t3r = p3[j] * w1r - p3[j + 1] * w1i, t3i = p3[j] * w1i + p3[j + 1] * w1r;
                const double b0r = p0[j] + t1r, b0i = p0[j + 1] + t1i;
                const double b1r = p0[j] - t1r, b1i = p0[j + 1] - t1i;
                const double b2r = p2[j] + t3r, b2i = p2[j + 1] + t3i;
                const double b3r = p2[j] - t3r, b3i = p2[j + 1] - t3i;
                // span 2h: (b0,b2) with w2, (b1,b3) with w2 * (sgn i)
                const double u2r = b2r * w2r - b2i * w2i, u2i = b2r * w2i + b2i * w2r;
                const double v3r = b3r * w2r - b3i * w2i, v3i = b3r * w2i + b3i * w2r;
                const double u3r = -sgn * v3i, u3i = sgn * v3r;   // (sgn i) * v3
                p0[j] = b0r + u2r; p0[j + 1] = b0i + u2i;
                p2[j] = b0r - u2r; p2[j + 1] = b0i - u2i;
                p1[j] = b1r + u3r; p1[j + 1] = b1i + u3i;
                p3[j] = b1r - u3r; p3[j + 1] = b1i - u3i;
            }
        }
    }
    for (; h < n; h <<= 1) {
        const double* w = tw + 2 * (h - 4);
        const int len2 = 4 * h;   // block length in doubles
        for (int i = 0; i < 2 * n; i += len2) {
            double* p = a + i;
            double* q = a + i + 2 * h;
            for (int j = 0; j < 2 * h; j += 2) {
                const double wr = w[j], wi = w[j + 1];
                const double xr = q[j], xi = q[j + 1];
                const double tr = xr * wr - xi * wi, ti = xr * wi + xi * wr;
                const double ur = p[j], ui = p[j + 1];
                p[j] = ur + tr; p[j + 1] = ui + ti;
                q[j] = ur - tr; q[j + 1] = ui - ti;
            }
        }
    }
}

void FFTf::prepare(int n) {
    if (n < 4 || (n & (n - 1)) != 0) throw std::invalid_argument("FFT size must be a power of two >= 4");
    n_ = n;
    int bits = 0;
    while ((1 << bits) < n) ++bits;
    swaps_.clear();
    rev_.assign(n, 0);
    for (int i = 0; i < n; ++i) {
        int r = 0;
        for (int b = 0; b < bits; ++b) r |= ((i >> b) & 1) << (bits - 1 - b);
        rev_[i] = r;
        if (i < r) swaps_.emplace_back(i, r);
    }
    sr_.assign(n, 0.f); si_.assign(n, 0.f);
    // stage with half-length h (h = 1, 2, 4, ..., n/2) occupies entries [h - 1, 2h - 1)
    wr_.assign(n, 0.f); wi_.assign(n, 0.f);
    for (int h = 1; h <= n / 2; h <<= 1)
        for (int j = 0; j < h; ++j) {
            const double a = std::numbers::pi_v<double> * j / h;   // +2 pi j / (2h): inverse
            wr_[h - 1 + j] = float(std::cos(a));
            wi_[h - 1 + j] = float(std::sin(a));
        }
}

void FFTf::inverse(float* re, float* im) const noexcept {
    std::copy(re, re + n_, sr_.data()); std::copy(im, im + n_, si_.data());
    inverse(sr_.data(), si_.data(), re, im);
}

void FFTf::inverse(const float* __restrict xr, const float* __restrict xi, float* __restrict re, float* __restrict im) const noexcept {
    const int n = n_;
    // v1.6.0: bit-reversal permutation fused with the first two stages (h = 1: twiddle 1; h = 2:
    // twiddles 1, +i): gather four permuted inputs, same expressions as the separate passes.
    const int* __restrict rv = rev_.data();
    for (int i = 0; i < n; i += 4) {
        const int k0 = rv[i], k1 = rv[i + 1], k2 = rv[i + 2], k3 = rv[i + 3];
        // h = 1
        const float p0r = xr[k0] + xr[k1], p0i = xi[k0] + xi[k1], p1r = xr[k0] - xr[k1], p1i = xi[k0] - xi[k1];
        const float p2r = xr[k2] + xr[k3], p2i = xi[k2] + xi[k3], p3r = xr[k2] - xr[k3], p3i = xi[k2] - xi[k3];
        // h = 2
        re[i] = p0r + p2r; im[i] = p0i + p2i; re[i + 2] = p0r - p2r; im[i + 2] = p0i - p2i;
        const float tr = -p3i, ti = p3r;   // +i * b
        re[i + 1] = p1r + tr; im[i + 1] = p1i + ti; re[i + 3] = p1r - tr; im[i + 3] = p1i - ti;
    }
    int h = 4;
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
    // v1.6.0: stages h and 2h fused into one pass over each 4h block with SSE2 (4 lanes).  Each lane
    // evaluates the same expressions in the same order as two separate radix-2 passes (no fused
    // multiply-add), so the result is bit-identical; the data is loaded and stored once per two stages.
    for (; 2 * h < n; h <<= 2) {
        const float* w1r = wr_.data() + (h - 1); const float* w1i = wi_.data() + (h - 1);
        const float* w2r = wr_.data() + (2 * h - 1); const float* w2i = wi_.data() + (2 * h - 1);
        for (int i = 0; i < n; i += 4 * h) {
            float* ar = re + i; float* ai = im + i;
            float* br = ar + h; float* bi = ai + h;
            float* cr = ar + 2 * h; float* ci = ai + 2 * h;
            float* dr = ar + 3 * h; float* di = ai + 3 * h;
            for (int j = 0; j < h; j += 4) {
                const __m128 W1r = _mm_loadu_ps(w1r + j), W1i = _mm_loadu_ps(w1i + j);
                const __m128 W2r = _mm_loadu_ps(w2r + j), W2i = _mm_loadu_ps(w2i + j);
                const __m128 W3r = _mm_loadu_ps(w2r + j + h), W3i = _mm_loadu_ps(w2i + j + h);
                const __m128 Ar = _mm_loadu_ps(ar + j), Ai = _mm_loadu_ps(ai + j), Br = _mm_loadu_ps(br + j), Bi = _mm_loadu_ps(bi + j);
                const __m128 Cr = _mm_loadu_ps(cr + j), Ci = _mm_loadu_ps(ci + j), Dr = _mm_loadu_ps(dr + j), Di = _mm_loadu_ps(di + j);
                const __m128 t1r = _mm_sub_ps(_mm_mul_ps(Br, W1r), _mm_mul_ps(Bi, W1i)), t1i = _mm_add_ps(_mm_mul_ps(Br, W1i), _mm_mul_ps(Bi, W1r));
                const __m128 a1r = _mm_add_ps(Ar, t1r), a1i = _mm_add_ps(Ai, t1i), b1r = _mm_sub_ps(Ar, t1r), b1i = _mm_sub_ps(Ai, t1i);
                const __m128 t2r = _mm_sub_ps(_mm_mul_ps(Dr, W1r), _mm_mul_ps(Di, W1i)), t2i = _mm_add_ps(_mm_mul_ps(Dr, W1i), _mm_mul_ps(Di, W1r));
                const __m128 c1r = _mm_add_ps(Cr, t2r), c1i = _mm_add_ps(Ci, t2i), d1r = _mm_sub_ps(Cr, t2r), d1i = _mm_sub_ps(Ci, t2i);
                const __m128 u1r = _mm_sub_ps(_mm_mul_ps(c1r, W2r), _mm_mul_ps(c1i, W2i)), u1i = _mm_add_ps(_mm_mul_ps(c1r, W2i), _mm_mul_ps(c1i, W2r));
                const __m128 u2r = _mm_sub_ps(_mm_mul_ps(d1r, W3r), _mm_mul_ps(d1i, W3i)), u2i = _mm_add_ps(_mm_mul_ps(d1r, W3i), _mm_mul_ps(d1i, W3r));
                _mm_storeu_ps(ar + j, _mm_add_ps(a1r, u1r)); _mm_storeu_ps(ai + j, _mm_add_ps(a1i, u1i));
                _mm_storeu_ps(cr + j, _mm_sub_ps(a1r, u1r)); _mm_storeu_ps(ci + j, _mm_sub_ps(a1i, u1i));
                _mm_storeu_ps(br + j, _mm_add_ps(b1r, u2r)); _mm_storeu_ps(bi + j, _mm_add_ps(b1i, u2i));
                _mm_storeu_ps(dr + j, _mm_sub_ps(b1r, u2r)); _mm_storeu_ps(di + j, _mm_sub_ps(b1i, u2i));
            }
        }
    }
#endif
    for (; h < n; h <<= 1) {
        const float* __restrict wr = wr_.data() + (h - 1);
        const float* __restrict wi = wi_.data() + (h - 1);
        for (int i = 0; i < n; i += 2 * h) {
            float* __restrict pr = re + i; float* __restrict pi = im + i;
            float* __restrict qr = re + i + h; float* __restrict qi = im + i + h;
            for (int j = 0; j < h; ++j) {
                const float tr = qr[j] * wr[j] - qi[j] * wi[j];
                const float ti = qr[j] * wi[j] + qi[j] * wr[j];
                const float ur = pr[j], ui = pi[j];
                pr[j] = ur + tr; pi[j] = ui + ti;
                qr[j] = ur - tr; qi[j] = ui - ti;
            }
        }
    }
}

} // namespace glide
