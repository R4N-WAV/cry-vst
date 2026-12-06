// glide_hosttest - loads the built Cry.vst3 through the SDK hosting classes
// and checks host-facing contracts on the real binary. This is an in-process
// harness, NOT a DAW test.
//
//   glide_hosttest path/to/Cry.vst3
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/connectionproxy.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "base/source/fobject.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/moduleinfo/moduleinfoparser.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "../source/glide_ids.h"
#include "../source/glide_state.h"
#include "cry_version.h"
#include "glide/pitch_math.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <functional>
#include <numbers>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

static int gFail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++gFail; std::printf("  FAIL: " __VA_ARGS__); std::printf("\n"); } else { std::printf("  ok: " __VA_ARGS__); std::printf("\n"); } } while (0)

// Exposes the processor-side connection proxy so a test can listen to processor -> controller messages.
struct TestProvider : PlugProvider {
    using PlugProvider::PlugProvider;
    IConnectionPoint* processorPeer() { return componentCP.get(); }
};
// Records messages the processor sends (v1.6.0 input-alignment results).
class MsgCatcher : public IConnectionPoint, public FObject {
public:
    std::string id; int64 ok = -1, aligned = -1, lag = 0, inv = 0; std::string text;
    tresult PLUGIN_API connect(IConnectionPoint*) override { return kResultOk; }
    tresult PLUGIN_API disconnect(IConnectionPoint*) override { return kResultOk; }
    tresult PLUGIN_API notify(IMessage* m) override {
        id = m->getMessageID();
        auto* a = m->getAttributes();
        a->getInt("ok", ok); a->getInt("aligned", aligned); a->getInt("lag", lag); a->getInt("inv", inv);
        String128 t{}; a->getString("text", t, sizeof(t));
        text.clear(); for (int i = 0; t[i] && i < 127; ++i) text.push_back(t[i] < 128 ? char(t[i]) : '?');
        return kResultOk;
    }
    OBJ_METHODS(MsgCatcher, FObject)
    DEFINE_INTERFACES DEF_INTERFACE(IConnectionPoint) END_DEFINE_INTERFACES(FObject)
    REFCOUNT_METHODS(FObject)
};

struct Instance {
    IPtr<TestProvider> provider;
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
            if (ci.category() == kVstAudioEffectClass) { provider = owned(new TestProvider(factory, ci, true)); break; }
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
                    appliedSt = Glide::cryNormToSt(v);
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

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: glide_hosttest Cry.vst3\n"); return 2; }
    std::string err;
    auto module = VST3::Hosting::Module::create(argv[1], err);
    if (!module) { std::printf("cannot load: %s\n", err.c_str()); return 1; }
    PluginContextFactory::instance().setPluginContext(new HostApplication);

    // ---- 0. identity: stable class IDs and names, release version everywhere the host reads it ----
    std::printf("[identity and version (expected %s)]\n", CRY_VERSION_STR);
    {
        auto factory = module->getFactory();
        int effects = 0, controllers = 0;
        for (auto& ci : factory.classInfos()) {
            const bool fx = ci.category() == kVstAudioEffectClass;
            effects += fx; controllers += ci.category() == kVstComponentControllerClass;
            // the IDs v1.0.0 shipped with, written out here so a change in glide_ids.h cannot pass unnoticed
            static const FUID v100Proc(0x2A29481B, 0x14F54E1B, 0x961C794C, 0x9C51CAC0);
            static const FUID v100Ctrl(0xF36A1251, 0x6D5A4C5F, 0xBBE6CCB2, 0x0D0E2FC5);
            const VST3::UID want = VST3::UID::fromTUID(fx ? v100Proc.toTUID() : v100Ctrl.toTUID());
            CHECK(ci.ID() == want, "%s class ID unchanged since v1.0.0 (%s)", ci.category().c_str(), ci.ID().toString().c_str());
            CHECK(ci.version() == CRY_VERSION_STR, "%s class version '%s'", ci.name().c_str(), ci.version().c_str());
            if (fx) CHECK(ci.name() == "Cry", "effect name '%s'", ci.name().c_str());
        }
        CHECK(effects == 1 && controllers == 1, "one effect and one controller class (%d, %d)", effects, controllers);
        CHECK(factory.info().vendor() == "R4N-WAV", "vendor '%s'", factory.info().vendor().c_str());
        if (auto path = VST3::Hosting::Module::getModuleInfoPath(argv[1])) {
            std::ifstream f(*path);
            std::stringstream ss; ss << f.rdbuf();
            auto mi = ModuleInfoLib::parseJson(ss.str(), nullptr);
            CHECK(mi && mi->version == CRY_VERSION_STR, "moduleinfo.json version '%s'", mi ? mi->version.c_str() : "(unparsed)");
        } else {
            std::printf("  (no moduleinfo.json in this bundle)\n");
        }
    }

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
        // v1.5.0: unity carries the faint base saturation, so the reference is the same
        // plug-in at Pitch 0 (no event), not raw dry
        Instance r;
        r.open(module, 512, kRealtime);
        auto y0 = r.run(x, nullptr);
        r.close();
        int64_t first = -1;
        for (size_t i = L; i < len; ++i)
            if (std::abs(double(y[0][i]) - double(y0[0][i])) > 1e-4) { first = int64_t(i) - L; break; }   // above the linear-phase saturation residual's pre-ring (< -80 dB)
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
        // The Max engine (always on in Cry) agrees across block partitions to float rounding.
        CHECK(m < 1e-7, "1024-sample blocks vs random 1..1024 blocks: max difference %g (< 1e-7, -140 dB)", m);
        a.close(); b.close();
    }

    // ---- 3. Cry always runs Max: what you hear live is what the export renders --
    std::printf("[live vs offline export parity]\n");
    {
        auto fn = [&](int64_t start, int, ParameterChanges& ch) { if (start == 0) addPoint(ch, 0, 0, 0.5 + 7.0 / 24.0); };   // +7 st
        Instance live, exportI;
        live.open(module, 512, kRealtime); exportI.open(module, 512, kOffline);
        auto yl = live.run(x, fn);
        auto ye = exportI.run(x, fn);
        double dle = 0;
        for (size_t i = 0; i < len; ++i) dle = std::max(dle, std::abs(double(yl[0][i]) - ye[0][i]));
        CHECK(live.latency == exportI.latency, "same reported latency live (%d) and offline (%d)", live.latency, exportI.latency);
        CHECK(dle == 0.0, "live == offline export (max diff %g)", dle);
        live.close(); exportI.close();
    }

    // ---- 4. state round trip ------------------------------------------------
    std::printf("[state round trip]\n");
    {
        Instance a, b;
        a.open(module, 512, kRealtime); b.open(module, 512, kRealtime);
        a.run(std::vector<std::vector<float>>(2, std::vector<float>(2048, 0.f)), [&](int64_t start, int, ParameterChanges& ch) {
            if (start == 0) { addPoint(ch, 0, 0, 0.625); addPoint(ch, 1, 0, 1.0); }
        });
        auto* ms = new MemoryStream;
        a.comp->getState(ms);
        ms->seek(0, IBStream::kIBSeekSet, nullptr);
        CHECK(b.comp->setState(ms) == kResultOk, "processor accepts its own state");
        ms->seek(0, IBStream::kIBSeekSet, nullptr);
        CHECK(b.ctrl->setComponentState(ms) == kResultOk, "controller accepts component state");
        CHECK(std::abs(b.ctrl->getParamNormalized(0) - 0.625) < 1e-12, "pitch restored (+3 st)");
        CHECK(b.ctrl->getParamNormalized(1) == 1.0, "FORMANT restored (HOLD)");
        String128 str;
        b.ctrl->getParamStringByValue(0, 0.625, str);
        char s8[64]; int i = 0; for (; str[i] && i < 63; ++i) s8[i] = char(str[i]); s8[i] = 0;
        CHECK(std::string(s8) == "+3.00 st", "display of +3 st: '%s'", s8);
        b.ctrl->getParamStringByValue(0, 0.5 + 1e-7, str);
        i = 0; for (; str[i] && i < 63; ++i) s8[i] = char(str[i]); s8[i] = 0;
        CHECK(std::string(s8) == "0.00 st", "no '-0.00' near zero: '%s'", s8);
        ParamValue v = 0;
        b.ctrl->getParamValueByString(0, (TChar*)STR16("-250 cents"), v);
        CHECK(std::abs(v - (0.5 - 2.5 / 24.0)) < 1e-12, "parses '-250 cents' -> %.6f", v);
        b.ctrl->getParamValueByString(0, (TChar*)STR16("+7,5 st"), v);
        CHECK(std::abs(v - (0.5 + 7.5 / 24.0)) < 1e-12, "parses '+7,5 st' (comma decimal) -> %.6f", v);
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
        CHECK(m == 0.0, "bypass (+6 st set) = input delayed by reported latency %d, max diff %g", a.latency, m);
        a.close();
    }

    // ---- 6. theme: per instance in the controller state, round trip ------
    std::printf("[theme in controller state]\n");
    {
        Instance a;
        a.open(module, 512, kRealtime);
        auto* ms = new MemoryStream;
        const uint32 magic = 0x45595243, ver = 1; const int32 theme = 3;   // 'CRYE' v1, Ultramarine
        ms->write((void*)&magic, 4, nullptr); ms->write((void*)&ver, 4, nullptr); ms->write((void*)&theme, 4, nullptr);
        ms->seek(0, IBStream::kIBSeekSet, nullptr);
        CHECK(a.ctrl->setState(ms) == kResultOk, "controller accepts a saved theme");
        auto* out = new MemoryStream;
        CHECK(a.ctrl->getState(out) == kResultOk, "controller writes its state");
        int64 size = 0; out->tell(&size);
        int32 got[3] = {0, 0, -1};
        out->seek(0, IBStream::kIBSeekSet, nullptr);
        out->read(got, 12, nullptr);
        CHECK(size == 12 && got[2] == 3, "theme survives the round trip (%d)", got[2]);
        ms->release(); out->release();
        a.close();
    }

    // ---- 7. v1.5.0: parameter list, MIX, migration of pre-1.5.0 states --------
    std::printf("[v1.5.0 parameters and migration]\n");
    {
        Instance a;
        a.open(module, 512, kRealtime);
        const int32 np = a.ctrl->getParameterCount();
        ParameterInfo pi{};
        ParamID ids[8] = {}; int32 flags[8] = {};
        for (int32 i = 0; i < np && i < 8; ++i) { a.ctrl->getParameterInfo(i, pi); ids[i] = pi.id; flags[i] = pi.flags; }
        CHECK(ids[0] == 0 && ids[1] == 1 && ids[2] == 3, "v1.0.0 parameters keep their indices and IDs (0:%u 1:%u 2:%u)", ids[0], ids[1], ids[2]);
        CHECK(ids[3] == 5 && (flags[3] & ParameterInfo::kCanAutomate), "MIX appended as index 3, ID 5, automatable");
        a.ctrl->getParameterInfo(3, pi);
        CHECK(pi.defaultNormalizedValue == 1.0, "MIX default 100%% (%g)", pi.defaultNormalizedValue);
        a.ctrl->getParameterInfo(0, pi);
        CHECK(pi.stepCount == 0 && pi.defaultNormalizedValue == 0.5, "Pitch stays continuous (stepCount %d), default 0 st", pi.stepCount);
        // a v1 state (Cry 1.0.0 / 1.1.0 layout) loads with MIX = 100 %
        auto* v1 = new MemoryStream;
        {
            const uint32 magic = 0x53595243, ver = 1; const double pitch = 0.5 - 3.27 / 24.0, timbre = 1.0;
            const int32 mode = 0, byp = 0, qual = 1;
            const auto blob = glide::DrawCurve::defaultCurve().serialize();
            const uint32 bl = uint32(blob.size());
            v1->write((void*)&magic, 4, nullptr); v1->write((void*)&ver, 4, nullptr);
            v1->write((void*)&pitch, 8, nullptr); v1->write((void*)&timbre, 8, nullptr);
            v1->write((void*)&mode, 4, nullptr); v1->write((void*)&byp, 4, nullptr); v1->write((void*)&qual, 4, nullptr);
            v1->write((void*)&bl, 4, nullptr); v1->write((void*)blob.data(), int32(bl), nullptr);
        }
        v1->seek(0, IBStream::kIBSeekSet, nullptr);
        CHECK(a.comp->setState(v1) == kResultOk, "processor loads a v1.1.0-format state");
        v1->seek(0, IBStream::kIBSeekSet, nullptr);
        CHECK(a.ctrl->setComponentState(v1) == kResultOk, "controller loads a v1.1.0-format state");
        CHECK(a.ctrl->getParamNormalized(5) == 1.0, "old session: MIX = 100%%");
        CHECK(std::abs(a.ctrl->getParamNormalized(0) - (0.5 - 3.27 / 24.0)) < 1e-15 && a.ctrl->getParamNormalized(1) == 1.0, "old session: Pitch -3.27 st and HOLD restored");
        // the processor now writes v2 with MIX, and reads it back
        auto* out = new MemoryStream;
        a.run(std::vector<std::vector<float>>(2, std::vector<float>(1024, 0.f)), [&](int64_t start, int, ParameterChanges& ch) { if (start == 0) addPoint(ch, 5, 0, 0.35); });
        a.comp->getState(out);
        out->seek(0, IBStream::kIBSeekSet, nullptr);
        Instance b; b.open(module, 512, kRealtime);
        b.comp->setState(out); out->seek(0, IBStream::kIBSeekSet, nullptr); b.ctrl->setComponentState(out);
        CHECK(std::abs(b.ctrl->getParamNormalized(5) - 0.35) < 1e-15, "MIX 35%% survives the state round trip");
        String128 str; char s8[64];
        auto txt = [&](ParamID id, double v) { b.ctrl->getParamStringByValue(id, v, str); int i = 0; for (; str[i] && i < 63; ++i) s8[i] = char(str[i]); s8[i] = 0; return std::string(s8); };
        CHECK(txt(5, 0.35) == "35 %", "MIX display '%s'", s8);
        ParamValue v = 0;
        CHECK(b.ctrl->getParamValueByString(5, (TChar*)STR16("50%"), v) == kResultOk && v == 0.5, "MIX parses '50%%'");
        v1->release(); out->release();
        a.close(); b.close();
    }

    // ---- 8. one-cent resolution: text round trip and a measured frequency change ----
    std::printf("[one cent]\n");
    {
        Instance a;
        a.open(module, 512, kRealtime);
        String128 str; char s8[64];
        auto txt = [&](double v) { a.ctrl->getParamStringByValue(0, v, str); int i = 0; for (; str[i] && i < 63; ++i) s8[i] = char(str[i]); s8[i] = 0; return std::string(s8); };
        auto parse = [&](const char16_t* t) { ParamValue v = -1; a.ctrl->getParamValueByString(0, (TChar*)t, v); return v; };
        const struct { const char16_t* in; double st; const char* shown; } rt[] = {
            {u"+0.01", 0.01, "+0.01 st"}, {u"-0.01", -0.01, "-0.01 st"}, {u"-3.27", -3.27, "-3.27 st"}, {u"12", 12.0, "+12.00 st"},
            {u"-12", -12.0, "-12.00 st"}, {u"+6 ct", 0.06, "+0.06 st"}, {u"-327c", -3.27, "-3.27 st"}, {u"0", 0.0, "0.00 st"}};
        for (const auto& r : rt) {
            const double v = parse(r.in);
            CHECK(std::abs(v - (r.st + 12.0) / 24.0) < 1e-15 && txt(v) == r.shown, "'%s' -> %.12f -> '%s'", r.shown, v, s8);
        }
        CHECK(parse(u"nan") == -1 && parse(u"inf") == -1 && parse(u"3 xyz") == -1, "rejects nan / inf / unknown units");
        CHECK(txt(0.5 - 1e-9) == "0.00 st", "no '-0.00' (sign crossing)");
        // a 1 kHz sine through the plug-in at +0.01 st and -0.01 st: measured frequency after settling
        for (double cents : {+1.0, -1.0}) {
            const size_t n = 48000 * 6;
            std::vector<std::vector<float>> xs(2, std::vector<float>(n));
            for (size_t i = 0; i < n; ++i) xs[0][i] = xs[1][i] = float(0.25 * std::sin(2 * std::numbers::pi * 1000.0 * double(i) / 48000.0));
            Instance c; c.open(module, 512, kRealtime);
            auto y = c.run(xs, [&](int64_t start, int, ParameterChanges& ch) { if (start == 0) addPoint(ch, 0, 0, (cents / 100.0 + 12.0) / 24.0); });
            // phase slope by least squares over 3 s of analytic phase from quadrature demodulation at 1 kHz
            const size_t a0 = 48000 * 2, b0 = 48000 * 5;
            double sx = 0, sy = 0, sxx = 0, sxy = 0, prev = 0, unwrap = 0; size_t k = 0;
            const size_t win = 480;   // 10 ms averages
            for (size_t s = a0; s + win <= b0; s += win, ++k) {
                double re = 0, im = 0;
                for (size_t i = s; i < s + win; ++i) { const double ph = 2 * std::numbers::pi * 1000.0 * double(i) / 48000.0; re += y[0][i] * std::cos(ph); im -= y[0][i] * std::sin(ph); }
                double ph = std::atan2(im, re);
                if (k > 0) { double d = ph - prev; while (d > std::numbers::pi) d -= 2 * std::numbers::pi; while (d < -std::numbers::pi) d += 2 * std::numbers::pi; unwrap += d; }
                prev = ph;
                const double t = double(s) / 48000.0;
                sx += t; sy += unwrap; sxx += t * t; sxy += t * unwrap;
            }
            const double slope = (double(k) * sxy - sx * sy) / (double(k) * sxx - sx * sx);   // rad/s offset from 1 kHz
            const double f = 1000.0 + slope / (2 * std::numbers::pi);
            const double measured = 1200.0 * std::log2(f / 1000.0);
            CHECK(std::abs(measured - cents) < 0.05, "%+.0f cent: measured %.4f Hz = %+.4f cents (target %+.0f)", cents, f, measured, cents);
            c.close();
        }
        a.close();
    }

    // ---- 9. v1.6.0: exact semitone entry, typed '\u2212 2' (Unicode minus) -> wire 5/12 -> 195.998 Hz from 220 Hz ----
    std::printf("[semitones: typed -2 renders -2]\n");
    {
        Instance a;
        a.open(module, 512, kRealtime);
        ParamValue v = -1;
        const bool okParse = a.ctrl->getParamValueByString(0, (TChar*)u"\u22122", v) == kResultOk;
        CHECK(okParse && v == 5.0 / 12.0, "'\u22122' parses to %.17g (5/12 = 0.41666666666666669)", v);
        ParamValue keep = 0.25;
        CHECK(a.ctrl->getParamValueByString(0, (TChar*)u"13", keep) != kResultOk && a.ctrl->getParamValueByString(0, (TChar*)u"-2 junk", keep) != kResultOk,
              "out-of-range and trailing-junk text are rejected");
        CHECK(std::abs(a.ctrl->normalizedParamToPlain(0, v) + 2.0) < 1e-15 && std::abs(a.ctrl->plainParamToNormalized(0, -2.0) - 5.0 / 12.0) < 1e-15,
              "plain <-> normalized: -2 st <-> 5/12");
        ParameterInfo pi{};
        a.ctrl->getParameterInfo(0, pi);
        char u8[8]; int i = 0; for (; pi.units[i] && i < 7; ++i) u8[i] = char(pi.units[i]); u8[i] = 0;
        CHECK(pi.id == 0 && pi.stepCount == 0 && pi.defaultNormalizedValue == 0.5 && (pi.flags & ParameterInfo::kCanAutomate) && std::string(u8) == "st",
              "Pitch: id 0, continuous, default 0.5, automatable, units '%s'", u8);
        const size_t n = 48000 * 5;
        std::vector<std::vector<float>> xs(2, std::vector<float>(n));
        for (size_t k = 0; k < n; ++k) xs[0][k] = xs[1][k] = float(0.25 * std::sin(2 * std::numbers::pi * 220.0 * double(k) / 48000.0));
        Instance c; c.open(module, 512, kRealtime);
        auto y = c.run(xs, [&](int64_t start, int, ParameterChanges& ch) { if (start == 0) addPoint(ch, 0, 0, v); });
        // frequency by phase slope of the analytic signal around the expected tone
        const double fe = 220.0 * std::pow(2.0, -2.0 / 12.0);
        const size_t a0 = 48000 * 2, b0 = 48000 * 4, win = 480;
        double sx = 0, sy = 0, sxx = 0, sxy = 0, prev = 0, unwrap = 0; size_t k = 0;
        for (size_t s0 = a0; s0 + win <= b0; s0 += win, ++k) {
            double re = 0, im = 0;
            for (size_t j = s0; j < s0 + win; ++j) { const double ph = 2 * std::numbers::pi * fe * double(j) / 48000.0; re += y[0][j] * std::cos(ph); im -= y[0][j] * std::sin(ph); }
            const double ph = std::atan2(im, re);
            if (k > 0) { double d = ph - prev; while (d > std::numbers::pi) d -= 2 * std::numbers::pi; while (d < -std::numbers::pi) d += 2 * std::numbers::pi; unwrap += d; }
            prev = ph;
            const double t = double(s0) / 48000.0;
            sx += t; sy += unwrap; sxx += t * t; sxy += t * unwrap;
        }
        const double f = fe + ((double(k) * sxy - sx * sy) / (double(k) * sxx - sx * sx)) / (2 * std::numbers::pi);
        CHECK(std::abs(f - 195.998) < 0.002, "220 Hz at typed -2 st renders %.4f Hz (target 195.998)", f);
        c.close(); a.close();
    }

    // ---- 10. v1.6.0 confirmed input repair: check -> proposal message -> apply -> state -> recall; old state = Preserve ----
    std::printf("[input repair through the real messages and state]\n");
    {
        const size_t n = 48000 * 3;
        std::vector<std::vector<float>> src(2, std::vector<float>(n)), bad(2, std::vector<float>(n));
        uint32_t seed = 12345; auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (double(seed >> 8) / double(1u << 24)) - 0.5; };
        double ph = 0;
        for (size_t i = 0; i < n; ++i) {
            ph += 2 * std::numbers::pi * 196.0 / 48000.0;
            double v = 0; for (int h = 1; h <= 16; ++h) v += std::sin(h * ph + 0.3 * h) / (h * 1.2);
            src[0][i] = src[1][i] = float(0.1 * v + 0.06 * rnd());
        }
        for (size_t i = 0; i < n; ++i) { bad[0][i] = src[0][i]; bad[1][i] = i >= 7 ? -src[1][i - 7] : 0.f; }
        Instance a; a.open(module, 512, kRealtime);
        FUnknownPtr<IConnectionPoint> pcp(a.comp);
        auto* catcher = new MsgCatcher;
        CHECK(pcp && pcp->disconnect(a.provider->processorPeer()) == kResultOk && pcp->connect(catcher) == kResultOk, "listening to the processor's messages");
        auto send = [&](const char* id, std::function<void(IAttributeList*)> fill) {
            auto* m = new HostMessage; m->setMessageID(id); if (fill) fill(m->getAttributes()); const tresult r = pcp->notify(m); m->release(); return r; };
        send(Glide::kMsgAlignAnalyze, nullptr);
        CHECK(catcher->id == Glide::kMsgAlignResult && catcher->ok == 0, "check before any audio: no proposal ('%s')", catcher->text.c_str());
        a.run(std::vector<std::vector<float>>{std::vector<float>(bad[0].begin(), bad[0].begin() + 48000), std::vector<float>(bad[1].begin(), bad[1].begin() + 48000)}, nullptr);
        send(Glide::kMsgAlignAnalyze, nullptr);
        CHECK(catcher->ok == 1 && catcher->lag == 7 && catcher->inv == 1, "R 7 samples late + inverted -> proposal lag %lld inv %lld: '%s'", (long long)catcher->lag, (long long)catcher->inv, catcher->text.c_str());
        // Preserve until applied: output is the delayed original
        Instance pz; pz.open(module, 512, kRealtime);
        auto yp = pz.run(bad, nullptr);
        double ep = 0; for (int c = 0; c < 2; ++c) for (size_t i = size_t(pz.latency); i < n; ++i) ep = std::max(ep, double(std::abs(yp[c][i] - bad[c][i - size_t(pz.latency)])));
        CHECK(ep == 0.0, "default (Preserve): exact delayed original (err %g)", ep);
        // apply on a fresh instance, render, then save and recall
        Instance b; b.open(module, 512, kRealtime);
        FUnknownPtr<IConnectionPoint> bcp(b.comp);
        { auto* m = new HostMessage; m->setMessageID(Glide::kMsgAlignSet); m->getAttributes()->setInt("lag", 7); m->getAttributes()->setInt("inv", 1); m->getAttributes()->setFloat("rate", 48000.0);
          CHECK(bcp->notify(m) == kResultOk, "apply message accepted"); m->release(); }
        auto yb = b.run(bad, nullptr);
        const size_t from = size_t(b.latency) + 4096;
        double dlr = 0; for (size_t i = from; i < n; ++i) dlr = std::max(dlr, double(std::abs(yb[0][i] - yb[1][i])));
        CHECK(dlr == 0.0 && b.latency == pz.latency, "applied: channels re-aligned exactly (max |L-R| %g), latency unchanged (%d)", dlr, b.latency);
        auto* st = new MemoryStream; b.comp->getState(st); st->seek(0, IBStream::kIBSeekSet, nullptr);
        Instance c; c.open(module, 512, kRealtime);
        CHECK(c.comp->setState(st) == kResultOk, "v3 state with the repair loads");
        auto yc = c.run(bad, nullptr);
        double rec = 0; for (int ch = 0; ch < 2; ++ch) for (size_t i = 0; i < n; ++i) rec = std::max(rec, double(std::abs(yc[ch][i] - yb[ch][i])));
        CHECK(rec == 0.0, "recall: the reloaded instance renders bit-identically (max diff %g)", rec);
        // MIX 0 is the original even with the repair stored
        Instance d; d.open(module, 512, kRealtime); st->seek(0, IBStream::kIBSeekSet, nullptr); d.comp->setState(st);
        auto yd = d.run(bad, [&](int64_t s0, int, ParameterChanges& ch) { if (s0 == 0) addPoint(ch, 5, 0, 0.0); });
        double e0 = 0; for (int ch = 0; ch < 2; ++ch) for (size_t i = from; i < n; ++i) e0 = std::max(e0, double(std::abs(yd[ch][i] - bad[ch][i - size_t(d.latency)])));
        CHECK(e0 == 0.0, "MIX 0 with a stored repair: exact original (err %g)", e0);
        // a Cry 1.5.0 (v2) state loads as Preserve
        auto* v2 = new MemoryStream;
        { const uint32 magic = 0x53595243, ver = 2; const double pitch = 0.5, timbre = 0.0, mix = 1.0; const int32 mode = 0, byp = 0, qual = 1;
          const auto blob = glide::DrawCurve::defaultCurve().serialize(); const uint32 bl = uint32(blob.size());
          v2->write((void*)&magic, 4, nullptr); v2->write((void*)&ver, 4, nullptr); v2->write((void*)&pitch, 8, nullptr); v2->write((void*)&timbre, 8, nullptr);
          v2->write((void*)&mode, 4, nullptr); v2->write((void*)&byp, 4, nullptr); v2->write((void*)&qual, 4, nullptr);
          v2->write((void*)&bl, 4, nullptr); v2->write((void*)blob.data(), int32(bl), nullptr); v2->write((void*)&mix, 8, nullptr); }
        v2->seek(0, IBStream::kIBSeekSet, nullptr);
        Instance e; e.open(module, 512, kRealtime);
        CHECK(e.comp->setState(v2) == kResultOk, "Cry 1.5.0 (v2) state loads");
        auto ye = e.run(bad, nullptr);
        double ee = 0; for (int ch = 0; ch < 2; ++ch) for (size_t i = size_t(e.latency); i < n; ++i) ee = std::max(ee, double(std::abs(ye[ch][i] - bad[ch][i - size_t(e.latency)])));
        CHECK(ee == 0.0, "1.5.0 state -> Preserve: exact delayed original (err %g)", ee);
        auto* back = new MemoryStream; e.comp->getState(back); back->seek(0, IBStream::kIBSeekSet, nullptr);
        Glide::ComponentState cs; CHECK(cs.read(back) && cs.alignLag == 0 && cs.alignInvert == 0, "re-saved as v3 with Preserve (lag %d, inv %d)", cs.alignLag, cs.alignInvert);
        pcp->disconnect(catcher); catcher->release();
        st->release(); v2->release(); back->release();
        a.close(); pz.close(); b.close(); c.close(); d.close(); e.close();
    }
    std::printf("\n%s (%d failures)\n", gFail ? "FAILED" : "ALL PASSED", gFail);
    return gFail ? 1 : 0;
}
