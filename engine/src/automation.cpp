#include "glide/automation.h"
#include <algorithm>
#include <cmath>

namespace glide {

int AutomationLane::render(std::span<const AutomationPoint> points, std::span<double> out,
                           std::vector<AutomationPoint>& scratch) {
    const int32_t n = static_cast<int32_t>(out.size());
    scratch.clear();
    for (const auto& p : points) {
        if (!std::isfinite(p.normalized)) continue;
        AutomationPoint q = p;
        if (n > 0) q.offset = std::clamp<int32_t>(q.offset, 0, n - 1);
        else q.offset = 0;
        q.normalized = clamp01(q.normalized);
        scratch.push_back(q);
    }
    // Stable sort keeps arrival order among duplicates, then last-wins.
    // insertion sort: stable, allocation-free, queues are short
    for (size_t i = 1; i < scratch.size(); ++i) {
        AutomationPoint v = scratch[i];
        size_t j = i;
        while (j > 0 && scratch[j - 1].offset > v.offset) { scratch[j] = scratch[j - 1]; --j; }
        scratch[j] = v;
    }
    size_t w = 0;
    for (size_t i = 0; i < scratch.size(); ++i) {
        if (w > 0 && scratch[w - 1].offset == scratch[i].offset) scratch[w - 1] = scratch[i];
        else scratch[w++] = scratch[i];
    }
    scratch.resize(w);

    if (n == 0) {
        // Zero-sample flush: time does not advance, but the latest supplied
        // value becomes the held state.
        if (!scratch.empty()) current_ = scratch.back().normalized;
        return static_cast<int>(scratch.size());
    }

    double prevVal = current_;
    int32_t prevOff = -1;
    int32_t i = 0;
    for (const auto& pt : scratch) {
        const double span = static_cast<double>(pt.offset - prevOff);
        for (; i <= pt.offset; ++i) {
            const double t = static_cast<double>(i - prevOff) / span;
            out[i] = (i == pt.offset) ? pt.normalized : prevVal + (pt.normalized - prevVal) * t;
        }
        prevVal = pt.normalized;
        prevOff = pt.offset;
    }
    for (; i < n; ++i) out[i] = prevVal;
    current_ = prevVal;
    return static_cast<int>(scratch.size());
}

} // namespace glide
