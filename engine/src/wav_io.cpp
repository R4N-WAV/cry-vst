#include "glide/wav_io.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>

namespace glide {
namespace {
uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24); }
uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
void wr32(std::ofstream& f, uint32_t v) { uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)}; f.write((char*)b, 4); }
void wr16(std::ofstream& f, uint16_t v) { uint8_t b[2] = {uint8_t(v), uint8_t(v >> 8)}; f.write((char*)b, 2); }
}

bool readWav(const std::string& path, WavData& out, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { if (err) *err = "cannot open " + path; return false; }
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    if (d.size() < 12 || std::memcmp(d.data(), "RIFF", 4) || std::memcmp(d.data() + 8, "WAVE", 4)) { if (err) *err = "not RIFF/WAVE"; return false; }
    size_t pos = 12;
    int fmt = 0, nch = 0, bits = 0; uint32_t sr = 0;
    const uint8_t* data = nullptr; size_t dataLen = 0;
    while (pos + 8 <= d.size()) {
        const uint32_t len = rd32(&d[pos + 4]);
        const uint8_t* body = &d[pos + 8];
        if (pos + 8 + len > d.size()) { if (err) *err = "truncated chunk"; return false; }
        if (!std::memcmp(&d[pos], "fmt ", 4)) {
            fmt = rd16(body); nch = rd16(body + 2); sr = rd32(body + 4); bits = rd16(body + 14);
            if (fmt == 0xFFFE && len >= 26) fmt = rd16(body + 24);
        } else if (!std::memcmp(&d[pos], "data", 4)) { data = body; dataLen = len; }
        pos += 8 + len + (len & 1);
    }
    if (!data || nch <= 0) { if (err) *err = "missing fmt/data"; return false; }
    const int bps = bits / 8;
    const size_t frames = dataLen / size_t(bps * nch);
    out.sampleRate = sr;
    out.ch.assign(nch, std::vector<double>(frames));
    for (size_t i = 0; i < frames; ++i)
        for (int c = 0; c < nch; ++c) {
            const uint8_t* p = data + (i * nch + c) * bps;
            double v = 0.0;
            if (fmt == 1 && bits == 16) v = int16_t(rd16(p)) / 32768.0;
            else if (fmt == 1 && bits == 24) { int32_t x = (p[0] << 8) | (p[1] << 16) | (p[2] << 24); v = (x >> 8) / 8388608.0; }
            else if (fmt == 1 && bits == 32) v = int32_t(rd32(p)) / 2147483648.0;
            else if (fmt == 3 && bits == 32) { float x; std::memcpy(&x, p, 4); v = x; }
            else if (fmt == 3 && bits == 64) { double x; std::memcpy(&x, p, 8); v = x; }
            else { if (err) *err = "unsupported format"; return false; }
            out.ch[c][i] = v;
        }
    return true;
}

bool writeWav(const std::string& path, const WavData& in, int bits, std::string* err) {
    std::ofstream f(path, std::ios::binary);
    if (!f) { if (err) *err = "cannot write " + path; return false; }
    const int nch = int(in.ch.size());
    const size_t frames = in.frames();
    const bool isFloat = bits == 32 || bits == 64;
    const int bps = bits / 8;
    const uint32_t dataLen = uint32_t(frames * nch * bps);
    f.write("RIFF", 4); wr32(f, 36 + dataLen); f.write("WAVE", 4);
    f.write("fmt ", 4); wr32(f, 16); wr16(f, isFloat ? 3 : 1); wr16(f, uint16_t(nch));
    wr32(f, uint32_t(in.sampleRate)); wr32(f, uint32_t(in.sampleRate) * nch * bps); wr16(f, uint16_t(nch * bps)); wr16(f, uint16_t(bits));
    f.write("data", 4); wr32(f, dataLen);
    for (size_t i = 0; i < frames; ++i)
        for (int c = 0; c < nch; ++c) {
            const double v = in.ch[c][i];
            if (bits == 64) { f.write((const char*)&v, 8); }
            else if (bits == 32) { float x = float(v); f.write((const char*)&x, 4); }
            else if (bits == 24) { int32_t x = int32_t(std::lround(std::clamp(v, -1.0, 1.0 - 1.0 / 8388608.0) * 8388608.0)); uint8_t b[3] = {uint8_t(x), uint8_t(x >> 8), uint8_t(x >> 16)}; f.write((char*)b, 3); }
            else { int16_t x = int16_t(std::lround(std::clamp(v, -1.0, 1.0 - 1.0 / 32768.0) * 32768.0)); wr16(f, uint16_t(x)); }
        }
    return bool(f);
}
}
