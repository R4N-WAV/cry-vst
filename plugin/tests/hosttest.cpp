// glide_hosttest - loads the built Glide.vst3 through the SDK hosting classes
// and checks host-facing contracts on the real binary. This is an in-process
// harness, NOT a DAW test.
//
//   glide_hosttest path/to/Glide.vst3
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "public.sdk/source/common/memorystream.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "../source/glide_state.h"
#include "glide/pitch_math.h"

#include <cmath>
#include <cstdio>
#include <functional>
#include <numbers>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

static int gFail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++gFail; std::printf("  FAIL: " __VA_ARGS__); std::printf("\n"); } else { std::printf("  ok: " __VA_ARGS__); std::printf("\n"); } } while (0)

struct Instance {
    IPtr<PlugProvider> provider;
    IPtr<IComponent> comp;
    FUnknownPtr<IAudioProcessor> proc;
    IPtr<IEditController> ctrl;
    HostProcessData data;
    ParameterChanges changes;
    ParameterChanges outChanges;
    ProcessContext ctx{};
    // Transport: when set, called per block with the block's first sample; fills ctx.
    std::function<void(int64_t, ProcessContext&)> transport;
    std::function<void(int64_t, int, Instance&)> onBlock;   // after each process() call
    double appliedSt = 0.0;   // last kCurrentPitchId value reported by the processor (st)
    int block = 512;
    int32 latency = 0;

    bool open(VST3::Hosting::Module::Ptr& module, int maxBlock, int32 mode, bool stereo = true) {
        auto factory = module->getFactory();
        for (auto& ci : factory.classInfos())
            if (ci.category() == kVstAudioEffectClass) { provider = owned(new PlugProvider(factory, ci, true)); break; }
        if (!provider || !provider->initialize()) return false;
        comp = provider->getComponentPtr();
        proc = FUnknownPtr<IAudioProcessor>(comp);
        ctrl = provider->getControllerPtr();
        block = maxBlock;
        SpeakerArrangement arr = stereo ? SpeakerArr::kStereo : SpeakerArr::kMono;
        proc->setBusArrangements(&arr, 1, &arr, 1);
        ProcessSetup setup{mode, kSample32, maxBlock, 48000.0};
        if (proc->setupProcessing(setup) != kResultOk) return false;
        comp->activateBus(kAudio, kInput, 0, true);
        comp->activateBus(kAudio, kOutput, 0, true);
        comp->setActive(true);
        latency = int32(proc->getLatencySamples());
        data.prepare(*comp, maxBlock, kSample32);
        data.inputParameterChanges = &changes;
        data.outputParameterChanges = &outChanges;
        data.processMode = mode;
        proc->setProcessing(true);
        return true;
    }
    void close() {
        proc->setProcessing(false);
        comp->setActive(false);
        data.unprepare();
    }
    // Process the whole input; paramFn(blockStart, n, changes) may add points.
    std::vector<std::vector<float>> run(const std::vector<std::vector<float>>& x,
                                        std::function<void(int64_t, int, ParameterChanges&)> paramFn,
                                        std::function<int()> blockGen = nullptr) {
        const size_t len = x[0].size();
        const int nch = int(x.size());
        std::vector<std::vector<float>> y(nch, std::vector<float>(len, 0.f));
        size_t pos = 0;
        while (pos < len) {
            const int n = int(std::min<size_t>(blockGen ? blockGen() : block, len - pos));
            changes.clearQueue();
            outChanges.clearQueue();
            if (paramFn) paramFn(int64_t(pos), n, changes);
            data.processContext = nullptr;
            if (transport) { transport(int64_t(pos), ctx); data.processContext = &ctx; }
            data.numSamples = n;
            for (int c = 0; c < nch; ++c) {
                std::copy(x[c].begin() + pos, x[c].begin() + pos + n, data.inputs[0].channelBuffers32[c]);
            }
            proc->process(data);
            for (int32 k = 0; k < outChanges.getParameterCount(); ++k) {
                IParamValueQueue* q = outChanges.getParameterData(k);
                int32 off; ParamValue v;
                if (q && q->getParameterId() == 100 && q->getPointCount() > 0 && q->getPoint(q->getPointCount() - 1, off, v) == kResultOk)
                    appliedSt = glide::normalizedToSemitones(v);
            }
            if (onBlock) onBlock(int64_t(pos), n, *this);
            for (int c = 0; c < nch; ++c)
                std::copy(data.outputs[0].channelBuffers32[c], data.outputs[0].channelBuffers32[c] + n, y[c].begin() + pos);
            pos += n;
        }
        return y;
    }
};

static void addPoint(ParameterChanges& ch, ParamID id, int32 off, double v) {
    int32 idx = 0;
    if (IParamValueQueue* q = ch.addParameterData(id, idx)) { int32 pi; q->addPoint(off, v, pi); }
}

// Loads mode + DRAW curve the way a project load does: through IComponent::setState.
static bool loadDrawState(Instance& a, const glide::DrawCurve& c, int mode, double pitchNorm = 0.5) {
    Glide::ComponentState st;
    st.mode = mode;
    st.pitchNorm = pitchNorm;
    st.curve = c;
    auto* ms = new MemoryStream;
    st.write(ms);
    ms->seek(0, IBStream::kIBSeekSet, nullptr);
    const bool ok = a.comp->setState(ms) == kResultOk;
    ms->release();
    return ok;
}

// 120 bpm, playing, musical position derived from the sample position (+ optional jump).
static void playing120(int64_t pos, ProcessContext& c, double ppqOffset = 0.0, bool playing = true) {
    c = ProcessContext{};
    c.state = (playing ? ProcessContext::kPlaying : 0) | ProcessContext::kProjectTimeMusicValid | ProcessContext::kTempoValid;
    c.sampleRate = 48000.0;
    c.tempo = 120.0;
    c.projectTimeSamples = pos;
    c.projectTimeMusic = double(pos) / 24000.0 + ppqOffset;   // 120 bpm at 48 kHz: 24000 samples per beat
}

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: glide_hosttest Glide.vst3\n"); return 2; }
    std::string err;
    auto module = VST3::Hosting::Module::create(argv[1], err);
    if (!module) { std::printf("cannot load: %s\n", err.c_str()); return 1; }
    PluginContextFactory::instance().setPluginContext(new HostApplication);

    const size_t len = 48000 * 2;
    std::vector<std::vector<float>> x(2, std::vector<float>(len));
    for (size_t i = 0; i < len; ++i) {
        x[0][i] = float(0.5 * std::sin(2 * std::numbers::pi * 440.0 * i / 48000));
        x[1][i] = float(0.3 * std::sin(2 * std::numbers::pi * 440.0 * i / 48000 + 0.5));
    }

    // ---- 1. interior automation offsets reach the engine at their samples ---
    std::printf("[interior offsets 7 and 31]\n");
    {
        Instance a;
        if (!a.open(module, 512, kRealtime)) { std::printf("open failed\n"); return 1; }
        const int64_t blk = 512 * 20;
        auto y = a.run(x, [&](int64_t start, int, ParameterChanges& ch) {
            if (start == blk) {
                int32 idx = 0;
                IParamValueQueue* q = ch.addParameterData(0, idx);
                int32 pi; q->addPoint(7, 0.5, pi); q->addPoint(31, 0.75, pi);
            }
        });
        const int L = a.latency;
        int64_t first = -1;
        for (size_t i = L; i < len; ++i)
            if (std::abs(double(y[0][i]) - double(x[0][i - L])) > 1e-6) { first = int64_t(i) - L; break; }
        std::printf("  latency %d samples; first audible deviation at input sample %lld (block start %lld)\n", L, (long long)first, (long long)blk);
        // d[n] first becomes non-zero at n = offset(7) + 2: r[8] > 1 is integrated into d[9]
        CHECK(first == blk + 9, "pitch starts moving at block offset 8 (first output effect at +9), got +%lld", (long long)(first - blk));
        a.close();
    }

    // ---- 2. block partition independence through the plug-in ---------------
    std::printf("[block partitions with sample-accurate automation]\n");
    {
        // a host sends the corner points of a piecewise-linear lane + block ends
        auto lane = [](int64_t n) { const double t = n / 48000.0; return t < 0.3 ? 0.5 : t < 0.5 ? 0.5 + 0.25 * (t - 0.3) / 0.2 : t < 1.2 ? 0.75 : 0.4; };
        auto fn = [&](int64_t start, int n, ParameterChanges& ch) {
            int32 idx = 0;
            IParamValueQueue* q = ch.addParameterData(0, idx);
            int32 pi;
            for (int i = 0; i < n; ++i) {
                const int64_t g = start + i;
                const bool corner = g == int64_t(0.3 * 48000) || g == int64_t(0.5 * 48000) || g == int64_t(1.2 * 48000) || g == int64_t(1.2 * 48000) - 1;
                if (corner || i == n - 1) q->addPoint(i, lane(g), pi);
            }
        };
        Instance a, b;
        a.open(module, 1024, kRealtime); b.open(module, 1024, kRealtime);
        unsigned s = 1;
        auto ya = a.run(x, fn, [] { return 1024; });
        auto yb = b.run(x, fn, [&] { s = s * 1103515245u + 12345u; return int(1 + (s >> 16) % 1024); });
        double m = 0;
        for (int c = 0; c < 2; ++c) for (size_t i = 0; i < len; ++i) m = std::max(m, std::abs(double(ya[c][i]) - double(yb[c][i])));
        CHECK(m == 0.0, "1024-sample blocks vs random 1..1024 blocks: max difference %g", m);
        a.close(); b.close();
    }

    // ---- 3. offline export forces Max; Max audition equals export ----------
    std::printf("[Max audition vs offline export parity]\n");
    {
        auto fn = [&](int64_t start, int n, ParameterChanges& ch) {
            if (start == 0) addPoint(ch, 0, 0, 0.5 + 7.0 / 48.0);          // +7 st held
            (void)n;
        };
        Instance live, exportI, online;
        live.open(module, 512, kRealtime); exportI.open(module, 512, kOffline); online.open(module, 512, kRealtime);
        auto fnMax = [&](int64_t start, int n, ParameterChanges& ch) { fn(start, n, ch); if (start == 0) addPoint(ch, 4, 0, 1.0); };
        // the quality switch to Max happens at time 0 before any audio history
        auto yl = live.run(x, fnMax);
        auto ye = exportI.run(x, fn);           // offline: user selection is Online, but Max is forced
        auto yo = online.run(x, fn);
        double dle = 0, doe = 0;
        for (size_t i = 0; i < len; ++i) { dle = std::max(dle, std::abs(double(yl[0][i]) - ye[0][i])); doe = std::max(doe, std::abs(double(yo[0][i]) - ye[0][i])); }
        CHECK(live.latency == exportI.latency, "same reported latency live (%d) and offline (%d)", live.latency, exportI.latency);
        CHECK(dle == 0.0, "Max audition == offline export (max diff %g)", dle);
        CHECK(doe > 1e-3, "Online differs from export (max diff %g) - Online never silently used for export", doe);
        live.close(); exportI.close(); online.close();
    }

    // ---- 4. state round trip ------------------------------------------------
    std::printf("[state round trip]\n");
    {
        Instance a, b;
        a.open(module, 512, kRealtime); b.open(module, 512, kRealtime);
        a.run(std::vector<std::vector<float>>(2, std::vector<float>(2048, 0.f)), [&](int64_t start, int, ParameterChanges& ch) {
            if (start == 0) { addPoint(ch, 0, 0, 0.5625); addPoint(ch, 1, 0, 0.3); addPoint(ch, 2, 0, 1.0); }
        });
        auto* ms = new MemoryStream;
        a.comp->getState(ms);
        ms->seek(0, IBStream::kIBSeekSet, nullptr);
        CHECK(b.comp->setState(ms) == kResultOk, "processor accepts its own state");
        ms->seek(0, IBStream::kIBSeekSet, nullptr);
        CHECK(b.ctrl->setComponentState(ms) == kResultOk, "controller accepts component state");
        CHECK(std::abs(b.ctrl->getParamNormalized(0) - 0.5625) < 1e-12, "pitch restored (+3 st)");
        CHECK(std::abs(b.ctrl->getParamNormalized(2) - 1.0) < 1e-12, "mode restored (DRAW)");
        String128 str;
        b.ctrl->getParamStringByValue(0, 0.5625, str);
        char s8[64]; int i = 0; for (; str[i] && i < 63; ++i) s8[i] = char(str[i]); s8[i] = 0;
        CHECK(std::string(s8) == "+3.00 st", "display of +3 st: '%s'", s8);
        b.ctrl->getParamStringByValue(0, 0.5 + 1e-7, str);
        i = 0; for (; str[i] && i < 63; ++i) s8[i] = char(str[i]); s8[i] = 0;
        CHECK(std::string(s8) == "0.00 st", "no '-0.00' near zero: '%s'", s8);
        ParamValue v = 0;
        b.ctrl->getParamValueByString(0, (TChar*)STR16("-250 cents"), v);
        CHECK(std::abs(v - (0.5 - 2.5 / 48.0)) < 1e-12, "parses '-250 cents' -> %.6f", v);
        b.ctrl->getParamValueByString(0, (TChar*)STR16("+7,5 st"), v);
        CHECK(std::abs(v - (0.5 + 7.5 / 48.0)) < 1e-12, "parses '+7,5 st' (comma decimal) -> %.6f", v);
        // invalid state is rejected
        auto* bad = new MemoryStream;
        int32 junk = 0x1234; bad->write(&junk, 4, nullptr); bad->seek(0, IBStream::kIBSeekSet, nullptr);
        CHECK(b.comp->setState(bad) != kResultOk, "garbage state rejected");
        ms->release(); bad->release();
        a.close(); b.close();
    }

    // ---- 5. mono bus, bypass keeps latency ---------------------------------
    std::printf("[mono + bypass]\n");
    {
        Instance a;
        a.open(module, 256, kRealtime, false);
        std::vector<std::vector<float>> xm = {x[0]};
        auto y = a.run(xm, [&](int64_t start, int, ParameterChanges& ch) {
            if (start == 0) { addPoint(ch, 3, 0, 1.0); addPoint(ch, 0, 0, 0.75); }
        });
        double m = 0;
        for (size_t i = a.latency + 1000; i < len; ++i) m = std::max(m, std::abs(double(y[0][i]) - xm[0][i - a.latency]));
        CHECK(m == 0.0, "bypass (+12 st set) = input delayed by reported latency %d, max diff %g", a.latency, m);
        a.close();
    }

    // ---- 6. DAW and DRAW render the same trajectory to the same samples ----
    std::printf("[DAW vs DRAW: identical trajectories]\n");
    {
        // 0 st until beat 2, linear to +5 st at beat 3, hold (120 bpm: 24000 samples/beat)
        glide::DrawCurve c;
        c.loopBeats = 8.0;
        c.points = {{0.0, 0.0, glide::SegmentShape::Hold, 0.5}, {2.0, 0.0, glide::SegmentShape::Linear, 0.5},
                    {3.0, 5.0, glide::SegmentShape::Hold, 0.5}};
        auto laneSt = [](int64_t n) { return n < 48000 ? 0.0 : n < 72000 ? 5.0 * double(n - 48000) / 24000.0 : 5.0; };
        // DAW: what a host sends for that lane: the corners plus a point at every block end
        auto dawFn = [&](int64_t start, int n, ParameterChanges& ch) {
            int32 idx = 0;
            IParamValueQueue* q = ch.addParameterData(0, idx);
            int32 pi;
            for (int i = 0; i < n; ++i) {
                const int64_t g = start + i;
                if (g == 48000 || g == 72000 || i == n - 1) q->addPoint(i, glide::semitonesToNormalized(laneSt(g)), pi);
            }
        };
        Instance daw, draw;
        daw.open(module, 512, kRealtime); draw.open(module, 512, kRealtime);
        daw.transport = [](int64_t pos, ProcessContext& cx) { playing120(pos, cx); };
        draw.transport = daw.transport;
        CHECK(loadDrawState(draw, c, 1), "DRAW curve + mode loaded through component state");
        auto yd = daw.run(x, dawFn);
        auto yr = draw.run(x, nullptr);
        double m = 0, e = 0;
        for (int ch = 0; ch < 2; ++ch)
            for (size_t i = 0; i < len; ++i) { m = std::max(m, std::abs(double(yd[ch][i]) - yr[ch][i])); e = std::max(e, std::abs(double(yd[ch][i]))); }
        std::printf("  max |DAW - DRAW| = %.3g (%.1f dB re peak)\n", m, m > 0 ? 20 * std::log10(m / e) : -999.0);
        CHECK(m < 1e-5, "DAW and DRAW outputs agree to better than -100 dBFS");
        CHECK(std::abs(draw.appliedSt - 5.0) < 1e-9, "DRAW applied pitch at the end = %+.6f st", draw.appliedSt);
        daw.close(); draw.close();
    }

    // ---- 7. DRAW follows seeks and holds while stopped -------------------
    std::printf("[DRAW transport: seek, stop]\n");
    {
        glide::DrawCurve c;
        c.loopBeats = 4.0;
        c.points = {{0.0, 0.0, glide::SegmentShape::Hold, 0.5}, {1.0, 7.0, glide::SegmentShape::Hold, 0.5},
                    {2.0, -3.0, glide::SegmentShape::Hold, 0.5}, {3.0, 0.0, glide::SegmentShape::Hold, 0.5}};
        Instance a;
        a.open(module, 512, kRealtime);
        loadDrawState(a, c, 1);
        const int64_t seekAt = 512 * 20, stopAt = 512 * 30;   // stop at beat ~2.71, inside the -3 st step
        a.transport = [&](int64_t pos, ProcessContext& cx) {
            // jump from beat ~0.43 to beat 2.5 at block 20 (-3 st region); stop at block 30
            playing120(pos, cx, pos >= seekAt ? 2.5 - double(seekAt) / 24000.0 : 0.0, pos < stopAt);
        };
        double before = 99, after = 99, stopped = 99, stoppedLater = 99;
        a.onBlock = [&](int64_t pos, int, Instance& in) {
            if (pos == seekAt - 512) before = in.appliedSt;
            if (pos == seekAt) after = in.appliedSt;
            if (pos == stopAt) stopped = in.appliedSt;
            if (pos == stopAt + 512 * 30) stoppedLater = in.appliedSt;
        };
        a.run(x, nullptr);
        CHECK(before == 0.0, "before the seek (beat ~0.4): %+.2f st", before);
        CHECK(after == -3.0, "first block after seeking to beat 2.5: %+.2f st", after);
        // stopped at beat ~2.71 (-3 st); the host keeps advancing its reported position, DRAW must hold
        CHECK(stopped == -3.0 && stoppedLater == -3.0, "transport stopped: pitch holds (%+.2f, 30 blocks later %+.2f st)", stopped, stoppedLater);
        a.close();
    }

    // ---- 8. mode switch is sample-accurate and never sums the sources -----
    std::printf("[mode switch DAW -> DRAW -> DAW inside blocks]\n");
    {
        // DAW lane holds +3; the DRAW curve is flat 0. Switching to DRAW at a block offset must
        // equal a DAW-only run whose lane steps from +3 to 0 at that same sample.
        const int64_t s1 = 512 * 20 + 100, s2 = 512 * 60 + 7;
        Instance sw, ref;
        sw.open(module, 512, kRealtime); ref.open(module, 512, kRealtime);
        sw.transport = [](int64_t pos, ProcessContext& cx) { playing120(pos, cx); };
        ref.transport = sw.transport;
        loadDrawState(sw, glide::DrawCurve::defaultCurve(), 0);
        auto swFn = [&](int64_t start, int n, ParameterChanges& ch) {
            if (start == 0) addPoint(ch, 0, 0, glide::semitonesToNormalized(3.0));
            if (s1 >= start && s1 < start + n) addPoint(ch, 2, int32(s1 - start), 1.0);
            if (s2 >= start && s2 < start + n) addPoint(ch, 2, int32(s2 - start), 0.0);
        };
        auto refFn = [&](int64_t start, int n, ParameterChanges& ch) {
            const double p3 = glide::semitonesToNormalized(3.0);
            if (start == 0) addPoint(ch, 0, 0, p3);
            int32 idx = 0;
            if (s1 >= start && s1 < start + n) {
                IParamValueQueue* q = ch.addParameterData(0, idx); int32 pi;
                if (s1 > start) q->addPoint(int32(s1 - start - 1), p3, pi);
                q->addPoint(int32(s1 - start), 0.5, pi);
            }
            if (s2 >= start && s2 < start + n) {
                IParamValueQueue* q = ch.addParameterData(0, idx); int32 pi;
                if (s2 > start) q->addPoint(int32(s2 - start - 1), 0.5, pi);
                q->addPoint(int32(s2 - start), p3, pi);
            }
        };
        auto ys = sw.run(x, swFn);
        auto yr = ref.run(x, refFn);
        double m = 0;
        for (int ch = 0; ch < 2; ++ch) for (size_t i = 0; i < len; ++i) m = std::max(m, std::abs(double(ys[ch][i]) - yr[ch][i]));
        CHECK(m == 0.0, "mode switches at offsets 100 and 7 == DAW lane steps at the same samples (max diff %g)", m);
        CHECK(sw.appliedSt == 3.0, "back in DAW mode the held +3 st applies again (%+.2f st)", sw.appliedSt);
        sw.close(); ref.close();
    }
    std::printf("\n%s (%d failures)\n", gFail ? "FAILED" : "ALL PASSED", gFail);
    return gFail ? 1 : 0;
}
