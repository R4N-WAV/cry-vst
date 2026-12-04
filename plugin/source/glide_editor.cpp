#include "glide_editor.h"
#include "glide/pitch_math.h"
#include "glide_ids.h"
#include "glide_vst_controller.h"
#if SMTG_OS_LINUX
#include "base/source/fobject.h"
#include "pluginterfaces/gui/iplugview.h"
#include "vstgui/lib/platform/linux/x11platform.h"
#include "vstgui/lib/platform/platform_x11.h"
#include <vector>
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

using namespace VSTGUI;
using namespace Steinberg;

namespace Glide {

namespace {
constexpr int kW = 820, kH = 560;
const CColor kBg(22, 24, 28), kPanel(32, 35, 41), kGrid(48, 52, 60), kGridStrong(70, 76, 88), kText(220, 224, 230),
    kDim(140, 146, 156), kAccent(255, 170, 60), kAccent2(90, 190, 255), kZero(120, 200, 140);
enum UiTag : int32_t {
    kTagPitchEntry = 1000, kTagMinus, kTagPlus, kTagReset, kTagBeat, kTagPointPitch, kTagCurve, kTagLoop, kTagGrid,
    kTagShape, kTagSnapSt, kTagDelete, kTagResetCurve, kTagRange
};
bool isParamTag(int32_t t) { return t >= 0 && t < 1000; }

std::string fmt(const char* f, double v) { char b[64]; std::snprintf(b, sizeof b, f, v); return b; }
bool parseNumber(std::string s, double& v) {
    for (auto& c : s) if (c == ',') c = '.';
    try { size_t i = 0; v = std::stod(s, &i); return std::isfinite(v); } catch (...) { return false; }
}
const char* shapeName(glide::SegmentShape s) {
    switch (s) { case glide::SegmentShape::Hold: return "Hold"; case glide::SegmentShape::Linear: return "Linear"; default: return "Curved"; }
}
} // namespace


#if SMTG_OS_LINUX
// Maps the host's Steinberg::Linux::IRunLoop (from IPlugFrame) to VSTGUI's IRunLoop,
// as VSTGUI's own VST3Editor does. Without it VSTGUI has no X connection on Linux.
class HostRunLoop : public VSTGUI::IRunLoop, public VSTGUI::AtomicReferenceCounted {
public:
    struct EventHandler : Steinberg::Linux::IEventHandler, public Steinberg::FObject {
        VSTGUI::IEventHandler* handler = nullptr;
        void PLUGIN_API onFDIsSet(Steinberg::Linux::FileDescriptor) override { if (handler) handler->onEvent(); }
        DELEGATE_REFCOUNT(Steinberg::FObject)
        DEFINE_INTERFACES DEF_INTERFACE(Steinberg::Linux::IEventHandler) END_DEFINE_INTERFACES(Steinberg::FObject)
    };
    struct TimerHandler : Steinberg::Linux::ITimerHandler, public Steinberg::FObject {
        VSTGUI::ITimerHandler* handler = nullptr;
        void PLUGIN_API onTimer() override { if (handler) handler->onTimer(); }
        DELEGATE_REFCOUNT(Steinberg::FObject)
        DEFINE_INTERFACES DEF_INTERFACE(Steinberg::Linux::ITimerHandler) END_DEFINE_INTERFACES(Steinberg::FObject)
    };
    explicit HostRunLoop(Steinberg::FUnknown* frame) : runLoop_(frame) {}
    bool valid() const { return runLoop_; }
    bool registerEventHandler(int fd, VSTGUI::IEventHandler* handler) override {
        if (!runLoop_) return false;
        auto h = Steinberg::owned(new EventHandler());
        h->handler = handler;
        if (runLoop_->registerEventHandler(h, fd) != Steinberg::kResultTrue) return false;
        events_.push_back(h);
        return true;
    }
    bool unregisterEventHandler(VSTGUI::IEventHandler* handler) override {
        if (!runLoop_) return false;
        for (auto it = events_.begin(); it != events_.end(); ++it)
            if ((*it)->handler == handler) { runLoop_->unregisterEventHandler(*it); events_.erase(it); return true; }
        return false;
    }
    bool registerTimer(uint64_t interval, VSTGUI::ITimerHandler* handler) override {
        if (!runLoop_) return false;
        auto h = Steinberg::owned(new TimerHandler());
        h->handler = handler;
        if (runLoop_->registerTimer(h, interval) != Steinberg::kResultTrue) return false;
        timers_.push_back(h);
        return true;
    }
    bool unregisterTimer(VSTGUI::ITimerHandler* handler) override {
        if (!runLoop_) return false;
        for (auto it = timers_.begin(); it != timers_.end(); ++it)
            if ((*it)->handler == handler) { runLoop_->unregisterTimer(*it); timers_.erase(it); return true; }
        return false;
    }
private:
    std::vector<Steinberg::IPtr<EventHandler>> events_;
    std::vector<Steinberg::IPtr<TimerHandler>> timers_;
    Steinberg::FUnknownPtr<Steinberg::Linux::IRunLoop> runLoop_;
};
#endif

// ------------------------------------------------------------------------
// The DRAW curve editor.
class CurveView : public CView {
public:
    CurveView(const CRect& r, GlideEditor* ed) : CView(r), ed_(ed) { setWantsFocus(true); }

    int selected = -1;

    void draw(CDrawContext* dc) override {
        const auto& c = ed_->ctrl()->curve();
        const CRect r = getViewSize();
        dc->setDrawMode(kAntiAliasing);
        dc->setFillColor(kPanel);
        dc->drawRect(r, kDrawFilled);
        const double loop = c.loopBeats > 0 ? c.loopBeats : 4.0;
        const double range = ed_->ctrl()->editorRangeSt;
        // grid: snap subdivisions, beats, semitones
        dc->setLineWidth(1);
        if (c.snapBeats > 0 && loop / c.snapBeats <= 256) {
            dc->setFrameColor(kGrid);
            for (double b = 0; b <= loop + 1e-9; b += c.snapBeats) dc->drawLine(CPoint(xOf(b), r.top), CPoint(xOf(b), r.bottom));
        }
        dc->setFrameColor(kGridStrong);
        for (double b = 0; b <= loop + 1e-9; b += 1.0) dc->drawLine(CPoint(xOf(b), r.top), CPoint(xOf(b), r.bottom));
        const int stStep = range > 12 ? 2 : 1;
        for (int s = -int(range); s <= int(range); s += stStep) {
            dc->setFrameColor(s == 0 ? kZero : (s % 12 == 0 ? kGridStrong : kGrid));
            dc->drawLine(CPoint(r.left, yOf(s)), CPoint(r.right, yOf(s)));
        }
        dc->setFont(kNormalFontSmaller);
        dc->setFontColor(kDim);
        for (int s = -int(range); s <= int(range); s += (range > 12 ? 6 : 3))
            dc->drawString(fmt("%+.0f", double(s)).c_str(), CPoint(r.left + 3, yOf(s) - 2));
        for (double b = 0; b < loop - 1e-9; b += 1.0)
            dc->drawString(fmt("%.0f", b + 1).c_str(), CPoint(xOf(b) + 3, r.top + 11));
        // curve
        CDrawContext::PointList pts;
        const int w = int(r.getWidth());
        for (int i = 0; i <= w; i += 2) {
            const double beat = loop * i / std::max(1, w);
            pts.push_back(CPoint(r.left + i, yOf(std::clamp(c.evaluate(beat), -range, range))));
        }
        dc->setFrameColor(kAccent);
        dc->setLineWidth(2);
        for (size_t i = 1; i < pts.size(); ++i) dc->drawLine(pts[i - 1], pts[i]);   // open polyline
        // points
        for (size_t i = 0; i < c.points.size(); ++i) {
            const CPoint p(xOf(c.points[i].beat), yOf(std::clamp(c.points[i].pitch, -range, range)));
            const CRect pr(p.x - 5, p.y - 5, p.x + 5, p.y + 5);
            dc->setFillColor(int(i) == selected ? kAccent : kBg);
            dc->drawEllipse(pr, kDrawFilled);
            dc->setFrameColor(int(i) == selected ? kText : kAccent);
            dc->setLineWidth(1.5);
            dc->drawEllipse(pr, kDrawStroked);
        }
        setDirty(false);
    }

    void onMouseDownEvent(MouseDownEvent& e) override {
        if (auto* f = getFrame()) f->setFocusView(this);
        glide::DrawCurve c = ed_->ctrl()->curve();
        const int hit = hitTest(c, e.mousePosition);
        if (e.buttonState.isRight()) {
            if (hit >= 0) {
                auto& s = c.points[hit].shape;
                s = s == glide::SegmentShape::Hold ? glide::SegmentShape::Linear : s == glide::SegmentShape::Linear ? glide::SegmentShape::Curved : glide::SegmentShape::Hold;
                selected = hit;
                ed_->curveEdited(c, selected);
            }
            e.consumed = true;
            return;
        }
        if (!e.buttonState.isLeft()) return;
        if (hit >= 0 && e.clickCount >= 2) {        // double-click deletes (keep one point)
            if (c.points.size() > 1) { c.points.erase(c.points.begin() + hit); selected = -1; ed_->curveEdited(c, selected); }
            e.consumed = true;
            return;
        }
        if (hit >= 0) {
            selected = hit;
            ed_->selectionChanged(selected);
        } else {
            glide::CurvePoint p;
            p.beat = snapBeat(c, beatOf(e.mousePosition.x), e.modifiers);
            p.pitch = snapPitch(c, pitchOf(e.mousePosition.y), e.modifiers);
            p.shape = glide::SegmentShape::Linear;
            if (c.loopBeats > 0 && p.beat >= c.loopBeats) p.beat = 0;
            c.points.push_back(p);
            c.sanitize();
            selected = findPoint(c, p.beat);
            ed_->curveEdited(c, selected);
        }
        dragging_ = true;
        e.consumed = true;
    }

    void onMouseMoveEvent(MouseMoveEvent& e) override {
        if (!dragging_ || selected < 0) return;
        glide::DrawCurve c = ed_->ctrl()->curve();
        if (selected >= int(c.points.size())) return;
        double b = snapBeat(c, beatOf(e.mousePosition.x), e.modifiers);
        if (c.loopBeats > 0) b = std::clamp(b, 0.0, c.loopBeats - std::max(1e-6, c.snapBeats > 0 ? c.snapBeats : 1e-3));
        // keep ordering: a point cannot pass its neighbours
        const double lo = selected > 0 ? c.points[selected - 1].beat + 1e-6 : 0.0;
        const double hi = selected + 1 < int(c.points.size()) ? c.points[selected + 1].beat - 1e-6 : 1e9;
        c.points[selected].beat = std::clamp(b, lo, hi);
        c.points[selected].pitch = snapPitch(c, pitchOf(e.mousePosition.y), e.modifiers);
        ed_->curveEdited(c, selected);
        e.consumed = true;
    }

    void onMouseUpEvent(MouseUpEvent& e) override { dragging_ = false; e.consumed = true; }

    void onKeyboardEvent(KeyboardEvent& e) override {
        if (e.type != EventType::KeyDown || selected < 0) return;
        if (e.virt == VirtualKey::Delete || e.virt == VirtualKey::Back) {
            glide::DrawCurve c = ed_->ctrl()->curve();
            if (c.points.size() > 1 && selected < int(c.points.size())) {
                c.points.erase(c.points.begin() + selected);
                selected = -1;
                ed_->curveEdited(c, selected);
            }
            e.consumed = true;
        }
    }

private:
    double loop() const { const auto& c = ed_->ctrl()->curve(); return c.loopBeats > 0 ? c.loopBeats : 4.0; }
    double xOf(double beat) const { const CRect r = getViewSize(); return r.left + (beat / loop()) * r.getWidth(); }
    double yOf(double st) const { const CRect r = getViewSize(); const double R = ed_->ctrl()->editorRangeSt; return r.top + (R - st) / (2 * R) * r.getHeight(); }
    double beatOf(double x) const { const CRect r = getViewSize(); return std::max(0.0, (x - r.left) / r.getWidth() * loop()); }
    double pitchOf(double y) const { const CRect r = getViewSize(); const double R = ed_->ctrl()->editorRangeSt; return std::clamp(R - (y - r.top) / r.getHeight() * 2 * R, -24.0, 24.0); }
    static double snapBeat(const glide::DrawCurve& c, double b, const Modifiers& m) {
        if (m.has(ModifierKey::Shift) || c.snapBeats <= 0) return b;   // Shift: free (fine) placement
        return std::round(b / c.snapBeats) * c.snapBeats;
    }
    static double snapPitch(const glide::DrawCurve& c, double p, const Modifiers& m) {
        if (m.has(ModifierKey::Shift) || !c.snapSemitone) return std::round(p * 100.0) / 100.0;
        return std::round(p);
    }
    int hitTest(const glide::DrawCurve& c, const CPoint& p) const {
        const double R = ed_->ctrl()->editorRangeSt;
        for (size_t i = 0; i < c.points.size(); ++i) {
            const double dx = xOf(c.points[i].beat) - p.x, dy = yOf(std::clamp(c.points[i].pitch, -R, R)) - p.y;
            if (dx * dx + dy * dy <= 49) return int(i);
        }
        return -1;
    }
    static int findPoint(const glide::DrawCurve& c, double beat) {
        for (size_t i = 0; i < c.points.size(); ++i) if (std::abs(c.points[i].beat - beat) < 1e-9) return int(i);
        return -1;
    }
    GlideEditor* ed_;
    bool dragging_ = false;
};

// ------------------------------------------------------------------------
static CTextLabel* label(CViewContainer* parent, const CRect& r, const char* text, CFontRef font = kNormalFont, CColor col = kText,
                         CHoriTxtAlign align = kLeftText) {
    auto* l = new CTextLabel(r, text);
    l->setFont(font);
    l->setFontColor(col);
    l->setBackColor(CColor(0, 0, 0, 0));
    l->setStyle(CParamDisplay::kNoFrame);
    l->setHoriAlign(align);
    parent->addView(l);
    return l;
}

static CTextEdit* edit(CViewContainer* parent, const CRect& r, IControlListener* l, int32_t tag, const char* text) {
    auto* e = new CTextEdit(r, l, tag, text);
    e->setFont(kNormalFont);
    e->setFontColor(kText);
    e->setBackColor(kBg);
    e->setFrameColor(kGridStrong);
    e->setHoriAlign(kCenterText);
    parent->addView(e);
    return e;
}

static CTextButton* button(CViewContainer* parent, const CRect& r, IControlListener* l, int32_t tag, const char* title,
                           CTextButton::Style style = CTextButton::kKickStyle) {
    auto* b = new CTextButton(r, l, tag, title, style);
    b->setFont(kNormalFontSmall);
    b->setTextColor(kText);
    b->setTextColorHighlighted(kBg);
    b->setFrameColor(kGridStrong);
    b->setGradient(VSTGUI::owned(CGradient::create(0, 1, kPanel, kPanel)));
    b->setGradientHighlighted(VSTGUI::owned(CGradient::create(0, 1, kAccent, kAccent)));
    b->setRoundRadius(3);
    parent->addView(b);
    return b;
}

static CSegmentButton* segments(CViewContainer* parent, const CRect& r, IControlListener* l, int32_t tag, std::initializer_list<const char*> names) {
    auto* s = new CSegmentButton(r, l, tag);
    for (auto* n : names) { CSegmentButton::Segment seg; seg.name = n; s->addSegment(seg); }
    s->setSelectionMode(CSegmentButton::SelectionMode::kSingle);
    s->setFont(kNormalFontSmall);
    s->setTextColor(kText);
    s->setTextColorHighlighted(kBg);
    s->setFrameColor(kGridStrong);
    s->setGradient(VSTGUI::owned(CGradient::create(0, 1, kPanel, kPanel)));
    s->setGradientHighlighted(VSTGUI::owned(CGradient::create(0, 1, kAccent, kAccent)));
    parent->addView(s);
    return s;
}

static CSlider* slider(CViewContainer* parent, const CRect& r, IControlListener* l, int32_t tag, CColor value) {
    auto* s = new CSlider(r, l, tag, int32_t(r.left), int32_t(r.right), nullptr, nullptr);
    s->setDrawStyle(CSlider::kDrawFrame | CSlider::kDrawBack | CSlider::kDrawValue | CSlider::kDrawValueFromCenter * (tag == kPitchId));
    s->setFrameColor(kGridStrong);
    s->setBackColor(kBg);
    s->setValueColor(value);
    s->setZoomFactor(12.f);   // modifier-drag: fine adjustment
    parent->addView(s);
    return s;
}

GlideEditor::GlideEditor(GlideVstController* controller)
: VSTGUIEditor(controller), controller_(controller) {
    ViewRect vr(0, 0, kW, kH);
    setRect(vr);
}

GlideEditor::~GlideEditor() { controller_->onCurveReplaced = nullptr; }

bool PLUGIN_API GlideEditor::open(void* parent, const PlatformType& platformType) {
    if (frame) return false;
    frame = new CFrame(CRect(0, 0, kW, kH), this);
    frame->setBackgroundColor(kBg);

    label(frame, CRect(16, 10, 140, 40), "GLIDE", kNormalFontBig, kAccent);
    label(frame, CRect(96, 16, 220, 36), "prototype", kNormalFontSmall, kDim);
    label(frame, CRect(232, 14, 280, 36), "Source", kNormalFontSmall, kDim);
    mode_ = segments(frame, CRect(280, 12, 420, 38), this, kModeId, {"DAW", "DRAW"});
    label(frame, CRect(436, 14, 490, 36), "Playback", kNormalFontSmall, kDim);
    quality_ = segments(frame, CRect(492, 12, 690, 38), this, kQualityId, {"Online", "Max audition"});
    bypass_ = button(frame, CRect(704, 12, 804, 38), this, kBypassId, "Bypass", CTextButton::kOnOffStyle);

    // performance panel
    label(frame, CRect(16, 52, 200, 70), "PITCH (applied)", kNormalFontSmall, kDim);
    readout_ = label(frame, CRect(16, 70, 300, 120), "0.00 st", kNormalFontVeryBig, kText);
    hostLane_ = label(frame, CRect(16, 120, 400, 138), "Host lane 50.00 %", kNormalFontSmall, kDim);
    label(frame, CRect(300, 74, 400, 92), "Enter pitch / point", kNormalFontSmall, kDim);
    pitchEntry_ = edit(frame, CRect(300, 92, 400, 116), this, kTagPitchEntry, "0.00 st");
    pitchSlider_ = slider(frame, CRect(16, 146, 400, 168), this, kPitchId, kAccent);
    button(frame, CRect(16, 176, 76, 198), this, kTagMinus, "-1 st");
    button(frame, CRect(82, 176, 142, 198), this, kTagPlus, "+1 st");
    button(frame, CRect(148, 176, 238, 198), this, kTagReset, "Reset 0");
    label(frame, CRect(246, 178, 404, 196), "drag+Ctrl/Shift: fine", kNormalFontSmaller, kDim);

    // timbre panel
    label(frame, CRect(430, 52, 804, 70), "TIMBRE", kNormalFontSmall, kDim);
    timbreLabel_ = label(frame, CRect(430, 74, 804, 100), "Sampled", kNormalFontBig, kText);
    timbreSlider_ = slider(frame, CRect(430, 146, 804, 168), this, kTimbreId, kAccent2);
    label(frame, CRect(430, 172, 600, 190), "Sampled", kNormalFontSmall, kDim);
    label(frame, CRect(600, 172, 804, 190), "Natural (experimental)", kNormalFontSmall, kDim, kRightText);
    status_ = label(frame, CRect(430, 110, 804, 140), "", kNormalFontSmall, kDim);

    // DRAW panel
    label(frame, CRect(16, 212, 400, 230), "DRAW curve  (click: add, drag: move, double-click/Del: delete, right-click: shape)", kNormalFontSmaller, kDim);
    button(frame, CRect(704, 210, 804, 230), this, kTagRange, "Range +/-12/24");
    curveView_ = new CurveView(CRect(16, 236, 804, 470), this);
    frame->addView(curveView_);

    const int y = 482, h = 24;
    label(frame, CRect(16, y - 2, 56, y + 22), "Beat", kNormalFontSmall, kDim);
    fBeat_ = edit(frame, CRect(54, y, 124, y + h), this, kTagBeat, "");
    label(frame, CRect(132, y - 2, 172, y + 22), "Pitch", kNormalFontSmall, kDim);
    fPitch_ = edit(frame, CRect(172, y, 262, y + h), this, kTagPointPitch, "");
    fShape_ = button(frame, CRect(270, y, 350, y + h), this, kTagShape, "Linear");
    label(frame, CRect(358, y - 2, 398, y + 22), "Curve", kNormalFontSmall, kDim);
    fCurve_ = edit(frame, CRect(398, y, 448, y + h), this, kTagCurve, "");
    button(frame, CRect(456, y, 520, y + h), this, kTagDelete, "Delete");
    label(frame, CRect(16, 516, 56, 540), "Loop", kNormalFontSmall, kDim);
    fLoop_ = edit(frame, CRect(54, 518, 124, 542), this, kTagLoop, "");
    label(frame, CRect(132, 516, 172, 540), "Grid", kNormalFontSmall, kDim);
    fGrid_ = edit(frame, CRect(172, 518, 262, 542), this, kTagGrid, "");
    fSnapSt_ = button(frame, CRect(270, 518, 380, 542), this, kTagSnapSt, "Semitone snap", CTextButton::kOnOffStyle);
    button(frame, CRect(388, 518, 488, 542), this, kTagResetCurve, "Reset curve");
    label(frame, CRect(500, 482, 804, 540), "Beats are quarter notes, loop anchored at project beat 0.\nShift: free placement. Snap is an editing aid only.", kNormalFontSmaller, kDim);

    controller_->onCurveReplaced = [this] { selected_ = -1; if (curveView_) { curveView_->selected = -1; curveView_->invalid(); } refreshSelectionFields(); };
#if SMTG_OS_LINUX
    // Linux: VSTGUI needs the host's run loop (taken from IPlugFrame) or it has no X connection.
    X11::FrameConfig x11config;
    auto rl = VSTGUI::makeOwned<HostRunLoop>(plugFrame);
    if (!rl->valid()) { frame->forget(); frame = nullptr; return false; }   // host offers no IRunLoop
    x11config.runLoop = rl;
    frame->open(parent, platformType, &x11config);
#else
    frame->open(parent, platformType);
#endif
    timer_ = makeOwned<CVSTGUITimer>([this](CVSTGUITimer*) { refresh(); }, 30);
    refresh();
    refreshSelectionFields();
    return true;
}

void PLUGIN_API GlideEditor::close() {
    timer_ = nullptr;
    controller_->onCurveReplaced = nullptr;
    if (frame) {
        frame->forget();
        frame = nullptr;
    }
    curveView_ = nullptr;
}

// Only real parameters produce host gestures; UI-only controls never do.
void GlideEditor::beginEdit(VSTGUI_INT32 index) { if (isParamTag(index)) VSTGUIEditor::beginEdit(index); }
void GlideEditor::endEdit(VSTGUI_INT32 index) { if (isParamTag(index)) VSTGUIEditor::endEdit(index); }

void GlideEditor::refresh() {
    if (!frame) return;
    const bool draw = controller_->getParamNormalized(kModeId) >= 0.5;
    const double applied = glide::normalizedToSemitones(controller_->getParamNormalized(draw ? kCurrentPitchId : kPitchId));
    readout_->setText(formatSemitones(applied).c_str());
    const double u = controller_->getParamNormalized(kPitchId);
    hostLane_->setText(fmt("Host lane %.2f %%  (DAW Pitch ", u * 100.0) + formatSemitones(glide::normalizedToSemitones(u)) + ")");
    auto sync = [&](CControl* c, Vst::ParamID id) {
        const float v = float(controller_->getParamNormalized(id));
        if (c && !c->isEditing() && std::abs(c->getValueNormalized() - v) > 1e-7f) {
            c->setValueNormalized(v);
            if (dynamic_cast<CSegmentButton*>(c)) {   // segment highlight only updates in valueChanged()
                syncing_ = true;
                c->valueChanged();
                syncing_ = false;
            }
            c->invalid();
        }
    };
    if (pitchEntry_ && !pitchEntry_->getPlatformTextEdit()) {   // follow the host lane unless the user is typing
        const auto txt = formatSemitones(glide::normalizedToSemitones(u));
        if (pitchEntry_->getText() != txt.c_str()) pitchEntry_->setText(txt.c_str());
    }
    sync(pitchSlider_, kPitchId);
    sync(timbreSlider_, kTimbreId);
    sync(mode_, kModeId);
    sync(quality_, kQualityId);
    sync(bypass_, kBypassId);
    const double t = controller_->getParamNormalized(kTimbreId);
    timbreLabel_->setText(t < 0.005 ? "Sampled" : (t > 0.995 ? "Natural" : fmt("%.0f%% Natural", t * 100)).c_str());
    const int st = int(std::lround(controller_->getParamNormalized(kStatusId) * ((1 << kStatusBitsCount) - 1)));
    std::string s;
    if (st & kStatusOffline) s += "OFFLINE EXPORT: Max forced. ";
    else if (st & kStatusMax) s += "Max audition (= export kernel). ";
    else s += "Online playback. ";
    if (st & kStatusOverload) s += "CPU OVERLOAD! ";
    if (draw && (st & kStatusStopped)) s += "DRAW holding (stopped). ";
    if (draw && (st & kStatusLocalClock)) s += "DRAW local clock (no host position). ";
    readout_->setFontColor(draw ? kAccent : kText);
    status_->setText(s.c_str());
    if (curveView_ && draw) curveView_->invalid();
}

void GlideEditor::refreshSelectionFields() {
    if (!frame) return;
    const auto& c = controller_->curve();
    fLoop_->setText(fmt("%.3g", c.loopBeats).c_str());
    fGrid_->setText(fmt("%.4g", c.snapBeats).c_str());
    fSnapSt_->setValue(c.snapSemitone ? 1.f : 0.f);
    if (selected_ >= 0 && selected_ < int(c.points.size())) {
        const auto& p = c.points[selected_];
        fBeat_->setText(fmt("%.4f", p.beat).c_str());
        fPitch_->setText(formatSemitones(p.pitch).c_str());
        fCurve_->setText(fmt("%.2f", p.curve).c_str());
        fShape_->setTitle(shapeName(p.shape));
    } else {
        fBeat_->setText("");
        fPitch_->setText("");
        fCurve_->setText("");
        fShape_->setTitle("-");
    }
    frame->invalid();
}

void GlideEditor::curveEdited(const glide::DrawCurve& c, int selected) {
    double beat = selected >= 0 && selected < int(c.points.size()) ? c.points[selected].beat : -1;
    controller_->setCurve(c);
    // re-find selection after sanitize (sorting)
    selected_ = -1;
    const auto& cc = controller_->curve();
    for (size_t i = 0; i < cc.points.size(); ++i) if (std::abs(cc.points[i].beat - beat) < 1e-9) selected_ = int(i);
    if (curveView_) { curveView_->selected = selected_; curveView_->invalid(); }
    refreshSelectionFields();
}

void GlideEditor::selectionChanged(int selected) {
    selected_ = selected;
    if (curveView_) curveView_->invalid();
    refreshSelectionFields();
}

void GlideEditor::applyPointField(int tag, const std::string& text) {
    glide::DrawCurve c = controller_->curve();
    double v = 0;
    switch (tag) {
    case kTagLoop: if (parseNumber(text, v) && v > 0 && v <= 4096) { c.loopBeats = v; for (auto& p : c.points) if (p.beat >= v) p.beat = std::fmod(p.beat, v); } break;
    case kTagGrid: if (parseNumber(text, v) && v >= 0 && v <= 64) c.snapBeats = v; break;
    default:
        if (selected_ < 0 || selected_ >= int(c.points.size())) { refreshSelectionFields(); return; }
        if (tag == kTagBeat && parseNumber(text, v) && v >= 0 && (c.loopBeats <= 0 || v < c.loopBeats)) c.points[selected_].beat = v;
        if (tag == kTagPointPitch && parseSemitones(text, v)) c.points[selected_].pitch = v;
        if (tag == kTagCurve && parseNumber(text, v)) c.points[selected_].curve = std::clamp(v, 0.0, 1.0);
        break;
    }
    curveEdited(c, selected_ >= 0 && selected_ < int(c.points.size()) ? selected_ : -1);
}

void GlideEditor::valueChanged(CControl* control) {
    if (syncing_) return;   // display update from the parameter, not a user edit
    const int32_t tag = control->getTag();
    if (isParamTag(tag)) {
        // begin/endEdit arrive from the control itself; this is the perform step
        const double v = control->getValueNormalized();
        controller_->setParamNormalized(tag, v);
        controller_->performEdit(tag, v);
        refresh();
        return;
    }
    auto text = [&]() { return std::string(static_cast<CTextEdit*>(control)->getText().getString()); };
    switch (tag) {
    case kTagPitchEntry: {
        double st;
        if (parseSemitones(text(), st)) {
            if (controller_->getParamNormalized(kModeId) >= 0.5 && selected_ >= 0) applyPointField(kTagPointPitch, text());
            else controller_->editParam(kPitchId, glide::semitonesToNormalized(st));
        }
        pitchEntry_->setText(formatSemitones(glide::normalizedToSemitones(controller_->getParamNormalized(kPitchId))).c_str());
        break;
    }
    case kTagMinus: case kTagPlus: case kTagReset:
        if (control->getValue() > 0.5f) {
            double st = glide::normalizedToSemitones(controller_->getParamNormalized(kPitchId));
            st = tag == kTagReset ? 0.0 : std::round(st) + (tag == kTagPlus ? 1.0 : -1.0);
            controller_->editParam(kPitchId, glide::semitonesToNormalized(std::clamp(st, -24.0, 24.0)));
        }
        break;
    case kTagBeat: case kTagPointPitch: case kTagCurve: case kTagLoop: case kTagGrid:
        applyPointField(tag, text());
        break;
    case kTagShape:
        if (control->getValue() > 0.5f && selected_ >= 0) {
            glide::DrawCurve c = controller_->curve();
            if (selected_ < int(c.points.size())) {
                auto& s = c.points[selected_].shape;
                s = s == glide::SegmentShape::Hold ? glide::SegmentShape::Linear : s == glide::SegmentShape::Linear ? glide::SegmentShape::Curved : glide::SegmentShape::Hold;
                curveEdited(c, selected_);
            }
        }
        break;
    case kTagSnapSt: {
        glide::DrawCurve c = controller_->curve();
        c.snapSemitone = control->getValue() > 0.5f;
        curveEdited(c, selected_);
        break;
    }
    case kTagDelete:
        if (control->getValue() > 0.5f && selected_ >= 0) {
            glide::DrawCurve c = controller_->curve();
            if (c.points.size() > 1 && selected_ < int(c.points.size())) { c.points.erase(c.points.begin() + selected_); selected_ = -1; curveEdited(c, -1); }
        }
        break;
    case kTagResetCurve:
        if (control->getValue() > 0.5f) { selected_ = -1; curveEdited(glide::DrawCurve::defaultCurve(), -1); }
        break;
    case kTagRange:
        if (control->getValue() > 0.5f) {
            controller_->editorRangeSt = controller_->editorRangeSt > 12 ? 12 : 24;
            if (curveView_) curveView_->invalid();
        }
        break;
    default: break;
    }
}

} // namespace Glide
