// Minimal RIFF/WAVE reader/writer (PCM 16/24/32, IEEE float 32/64).
#pragma once
#include <string>
#include <vector>

namespace glide {
struct WavData {
    double sampleRate = 48000.0;
    std::vector<std::vector<double>> ch;   // [channel][sample]
    size_t frames() const { return ch.empty() ? 0 : ch[0].size(); }
};
bool readWav(const std::string& path, WavData& out, std::string* err = nullptr);
// bits: 16, 24 (PCM) or 32 (float) or 64 (float)
bool writeWav(const std::string& path, const WavData& in, int bits = 32, std::string* err = nullptr);
}
