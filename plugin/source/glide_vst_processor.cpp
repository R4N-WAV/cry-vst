#include "glide_vst_processor.h"
#include "glide/input_align.h"
#include "glide/pitch_math.h"
#include "glide_ids.h"
#include "glide_state.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace Glide {

GlideVstProcessor::GlideVstProcessor() {
    setControllerClass(kControllerUID);
    activeCurve_ = new glide::DrawCurve(glide::DrawCurve::defaultCurve());
    stateCurve_ = *activeCurve_;
}

GlideVstProcessor::~GlideVstProcessor() {
    delete activeCurve_;
    delete pendingCurve_.exchange(nullptr);
    for (auto& r : retired_) delete r.exchange(nullptr);
}

tresult PLUGIN_API GlideVstProcessor::initialize(FUnknown* context) {
    const tresult res = AudioEffect::initialize(context);
    if (res != kResultOk) return res;
    addAudioInput(STR16("Input"), SpeakerArr::kStereo);
    addAudioOutput(STR16("Output"), SpeakerArr::kStereo);
    pitchPts_.reserve(1024); timbrePts_.reserve(1024); mixPts_.reserve(1024); scratch_.reserve(1024); subP_.reserve(1024); subT_.reserve(1024); subM_.reserve(1024);
    return kResultOk;
}

tresult PLUGIN_API GlideVstProcessor::terminate() { return AudioEffect::terminate(); }

tresult PLUGIN_API GlideVstProcessor::setBusArrangements(SpeakerArrangement* inputs, int32 numIns,
                                                         SpeakerArrangement* outputs, int32 numOuts) {
    // Mono and stereo are first-class; input and output layouts must match.
    if (numIns != 1 || numOuts != 1) return kResultFalse;
    if (inputs[0] != outputs[0]) return kResultFalse;
    if (inputs[0] != SpeakerArr::kMono && inputs[0] != SpeakerArr::kStereo) return kResultFalse;
    return AudioEffect::setBusArrangements(inputs, numIns, outputs, numOuts);
}

tresult PLUGIN_API GlideVstProcessor::canProcessSampleSize(int32 s) {
    return (s == kSample32 || s == kSample64) ? kResultTrue : kResultFalse;
}

tresult PLUGIN_API GlideVstProcessor::setupProcessing(ProcessSetup& setup) {
    sampleRate_ = setup.sampleRate;
    maxBlock_ = std::max<int32>(1, setup.maxSamplesPerBlock);
    offline_ = setup.processMode == kOffline;   // prefetch keeps the user's selection
    return AudioEffect::setupProcessing(setup);
}

tresult PLUGIN_API GlideVstProcessor::setActive(TBool state) {
    if (state) {
        SpeakerArrangement arr = SpeakerArr::kStereo;
        getBusArrangement(kInput, 0, arr);
        channels_ = std::max(1, SpeakerArr::getChannelCount(arr));
        engine_.prepare(sampleRate_, maxBlock_, channels_);
        engine_.setQuality(quality_ ? glide::Quality::Max : glide::Quality::Online);
        engine_.setOffline(offline_);
        engine_.setBypass(bypass_);
        engine_.reset();
        normBuf_.assign(maxBlock_, 0.5); dawSt_.assign(maxBlock_, 0.0); drawSt_.assign(maxBlock_, 0.0);
        timbreBuf_.assign(maxBlock_, 0.0); cmdSt_.assign(maxBlock_, 0.0); mixBuf_.assign(maxBlock_, 1.0);
        zeros32_.assign(maxBlock_, 0.f); zeros64_.assign(maxBlock_, 0.0);
        drawClock_.reset();
        havePpq_ = false;
        // ~1.4 s capture ring for the input-alignment estimator (power of two)
        size_t len = 1; while (len < size_t(1.4 * sampleRate_)) len <<= 1;
        for (auto& r : cap_) { std::vector<std::atomic<float>> v(len); for (auto& a : v) a.store(0.f, std::memory_order_relaxed); r.swap(v); }
        capMask_ = len - 1; capWrite_.store(0);
        applyAlignSetting();
        engine_.reset();
    }
    reclaimRetired();
    return AudioEffect::setActive(state);
}

tresult PLUGIN_API GlideVstProcessor::setProcessing(TBool state) {
    if (state) { engine_.reset(); havePpq_ = false; }   // engine restarts from exact dry with retained parameters
    return kResultOk;
}

uint32 PLUGIN_API GlideVstProcessor::getLatencySamples() { return uint32(engine_.latencySamples()); }
uint32 PLUGIN_API GlideVstProcessor::getTailSamples() { return uint32(engine_.tailSamples()); }

void GlideVstProcessor::publishCurve(glide::DrawCurve* c) {
    reclaimRetired();
    delete pendingCurve_.exchange(c);   // an unconsumed older pending curve is ours to free
}

void GlideVstProcessor::adoptPendingCurve() {
    glide::DrawCurve* c = pendingCurve_.exchange(nullptr);
    if (!c) return;
    glide::DrawCurve* old = activeCurve_;
    activeCurve_ = c;
    for (auto& r : retired_) {
        glide::DrawCurve* expected = nullptr;
        if (r.compare_exchange_strong(expected, old)) { old = nullptr; break; }
    }
    // If every retired slot is full (UI thread has not run), keep the old
    // curve alive by putting it back as pending is not possible; leak-free
    // fallback: swap back (the new curve is retried next block).
    if (old) { activeCurve_ = old; pendingCurve_.store(c); }
}

void GlideVstProcessor::reclaimRetired() {
    for (auto& r : retired_) delete r.exchange(nullptr);
}

void GlideVstProcessor::applyAlignSetting() {
    const double rate = alignRateShared_.load();
    glide::AlignSetting a;
    a.lag = int(std::lround(alignLagShared_.load() * sampleRate_ / (rate > 0 ? rate : sampleRate_)));
    a.lag = std::clamp(a.lag, -engine_.maxAlignLag(), engine_.maxAlignLag());
    a.invertR = alignInvShared_.load() != 0;
    engine_.setInputAlign(a);
}

template <typename T>
void GlideVstProcessor::captureInput(const T* const* ip, int nch, int n) {
    if (capMask_ == 0 || nch < 2) return;
    int64_t w = capWrite_.load(std::memory_order_relaxed);
    for (int i = 0; i < n; ++i, ++w) {
        cap_[0][size_t(w) & capMask_].store(float(ip[0][i]), std::memory_order_relaxed);
        cap_[1][size_t(w) & capMask_].store(float(ip[1][i]), std::memory_order_relaxed);
    }
    capWrite_.store(w, std::memory_order_release);
}

tresult PLUGIN_API GlideVstProcessor::notify(IMessage* message) {
    if (!message) return kInvalidArgument;
    if (std::strcmp(message->getMessageID(), kMsgAlignAnalyze) == 0) {
        // Estimate on a bounded copy of the last ~0.9 s of input (never on the audio thread).
        glide::AlignProposal pr;
        const size_t need = size_t(0.9 * sampleRate_);
        std::vector<float> l(need), r(need);
        bool okCopy = false;
        for (int attempt = 0; attempt < 3 && !okCopy; ++attempt) {
            const int64_t end = capWrite_.load(std::memory_order_acquire);
            if (capMask_ == 0 || end < int64_t(need)) break;
            for (size_t i = 0; i < need; ++i) {
                const size_t k = size_t(end - int64_t(need) + int64_t(i)) & capMask_;
                l[i] = cap_[0][k].load(std::memory_order_relaxed); r[i] = cap_[1][k].load(std::memory_order_relaxed);
            }
            // the copy is valid if the writer did not lap the oldest copied sample meanwhile
            okCopy = capWrite_.load(std::memory_order_acquire) - end < int64_t(capMask_ + 1 - need);
        }
        if (channels_ < 2) pr.reason = "mono input: nothing to align";
        else if (!okCopy) pr.reason = "not enough audio yet: play about 1 s of the source, then check again";
        else pr = glide::estimateAlignment(l.data(), r.data(), need, sampleRate_);
        if (IMessage* m = allocateMessage()) {
            m->setMessageID(kMsgAlignResult);
            auto* a = m->getAttributes();
            a->setInt("ok", pr.ok ? 1 : 0); a->setInt("aligned", pr.alreadyAligned ? 1 : 0);
            a->setInt("lag", pr.setting.lag); a->setInt("inv", pr.setting.invertR ? 1 : 0);
            a->setFloat("rate", sampleRate_);
            Vst::String128 t{}; Cry::PitchText::utf8ToUtf16(pr.reason, reinterpret_cast<char16_t*>(t), 128);
            a->setString("text", t);
            sendMessage(m);
            m->release();
        }
        return kResultOk;
    }
    if (std::strcmp(message->getMessageID(), kMsgAlignSet) == 0) {
        int64 lag = 0, inv = 0; double rate = sampleRate_;
        auto* a = message->getAttributes();
        if (a->getInt("lag", lag) != kResultOk || a->getInt("inv", inv) != kResultOk) return kInvalidArgument;
        a->getFloat("rate", rate);
        if (std::abs(lag) > 4096 || !(rate >= 8000.0 && rate <= 1536000.0)) return kInvalidArgument;
        alignLagShared_ = int(lag); alignInvShared_ = inv ? 1 : 0; alignRateShared_ = rate;
        alignDirty_ = true;
        return kResultOk;
    }
    if (std::strcmp(message->getMessageID(), kMsgCurve) == 0) {
        const void* data = nullptr; uint32 size = 0;
        if (message->getAttributes()->getBinary(kMsgCurveAttr, data, size) == kResultOk && data) {
            auto* c = new glide::DrawCurve;
            if (glide::DrawCurve::deserialize({static_cast<const uint8_t*>(data), size}, *c)) {
                stateCurve_ = *c;
                publishCurve(c);
            } else delete c;
        }
        return kResultOk;
    }
    return AudioEffect::notify(message);
}

tresult PLUGIN_API GlideVstProcessor::setState(IBStream* state) {
    ComponentState st;
    if (!st.read(state)) return kResultFalse;
    pitchNormShared_ = st.pitchNorm; timbreShared_ = st.timbre; mixShared_ = st.mix;
    modeShared_ = 0; bypassShared_ = st.bypass; qualityShared_ = 1;   // Cry: DAW source, Max quality
    stateCurve_ = st.curve;
    alignLagShared_ = st.alignLag; alignInvShared_ = st.alignInvert; alignRateShared_ = st.alignRate; alignDirty_ = true;
    publishCurve(new glide::DrawCurve(st.curve));
    stateDirty_ = true;   // applied on the audio thread at the next process call
    return kResultOk;
}

tresult PLUGIN_API GlideVstProcessor::getState(IBStream* state) {
    ComponentState st;
    st.pitchNorm = pitchNormShared_; st.timbre = timbreShared_; st.mix = mixShared_;
    st.mode = modeShared_; st.bypass = bypassShared_; st.quality = qualityShared_;
    st.curve = stateCurve_;
    st.alignLag = alignLagShared_; st.alignInvert = alignInvShared_; st.alignRate = alignRateShared_;
    return st.write(state) ? kResultOk : kResultFalse;
}

void GlideVstProcessor::readParameters(ProcessData& data) {
    pitchPts_.clear(); timbrePts_.clear(); mixPts_.clear();
    modeChangeOffset_ = -1;
    IParameterChanges* changes = data.inputParameterChanges;
    if (!changes) return;
    const int32 n = changes->getParameterCount();
    for (int32 i = 0; i < n; ++i) {
        IParamValueQueue* q = changes->getParameterData(i);
        if (!q) continue;
        const int32 pc = q->getPointCount();
        if (pc <= 0) continue;
        int32 off = 0; ParamValue v = 0;
        switch (q->getParameterId()) {
        case kPitchId:
            for (int32 k = 0; k < pc; ++k)
                if (q->getPoint(k, off, v) == kResultOk && pitchPts_.size() < pitchPts_.capacity()) pitchPts_.push_back({off, v});
            break;
        case kTimbreId:
            for (int32 k = 0; k < pc; ++k)
                if (q->getPoint(k, off, v) == kResultOk && timbrePts_.size() < timbrePts_.capacity()) timbrePts_.push_back({off, v});
            break;
        case kMixId:
            for (int32 k = 0; k < pc; ++k)
                if (q->getPoint(k, off, v) == kResultOk && mixPts_.size() < mixPts_.capacity()) mixPts_.push_back({off, v});
            break;
        case kBypassId:
            if (q->getPoint(pc - 1, off, v) == kResultOk && std::isfinite(v)) bypass_ = v >= 0.5;
            break;
        default: break;   // unknown / invalid IDs are ignored
        }
    }
}

tresult PLUGIN_API GlideVstProcessor::process(ProcessData& data) {
    const auto t0 = std::chrono::steady_clock::now();
    adoptPendingCurve();

    if (stateDirty_.exchange(false)) {
        mode_ = modeShared_.load(); bypass_ = bypassShared_.load() != 0; quality_ = qualityShared_.load();
        pitchLane_.reset(pitchNormShared_.load()); timbreLane_.reset(timbreShared_.load()); mixLane_.reset(mixShared_.load());
    }

    if (alignDirty_.exchange(false)) applyAlignSetting();
    readParameters(data);
    engine_.setBypass(bypass_);
    engine_.setQuality(quality_ ? glide::Quality::Max : glide::Quality::Online);
    engine_.setOffline(offline_);

    const int32 n = data.numSamples;
    if (n <= 0 || data.numOutputs < 1 || !data.outputs) {
        // zero-sample flush (or nothing to write to): absorb parameter changes without advancing time
        pitchLane_.render(pitchPts_, std::span<double>(), scratch_);
        timbreLane_.render(timbrePts_, std::span<double>(), scratch_);
        mixLane_.render(mixPts_, std::span<double>(), scratch_);
        if (modeChangeOffset_ >= 0) mode_ = newMode_;
        pitchNormShared_ = pitchLane_.current(); timbreShared_ = timbreLane_.current(); mixShared_ = mixLane_.current();
        modeShared_.store(mode_); bypassShared_.store(bypass_ ? 1 : 0); qualityShared_.store(quality_);
        return kResultOk;
    }

    // Transport for DRAW
    glide::TransportInfo tr;
    if (const ProcessContext* ctx = data.processContext) {
        tr.playing = (ctx->state & ProcessContext::kPlaying) != 0;
        tr.hasPosition = (ctx->state & ProcessContext::kProjectTimeMusicValid) != 0;
        tr.ppq = ctx->projectTimeMusic;
        tr.hasTempo = (ctx->state & ProcessContext::kTempoValid) != 0;
        tr.tempo = ctx->tempo;
    }
    // Tape return: validated quarter-note tempo and seek detection.  A jump of the musical
    // position while playing is a seek unless it is the host's loop (cycle) wrapping to the
    // cycle start, where the tail continues with the music.
    {
        double bpm = 0.0;
        bool jumped = false;
        if (const ProcessContext* ctx = data.processContext) {
            if ((ctx->state & ProcessContext::kTempoValid) && std::isfinite(ctx->tempo) && ctx->tempo > 0.0) bpm = ctx->tempo;
            if (tr.hasPosition && std::isfinite(tr.ppq) && tr.playing) {
                if (havePpq_ && std::abs(tr.ppq - nextPpq_) > 1e-3) {
                    const bool cycle = (ctx->state & ProcessContext::kCycleActive) && (ctx->state & ProcessContext::kCycleValid) &&
                                       std::abs(tr.ppq - ctx->cycleStartMusic) < 1e-3 && std::abs(nextPpq_ - ctx->cycleEndMusic) < 1e-3;
                    jumped = !cycle;
                }
                nextPpq_ = tr.ppq + (bpm > 0.0 ? double(n) * bpm / (60.0 * sampleRate_) : 0.0);
                havePpq_ = bpm > 0.0;
            } else havePpq_ = false;
        }
        engine_.setTransport(bpm, jumped);
    }

    int32 done = 0;
    while (done < n) {
        const int32 m = std::min<int32>(maxBlock_, n - done);
        // automation points of this sub-block (offsets rebased; hosts normally stay within maxBlock)
        subP_.clear(); subT_.clear();
        for (auto& p : pitchPts_) if (p.offset >= done && p.offset < done + m) subP_.push_back({p.offset - done, p.normalized});
        for (auto& p : timbrePts_) if (p.offset >= done && p.offset < done + m) subT_.push_back({p.offset - done, p.normalized});
        pitchLane_.render(subP_, std::span<double>(normBuf_.data(), m), scratch_);
        for (int32 i = 0; i < m; ++i) dawSt_[i] = cryNormToSt(normBuf_[i]);
        timbreLane_.render(subT_, std::span<double>(timbreBuf_.data(), m), scratch_);
        subM_.clear();
        for (auto& p : mixPts_) if (p.offset >= done && p.offset < done + m) subM_.push_back({p.offset - done, p.normalized});
        mixLane_.render(subM_, std::span<double>(mixBuf_.data(), m), scratch_);
        glide::TransportInfo trs = tr;
        if (done > 0) trs.ppq = drawClock_.beat();
        drawClock_.render(*activeCurve_, trs, sampleRate_, std::span<double>(drawSt_.data(), m));
        for (int32 i = 0; i < m; ++i) {
            if (modeChangeOffset_ >= 0 && done + i == modeChangeOffset_) mode_ = newMode_;
            cmdSt_[i] = mode_ ? drawSt_[i] : dawSt_[i];   // one curve, never the sum
        }
        lastCmdSt_ = cmdSt_[m - 1];
        // v1.5.0: every output channel the host gave us is written on every call.  Input
        // channels the host did not supply (narrower or missing input bus, null pointers)
        // are processed as silence; output channels beyond the engine's are zeroed.
        // (v1.1.0 left such output samples untouched, so stale host buffer content passed.)
        AudioBusBuffers* in = (data.numInputs >= 1 && data.inputs) ? &data.inputs[0] : nullptr;
        AudioBusBuffers& out = data.outputs[0];
        const int outCh = std::clamp<int32>(out.numChannels, 0, 16);
        const int nch = std::min(outCh, channels_);
        const int inCh = in ? std::clamp<int32>(in->numChannels, 0, 16) : 0;
        if (data.symbolicSampleSize == kSample64) {
            const double* ip[16]; double* op[16];
            for (int c = 0; c < nch; ++c) {
                const double* src = (c < inCh && in->channelBuffers64 && in->channelBuffers64[c]) ? in->channelBuffers64[c] + done : nullptr;
                ip[c] = src ? src : zeros64_.data();
                op[c] = (out.channelBuffers64 && out.channelBuffers64[c]) ? out.channelBuffers64[c] + done : nullptr;
            }
            captureInput<double>(ip, nch, m);
            engine_.process<double>(ip, op, nch, m, cmdSt_.data(), timbreBuf_.data(), mixBuf_.data());
            for (int c = nch; c < outCh; ++c) if (out.channelBuffers64 && out.channelBuffers64[c]) std::fill(out.channelBuffers64[c] + done, out.channelBuffers64[c] + done + m, 0.0);
        } else {
            const float* ip[16]; float* op[16];
            for (int c = 0; c < nch; ++c) {
                const float* src = (c < inCh && in->channelBuffers32 && in->channelBuffers32[c]) ? in->channelBuffers32[c] + done : nullptr;
                ip[c] = src ? src : zeros32_.data();
                op[c] = (out.channelBuffers32 && out.channelBuffers32[c]) ? out.channelBuffers32[c] + done : nullptr;
            }
            captureInput<float>(ip, nch, m);
            engine_.process<float>(ip, op, nch, m, cmdSt_.data(), timbreBuf_.data(), mixBuf_.data());
            for (int c = nch; c < outCh; ++c) if (out.channelBuffers32 && out.channelBuffers32[c]) std::fill(out.channelBuffers32[c] + done, out.channelBuffers32[c] + done + m, 0.f);
        }
        done += m;
    }
    data.outputs[0].silenceFlags = 0;
    pitchNormShared_ = pitchLane_.current();
    timbreShared_ = timbreLane_.current();
    mixShared_ = mixLane_.current();
    modeShared_.store(mode_); bypassShared_.store(bypass_ ? 1 : 0); qualityShared_.store(quality_);

    // overload status: processing > 90% of the block duration
    const double used = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!offline_ && used > 0.9 * n / sampleRate_) overloadHold_ = int(sampleRate_ / std::max(1, n));  // ~1 s
    else if (overloadHold_ > 0) --overloadHold_;

    int status = 0;
    if (offline_) status |= kStatusOffline;
    if (engine_.effectiveQuality() == glide::Quality::Max) status |= kStatusMax;
    if (mode_ && drawClock_.usingLocalClock()) status |= kStatusLocalClock;
    if (mode_ && !tr.playing) status |= kStatusStopped;
    if (overloadHold_ > 0) status |= kStatusOverload;
    if (IParameterChanges* outCh = data.outputParameterChanges) {
        const double cur = cryStToNorm(lastCmdSt_);
        int32 idx = 0;
        if (cur != lastPitchSent_) {
            if (IParamValueQueue* q = outCh->addParameterData(kCurrentPitchId, idx)) { int32 pi; q->addPoint(n - 1, cur, pi); lastPitchSent_ = cur; }
        }
        if (status != lastStatusSent_) {
            if (IParamValueQueue* q = outCh->addParameterData(kStatusId, idx)) {
                int32 pi; q->addPoint(0, double(status) / double((1 << kStatusBitsCount) - 1), pi); lastStatusSent_ = status;
            }
        }
    }
    return kResultOk;
}

} // namespace Glide
