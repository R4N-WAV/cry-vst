// Cry VST3 - editor: the rendered hardware panel (VSTGUI, bitmaps from the Blender scene).
#pragma once
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "pluginterfaces/vst/ivstcontextmenu.h"
#include "pluginterfaces/vst/ivstplugview.h"
#include <string>
#include "public.sdk/source/vst/vstguieditor.h"
#include "vstgui/vstgui.h"

namespace Glide {

class GlideVstController;

// Implements IParameterFinder so hosts can map a mouse position to the parameter under it.
class CryEditor : public Steinberg::Vst::VSTGUIEditor,
                  public Steinberg::Vst::IParameterFinder,
                  public Steinberg::IPlugViewContentScaleSupport,
                  public VSTGUI::IControlListener,
                  public VSTGUI::IKeyboardHook {
public:
    explicit CryEditor(GlideVstController* controller);
    ~CryEditor() override;

    bool PLUGIN_API open(void* parent, const VSTGUI::PlatformType& platformType) override;
    void PLUGIN_API close() override;
    void valueChanged(VSTGUI::CControl* control) override;
    void onKeyboardEvent(VSTGUI::KeyboardEvent& event, VSTGUI::CFrame* frame) override;
    // VSTGUI reports gestures of every control by tag; only real parameters reach the host (the text
    // field's tag -100 must not become beginEdit(4294967196): v1.5.0 sent that)
    void beginEdit(VSTGUI_INT32 index) override { if (index >= 0) VSTGUIEditor::beginEdit(index); }
    void endEdit(VSTGUI_INT32 index) override { if (index >= 0) VSTGUIEditor::endEdit(index); }

    // IPlugViewContentScaleSupport (v1.6.0): the host's display scale (Windows 125/150/200 %) zooms the
    // whole panel and the view reports the scaled size, so the panel covers the host's client area.
    Steinberg::tresult PLUGIN_API setContentScaleFactor(ScaleFactor factor) override;
    double contentScale() const { return scale_; }
    Steinberg::tresult PLUGIN_API onSize(Steinberg::ViewRect* newSize) override;

    // IParameterFinder
    Steinberg::tresult PLUGIN_API findParameter(Steinberg::int32 xPos, Steinberg::int32 yPos, Steinberg::Vst::ParamID& resultTag) override;

    // Shared by every control (called from the mouse router before any drag/toggle starts):
    // the host's own menu for the control's parameter (IComponentHandler3), else local actions.
    void openContextMenu(VSTGUI::CControl* control, VSTGUI::CPoint where);
    // Exact edits from the controls (double precision, one bounded gesture each).
    void beginGesture(Steinberg::Vst::ParamID id);
    void perform(Steinberg::Vst::ParamID id, double normalized);
    void endGesture(Steinberg::Vst::ParamID id);
    double paramNormalized(Steinberg::Vst::ParamID id) const;
    void startTextEntry(VSTGUI::CControl* control);
    // v1.6.0: exact semitone entry and the host-lane equivalent of the current pitch
    void copyClipValue(bool unit01);
    static std::string clipItemLabel(double st, bool unit01);
    void addPitchItems(Steinberg::Vst::IContextMenu* menu, VSTGUI::CControl* knob);
    void showReadout(bool withLane);
    // v1.6.0 confirmed input repair on the IN/OUT context menu: check / apply proposal / reset to Preserve
    void addInputItems(Steinberg::Vst::IContextMenu* menu);
    void inputAction(int tag);   // 11 check, 12 apply the proposal, 13 reset to Preserve
    std::string inputItemLabel(int tag) const;   // empty: item not offered now
    void showMessage(const std::string& text, int ticks = 230);
    bool isOpen() const { return frame != nullptr; }

    DELEGATE_REFCOUNT(Steinberg::Vst::VSTGUIEditor)
    Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID iid, void** obj) override;

private:
    void loadTheme(int theme);
    void refresh();
    void finishTextEntry(bool commit);

    GlideVstController* controller_;
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer_;
    VSTGUI::CView* bgView_ = nullptr;
    VSTGUI::CControl* knob_ = nullptr;
    VSTGUI::CControl* inout_ = nullptr;
    VSTGUI::CControl* switch_ = nullptr;
    VSTGUI::CControl* mix_ = nullptr;
    VSTGUI::CTextEdit* textEdit_ = nullptr;
    VSTGUI::CTextLabel* readout_ = nullptr;
    double readoutNorm_ = -1.0;
    int readoutTicks_ = 0;
    Steinberg::Vst::ParamID textParam_ = 0;
    int theme_ = -1;
    double scale_ = 1.0;
    void applyScale();
    char typedKey_ = 0;   // letter key the editor saw go down and not yet up
};

} // namespace Glide
