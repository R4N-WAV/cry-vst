#include "cry_editor.h"
#include "cry_layout.h"
#include "cry_theme.h"
#include "glide_ids.h"
#include "glide_vst_controller.h"
#include "pluginterfaces/vst/ivstcontextmenu.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#if SMTG_OS_LINUX
#include "base/source/fobject.h"
#include "pluginterfaces/gui/iplugview.h"
#include "vstgui/lib/platform/linux/x11platform.h"
#include "vstgui/lib/platform/platform_x11.h"
#include <vector>
#endif
#include "vstgui/lib/platform/iplatformbitmap.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <string>

using namespace VSTGUI;
using namespace Steinberg;
using Steinberg::Vst::ParamID;

namespace Glide {

namespace {

constexpr double kScale = 2.0;   // the bitmaps are rendered at 2x the logical size

CRect logicalRect(const int r[4]) { return CRect(r[0], r[1], r[2], r[3]); }

SharedPointer<CBitmap> loadBitmap(const std::string& name) {
    auto b = makeOwned<CBitmap>(CResourceDescription(name.c_str()));
    if (!b->isLoaded()) return nullptr;
    if (auto pb = b->getPlatformBitmap()) pb->setScaleFactor(kScale);
    return b;
}

bool isPopupGesture(const MouseDownEvent& e) {
    // right button everywhere; physical Control + left is the macOS secondary click (VSTGUI calls that
    // key Super on macOS; its ModifierKey::Control is Command there)
    return e.buttonState.isRight() || (SMTG_OS_MACOS && e.buttonState.isLeft() && e.modifiers.has(ModifierKey::Super));
}

// A control drawn as one frame of a sprite sheet (frames left to right, then top to bottom).
// Every control routes the popup gesture to the editor before anything else happens and
// swallows the matching move/up events, so a right-click never starts a drag or a toggle.
class SpriteControl : public CControl {
public:
    SpriteControl(const CRect& r, CryEditor* ed, int32_t tag, int frames, int cols)
    : CControl(r, ed, tag), ed_(ed), frames_(frames), cols_(cols) {}
    void setSheet(SharedPointer<CBitmap> s) { sheet_ = std::move(s); invalid(); }
    virtual int frameIndex() const = 0;
    void draw(CDrawContext* dc) override {
        const CRect r = getViewSize();
        if (sheet_) {
            const int i = std::clamp(frameIndex(), 0, frames_ - 1);
            sheet_->draw(dc, r, CPoint((i % cols_) * r.getWidth(), (i / cols_) * r.getHeight()));
        }
        setDirty(false);
    }
    // the exact (double) value as the controller holds it; the float CControl value is for drawing only
    double exact() const { return ed_->paramNormalized(ParamID(getTag())); }
protected:
    bool popupFirst(MouseDownEvent& e) {
        if (!isPopupGesture(e)) return false;
        ed_->openContextMenu(this, e.mousePosition);
        e.consumed = true;
        e.ignoreFollowUpMoveAndUpEvents(true);
        return true;
    }
    CryEditor* ed_;
    SharedPointer<CBitmap> sheet_;
    int frames_, cols_;
};

// Relative drag with event-rate independent acceleration and a kept fractional residual.
// Returns units to move (positive = up) for this event; `fine` and `coarse` are absolute gains.
class DragAccel {
public:
    void start(CCoord y) { lastY_ = y; residual_ = 0.0; lastDir_ = 0; last_ = std::chrono::steady_clock::now(); }
    int step(CCoord y, double unitPerPx, double maxGain, bool accelerate) {
        const auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - last_).count();
        last_ = now;
        dt = std::clamp(dt, 0.002, 0.1);            // clamp outlier event times
        const double dy = lastY_ - y;                // up = positive
        lastY_ = y;
        if (dy == 0.0) return 0;
        const int dir = dy > 0 ? 1 : -1;
        if (dir != lastDir_) { residual_ = 0.0; lastDir_ = dir; }   // reversal: no carried fraction
        double g = 1.0;
        if (accelerate) {                            // physical speed in logical px per second
            const double v = std::abs(dy) / dt;
            g = std::clamp(1.0 + (v - 150.0) / 1350.0 * (maxGain - 1.0), 1.0, maxGain);
        }
        residual_ += dy * unitPerPx * g;
        const int whole = int(residual_);            // truncates toward zero
        residual_ -= whole;
        return whole;
    }
    void hitEdge() { residual_ = 0.0; }
private:
    CCoord lastY_ = 0;
    double residual_ = 0.0;
    int lastDir_ = 0;
    std::chrono::steady_clock::time_point last_;
};

// PITCH: integer cents in the editor (the parameter itself stays continuous).
//   drag: 1 cent per pixel when moving slowly, accelerating with physical speed to 12 cents/px;
//         Shift: coarse 10 cents/px; Ctrl/Alt: exactly 1 cent/px, no acceleration.
//   wheel: 10 cents per notch (Shift 1 st, Ctrl/Alt 1 cent). Keys (after a click): Up/Down 1 cent,
//   Shift+Up/Down 10 cents, PageUp/PageDown 1 st, Home or 0: 0 st. Double-click: 0 st.
class KnobControl : public SpriteControl {
public:
    KnobControl(const CRect& r, CryEditor* ed, int32_t tag)
    : SpriteControl(r, ed, tag, Cry::Layout::kKnobFrames, Cry::Layout::kKnobCols) { setDefaultValue(0.5f); setWantsFocus(true); }
    int frameIndex() const override { return int(std::lround(getValueNormalized() * (frames_ - 1))); }
    CLASS_METHODS(KnobControl, CControl)

    static int centsOf(double norm) { return int(std::lround((std::clamp(norm, 0.0, 1.0) * 24.0 - 12.0) * 100.0)); }
    static double normOf(int cents) { return (double(std::clamp(cents, -1200, 1200)) + 1200.0) / 2400.0; }

    bool hit(const CPoint& p) const {
        const CPoint c(Cry::Layout::kKnobCenter[0], Cry::Layout::kKnobCenter[1]);
        const double dx = p.x - c.x, dy = p.y - c.y, r = Cry::Layout::kKnobRadius + 4;
        return dx * dx + dy * dy <= r * r;
    }
    void set(int cents) {
        cents = std::clamp(cents, -1200, 1200);
        if (cents == cur_) return;
        cur_ = cents;
        const double n = normOf(cents);
        ed_->perform(ParamID(getTag()), n);
        setValueNormalized(float(n));
        invalid();
    }
    void onMouseDownEvent(MouseDownEvent& e) override {
        if (!hit(e.mousePosition)) return;
        if (popupFirst(e)) return;
        if (!e.buttonState.isLeft()) return;
        if (auto f = getFrame()) f->setFocusView(this);
        if (e.clickCount >= 2) {
            ed_->beginGesture(ParamID(getTag())); cur_ = centsOf(exact()); set(0); ed_->endGesture(ParamID(getTag()));
            e.consumed = true;
            e.ignoreFollowUpMoveAndUpEvents(true);
            return;
        }
        ed_->beginGesture(ParamID(getTag()));
        cur_ = centsOf(exact());
        dragging_ = true;
        drag_.start(e.mousePosition.y);
        e.consumed = true;
    }
    void onMouseMoveEvent(MouseMoveEvent& e) override {
        if (!dragging_) return;
        const bool coarse = e.modifiers.has(ModifierKey::Shift);
        const bool precise = e.modifiers.has(ModifierKey::Control) || e.modifiers.has(ModifierKey::Alt);
        const int d = drag_.step(e.mousePosition.y, coarse ? 10.0 : 1.0, 12.0, !coarse && !precise);
        if (d != 0) {
            const int want = cur_ + d;
            if (want < -1200 || want > 1200) drag_.hitEdge();
            set(want);
        }
        e.consumed = true;
    }
    void onMouseUpEvent(MouseUpEvent& e) override {
        if (dragging_) { dragging_ = false; ed_->endGesture(ParamID(getTag())); }
        e.consumed = true;
    }
    void onMouseCancelEvent(MouseCancelEvent& e) override {
        if (dragging_) { dragging_ = false; ed_->endGesture(ParamID(getTag())); }
        e.consumed = true;
    }
    void onMouseWheelEvent(MouseWheelEvent& e) override {
        if (!hit(e.mousePosition) || e.deltaY == 0) return;
        const int step = e.modifiers.has(ModifierKey::Shift) ? 100
                       : (e.modifiers.has(ModifierKey::Control) || e.modifiers.has(ModifierKey::Alt)) ? 1 : 10;
        ed_->beginGesture(ParamID(getTag()));
        cur_ = centsOf(exact());
        set(cur_ + (e.deltaY > 0 ? step : -step));
        ed_->endGesture(ParamID(getTag()));
        e.consumed = true;
    }
    void onKeyboardEvent(KeyboardEvent& e) override {
        if (e.type != EventType::KeyDown) return;
        int d = 0; bool zero = false;
        const bool sh = e.modifiers.has(ModifierKey::Shift);
        switch (e.virt) {
        case VirtualKey::Up: case VirtualKey::Right: d = sh ? 10 : 1; break;
        case VirtualKey::Down: case VirtualKey::Left: d = sh ? -10 : -1; break;
        case VirtualKey::PageUp: d = 100; break;
        case VirtualKey::PageDown: d = -100; break;
        case VirtualKey::Home: zero = true; break;
        default: if (e.character == '0') zero = true; break;
        }
        if (!d && !zero) return;
        ed_->beginGesture(ParamID(getTag()));
        cur_ = centsOf(exact());
        set(zero ? 0 : cur_ + d);
        ed_->endGesture(ParamID(getTag()));
        e.consumed = true;
    }
private:
    bool dragging_ = false;
    int cur_ = 0;
    DragAccel drag_;
};

// MIX trim screw: 0..100 % in 0.1 % steps; -65 deg (dry) .. +65 deg (wet). Invisible hit target
// larger than the visible head. Drag: 0.5 %/px (Ctrl/Alt 0.1 %/px, Shift 2 %/px); wheel 1 %
// (Shift 10 %, Ctrl/Alt 0.1 %); double-click: 100 % (default).
class ScrewControl : public SpriteControl {
public:
    ScrewControl(const CRect& r, CryEditor* ed, int32_t tag)
    : SpriteControl(r, ed, tag, Cry::Layout::kMixFrames, Cry::Layout::kMixCols) { setDefaultValue(1.f); setWantsFocus(true); }
    int frameIndex() const override { return int(std::lround(getValueNormalized() * (frames_ - 1))); }
    CLASS_METHODS(ScrewControl, CControl)
    static int permilleOf(double norm) { return int(std::lround(std::clamp(norm, 0.0, 1.0) * 1000.0)); }
    bool hit(const CPoint& p) const {
        const double dx = p.x - Cry::Layout::kMixCenter[0], dy = p.y - Cry::Layout::kMixCenter[1], r = Cry::Layout::kMixHitRadius;
        return dx * dx + dy * dy <= r * r;
    }
    void set(int pm) {
        pm = std::clamp(pm, 0, 1000);
        if (pm == cur_) return;
        cur_ = pm;
        const double n = pm / 1000.0;
        ed_->perform(ParamID(getTag()), n);
        setValueNormalized(float(n));
        invalid();
    }
    void onMouseDownEvent(MouseDownEvent& e) override {
        if (!hit(e.mousePosition)) return;
        if (popupFirst(e)) return;
        if (!e.buttonState.isLeft()) return;
        if (auto f = getFrame()) f->setFocusView(this);
        ed_->beginGesture(ParamID(getTag()));
        cur_ = permilleOf(exact());
        if (e.clickCount >= 2) {
            set(1000); ed_->endGesture(ParamID(getTag()));
            e.consumed = true; e.ignoreFollowUpMoveAndUpEvents(true);
            return;
        }
        dragging_ = true;
        drag_.start(e.mousePosition.y);
        e.consumed = true;
    }
    void onMouseMoveEvent(MouseMoveEvent& e) override {
        if (!dragging_) return;
        const bool coarse = e.modifiers.has(ModifierKey::Shift);
        const bool precise = e.modifiers.has(ModifierKey::Control) || e.modifiers.has(ModifierKey::Alt);
        const int d = drag_.step(e.mousePosition.y, precise ? 1.0 : (coarse ? 20.0 : 5.0), 1.0, false);
        if (d) { const int want = cur_ + d; if (want < 0 || want > 1000) drag_.hitEdge(); set(want); }
        e.consumed = true;
    }
    void onMouseUpEvent(MouseUpEvent& e) override { if (dragging_) { dragging_ = false; ed_->endGesture(ParamID(getTag())); } e.consumed = true; }
    void onMouseCancelEvent(MouseCancelEvent& e) override { if (dragging_) { dragging_ = false; ed_->endGesture(ParamID(getTag())); } e.consumed = true; }
    void onMouseWheelEvent(MouseWheelEvent& e) override {
        if (!hit(e.mousePosition) || e.deltaY == 0) return;
        const int step = e.modifiers.has(ModifierKey::Shift) ? 100 : (e.modifiers.has(ModifierKey::Control) || e.modifiers.has(ModifierKey::Alt)) ? 1 : 10;
        ed_->beginGesture(ParamID(getTag()));
        cur_ = permilleOf(exact());
        set(cur_ + (e.deltaY > 0 ? step : -step));
        ed_->endGesture(ParamID(getTag()));
        e.consumed = true;
    }
    void onKeyboardEvent(KeyboardEvent& e) override {
        if (e.type != EventType::KeyDown) return;
        int d = 0;
        switch (e.virt) {
        case VirtualKey::Up: case VirtualKey::Right: d = e.modifiers.has(ModifierKey::Shift) ? 100 : 10; break;
        case VirtualKey::Down: case VirtualKey::Left: d = e.modifiers.has(ModifierKey::Shift) ? -100 : -10; break;
        default: return;
        }
        ed_->beginGesture(ParamID(getTag())); cur_ = permilleOf(exact()); set(cur_ + d); ed_->endGesture(ParamID(getTag()));
        e.consumed = true;
    }
private:
    bool dragging_ = false;
    int cur_ = 1000;
    DragAccel drag_;
};

// IN/OUT button and FORMANT toggle: two frames, a left click flips the value.
class ToggleControl : public SpriteControl {
public:
    ToggleControl(const CRect& r, CryEditor* ed, int32_t tag) : SpriteControl(r, ed, tag, 2, 2) {}
    int frameIndex() const override { return getValueNormalized() >= 0.5f ? 1 : 0; }
    CLASS_METHODS(ToggleControl, CControl)
    void onMouseDownEvent(MouseDownEvent& e) override {
        if (popupFirst(e)) return;
        if (!e.buttonState.isLeft()) return;
        const double n = exact() >= 0.5 ? 0.0 : 1.0;
        ed_->beginGesture(ParamID(getTag()));
        ed_->perform(ParamID(getTag()), n);
        ed_->endGesture(ParamID(getTag()));
        setValueNormalized(float(n));
        valueChanged();   // the editor's listener handles UI-only side effects (theme switch)
        invalid();
        e.consumed = true;
        e.ignoreFollowUpMoveAndUpEvents(true);
    }
};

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

CryEditor::CryEditor(GlideVstController* controller) : VSTGUIEditor(controller), controller_(controller) {
    Steinberg::ViewRect vr(0, 0, Cry::Layout::kWidth, Cry::Layout::kHeight);
    setRect(vr);
}

CryEditor::~CryEditor() = default;

tresult PLUGIN_API CryEditor::queryInterface(const TUID iid, void** obj) {
    QUERY_INTERFACE(iid, obj, Vst::IParameterFinder::iid, Vst::IParameterFinder)
    return VSTGUIEditor::queryInterface(iid, obj);
}

bool PLUGIN_API CryEditor::open(void* parent, const PlatformType& platformType) {
    if (frame) return false;
    frame = new CFrame(CRect(0, 0, Cry::Layout::kWidth, Cry::Layout::kHeight), this);
    frame->setBackgroundColor(CColor(28, 52, 120));
    knob_ = new KnobControl(logicalRect(Cry::Layout::kKnobRect), this, kPitchId);
    inout_ = new ToggleControl(logicalRect(Cry::Layout::kInoutRect), this, kBypassId);
    switch_ = new ToggleControl(logicalRect(Cry::Layout::kSwitchRect), this, kTimbreId);
    mix_ = new ScrewControl(logicalRect(Cry::Layout::kMixRect), this, kMixId);
    for (auto* c : {knob_, inout_, switch_, mix_}) frame->addView(c);
    knob_->setTooltipText(nullptr);
    theme_ = -1;
    loadTheme(controller_->theme());
    frame->registerKeyboardHook(this);
#if SMTG_OS_LINUX
    // Linux: VSTGUI needs the host's run loop (taken from IPlugFrame) or it has no X connection.
    X11::FrameConfig x11config;
    auto rl = VSTGUI::makeOwned<HostRunLoop>(plugFrame);
    if (!rl->valid()) { frame->forget(); frame = nullptr; return false; }
    x11config.runLoop = rl;
    frame->open(parent, platformType, &x11config);
#else
    frame->open(parent, platformType);
#endif
    timer_ = makeOwned<CVSTGUITimer>([this](CVSTGUITimer*) { refresh(); }, 30);
    refresh();
    return true;
}

void PLUGIN_API CryEditor::close() {
    timer_ = nullptr;
    if (frame) {
        if (textEdit_) { frame->removeView(textEdit_); textEdit_ = nullptr; }
        frame->unregisterKeyboardHook(this);
        frame->forget();
        frame = nullptr;
    }
    knob_ = inout_ = switch_ = mix_ = nullptr;
}

void CryEditor::loadTheme(int theme) {
    if (!frame || theme == theme_) return;
    theme_ = theme;
    const std::string t = Cry::themeName(theme);
    if (auto bg = loadBitmap("bg_" + t + ".png")) frame->setBackground(bg);
    static_cast<SpriteControl*>(knob_)->setSheet(loadBitmap("knob_" + t + ".png"));
    static_cast<SpriteControl*>(inout_)->setSheet(loadBitmap("inout_" + t + ".png"));
    static_cast<SpriteControl*>(switch_)->setSheet(loadBitmap("switch_" + t + ".png"));
    static_cast<SpriteControl*>(mix_)->setSheet(loadBitmap("mix_" + t + ".png"));
    frame->invalid();
}

void CryEditor::refresh() {
    if (!frame) return;
    if (controller_->theme() != theme_) loadTheme(controller_->theme());
    // host automation, state recall and native menu commands move the drawn controls
    for (auto* c : {knob_, inout_, switch_, mix_}) {
        const float v = float(controller_->getParamNormalized(c->getTag()));
        if (!c->isEditing() && c->getValueNormalized() != v) { c->setValueNormalized(v); c->invalid(); }
    }
}

double CryEditor::paramNormalized(Vst::ParamID id) const { return controller_->getParamNormalized(id); }
void CryEditor::beginGesture(Vst::ParamID id) { controller_->beginEdit(id); }
void CryEditor::perform(Vst::ParamID id, double n) {
    n = std::clamp(n, 0.0, 1.0);
    controller_->setParamNormalized(id, n);
    controller_->performEdit(id, n);
}
void CryEditor::endGesture(Vst::ParamID id) { controller_->endEdit(id); }

tresult PLUGIN_API CryEditor::findParameter(int32 xPos, int32 yPos, Vst::ParamID& resultTag) {
    const CPoint p(xPos, yPos);
    if (static_cast<KnobControl*>(knob_) && static_cast<KnobControl*>(knob_)->hit(p)) { resultTag = kPitchId; return kResultTrue; }
    if (mix_ && static_cast<ScrewControl*>(mix_)->hit(p)) { resultTag = kMixId; return kResultTrue; }
    if (switch_ && switch_->getViewSize().pointInside(p)) { resultTag = kTimbreId; return kResultTrue; }
    if (inout_ && inout_->getViewSize().pointInside(p)) { resultTag = kBypassId; return kResultTrue; }
    return kResultFalse;
}

void CryEditor::openContextMenu(CControl* control, CPoint where) {
    if (!frame || !control) return;
    const Vst::ParamID id = Vst::ParamID(control->getTag());
    // 1. the host's own menu for this parameter (automation, type-in, reset ... as the host offers)
    if (FUnknownPtr<Vst::IComponentHandler3> h3 = controller_->getComponentHandler()) {
        Vst::ParamID pid = id;
        if (Vst::IContextMenu* menu = h3->createContextMenu(this, &pid)) {
            CPoint p = where;
            frame->getTransform().transform(p);   // view coordinates, as VSTGUI's VST3Editor does
            controller_->noteUiEvent(id, "host-menu");
            frame->doAfterEventProcessing([menu, p]() {
                menu->popup(UCoord(p.x), UCoord(p.y));
                menu->release();
            });
            return;
        }
    }
    // 2. local fallback for hosts without a parameter menu: type a value / reset
    controller_->noteUiEvent(id, "local-menu");
    auto* m = new COptionMenu(CRect(where, CPoint(1, 1)), nullptr, -1);
    auto* type = new CCommandMenuItem(CCommandMenuItem::Desc("Type value..."));
    type->setActions([this, control](CCommandMenuItem*) { startTextEntry(control); });
    m->addEntry(type);
    auto* reset = new CCommandMenuItem(CCommandMenuItem::Desc("Reset to default"));
    reset->setActions([this, id](CCommandMenuItem*) {
        Vst::ParameterInfo pi{};
        for (int32 i = 0; i < controller_->getParameterCount(); ++i)
            if (controller_->getParameterInfo(i, pi) == kResultOk && pi.id == id) {
                beginGesture(id); perform(id, pi.defaultNormalizedValue); endGesture(id);
                break;
            }
    });
    m->addEntry(reset);
    SharedPointer<CFrame> f = frame;
    frame->doAfterEventProcessing([m, f, where]() {
        m->setStyle(COptionMenu::kPopupStyle);
        m->popup(f, where);
        m->forget();
    });
}

void CryEditor::startTextEntry(CControl* control) {
    if (!frame || !control) return;
    finishTextEntry(false);
    textParam_ = Vst::ParamID(control->getTag());
    const CRect cr = control->getViewSize();
    CRect r(0, 0, 84, 18);
    r.offset(cr.getCenter().x - 42, cr.getCenter().y - 9);
    textEdit_ = new CTextEdit(r, this, -100);
    Vst::String128 s;
    controller_->getParamStringByValue(textParam_, controller_->getParamNormalized(textParam_), s);
    std::string utf8;
    for (int i = 0; s[i] && i < 127; ++i) utf8.push_back(s[i] < 128 ? char(s[i]) : '?');
    textEdit_->setText(utf8.c_str());
    textEdit_->setBackColor(CColor(10, 16, 34, 235));
    textEdit_->setFontColor(CColor(230, 236, 245));
    textEdit_->setFrameColor(CColor(120, 140, 190));
    textEdit_->setHoriAlign(kCenterText);
    frame->addView(textEdit_);
    textEdit_->takeFocus();
}

void CryEditor::finishTextEntry(bool commit) {
    if (!textEdit_ || !frame) return;
    if (commit) {
        const std::string t = textEdit_->getText().getString();
        Vst::String128 s{};
        size_t i = 0;
        for (; i < t.size() && i < 127; ++i) s[i] = Vst::TChar(static_cast<unsigned char>(t[i]));
        s[i] = 0;
        Vst::ParamValue v = 0;
        if (controller_->getParamValueByString(textParam_, s, v) == kResultOk) { beginGesture(textParam_); perform(textParam_, v); endGesture(textParam_); }
    }
    CTextEdit* te = textEdit_;
    textEdit_ = nullptr;
    frame->doAfterEventProcessing([f = SharedPointer<CFrame>(frame), te]() { f->removeView(te); });
}

void CryEditor::valueChanged(CControl* control) {
    if (control == textEdit_) { finishTextEntry(true); return; }
    const auto tag = Vst::ParamID(control->getTag());
    const double v = control->getValueNormalized();
    // The secret theme switch: IN/OUT turned back on (LED lights) while a theme letter is held.
    // (The value itself was already sent by the control as an exact edit.)
    if (tag == kBypassId && v < 0.5) {
        const int t = Cry::heldThemeKey(typedKey_);
        if (t >= 0) {
            controller_->setTheme(t);
            loadTheme(t);
        }
    }
}

void CryEditor::onKeyboardEvent(KeyboardEvent& e, CFrame*) {
    // Track the letter held down for platforms where the OS key state cannot be queried. Never consumed.
    const char c = e.character < 128 ? char(std::toupper(int(e.character))) : 0;
    if (Cry::themeForKey(c) < 0) return;
    if (e.type == EventType::KeyDown) typedKey_ = c;
    else if (e.type == EventType::KeyUp && typedKey_ == c) typedKey_ = 0;
}

} // namespace Glide
