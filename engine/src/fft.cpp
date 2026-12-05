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
    for (int h = 4; h < n; h <<= 1) {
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

} // namespace glide
