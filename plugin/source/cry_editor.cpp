#include "cry_editor.h"
#include "cry_layout.h"
#include "cry_theme.h"
#include "glide_ids.h"
#include "glide_vst_controller.h"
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
#include <cmath>
#include <string>

using namespace VSTGUI;
using namespace Steinberg;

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

// A control drawn as one frame of a sprite sheet (frames left to right, then top to bottom).
class SpriteControl : public CControl {
public:
    SpriteControl(const CRect& r, IControlListener* l, int32_t tag, int frames, int cols)
    : CControl(r, l, tag), frames_(frames), cols_(cols) {}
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
protected:
    SharedPointer<CBitmap> sheet_;
    int frames_, cols_;
};

// PITCH: vertical drag (Shift/Ctrl: fine), wheel, double-click resets to 0 st.
class KnobControl : public SpriteControl {
public:
    KnobControl(const CRect& r, IControlListener* l, int32_t tag)
    : SpriteControl(r, l, tag, Cry::Layout::kKnobFrames, Cry::Layout::kKnobCols) { setDefaultValue(0.5f); setWheelInc(1.f / 24.f); }
    int frameIndex() const override { return int(std::lround(getValueNormalized() * (frames_ - 1))); }
    CLASS_METHODS(KnobControl, CControl)

    bool hit(const CPoint& p) const {
        const CPoint c(Cry::Layout::kKnobCenter[0], Cry::Layout::kKnobCenter[1]);
        const double dx = p.x - c.x, dy = p.y - c.y, r = Cry::Layout::kKnobRadius + 4;
        return dx * dx + dy * dy <= r * r;
    }
    void onMouseDownEvent(MouseDownEvent& e) override {
        if (!e.buttonState.isLeft() || !hit(e.mousePosition)) return;
        if (e.clickCount >= 2) {
            beginEdit(); setValue(getDefaultValue()); valueChanged(); endEdit();
            e.consumed = true;
            e.ignoreFollowUpMoveAndUpEvents(true);
            return;
        }
        beginEdit();
        dragging_ = true;
        lastY_ = e.mousePosition.y;
        e.consumed = true;
    }
    void onMouseMoveEvent(MouseMoveEvent& e) override {
        if (!dragging_) return;
        const bool fine = e.modifiers.has(ModifierKey::Shift) || e.modifiers.has(ModifierKey::Control);
        const double perPixel = (fine ? 0.1 : 1.0) / 240.0;   // 240 px for the whole sweep
        const double v = std::clamp(getValueNormalized() + (lastY_ - e.mousePosition.y) * perPixel, 0.0, 1.0);
        lastY_ = e.mousePosition.y;
        if (float(v) != getValueNormalized()) { setValueNormalized(float(v)); valueChanged(); invalid(); }
        e.consumed = true;
    }
    void onMouseUpEvent(MouseUpEvent& e) override {
        if (dragging_) { dragging_ = false; endEdit(); }
        e.consumed = true;
    }
    void onMouseCancelEvent(MouseCancelEvent& e) override {
        if (dragging_) { dragging_ = false; endEdit(); }
        e.consumed = true;
    }
    void onMouseWheelEvent(MouseWheelEvent& e) override {
        if (!hit(e.mousePosition) || e.deltaY == 0) return;
        const bool fine = e.modifiers.has(ModifierKey::Shift) || e.modifiers.has(ModifierKey::Control);
        const double step = (fine ? 0.1 : 1.0) / 24.0;   // 1 st per notch, 0.1 st fine
        beginEdit();
        setValueNormalized(float(std::clamp(getValueNormalized() + (e.deltaY > 0 ? step : -step), 0.0, 1.0)));
        valueChanged();
        endEdit();
        invalid();
        e.consumed = true;
    }
private:
    bool dragging_ = false;
    CCoord lastY_ = 0;
};

// IN/OUT button and FORMANT toggle: two frames, a click flips the value.
class ToggleControl : public SpriteControl {
public:
    ToggleControl(const CRect& r, IControlListener* l, int32_t tag) : SpriteControl(r, l, tag, 2, 2) {}
    int frameIndex() const override { return getValueNormalized() >= 0.5f ? 1 : 0; }
    CLASS_METHODS(ToggleControl, CControl)
    void onMouseDownEvent(MouseDownEvent& e) override {
        if (!e.buttonState.isLeft()) return;
        beginEdit();
        setValueNormalized(getValueNormalized() >= 0.5f ? 0.f : 1.f);
        valueChanged();
        endEdit();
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
    ViewRect vr(0, 0, Cry::Layout::kWidth, Cry::Layout::kHeight);
    setRect(vr);
}

CryEditor::~CryEditor() = default;

bool PLUGIN_API CryEditor::open(void* parent, const PlatformType& platformType) {
    if (frame) return false;
    frame = new CFrame(CRect(0, 0, Cry::Layout::kWidth, Cry::Layout::kHeight), this);
    frame->setBackgroundColor(CColor(28, 52, 120));
    knob_ = new KnobControl(logicalRect(Cry::Layout::kKnobRect), this, kPitchId);
    inout_ = new ToggleControl(logicalRect(Cry::Layout::kInoutRect), this, kBypassId);
    switch_ = new ToggleControl(logicalRect(Cry::Layout::kSwitchRect), this, kTimbreId);
    for (auto* c : {knob_, inout_, switch_}) frame->addView(c);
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
        frame->unregisterKeyboardHook(this);
        frame->forget();
        frame = nullptr;
    }
    knob_ = inout_ = switch_ = nullptr;
}

void CryEditor::loadTheme(int theme) {
    if (!frame || theme == theme_) return;
    theme_ = theme;
    const std::string t = Cry::themeName(theme);
    if (auto bg = loadBitmap("bg_" + t + ".png")) frame->setBackground(bg);
    static_cast<SpriteControl*>(knob_)->setSheet(loadBitmap("knob_" + t + ".png"));
    static_cast<SpriteControl*>(inout_)->setSheet(loadBitmap("inout_" + t + ".png"));
    static_cast<SpriteControl*>(switch_)->setSheet(loadBitmap("switch_" + t + ".png"));
    frame->invalid();
}

void CryEditor::refresh() {
    if (!frame) return;
    if (controller_->theme() != theme_) loadTheme(controller_->theme());
    for (auto* c : {knob_, inout_, switch_}) {
        const float v = float(controller_->getParamNormalized(c->getTag()));
        if (!c->isEditing() && c->getValueNormalized() != v) { c->setValueNormalized(v); c->invalid(); }
    }
}

void CryEditor::valueChanged(CControl* control) {
    const auto tag = Vst::ParamID(control->getTag());
    const double v = control->getValueNormalized();
    // The secret theme switch: IN/OUT turned back on (LED lights) while a theme letter is held.
    if (tag == kBypassId && controller_->getParamNormalized(kBypassId) >= 0.5 && v < 0.5) {
        const int t = Cry::heldThemeKey(typedKey_);
        if (t >= 0) {
            controller_->setTheme(t);
            loadTheme(t);
        }
    }
    controller_->setParamNormalized(tag, v);
    controller_->performEdit(tag, v);
}

void CryEditor::onKeyboardEvent(KeyboardEvent& e, CFrame*) {
    // Track the letter held down for platforms where the OS key state cannot be queried. Never consumed.
    const char c = e.character < 128 ? char(std::toupper(int(e.character))) : 0;
    if (Cry::themeForKey(c) < 0) return;
    if (e.type == EventType::KeyDown) typedKey_ = c;
    else if (e.type == EventType::KeyUp && typedKey_ == c) typedKey_ = 0;
}

} // namespace Glide
