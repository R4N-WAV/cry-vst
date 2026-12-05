#include "glide/fft.h"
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
    for (int i = 0; i < n; ++i) {
        int r = 0;
        for (int b = 0; b < bits; ++b) r |= ((i >> b) & 1) << (bits - 1 - b);
        if (i < r) swaps_.emplace_back(i, r);
    }
    // stage with half-length h (h = 1, 2, 4, ..., n/2) occupies entries [h - 1, 2h - 1)
    wr_.assign(n, 0.f); wi_.assign(n, 0.f);
    for (int h = 1; h <= n / 2; h <<= 1)
        for (int j = 0; j < h; ++j) {
            const double a = std::numbers::pi_v<double> * j / h;   // +2 pi j / (2h): inverse
            wr_[h - 1 + j] = float(std::cos(a));
            wi_[h - 1 + j] = float(std::sin(a));
        }
}

void FFTf::inverse(float* __restrict re, float* __restrict im) const noexcept {
    const int n = n_;
    for (const auto& [i, j] : swaps_) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
    // h = 1: twiddle 1
    for (int i = 0; i < n; i += 2) {
        const float ar = re[i], ai = im[i], br = re[i + 1], bi = im[i + 1];
        re[i] = ar + br; im[i] = ai + bi; re[i + 1] = ar - br; im[i + 1] = ai - bi;
    }
    // h = 2: twiddles 1, +i
    for (int i = 0; i < n; i += 4) {
        float ar = re[i], ai = im[i], br = re[i + 2], bi = im[i + 2];
        re[i] = ar + br; im[i] = ai + bi; re[i + 2] = ar - br; im[i + 2] = ai - bi;
        ar = re[i + 1]; ai = im[i + 1];
        const float tr = -im[i + 3], ti = re[i + 3];   // +i * b
        re[i + 1] = ar + tr; im[i + 1] = ai + ti; re[i + 3] = ar - tr; im[i + 3] = ai - ti;
    }
    for (int h = 4; h < n; h <<= 1) {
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
