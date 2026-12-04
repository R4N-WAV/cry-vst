// Glide - plain iterative radix-2 complex FFT (standard numerical primitive).
#pragma once
#include <complex>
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
    std::vector<cd> tw_;               // e^{-2πik/n}, k < n/2
};

} // namespace glide
