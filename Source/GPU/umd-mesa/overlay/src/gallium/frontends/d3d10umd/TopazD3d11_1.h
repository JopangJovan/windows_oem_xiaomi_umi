/*
 * TopazD3d11_1.h - Direct3D 11.0 / 11.1 DDI + DXGI 1.1 / 1.2 DDI layer for Adreno 740 Freedreno UMD.
 *
 * Bridges Windows 11 D3D11.1 runtime (DWM, Edge/Chromium ANGLE, Skia, DirectComposition,
 * Media Foundation) onto Gallium Freedreno (Adreno 740) with zero NULL DDI entries.
 */
#pragma once

#include "DriverIncludes.h"

struct Device;

void TopazBootTrace(const char *fmt, ...);

HRESULT APIENTRY TopazGetCaps(D3D10DDI_HADAPTER hAdapter, const D3D10_2DDIARG_GETCAPS *pData);

void TopazFillD3d11DeviceFuncs(D3D11DDI_DEVICEFUNCS *f);
void TopazFillD3d11_1DeviceFuncs(D3D11_1DDI_DEVICEFUNCS *f);
void TopazFillDxgi1_1Funcs(DXGI1_1_DDI_BASE_FUNCTIONS *f);
void TopazFillDxgi1_2Funcs(DXGI1_2_DDI_BASE_FUNCTIONS *f);
