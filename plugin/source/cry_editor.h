// Cry VST3 - editor: the rendered hardware panel (VSTGUI, bitmaps from the Blender scene).
#pragma once
#include "public.sdk/source/vst/vstguieditor.h"
#include "vstgui/vstgui.h"

namespace Glide {

class GlideVstController;

class CryEditor : public Steinberg::Vst::VSTGUIEditor, public VSTGUI::IControlListener, public VSTGUI::IKeyboardHook {
public:
    explicit CryEditor(GlideVstController* controller);
    ~CryEditor() override;

    bool PLUGIN_API open(void* parent, const VSTGUI::PlatformType& platformType) override;
    void PLUGIN_API close() override;
    void valueChanged(VSTGUI::CControl* control) override;
    void onKeyboardEvent(VSTGUI::KeyboardEvent& event, VSTGUI::CFrame* frame) override;

private:
    void loadTheme(int theme);
    void refresh();

    GlideVstController* controller_;
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer_;
    VSTGUI::CControl* knob_ = nullptr;
    VSTGUI::CControl* inout_ = nullptr;
    VSTGUI::CControl* switch_ = nullptr;
    int theme_ = -1;
    char typedKey_ = 0;   // letter key the editor saw go down and not yet up
};

} // namespace Glide
