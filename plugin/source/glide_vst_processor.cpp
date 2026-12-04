#include "glide_vst_processor.h"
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
    pitchPts_.reserve(1024); timbrePts_.reserve(1024); scratch_.reserve(1024); subP_.reserve(1024); subT_.reserve(1024);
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
        timbreBuf_.assign(maxBlock_, 0.0); cmdSt_.assign(maxBlock_, 0.0);
        drawClock_.reset();
    }
    reclaimRetired();
    return AudioEffect::setActive(state);
}

tresult PLUGIN_API GlideVstProcessor::setProcessing(TBool state) {
    if (state) engine_.reset();   // engine restarts from exact dry with retained parameters
    return kResultOk;
}

uint32 PLUGIN_API GlideVstProcessor::getLatencySamples() { return uint32(engine_.latencySamples()); }
uint32 PLUGIN_API GlideVstProcessor::getTailSamples() { return uint32(engine_.latencySamples()); }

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

tresult PLUGIN_API GlideVstProcessor::notify(IMessage* message) {
    if (!message) return kInvalidArgument;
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
    pitchNormShared_ = st.pitchNorm; timbreShared_ = st.timbre;
    modeShared_ = st.mode; bypassShared_ = st.bypass; qualityShared_ = st.quality;
    stateCurve_ = st.curve;
    publishCurve(new glide::DrawCurve(st.curve));
    stateDirty_ = true;   // applied on the audio thread at the next process call
    return kResultOk;
}

tresult PLUGIN_API GlideVstProcessor::getState(IBStream* state) {
    ComponentState st;
    st.pitchNorm = pitchNormShared_; st.timbre = timbreShared_;
    st.mode = modeShared_; st.bypass = bypassShared_; st.quality = qualityShared_;
    st.curve = stateCurve_;
    return st.write(state) ? kResultOk : kResultFalse;
}

void GlideVstProcessor::readParameters(ProcessData& data) {
    pitchPts_.clear(); timbrePts_.clear();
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
        case kModeId:
            if (q->getPoint(pc - 1, off, v) == kResultOk && std::isfinite(v)) { newMode_ = v >= 0.5 ? 1 : 0; modeChangeOffset_ = std::max<int32>(0, off); }
            break;
        case kBypassId:
            if (q->getPoint(pc - 1, off, v) == kResultOk && std::isfinite(v)) bypass_ = v >= 0.5;
            break;
        case kQualityId:
            if (q->getPoint(pc - 1, off, v) == kResultOk && std::isfinite(v)) quality_ = v >= 0.5 ? 1 : 0;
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
        pitchLane_.reset(pitchNormShared_.load()); timbreLane_.reset(timbreShared_.load());
    }

    readParameters(data);
    engine_.setBypass(bypass_);
    engine_.setQuality(quality_ ? glide::Quality::Max : glide::Quality::Online);
    engine_.setOffline(offline_);

    const int32 n = data.numSamples;
    if (n <= 0 || data.numInputs < 1 || data.numOutputs < 1) {
        // zero-sample flush: absorb parameter changes without advancing time
        pitchLane_.render(pitchPts_, std::span<double>(), scratch_);
        timbreLane_.render(timbrePts_, std::span<double>(), scratch_);
        if (modeChangeOffset_ >= 0) mode_ = newMode_;
        pitchNormShared_ = pitchLane_.current(); timbreShared_ = timbreLane_.current();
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

    int32 done = 0;
    while (done < n) {
        const int32 m = std::min<int32>(maxBlock_, n - done);
        // automation points of this sub-block (offsets rebased; hosts normally stay within maxBlock)
        subP_.clear(); subT_.clear();
        for (auto& p : pitchPts_) if (p.offset >= done && p.offset < done + m) subP_.push_back({p.offset - done, p.normalized});
        for (auto& p : timbrePts_) if (p.offset >= done && p.offset < done + m) subT_.push_back({p.offset - done, p.normalized});
        pitchLane_.render(subP_, std::span<double>(normBuf_.data(), m), scratch_);
        for (int32 i = 0; i < m; ++i) dawSt_[i] = glide::normalizedToSemitones(normBuf_[i]);
        timbreLane_.render(subT_, std::span<double>(timbreBuf_.data(), m), scratch_);
        glide::TransportInfo trs = tr;
        if (done > 0) trs.ppq = drawClock_.beat();
        drawClock_.render(*activeCurve_, trs, sampleRate_, std::span<double>(drawSt_.data(), m));
        for (int32 i = 0; i < m; ++i) {
            if (modeChangeOffset_ >= 0 && done + i == modeChangeOffset_) mode_ = newMode_;
            cmdSt_[i] = mode_ ? drawSt_[i] : dawSt_[i];   // one curve, never the sum
        }
        lastCmdSt_ = cmdSt_[m - 1];
        AudioBusBuffers& in = data.inputs[0];
        AudioBusBuffers& out = data.outputs[0];
        const int nch = std::min<int32>(std::min<int32>(in.numChannels, out.numChannels), 16);
        if (data.symbolicSampleSize == kSample64) {
            double* ip[16]; double* op[16];
            for (int c = 0; c < nch; ++c) { ip[c] = in.channelBuffers64[c] + done; op[c] = out.channelBuffers64[c] + done; }
            engine_.process<double>(ip, op, nch, m, cmdSt_.data(), timbreBuf_.data());
        } else {
            float* ip[16]; float* op[16];
            for (int c = 0; c < nch; ++c) { ip[c] = in.channelBuffers32[c] + done; op[c] = out.channelBuffers32[c] + done; }
            engine_.process<float>(ip, op, nch, m, cmdSt_.data(), timbreBuf_.data());
        }
        done += m;
    }
    data.outputs[0].silenceFlags = 0;
    pitchNormShared_ = pitchLane_.current();
    timbreShared_ = timbreLane_.current();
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
        const double cur = glide::semitonesToNormalized(lastCmdSt_);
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
