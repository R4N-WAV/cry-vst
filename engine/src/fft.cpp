#include "glide/fft.h"
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace glide {

void FFT::prepare(int n) {
    if (n < 2 || (n & (n - 1)) != 0) throw std::invalid_argument("FFT size must be a power of two");
    n_ = n;
    rev_.assign(n, 0);
    int bits = 0;
    while ((1 << bits) < n) ++bits;
    for (int i = 0; i < n; ++i) {
        int r = 0;
        for (int b = 0; b < bits; ++b) r |= ((i >> b) & 1) << (bits - 1 - b);
        rev_[i] = r;
    }
    tw_.resize(n / 2);
    for (int k = 0; k < n / 2; ++k) {
        const double a = -2.0 * std::numbers::pi_v<double> * k / n;
        tw_[k] = cd(std::cos(a), std::sin(a));
    }
}

void FFT::transform(cd* a, bool inv) const noexcept {
    const int n = n_;
    for (int i = 0; i < n; ++i)
        if (i < rev_[i]) std::swap(a[i], a[rev_[i]]);
    for (int len = 2; len <= n; len <<= 1) {
        const int half = len >> 1;
        const int step = n / len;
        for (int i = 0; i < n; i += len) {
            for (int j = 0; j < half; ++j) {
                cd w = tw_[j * step];
                if (inv) w = std::conj(w);
                // manual complex multiply (avoids NaN-checking slow path)
                const double ur = a[i + j + half].real(), ui = a[i + j + half].imag();
                const cd t(ur * w.real() - ui * w.imag(), ur * w.imag() + ui * w.real());
                const cd u = a[i + j];
                a[i + j] = cd(u.real() + t.real(), u.imag() + t.imag());
                a[i + j + half] = cd(u.real() - t.real(), u.imag() - t.imag());
            }
        }
    }
}

} // namespace glide
