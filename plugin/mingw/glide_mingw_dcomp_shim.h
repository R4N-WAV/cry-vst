// Force-included (mingw-w64 only) into VSTGUI's win32directcomposition.cpp.
// mingw-w64's <dcomp.h> lacks IDCompositionVisual3, which VSTGUI uses only to set
// visual opacity. We declare a stand-in with a deliberately private IID that no
// DirectComposition object implements, so QueryInterface fails and VSTGUI takes its
// existing "not supported" path. Nothing is ever called through this vtable, so a
// layout mismatch with the real interface cannot occur. Glide's editor uses no
// opacity animation or layered views.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dcomp.h>

#undef INTERFACE
#define INTERFACE IDCompositionVisual3
DECLARE_INTERFACE_IID_(IDCompositionVisual3, IDCompositionVisualDebug, "6A1F0B52-31C9-4C1E-9F0A-6C1D9E0B7A41")
{
    STDMETHOD(SetOpacity)(float opacity) PURE;
    STDMETHOD(SetOpacity)(IDCompositionAnimation* animation) PURE;
};
#undef INTERFACE
__CRT_UUID_DECL(IDCompositionVisual3, 0x6a1f0b52, 0x31c9, 0x4c1e, 0x9f, 0x0a, 0x6c, 0x1d, 0x9e, 0x0b, 0x7a, 0x41);
