#include "glide_ids.h"
#include "glide_vst_controller.h"
#include "glide_vst_processor.h"
#include "version.h"
#include "public.sdk/source/main/pluginfactory.h"

#define stringPluginName "Glide"

BEGIN_FACTORY_DEF(GLIDE_VENDOR, GLIDE_URL, GLIDE_EMAIL)

DEF_CLASS2(INLINE_UID_FROM_FUID(Glide::kProcessorUID), PClassInfo::kManyInstances, kVstAudioEffectClass, stringPluginName,
           Vst::kDistributable, Vst::PlugType::kFxPitchShift, GLIDE_VERSION_STR, kVstVersionString,
           Glide::GlideVstProcessor::createInstance)

DEF_CLASS2(INLINE_UID_FROM_FUID(Glide::kControllerUID), PClassInfo::kManyInstances, kVstComponentControllerClass,
           stringPluginName "Controller", 0, "", GLIDE_VERSION_STR, kVstVersionString,
           Glide::GlideVstController::createInstance)

END_FACTORY
