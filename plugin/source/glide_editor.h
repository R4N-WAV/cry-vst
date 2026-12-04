// Glide VST3 - editor (VSTGUI, constructed in code).
#pragma once
#include "glide/draw_curve.h"
#include "public.sdk/source/vst/vstguieditor.h"
#include "vstgui/vstgui.h"

namespace Glide {

class GlideVstController;
class CurveView;

class GlideEditor : public Steinberg::Vst::VSTGUIEditor, public VSTGUI::IControlListener {
public:
    explicit GlideEditor(GlideVstController* controller);
    ~GlideEditor() override;

    bool PLUGIN_API open(void* parent, const VSTGUI::PlatformType& platformType) override;
    void PLUGIN_API close() override;
    void valueChanged(VSTGUI::CControl* control) override;
    void beginEdit(VSTGUI_INT32 index) override;
    void endEdit(VSTGUI_INT32 index) override;

    // curve editing (called by CurveView)
    GlideVstController* ctrl() const { return controller_; }
    void curveEdited(const glide::DrawCurve& c, int selected);
    void selectionChanged(int selected);

private:
    void refresh();
    void refreshSelectionFields();
    void applyPointField(int tag, const std::string& text);

    GlideVstController* controller_;
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer_;
    VSTGUI::CTextLabel* readout_ = nullptr;
    VSTGUI::CTextLabel* hostLane_ = nullptr;
    VSTGUI::CTextLabel* status_ = nullptr;
    VSTGUI::CTextLabel* timbreLabel_ = nullptr;
    VSTGUI::CTextEdit* pitchEntry_ = nullptr;
    VSTGUI::CSlider* pitchSlider_ = nullptr;
    VSTGUI::CSlider* timbreSlider_ = nullptr;
    VSTGUI::CSegmentButton* mode_ = nullptr;
    VSTGUI::CSegmentButton* quality_ = nullptr;
    VSTGUI::CTextButton* bypass_ = nullptr;
    VSTGUI::CTextEdit* fBeat_ = nullptr;
    VSTGUI::CTextEdit* fPitch_ = nullptr;
    VSTGUI::CTextEdit* fCurve_ = nullptr;
    VSTGUI::CTextEdit* fLoop_ = nullptr;
    VSTGUI::CTextEdit* fGrid_ = nullptr;
    VSTGUI::CTextButton* fShape_ = nullptr;
    VSTGUI::CTextButton* fSnapSt_ = nullptr;
    CurveView* curveView_ = nullptr;
    int selected_ = -1;
    bool syncing_ = false;
};

} // namespace Glide
