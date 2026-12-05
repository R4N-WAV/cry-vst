// Glide - iterative radix-2 complex FFT (standard numerical primitive).
#pragma once
#include <complex>
#include <utility>
#include <vector>

namespace glide {

class FFT {
public:
    using cd = std::complex<double>;
    void prepare(int n);               // n must be a power of two
    int size() const noexcept { return n_; }
    void forward(cd* data) const noexcept { transform(data, false); }
    void inverse(cd* data) const noexcept { transform(data, true); }   // unnormalized
private:
    void transform(cd* data, bool inv) const noexcept;
    int n_ = 0;
    std::vector<int> rev_;
    std::vector<std::pair<int, int>> swaps_;   // bit-reversal permutation as swap list
    std::vector<double> twf_, twi_;    // per-stage twiddles (re, im), forward / inverse
};

// Single-precision split-format (separate real/imag arrays) complex FFT for
// the shared synthesis transforms (v1.1.0): the butterfly loops run over
// contiguous arrays so the compiler can vectorise them.  Same algorithm and
// twiddle layout as FFT; rounding is ~1e-7 of the transformed magnitude.
class FFTf {
public:
    void prepare(int n);
    int size() const noexcept { return n_; }
    void inverse(float* re, float* im) const noexcept;   // unnormalized, in place
private:
    int n_ = 0;
    std::vector<std::pair<int, int>> swaps_;
    std::vector<float> wr_, wi_;   // inverse twiddles per stage, split
};

} // namespace glide
