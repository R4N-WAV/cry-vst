// Offline time-domain comparator: WSOLA time-scale modification followed by
// bandlimited resampling on the shared monotone coordinate v(t)=∫r dt.
#pragma once
#include "glide/wav_io.h"
#include <vector>

namespace glide {
struct WsolaParams {
    int frame = 1024;          // analysis/synthesis frame (Hann)
    int searchRadius = 1200;   // ± samples (must exceed the low-note period for 808)
    int sincZeros = 16;        // resampler half-width in zero crossings
    double silenceDb = -90.0;
};
void renderWsola(const WavData& in, const std::vector<double>& pitchSt, const WsolaParams& p, WavData& out);
}
